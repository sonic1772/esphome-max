"""Websocket-Befehle für die Seite in der Seitenleiste."""

from __future__ import annotations

import time
from typing import Any

import voluptuous as vol

from homeassistant.components import websocket_api
from homeassistant.core import HomeAssistant, callback
from homeassistant.helpers import device_registry as dr, entity_registry as er

from . import protocol as P
from .const import DOMAIN, TYPE_NAMES
from .hub import MaxHub, fmt

VWT_BASE = 0x4D4201
VWC_BASE = 0x4D4301


def _hub(hass: HomeAssistant, entry_id: str | None) -> MaxHub | None:
    for e in hass.config_entries.async_loaded_entries(DOMAIN):
        if entry_id is None or e.entry_id == entry_id:
            return e.runtime_data
    return None


def _airtime_entity(hass: HomeAssistant, hub: MaxHub) -> str | None:
    if not hub.bridge_device_id:
        return None
    for ent in er.async_entries_for_device(er.async_get(hass), hub.bridge_device_id):
        if ent.domain == "sensor" and ent.unique_id.endswith("/sensor/Sendezeit letzte Stunde"):
            return ent.entity_id
    return None


def _brake_entity(hass: HomeAssistant, hub: MaxHub) -> str | None:
    if not hub.bridge_device_id:
        return None
    for ent in er.async_entries_for_device(er.async_get(hass), hub.bridge_device_id):
        if ent.domain == "switch" and ent.unique_id.endswith("/switch/Sendezeitbremse"):
            return ent.entity_id
    return None


def _device_payload(hass: HomeAssistant, hub: MaxHub) -> list[dict[str, Any]]:
    reg = dr.async_get(hass)
    out = []
    for dev in hub.devices.values():
        dev_id = hub.device_registry_id(dev)
        entry = reg.async_get(dev_id) if dev_id else None
        climate_entity = None
        if dev_id:
            for ent in er.async_entries_for_device(er.async_get(hass), dev_id):
                if ent.domain == "climate":
                    climate_entity = ent.entity_id
        s = dev.state
        out.append(
            {
                "address": fmt(dev.address),
                "device_type": dev.device_type,
                "type_name": TYPE_NAMES.get(dev.device_type, "?"),
                "serial": dev.serial,
                "device_id": dev_id,
                "name": (entry.name_by_user or entry.name) if entry else dev.display_name,
                "area_id": entry.area_id if entry else None,
                "climate_entity": climate_entity,
                "mode": s.mode,
                "target": s.target,
                "measured": s.measured,
                "room_temperature": hub.room_temperature(dev),
                "valve": s.valve,
                "battery_low": s.battery_low,
                "window_open": s.window_open,
                "rssi": dev.rssi,
                "last_seen": dev.last_seen,
                "vwt": {**dev.vwt, "address": fmt(dev.vwt["address"])} if dev.vwt else None,
                "vwc": {**dev.vwc, "address": fmt(dev.vwc["address"])} if dev.vwc else None,
                "week_profile": dev.week_profile,
                "week_writing": sorted(dev.week_writing, key=lambda d: P.WEEKDAYS.index(d)),
                "week_error": dev.week_error,
                "eq3_climate": _eq3_climate(hass, dev),
                "partners": [
                    {
                        "address": k,
                        "linked": bool(v.get("linked")),
                        "error": v.get("error"),
                    }
                    for k, v in dev.partners.items()
                ],
                "is_radiator": dev.is_radiator,
                "is_wall": dev.is_wall,
            }
        )
    return out


@callback
def async_register(hass: HomeAssistant) -> None:
    if hass.data.get(f"{DOMAIN}_ws"):
        return
    hass.data[f"{DOMAIN}_ws"] = True
    for handler in (ws_state, ws_pair, ws_set_vwt, ws_set_vwc, ws_forget, ws_command, ws_set_week, ws_set_wall_link):
        websocket_api.async_register_command(hass, handler)


@websocket_api.websocket_command({vol.Required("type"): "esphome_max/state", vol.Optional("entry_id"): str})
@websocket_api.require_admin
@callback
def ws_state(hass: HomeAssistant, connection: websocket_api.ActiveConnection, msg: dict) -> None:
    hub = _hub(hass, msg.get("entry_id"))
    if hub is None:
        connection.send_error(msg["id"], "not_found", "Keine Funkbrücke eingerichtet")
        return
    connection.send_result(
        msg["id"],
        {
            "entry_id": hub.entry.entry_id,
            "prefix": hub.prefix,
            "bridge_address": fmt(hub.bridge_address) if hub.bridge_address else None,
            "bridge_device_id": hub.bridge_device_id,
            "airtime_entity": _airtime_entity(hass, hub),
            "brake_entity": _brake_entity(hass, hub),
            "pairing_remaining": max(0, round(hub.pairing_until - time.time())),
            "devices": _device_payload(hass, hub),
            "log": list(hub.log)[:40],
        },
    )


@websocket_api.websocket_command(
    {vol.Required("type"): "esphome_max/pair", vol.Optional("entry_id"): str, vol.Optional("seconds", default=60): int}
)
@websocket_api.require_admin
@websocket_api.async_response
async def ws_pair(hass: HomeAssistant, connection: websocket_api.ActiveConnection, msg: dict) -> None:
    hub = _hub(hass, msg.get("entry_id"))
    if hub is None:
        connection.send_error(msg["id"], "not_found", "Keine Funkbrücke eingerichtet")
        return
    await hub.async_pair(max(10, min(300, msg["seconds"])))
    connection.send_result(msg["id"], {})


def _virtual_schema(kind: str):
    return {
        vol.Required("type"): f"esphome_max/{kind}",
        vol.Optional("entry_id"): str,
        vol.Required("address"): str,
        vol.Optional("entity_id"): vol.Any(str, None),
        vol.Optional("entity_ids"): vol.Any([str], None),
    }


async def _set_virtual(hass, connection, msg, base: int, which: str) -> None:
    hub = _hub(hass, msg.get("entry_id"))
    address = int(msg["address"], 16)
    if hub is None or address not in hub.devices:
        connection.send_error(msg["id"], "not_found", "Gerät unbekannt")
        return
    dev = hub.devices[address]
    if which == "vwc":
        entity_id = msg.get("entity_ids") or ([msg["entity_id"]] if msg.get("entity_id") else [])
    else:
        entity_id = msg.get("entity_id")
    current = getattr(dev, which)
    if entity_id:
        # Bestehende virtuelle Adresse weiterverwenden, sonst die nächste freie nehmen
        vaddr = current["address"] if current else hub.allocate_address(base)
    else:
        vaddr = None
    if which == "vwt":
        await hub.async_configure_vwt(address, vaddr, entity_id)
    else:
        await hub.async_configure_vwc(address, vaddr, entity_id)
    connection.send_result(msg["id"], {"virtual_address": fmt(vaddr) if vaddr else None})


@websocket_api.websocket_command(_virtual_schema("set_vwt"))
@websocket_api.require_admin
@websocket_api.async_response
async def ws_set_vwt(hass: HomeAssistant, connection: websocket_api.ActiveConnection, msg: dict) -> None:
    await _set_virtual(hass, connection, msg, VWT_BASE, "vwt")


@websocket_api.websocket_command(_virtual_schema("set_vwc"))
@websocket_api.require_admin
@websocket_api.async_response
async def ws_set_vwc(hass: HomeAssistant, connection: websocket_api.ActiveConnection, msg: dict) -> None:
    await _set_virtual(hass, connection, msg, VWC_BASE, "vwc")


@websocket_api.websocket_command(
    {vol.Required("type"): "esphome_max/forget", vol.Optional("entry_id"): str, vol.Required("address"): str}
)
@websocket_api.require_admin
@websocket_api.async_response
async def ws_forget(hass: HomeAssistant, connection: websocket_api.ActiveConnection, msg: dict) -> None:
    hub = _hub(hass, msg.get("entry_id"))
    if hub is None:
        connection.send_error(msg["id"], "not_found", "Keine Funkbrücke eingerichtet")
        return
    address = int(msg["address"], 16)
    dev_id = hub.devices.get(address) and hub.device_registry_id(hub.devices[address])
    await hub.async_forget(address)
    if dev_id:
        dr.async_get(hass).async_update_device(dev_id, remove_config_entry_id=hub.entry.entry_id)
    connection.send_result(msg["id"], {})


@websocket_api.websocket_command(
    {
        vol.Required("type"): "esphome_max/command",
        vol.Optional("entry_id"): str,
        vol.Required("address"): str,
        vol.Required("command"): vol.In(["status", "send_settings", "send_time"]),
    }
)
@websocket_api.require_admin
@websocket_api.async_response
async def ws_command(hass: HomeAssistant, connection: websocket_api.ActiveConnection, msg: dict) -> None:
    hub = _hub(hass, msg.get("entry_id"))
    address = int(msg["address"], 16)
    if hub is None or address not in hub.devices:
        connection.send_error(msg["id"], "not_found", "Gerät unbekannt")
        return
    cmd = msg["command"]
    if cmd == "status":
        await hub.async_wakeup(address)
    elif cmd == "send_settings":
        await hub.async_send_settings(address)
    elif cmd == "send_time":
        await hub.async_send_time(address)
    connection.send_result(msg["id"], {})


def _eq3_climate(hass: HomeAssistant, dev) -> str | None:
    """Gleiches Gerät in der Integration eq3_max (über die Seriennummer) – um dessen Wochenprogramm zu übernehmen."""
    if not dev.serial:
        return None
    for st in hass.states.async_all("climate"):
        if st.attributes.get("id") == dev.serial and st.attributes.get("wochenprogramm"):
            return st.entity_id
    return None


@websocket_api.websocket_command(
    {
        vol.Required("type"): "esphome_max/set_week",
        vol.Optional("entry_id"): str,
        vol.Required("address"): str,
        vol.Required("days"): [str],
        vol.Required("points"): [dict],
        vol.Optional("include_partners", default=False): bool,
    }
)
@websocket_api.require_admin
@websocket_api.async_response
async def ws_set_week(hass: HomeAssistant, connection: websocket_api.ActiveConnection, msg: dict) -> None:
    hub = _hub(hass, msg.get("entry_id"))
    address = int(msg["address"], 16)
    if hub is None or address not in hub.devices:
        connection.send_error(msg["id"], "not_found", "Gerät unbekannt")
        return
    try:
        targets = [address]
        if msg.get("include_partners"):
            targets += hub.linked_partners(address)
        for addr in targets:
            await hub.async_set_week_profile(addr, msg["days"], msg["points"])
    except (ValueError, KeyError, TypeError) as err:
        connection.send_error(msg["id"], "invalid", str(err))
        return
    connection.send_result(msg["id"], {})


@websocket_api.websocket_command(
    {
        vol.Required("type"): "esphome_max/set_wall_link",
        vol.Optional("entry_id"): str,
        vol.Required("address"): str,
        vol.Required("partner"): str,
        vol.Required("link"): bool,
    }
)
@websocket_api.require_admin
@websocket_api.async_response
async def ws_set_wall_link(hass: HomeAssistant, connection: websocket_api.ActiveConnection, msg: dict) -> None:
    hub = _hub(hass, msg.get("entry_id"))
    if hub is None:
        connection.send_error(msg["id"], "not_found", "Funkbrücke unbekannt")
        return
    try:
        await hub.async_link_wall(int(msg["address"], 16), int(msg["partner"], 16), msg["link"])
    except ValueError as err:
        connection.send_error(msg["id"], "invalid", str(err))
        return
    connection.send_result(msg["id"], {})
