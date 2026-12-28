"""Verbindung zur ESPHome-Funkbrücke und Gerätelogik."""

from __future__ import annotations

import dataclasses

from collections import deque
from collections.abc import Callable
from dataclasses import dataclass, field
from datetime import timedelta
import logging
import time
from typing import Any
import uuid

from homeassistant.config_entries import ConfigEntry
from homeassistant.const import ATTR_DEVICE_ID, STATE_ON, STATE_UNAVAILABLE, STATE_UNKNOWN
from homeassistant.core import CALLBACK_TYPE, Event, HomeAssistant, callback
from homeassistant.helpers import device_registry as dr
from homeassistant.helpers.dispatcher import async_dispatcher_send
from homeassistant.helpers.event import (
    async_call_later,
    async_track_state_change_event,
    async_track_time_change,
    async_track_time_interval,
)
from homeassistant.helpers.storage import Store
from homeassistant.util import dt as dt_util

from . import protocol as P
from .const import (
    CONF_SERVICE_PREFIX,
    DEFAULT_SETTINGS,
    DOMAIN,
    EVENT_DEVICES,
    EVENT_MESSAGE,
    EVENT_PAIRED,
    EVENT_TX,
    RADIATOR_TYPES,
    SIGNAL_NEW_DEVICE,
    SIGNAL_UPDATE,
    TYPE_NAMES,
    TYPE_WALL,
    VWC_RETRIES,
    VWC_RETRY_S,
    VWT_DELTA,
    VWT_INTERVAL_S,
    VWT_MIN_GAP_S,
    TIME_SYNC_GAP_S,
    TIME_SYNC_HOUR,
    TIME_SYNC_RETRIES,
    TIME_SYNC_RETRY_S,
    TIME_SYNC_MINUTE,
    VWT_SWITCH_GUARD_MIN,
)

_LOGGER = logging.getLogger(__name__)

STORAGE_VERSION = 1


def fmt(address: int) -> str:
    return f"{address:06X}"


@dataclass
class MaxDevice:
    """Ein angelerntes Gerät und sein letzter bekannter Zustand."""

    address: int
    device_type: int
    serial: str = ""
    name: str | None = None
    settings: dict = field(default_factory=lambda: dict(DEFAULT_SETTINGS))
    # Virtuelles Wandthermostat / virtueller Fensterkontakt: {"address": int, "entity_id": str, "linked": bool}
    vwt: dict | None = None
    vwc: dict | None = None
    # Wochenprogramm, wie es das Gerät zuletzt quittiert hat: {"Montag": [{"temperature", "until"}], …}
    # (das Gerät meldet sein Programm nicht; unbekannte Tage fehlen)
    week_profile: dict = field(default_factory=dict)
    # Echte Partner (Wandthermostat <-> Heizkörper): {"1A6AFD": {"linked": bool}}, auf beiden Seiten gespeichert
    partners: dict = field(default_factory=dict)
    # Laufzeit
    week_writing: set = field(default_factory=set)
    week_error: str | None = None
    state: P.DeviceState = field(default_factory=P.DeviceState)
    rssi: float | None = None
    last_seen: float | None = None
    # Wann das Gerät zuletzt eine Solltemperatur gemeldet hat (oder HA eine gesetzt hat), Unix-Zeit
    target_at: float | None = None

    @property
    def is_radiator(self) -> bool:
        return self.device_type in RADIATOR_TYPES

    @property
    def is_wall(self) -> bool:
        return self.device_type == TYPE_WALL

    @property
    def display_name(self) -> str:
        return self.name or f"{TYPE_NAMES.get(self.device_type, 'MAX!')} {fmt(self.address)}"

    def to_store(self) -> dict:
        return {
            "address": self.address,
            "device_type": self.device_type,
            "serial": self.serial,
            "name": self.name,
            "settings": self.settings,
            "vwt": self.vwt,
            "vwc": self.vwc,
            "week_profile": self.week_profile,
            "partners": self.partners,
            # letzter bekannter Zustand – damit nach einem Neustart die Bedienung sofort da ist
            "state": dataclasses.asdict(self.state),
            "rssi": self.rssi,
            "last_seen": self.last_seen,
            "target_at": self.target_at,
        }

    @classmethod
    def from_store(cls, d: dict) -> MaxDevice:
        settings = dict(DEFAULT_SETTINGS)
        settings.update(d.get("settings") or {})
        return cls(
            address=d["address"],
            device_type=d["device_type"],
            serial=d.get("serial", ""),
            name=d.get("name"),
            settings=settings,
            vwt=d.get("vwt"),
            vwc=_migrate_vwc(d.get("vwc")),
            week_profile=d.get("week_profile") or {},
            partners=d.get("partners") or {},
            state=P.DeviceState(**{k: v for k, v in (d.get("state") or {}).items() if k in P.DeviceState.__dataclass_fields__}),
            rssi=d.get("rssi"),
            last_seen=d.get("last_seen"),
            target_at=d.get("target_at"),
        )


def _migrate_vwc(vwc: dict | None) -> dict | None:
    """Ältere Speicherstände hatten nur einen Fensterkontakt (entity_id)."""
    if not vwc:
        return vwc
    if "entity_ids" not in vwc:
        eid = vwc.pop("entity_id", None)
        vwc["entity_ids"] = [eid] if eid else []
    return vwc


def _as_list(value: str | list[str] | None) -> list[str]:
    if not value:
        return []
    if isinstance(value, str):
        return [value]
    return [v for v in dict.fromkeys(value) if v]


class MaxHub:
    """Spricht über die ESPHome-Aktionen max_* mit der Funkbrücke."""

    def __init__(self, hass: HomeAssistant, entry: ConfigEntry) -> None:
        self.hass = hass
        self.entry = entry
        self.prefix: str = entry.data[CONF_SERVICE_PREFIX]
        self.store: Store = Store(hass, STORAGE_VERSION, f"{DOMAIN}.{entry.entry_id}")
        self.devices: dict[int, MaxDevice] = {}
        self.bridge_device_id: str | None = None
        self.bridge_address: int | None = None
        self._unsubs: list[CALLBACK_TYPE] = []
        self._vwt_unsubs: dict[int, list[CALLBACK_TYPE]] = {}
        self._vwt_last: dict[int, tuple[float, float]] = {}
        self._vwc_last: dict[int, bool] = {}
        self._vwc_retry: dict[int, CALLBACK_TYPE] = {}
        self._tx_waiters: dict[str, Callable[[str], None]] = {}
        # Letzte Telegramme für die Seite in der Seitenleiste
        self.log: deque[dict] = deque(maxlen=60)
        self.pairing_until: float = 0.0

    # ------------------------------------------------------------------ Start / Stopp

    async def async_setup(self) -> None:
        data = await self.store.async_load() or {}
        self.bridge_device_id = data.get("bridge_device_id")
        for d in data.get("devices", []):
            dev = MaxDevice.from_store(d)
            self.devices[dev.address] = dev

        bus = self.hass.bus
        self._unsubs.append(bus.async_listen(EVENT_MESSAGE, self._on_message))
        self._unsubs.append(bus.async_listen(EVENT_PAIRED, self._on_paired))
        self._unsubs.append(bus.async_listen(EVENT_DEVICES, self._on_devices))
        self._unsubs.append(bus.async_listen(EVENT_TX, self._on_tx))

        # Liste der angelernten Geräte vom ESP holen; virtuelle Adressen erneut anmelden
        await self.async_call("max_list", {})
        for dev in self.devices.values():
            self._setup_virtual(dev)

        # Thermostate ohne bekannten Zustand einmal abfragen (z. B. nach dem ersten Start), damit die
        # Bedienung nicht erst beim nächsten eigenen Telegramm des Geräts erscheint. Gestaffelt, je ~1 s Sendezeit.
        @callback
        def _query(_now) -> None:
            delay = 0
            for dev in list(self.devices.values()):
                if (dev.is_radiator or dev.is_wall) and dev.state.mode is None:
                    self._later(delay, self.async_wakeup, dev.address)
                    delay += 5

        self._unsubs.append(async_call_later(self.hass, 30, _query))

        # Uhrzeit täglich abgleichen. 03:17 liegt nach beiden Zeitumstellungen (02→03 und 03→02 Uhr).
        self._unsubs.append(
            async_track_time_change(
                self.hass, self._daily_time_sync, hour=TIME_SYNC_HOUR, minute=TIME_SYNC_MINUTE, second=0
            )
        )

    async def async_unload(self) -> None:
        for unsub in self._unsubs:
            unsub()
        self._unsubs.clear()
        for subs in self._vwt_unsubs.values():
            for unsub in subs:
                unsub()
        self._vwt_unsubs.clear()
        for unsub in self._vwc_retry.values():
            unsub()
        self._vwc_retry.clear()

    async def async_save(self) -> None:
        await self.store.async_save(self._store_data())

    # ------------------------------------------------------------------ ESP-Aktionen

    async def async_call(self, action: str, data: dict[str, Any]) -> None:
        service = f"{self.prefix}_{action}"
        if not self.hass.services.has_service("esphome", service):
            _LOGGER.warning("Aktion esphome.%s nicht gefunden – ist api_bridge: true gesetzt und der ESP online?", service)
            return
        await self.hass.services.async_call("esphome", service, data, blocking=False)

    async def async_send(
        self,
        dst: int,
        msg_type: int,
        payload: bytes = b"",
        *,
        wake: bool = True,
        src: int | None = None,
        on_result: Callable[[str], None] | None = None,
    ) -> None:
        token = uuid.uuid4().hex[:8]
        if on_result is not None:
            self._tx_waiters[token] = on_result
        await self.async_call(
            "max_send",
            {
                "dst": fmt(dst),
                "type": msg_type,
                "payload": payload.hex().upper(),
                "wake": wake,
                "src": fmt(src) if src else "",
                "token": token,
            },
        )

    # ------------------------------------------------------------------ Ereignisse vom ESP

    def _from_our_bridge(self, event: Event) -> bool:
        dev_id = event.data.get(ATTR_DEVICE_ID)
        if self.bridge_device_id is None:
            return True  # noch nicht zugeordnet – wird mit max_rf_devices festgelegt
        return dev_id == self.bridge_device_id

    @callback
    def _on_devices(self, event: Event) -> None:
        # Antwort auf max_list – damit wissen wir, von welchem ESPHome-Gerät die Ereignisse kommen
        if self.bridge_device_id is None and event.data.get(ATTR_DEVICE_ID):
            self.bridge_device_id = event.data[ATTR_DEVICE_ID]
        if not self._from_our_bridge(event):
            return
        try:
            self.bridge_address = int(event.data.get("address", "0"), 16)
        except ValueError:
            pass
        changed = False
        for item in filter(None, event.data.get("paired", "").split(",")):
            parts = item.split(":")
            try:
                address = int(parts[0], 16)
                dtype = int(parts[1]) if len(parts) > 1 else 1
            except ValueError:
                continue
            serial = parts[2] if len(parts) > 2 else ""
            if address not in self.devices:
                self._add_device(address, dtype, serial)
                changed = True
        if changed or self.bridge_device_id:
            self.hass.async_create_task(self.async_save())

    @callback
    def _on_paired(self, event: Event) -> None:
        if not self._from_our_bridge(event):
            return
        try:
            address = int(event.data["address"], 16)
            dtype = int(event.data.get("device_type", "1"))
        except (KeyError, ValueError):
            return
        serial = event.data.get("serial", "")
        dev = self.devices.get(address)
        if dev is None:
            dev = self._add_device(address, dtype, serial)
        else:
            dev.serial = serial or dev.serial
        _LOGGER.info("MAX!-Gerät %s angelernt (%s, %s)", fmt(address), TYPE_NAMES.get(dtype), serial)
        self.hass.async_create_task(self.async_save())
        # Nach dem Anlernen die gespeicherten Einstellungen schicken
        if dev.is_radiator:
            self.hass.async_create_task(self.async_send_settings(address))

    @callback
    def _on_tx(self, event: Event) -> None:
        if not self._from_our_bridge(event):
            return
        cb = self._tx_waiters.pop(event.data.get("token", ""), None)
        if cb is not None:
            cb(event.data.get("result", ""))

    @callback
    def _on_message(self, event: Event) -> None:
        if not self._from_our_bridge(event):
            return
        try:
            src = int(event.data["src"], 16)
            dst = int(event.data["dst"], 16)
            msg_type = int(event.data["type"])
            payload = bytes.fromhex(event.data.get("payload", ""))
            rssi = float(event.data.get("rssi", "nan"))
        except (KeyError, ValueError):
            return
        self.log.appendleft(
            {
                "time": time.time(),
                "src": fmt(src),
                "dst": fmt(dst),
                "type": msg_type,
                "payload": payload.hex().upper(),
                "rssi": rssi,
            }
        )
        dev = self.devices.get(src)
        if dev is None:
            return
        if msg_type == P.TIME_INFORMATION and not payload and dst == self.bridge_address:
            # Gerät fragt nach der Uhrzeit (z. B. nach einem Batteriewechsel) – es empfängt gerade
            _LOGGER.info("%s fragt nach der Uhrzeit", fmt(src))
            self.hass.async_create_task(self.async_send_time(src, wake=False))
        dev.rssi = rssi
        dev.last_seen = time.time()
        new = P.decode(dev.device_type, msg_type, payload)
        if new is not None:
            # Fensterkontakt sendet ShutterContactState; Thermostat an sein WT sendet SetTemperature
            if msg_type == P.SET_TEMPERATURE and not self._is_ours(dst):
                new = None  # Befehl eines anderen Geräts an dieses – kein Zustand
        if new is not None:
            for key, value in vars(new).items():
                if value is not None:
                    setattr(dev.state, key, value)
            if new.target is not None:
                dev.target_at = time.time()
        self._signal(src)

    def _is_ours(self, address: int) -> bool:
        if address == self.bridge_address:
            return True
        return any(
            (d.vwt and d.vwt.get("address") == address) or (d.vwc and d.vwc.get("address") == address)
            for d in self.devices.values()
        )

    # ------------------------------------------------------------------ Geräte

    def _add_device(self, address: int, dtype: int, serial: str) -> MaxDevice:
        dev = MaxDevice(address=address, device_type=dtype, serial=serial)
        self.devices[address] = dev
        async_dispatcher_send(self.hass, SIGNAL_NEW_DEVICE.format(entry_id=self.entry.entry_id), dev)
        return dev

    @callback
    def _store_data(self) -> dict:
        return {
            "bridge_device_id": self.bridge_device_id,
            "devices": [d.to_store() for d in self.devices.values()],
        }

    def _signal(self, address: int) -> None:
        # Zustand verzögert sichern (höchstens alle 60 s ein Schreibvorgang)
        self.store.async_delay_save(self._store_data, 60)
        async_dispatcher_send(self.hass, SIGNAL_UPDATE.format(entry_id=self.entry.entry_id, address=address))

    def device_info(self, dev: MaxDevice) -> dr.DeviceInfo:
        return dr.DeviceInfo(
            identifiers={(DOMAIN, fmt(dev.address))},
            name=dev.display_name,
            manufacturer="eQ-3",
            model=TYPE_NAMES.get(dev.device_type, "MAX!"),
            serial_number=dev.serial or None,
        )

    @callback
    def link_via_bridge(self, dev: MaxDevice) -> None:
        """Gerät in HA als „verbunden über“ die Funkbrücke eintragen."""
        if not self.bridge_device_id:
            return
        reg = dr.async_get(self.hass)
        entry = reg.async_get_device(identifiers={(DOMAIN, fmt(dev.address))})
        if entry is not None and entry.via_device_id != self.bridge_device_id:
            reg.async_update_device(entry.id, via_device_id=self.bridge_device_id)

    async def async_pair(self, seconds: int = 60) -> None:
        self.pairing_until = time.time() + seconds
        await self.async_call("max_pair", {"seconds": seconds})

    def device_registry_id(self, dev: MaxDevice) -> str | None:
        entry = dr.async_get(self.hass).async_get_device(identifiers={(DOMAIN, fmt(dev.address))})
        return entry.id if entry else None

    def used_addresses(self) -> set[int]:
        used = set(self.devices)
        if self.bridge_address:
            used.add(self.bridge_address)
        for d in self.devices.values():
            for v in (d.vwt, d.vwc):
                if v:
                    used.add(v["address"])
        return used

    def allocate_address(self, base: int) -> int:
        """Nächste freie virtuelle Adresse ab base (z. B. 0x4D4201 für Wandthermostate)."""
        used = self.used_addresses()
        a = base
        while a in used:
            a += 1
        return a

    async def async_forget(self, address: int) -> None:
        dev = self.devices.pop(address, None)
        if dev is not None:
            self._teardown_virtual(dev, remove=True)
            self._cancel_vwc_retry(address)
            for other in self.devices.values():
                if other.partners.pop(fmt(address), None) is not None:
                    self._signal(other.address)
        await self.async_call("max_forget", {"address": fmt(address)})
        await self.async_save()

    # ------------------------------------------------------------------ Wandthermostat <-> Heizkörper

    def linked_partners(self, address: int) -> list[int]:
        """Adressen der verknüpften (quittierten) echten Partner, die hier angelernt sind."""
        dev = self.devices.get(address)
        if dev is None:
            return []
        return [int(k, 16) for k, v in dev.partners.items() if v.get("linked") and int(k, 16) in self.devices]

    async def async_link_wall(self, address: int, partner: int, link: bool = True) -> None:
        """Echtes Wandthermostat mit einem Heizkörper verknüpfen (oder trennen).

        Beide müssen an dieser Funkbrücke angelernt sein. Die Zentrale schickt jedem Gerät die Adresse des
        anderen (AddLinkPartner/RemoveLinkPartner mit Gerätetyp); danach sprechen sie direkt miteinander.
        """
        a = self.devices.get(address)
        b = self.devices.get(partner)
        if a is None or b is None:
            raise ValueError("Beide Geräte müssen an dieser Funkbrücke angelernt sein")
        if not ((a.is_wall and b.is_radiator) or (a.is_radiator and b.is_wall)):
            raise ValueError("Verknüpfen geht nur zwischen Wandthermostat und Heizkörperthermostat")
        msg = P.ADD_LINK_PARTNER if link else P.REMOVE_LINK_PARTNER
        ka, kb = fmt(a.address), fmt(b.address)
        if link:
            a.partners[kb] = {"linked": False}
            b.partners[ka] = {"linked": False}
        acked: set[int] = set()

        def done(dev_addr: int, result: str) -> None:
            if result != "acked":
                _LOGGER.warning("%s an %s: %s", "Verknüpfen" if link else "Trennen", fmt(dev_addr), result)
                if link:
                    for d, k in ((a, kb), (b, ka)):
                        if k in d.partners:
                            d.partners[k]["error"] = f"keine Quittung von {fmt(dev_addr)}"
                    self._signal(a.address)
                    self._signal(b.address)
                return
            acked.add(dev_addr)
            if len(acked) == 2 and link:
                a.partners[kb] = {"linked": True}
                b.partners[ka] = {"linked": True}
                self.hass.async_create_task(self.async_save())
                self._signal(a.address)
                self._signal(b.address)

        if not link:
            # Lokal sofort entfernen; lehnt ein Gerät ab, merkt es sich den Partner evtl. weiter (Log-Warnung)
            a.partners.pop(kb, None)
            b.partners.pop(ka, None)
        await self.async_send(
            a.address, msg, P.link_partner(b.address, b.device_type), on_result=lambda r: done(a.address, r)
        )
        await self.async_send(
            b.address, msg, P.link_partner(a.address, a.device_type), on_result=lambda r: done(b.address, r)
        )
        await self.async_save()
        self._signal(a.address)
        self._signal(b.address)

    # ------------------------------------------------------------------ Befehle

    async def async_set_temperature(self, address: int, mode: int, temperature: float) -> None:
        dev = self.devices[address]
        await self.async_send(address, P.SET_TEMPERATURE, P.set_temperature(mode, temperature))
        # Optimistisch übernehmen, die Quittung bestätigt
        dev.state.mode = mode
        if temperature > 0:
            dev.state.target = temperature
            dev.target_at = time.time()
        self._signal(address)

    async def async_comfort(self, address: int) -> None:
        await self.async_send(address, P.SET_COMFORT_TEMPERATURE)

    async def async_eco(self, address: int) -> None:
        await self.async_send(address, P.SET_ECO_TEMPERATURE)

    async def async_wakeup(self, address: int) -> None:
        await self.async_send(address, P.WAKE_UP, b"\x3f")

    async def async_send_settings(self, address: int) -> None:
        dev = self.devices[address]
        if not dev.is_radiator:
            _LOGGER.warning("Einstellungen gibt es bisher nur für Heizkörperthermostate")
            return
        await self.async_send(address, P.CONFIG_TEMPERATURES, P.config_temperatures(dev.settings))
        await self.async_send(address, P.CONFIG_VALVE, P.config_valve(dev.settings))

    async def async_update_setting(self, address: int, key: str, value: float) -> None:
        dev = self.devices[address]
        dev.settings[key] = value
        await self.async_save()
        await self.async_send_settings(address)

    async def async_display_actual(self, address: int, actual: bool) -> None:
        await self.async_send(address, P.SET_DISPLAY_ACTUAL_TEMPERATURE, b"\x04" if actual else b"\x00")

    async def async_set_week_profile(self, address: int, days: list[str], points: list[dict]) -> None:
        """Wochenprogramm für die angegebenen Tage schreiben. Ein Tag gilt erst als übernommen,
        wenn alle seine Telegramme quittiert sind; bis dahin steht er in week_writing."""
        dev = self.devices[address]
        if not dev.is_radiator and not dev.is_wall:
            raise ValueError("Wochenprogramm gibt es nur für Thermostate")
        day_points = P.normalize_day(points)  # wirft ValueError mit verständlichem Text
        days = [d for d in P.WEEKDAYS if d in days]  # Reihenfolge wie im Gerät, Unbekanntes raus
        if not days:
            raise ValueError("Kein Wochentag gewählt")
        dev.week_error = None
        for day in days:
            parts = P.week_profile_parts(day, day_points)
            dev.week_writing.add(day)
            pending = {"left": len(parts), "failed": False}

            def done(result: str, day=day, pending=pending) -> None:
                if pending["failed"]:
                    return
                if result in ("acked", "sent"):
                    pending["left"] -= 1
                    if pending["left"] == 0:
                        dev.week_profile[day] = [dict(p) for p in day_points]
                        dev.week_writing.discard(day)
                        self.hass.async_create_task(self.async_save())
                        self._signal(address)
                else:
                    pending["failed"] = True
                    dev.week_writing.discard(day)
                    dev.week_error = f"{day}: keine Quittung vom Thermostat ({result})"
                    self._signal(address)

            for part in parts:
                await self.async_send(address, P.CONFIG_WEEK_PROFILE, part, on_result=done)
        self._signal(address)

    async def async_send_time(self, address: int, wake: bool = True) -> None:
        """Aktuelle HA-Zeit an ein Gerät. wake=False nur als direkte Antwort, solange das Gerät empfängt."""
        await self.async_send(address, P.TIME_INFORMATION, P.time_information(dt_util.now()), wake=wake)

    @callback
    def _daily_time_sync(self, _now) -> None:
        """Alle Thermostate nacheinander mit der HA-Zeit stellen (gestaffelt, je ~1 s Sendezeit)."""
        delay = 0
        for dev in list(self.devices.values()):
            if dev.is_radiator or dev.is_wall:
                self._later(delay, self._async_sync_time, dev.address)
                delay += TIME_SYNC_GAP_S

    async def _async_sync_time(self, address: int, attempt: int = 0) -> None:
        """Zeit senden; ohne Quittung nach TIME_SYNC_RETRY_S bis zu TIME_SYNC_RETRIES-mal wiederholen."""

        def done(result: str) -> None:
            if result != "failed":
                return
            if attempt >= TIME_SYNC_RETRIES:
                _LOGGER.warning("Uhrzeit an %s nicht angekommen (%d Versuche)", fmt(address), attempt + 1)
                return

            @callback
            def _retry(_now) -> None:
                self.hass.async_create_task(self._async_sync_time(address, attempt + 1))

            self._unsubs.append(async_call_later(self.hass, TIME_SYNC_RETRY_S, _retry))

        await self.async_send(
            address, P.TIME_INFORMATION, P.time_information(dt_util.now()), wake=True, on_result=done
        )

    def _later(self, delay: float, func, address: int) -> None:
        """func(address) nach delay Sekunden im Event-Loop starten.

        Der Rückruf muss als @callback markiert sein: Ein einfaches Lambda führt HA im Thread-Pool aus,
        und hass.async_create_task von dort ist nicht erlaubt.
        """

        @callback
        def _run(_now) -> None:
            self.hass.async_create_task(func(address))

        self._unsubs.append(async_call_later(self.hass, delay, _run))

    # ------------------------------------------------------------------ Virtuelles Wandthermostat / Fensterkontakt

    async def async_configure_vwt(self, address: int, vwt_address: int | None, entity_id: str | None) -> None:
        """Virtuelles Wandthermostat einrichten (oder mit None entfernen) und verknüpfen."""
        dev = self.devices[address]
        old = dev.vwt
        if old:
            self._teardown_virtual(dev, which="vwt")
            if old.get("linked"):
                await self.async_send(address, P.REMOVE_LINK_PARTNER, P.link_partner(old["address"], 3))
            await self.async_call("max_remove_virtual", {"address": fmt(old["address"])})
        dev.vwt = None
        self._setup_virtual(dev)  # Fensterkontakt-Abos wiederherstellen
        if vwt_address and entity_id:
            dev.vwt = {"address": vwt_address, "entity_id": entity_id, "linked": False}
            await self.async_call("max_add_virtual", {"address": fmt(vwt_address)})

            def done(result: str) -> None:
                if result == "acked" and dev.vwt:
                    dev.vwt["linked"] = True
                    self.hass.async_create_task(self.async_save())
                    self._setup_virtual(dev)
                    self.hass.async_create_task(self._async_vwt_tick(dev, force=True))
                    self._signal(address)

            await self.async_send(address, P.ADD_LINK_PARTNER, P.link_partner(vwt_address, 3), on_result=done)
        await self.async_save()
        self._signal(address)

    async def async_configure_vwc(
        self, address: int, vwc_address: int | None, entity_ids: str | list[str] | None
    ) -> None:
        """Virtuellen Fensterkontakt einrichten (oder ohne Sensoren entfernen) und verknüpfen.

        Mehrere Sensoren (mehrere Fenster im Raum) ergeben EINEN virtuellen Kontakt:
        offen, sobald einer offen ist. Das spart Sendezeit und Verknüpfungsplätze.
        """
        dev = self.devices[address]
        sources = _as_list(entity_ids)
        old = dev.vwc
        # Nur die Sensorliste ändert sich, Adresse bleibt und ist verknüpft → nicht neu verknüpfen
        if old and sources and vwc_address == old["address"] and old.get("linked"):
            old["entity_ids"] = sources
            self._setup_virtual(dev)
            await self.async_save()
            # Nur senden, wenn sich der Gesamtzustand dadurch ändert (spart Sendezeit)
            await self._async_vwc_send(dev)
            self._signal(address)
            return
        if old:
            self._teardown_virtual(dev)
            self._cancel_vwc_retry(address)
            self._vwc_last.pop(address, None)
            if old.get("linked"):
                await self.async_send(address, P.REMOVE_LINK_PARTNER, P.link_partner(old["address"], 4))
            await self.async_call("max_remove_virtual", {"address": fmt(old["address"])})
        dev.vwc = None
        self._setup_virtual(dev)  # Wandthermostat-Abos wiederherstellen
        if vwc_address and sources:
            dev.vwc = {"address": vwc_address, "entity_ids": sources, "linked": False}
            await self.async_call("max_add_virtual", {"address": fmt(vwc_address)})

            def done(result: str) -> None:
                if result == "acked" and dev.vwc:
                    dev.vwc["linked"] = True
                    self.hass.async_create_task(self.async_save())
                    self._setup_virtual(dev)
                    self.hass.async_create_task(self._async_vwc_send(dev, force=True))
                    self._signal(address)

            await self.async_send(address, P.ADD_LINK_PARTNER, P.link_partner(vwc_address, 4), on_result=done)
        await self.async_save()
        self._signal(address)

    def entity_name(self, entity_id: str) -> str:
        """Anzeigename eines Sensors (wie in HA), sonst die Entitäts-ID."""
        st = self.hass.states.get(entity_id)
        if st is not None and st.name:
            return st.name
        return entity_id

    def _device_name(self, dev: MaxDevice) -> str:
        """Name wie in HA (vom Nutzer vergeben), sonst der Standardname."""
        entry = dr.async_get(self.hass).async_get_device(identifiers={(DOMAIN, fmt(dev.address))})
        if entry is not None:
            return entry.name_by_user or entry.name or dev.display_name
        return dev.display_name

    def link_summary(self, dev: MaxDevice) -> dict[str, Any]:
        """Klartext, womit das Thermostat verknüpft ist."""
        out: dict[str, Any] = {}
        if dev.vwt:
            out["raumtemperatur"] = self.entity_name(dev.vwt["entity_id"])
            out["raumtemperatur_entity"] = dev.vwt["entity_id"]
            out["raumtemperatur_status"] = "verknüpft" if dev.vwt.get("linked") else "wartet auf Bestätigung"
            out["virtuelles_wandthermostat"] = fmt(dev.vwt["address"])
        if dev.vwc:
            out["fensterkontakte"] = [self.entity_name(e) for e in dev.vwc.get("entity_ids", [])]
            out["fensterkontakte_entities"] = list(dev.vwc.get("entity_ids", []))
            out["fensterkontakte_status"] = "verknüpft" if dev.vwc.get("linked") else "wartet auf Bestätigung"
            out["virtueller_fensterkontakt"] = fmt(dev.vwc["address"])
        if dev.partners:
            key = "wandthermostate" if dev.is_radiator else "heizkoerper"
            out[key] = [
                {"adresse": k, "name": self._device_name(self.devices[int(k, 16)]) if int(k, 16) in self.devices else k,
                 "verknuepft": bool(v.get("linked"))}
                for k, v in dev.partners.items()
            ]
        return out

    def link_text(self, dev: MaxDevice) -> str:
        parts = []
        if dev.vwt:
            p = f"Raumtemperatur: {self.entity_name(dev.vwt['entity_id'])}"
            if not dev.vwt.get("linked"):
                p += " (wartet)"
            parts.append(p)
        if dev.vwc and dev.vwc.get("entity_ids"):
            names = ", ".join(self.entity_name(e) for e in dev.vwc["entity_ids"])
            p = f"Fenster: {names}"
            if not dev.vwc.get("linked"):
                p += " (wartet)"
            parts.append(p)
        for addr, info in dev.partners.items():
            other = self.devices.get(int(addr, 16))
            label = "Wandthermostat" if dev.is_radiator else "Heizkörper"
            name = self._device_name(other) if other else addr
            parts.append(f"{label}: {name}" + ("" if info.get("linked") else " (wartet)"))
        text = " · ".join(parts) if parts else "keine"
        return text if len(text) <= 255 else text[:252] + "…"

    def vwc_open(self, dev: MaxDevice) -> bool | None:
        """Zusammengefasster Fensterzustand: offen, sobald ein Sensor offen ist.

        Sensoren ohne Zustand (unbekannt/nicht verfügbar) zählen nicht. None, wenn keiner einen Zustand hat.
        """
        if not dev.vwc:
            return None
        known = False
        for eid in dev.vwc.get("entity_ids", []):
            st = self.hass.states.get(eid)
            if st is None or st.state in (STATE_UNKNOWN, STATE_UNAVAILABLE):
                continue
            known = True
            if st.state == STATE_ON:
                return True
        return False if known else None

    def room_temperature(self, dev: MaxDevice) -> float | None:
        """Raumtemperatur: vom Sensor des virtuellen Wandthermostats, sonst vom Gerät."""
        if dev.vwt and dev.vwt.get("linked"):
            st = self.hass.states.get(dev.vwt["entity_id"])
            if st is not None and st.state not in (STATE_UNKNOWN, STATE_UNAVAILABLE):
                try:
                    return float(st.state)
                except ValueError:
                    pass
        if dev.is_radiator:
            # Mit echtem Wandthermostat verknüpft: dessen Messwert ist die Raumtemperatur
            for addr, info in dev.partners.items():
                wt = self.devices.get(int(addr, 16))
                if info.get("linked") and wt is not None and wt.is_wall and wt.state.measured is not None:
                    return wt.state.measured
        return dev.state.measured

    def _setup_virtual(self, dev: MaxDevice) -> None:
        self._teardown_virtual(dev)
        subs: list[CALLBACK_TYPE] = []
        if dev.vwt and dev.vwt.get("linked"):

            async def _interval(_now) -> None:
                await self._async_vwt_tick(dev, force=True)

            @callback
            def _changed(_event) -> None:
                self.hass.async_create_task(self._async_vwt_tick(dev, force=False))
                self._signal(dev.address)

            subs.append(async_track_time_interval(self.hass, _interval, timedelta(seconds=VWT_INTERVAL_S)))
            subs.append(async_track_state_change_event(self.hass, [dev.vwt["entity_id"]], _changed))
        if dev.vwc and dev.vwc.get("linked"):

            @callback
            def _contact(_event) -> None:
                self.hass.async_create_task(self._async_vwc_send(dev))

            subs.append(async_track_state_change_event(self.hass, dev.vwc.get("entity_ids", []), _contact))
        if subs:
            self._vwt_unsubs[dev.address] = subs

    def _teardown_virtual(self, dev: MaxDevice, which: str | None = None, remove: bool = False) -> None:
        for unsub in self._vwt_unsubs.pop(dev.address, []):
            unsub()

    async def _async_vwt_tick(self, dev: MaxDevice, force: bool) -> None:
        if not (dev.vwt and dev.vwt.get("linked")):
            return
        temp = self.room_temperature(dev)
        if temp is None:
            return
        desired = self._vwt_desired(dev)
        if desired is None:
            return
        now = time.monotonic()
        last_t, last_ts = self._vwt_last.get(dev.address, (None, 0.0))
        if not force:
            if last_t is not None and abs(temp - last_t) < VWT_DELTA:
                return
            if now - last_ts < VWT_MIN_GAP_S:
                return
        self._vwt_last[dev.address] = (temp, now)
        await self.async_send(
            dev.address, P.WALL_THERMOSTAT_CONTROL, P.wall_thermostat_control(desired, temp), src=dev.vwt["address"]
        )

    def _vwt_desired(self, dev: MaxDevice) -> float | None:
        """Solltemperatur, die das virtuelle Wandthermostat mitschickt (None = jetzt nicht senden).

        Das Heizkörperthermostat übernimmt die Solltemperatur aus WallThermostatControl. Schickt HA
        kurz nach einem Schaltpunkt des Wochenprogramms noch den alten Sollwert, weil das Gerät den
        neuen noch nicht gemeldet hat, wird der Schaltpunkt überschrieben. Im Automatikbetrieb gilt
        deshalb: Hat das Gerät seit Beginn des laufenden Zeitraums keinen Sollwert gemeldet, wird der
        Wert aus dem Programm geschickt; kurz vor einem Schaltpunkt wird gar nicht gesendet, falls die
        Uhr des Geräts etwas vorgeht.
        """
        desired = dev.state.target
        if dev.state.mode != P.MODE_AUTO:
            return desired
        now = dt_util.now()
        prog = P.program_at(dev.week_profile, now)
        if prog is None:
            return desired
        temp, start, end = prog
        minute = now.hour * 60 + now.minute + now.second / 60
        if end - minute <= VWT_SWITCH_GUARD_MIN:
            return None
        slot_start = now.replace(hour=0, minute=0, second=0, microsecond=0) + timedelta(minutes=start)
        if dev.target_at is None or dev.target_at < slot_start.timestamp():
            return temp
        return desired

    def _cancel_vwc_retry(self, address: int) -> None:
        unsub = self._vwc_retry.pop(address, None)
        if unsub:
            unsub()

    async def _async_vwc_send(self, dev: MaxDevice, force: bool = False, attempt: int = 0) -> None:
        if not (dev.vwc and dev.vwc.get("linked")):
            return
        is_open = self.vwc_open(dev)
        if is_open is None:
            return
        if not force and attempt == 0 and self._vwc_last.get(dev.address) == is_open:
            return  # z. B. zweites Fenster geht auf, obwohl schon eins offen ist
        self._cancel_vwc_retry(dev.address)
        self._vwc_last[dev.address] = is_open
        address = dev.address

        def done(result: str) -> None:
            if result != "failed" or attempt >= VWC_RETRIES:
                return
            # Später noch einmal versuchen – mit dem dann aktuellen Zustand

            @callback
            def _retry(_now) -> None:
                self._vwc_retry.pop(address, None)
                d = self.devices.get(address)
                if d is not None:
                    self.hass.async_create_task(self._async_vwc_send(d, force=True, attempt=attempt + 1))

            self._vwc_retry[address] = async_call_later(self.hass, VWC_RETRY_S, _retry)

        await self.async_send(
            dev.address, P.SHUTTER_CONTACT_STATE, P.shutter_contact(is_open), src=dev.vwc["address"], on_result=done
        )
