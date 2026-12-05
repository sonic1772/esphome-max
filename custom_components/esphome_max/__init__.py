"""eQ-3 MAX! über eine ESPHome-Funkbrücke (esphome-max)."""

from __future__ import annotations

import hashlib

from pathlib import Path

import voluptuous as vol

from homeassistant.components import frontend, panel_custom
from homeassistant.components.http import StaticPathConfig

from homeassistant.config_entries import ConfigEntry
from homeassistant.const import Platform
from homeassistant.core import HomeAssistant, ServiceCall
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers import config_validation as cv

from . import websocket
from . import protocol as P
from .const import DOMAIN
from .hub import MaxHub

PANEL_URL = "esphome-max"
STATIC_URL = "/esphome_max_static"

PLATFORMS = [Platform.CLIMATE, Platform.SENSOR, Platform.BINARY_SENSOR, Platform.NUMBER, Platform.BUTTON, Platform.SWITCH]

type MaxConfigEntry = ConfigEntry[MaxHub]


def _addr(value) -> int:
    try:
        v = int(str(value), 16)
    except ValueError as err:
        raise vol.Invalid("Adresse als Hex angeben, z. B. 08FD79") from err
    if not 0 < v <= 0xFFFFFF:
        raise vol.Invalid("Adresse außerhalb 000001–FFFFFF")
    return v


async def async_setup_entry(hass: HomeAssistant, entry: MaxConfigEntry) -> bool:
    hub = MaxHub(hass, entry)
    await hub.async_setup()
    entry.runtime_data = hub
    await hass.config_entries.async_forward_entry_setups(entry, PLATFORMS)
    _register_services(hass)
    websocket.async_register(hass)
    await _async_register_panel(hass, entry)
    return True


async def _async_register_panel(hass: HomeAssistant, entry: MaxConfigEntry) -> None:
    """Eigene Seite „MAX! Heizung“ in der Seitenleiste (nur für Administratoren)."""
    if not hass.data.get(f"{DOMAIN}_static"):
        await hass.http.async_register_static_paths(
            [StaticPathConfig(STATIC_URL, str(Path(__file__).parent / "frontend"), False)]
        )
        hass.data[f"{DOMAIN}_static"] = True
    if PANEL_URL in hass.data.get(frontend.DATA_PANELS, {}):
        return
    # Version und Prüfsumme der Seite in die URL, damit der Browser nach einem Update die neue Seite lädt
    from homeassistant.loader import async_get_integration

    version = str((await async_get_integration(hass, DOMAIN)).version)
    panel_file = Path(__file__).parent / "frontend" / "panel.js"
    digest = await hass.async_add_executor_job(lambda: hashlib.md5(panel_file.read_bytes()).hexdigest()[:8])
    await panel_custom.async_register_panel(
        hass,
        frontend_url_path=PANEL_URL,
        webcomponent_name="esphome-max-panel",
        sidebar_title="MAX! Heizung",
        sidebar_icon="mdi:radiator",
        module_url=f"{STATIC_URL}/panel.js?v={version}-{digest}",
        require_admin=True,
        config={"entry_id": entry.entry_id, "version": version},
    )


async def async_unload_entry(hass: HomeAssistant, entry: MaxConfigEntry) -> bool:
    ok = await hass.config_entries.async_unload_platforms(entry, PLATFORMS)
    if ok:
        await entry.runtime_data.async_unload()
        if not [e for e in hass.config_entries.async_loaded_entries(DOMAIN) if e.entry_id != entry.entry_id]:
            frontend.async_remove_panel(hass, PANEL_URL)
    return ok


def _hub(hass: HomeAssistant, call: ServiceCall) -> MaxHub:
    entries = [e for e in hass.config_entries.async_loaded_entries(DOMAIN)]
    if not entries:
        raise HomeAssistantError("Keine MAX!-Funkbrücke eingerichtet")
    entry_id = call.data.get("entry_id")
    for e in entries:
        if entry_id is None or e.entry_id == entry_id:
            return e.runtime_data
    raise HomeAssistantError("Funkbrücke nicht gefunden")


def _register_services(hass: HomeAssistant) -> None:
    if hass.services.has_service(DOMAIN, "pair"):
        return

    async def pair(call: ServiceCall) -> None:
        await _hub(hass, call).async_pair(call.data.get("seconds", 60))

    async def forget(call: ServiceCall) -> None:
        await _hub(hass, call).async_forget(call.data["address"])

    async def virtual_wall_thermostat(call: ServiceCall) -> None:
        hub = _hub(hass, call)
        if call.data["address"] not in hub.devices:
            raise HomeAssistantError("Gerät unbekannt")
        await hub.async_configure_vwt(call.data["address"], call.data.get("virtual_address"), call.data.get("entity_id"))

    async def virtual_window_contact(call: ServiceCall) -> None:
        hub = _hub(hass, call)
        if call.data["address"] not in hub.devices:
            raise HomeAssistantError("Gerät unbekannt")
        await hub.async_configure_vwc(call.data["address"], call.data.get("virtual_address"), call.data.get("entity_id"))

    async def set_week_profile(call: ServiceCall) -> None:
        hub = _hub(hass, call)
        if call.data["address"] not in hub.devices:
            raise HomeAssistantError("Gerät unbekannt")
        try:
            await hub.async_set_week_profile(call.data["address"], call.data["weekday"], call.data["profile"])
        except ValueError as err:
            raise HomeAssistantError(str(err)) from err

    base = {vol.Optional("entry_id"): cv.string}
    hass.services.async_register(
        DOMAIN, "pair", pair, vol.Schema({**base, vol.Optional("seconds", default=60): vol.All(int, vol.Range(10, 300))})
    )
    hass.services.async_register(DOMAIN, "forget", forget, vol.Schema({**base, vol.Required("address"): _addr}))
    virt = vol.Schema(
        {
            **base,
            vol.Required("address"): _addr,
            vol.Optional("virtual_address"): _addr,
            vol.Optional("entity_id"): cv.entity_id,
        }
    )
    hass.services.async_register(DOMAIN, "virtual_wall_thermostat", virtual_wall_thermostat, virt)
    virt_contact = vol.Schema(
        {
            **base,
            vol.Required("address"): _addr,
            vol.Optional("virtual_address"): _addr,
            vol.Optional("entity_id"): cv.entity_ids,  # ein oder mehrere Fensterkontakte
        }
    )
    hass.services.async_register(DOMAIN, "virtual_window_contact", virtual_window_contact, virt_contact)
    hass.services.async_register(
        DOMAIN,
        "set_week_profile",
        set_week_profile,
        vol.Schema(
            {
                **base,
                vol.Required("address"): _addr,
                vol.Required("weekday"): vol.All(cv.ensure_list, [vol.In(P.WEEKDAYS)]),
                vol.Required("profile"): vol.All(cv.ensure_list, [dict]),
            }
        ),
    )
