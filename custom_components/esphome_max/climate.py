"""Heizkörper- und Wandthermostate."""

from __future__ import annotations

from typing import Any

from homeassistant.components.climate import (
    ATTR_HVAC_MODE,
    ClimateEntity,
    ClimateEntityFeature,
    HVACAction,
    HVACMode,
)
from homeassistant.components.climate.const import PRESET_BOOST, PRESET_COMFORT, PRESET_ECO, PRESET_NONE
from homeassistant.const import ATTR_TEMPERATURE, UnitOfTemperature
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddEntitiesCallback

from . import MaxConfigEntry
from . import protocol as P
from .entity import MaxEntity, setup_platform
from .hub import MaxDevice, MaxHub

OFF_TEMP = 4.5


async def async_setup_entry(hass: HomeAssistant, entry: MaxConfigEntry, async_add_entities: AddEntitiesCallback) -> None:
    def factory(hub: MaxHub, dev: MaxDevice):
        if dev.is_radiator or dev.is_wall:
            return [MaxClimate(hub, dev)]
        return []

    entry.async_on_unload(setup_platform(hass, entry.runtime_data, async_add_entities, factory))


class MaxClimate(MaxEntity, ClimateEntity):
    _attr_name = None
    _attr_temperature_unit = UnitOfTemperature.CELSIUS
    _attr_target_temperature_step = 0.5
    _attr_min_temp = OFF_TEMP
    _attr_max_temp = 30.5
    _attr_hvac_modes = [HVACMode.OFF, HVACMode.HEAT, HVACMode.AUTO]
    _attr_preset_modes = [PRESET_NONE, PRESET_COMFORT, PRESET_ECO, PRESET_BOOST]
    _attr_supported_features = (
        ClimateEntityFeature.TARGET_TEMPERATURE
        | ClimateEntityFeature.PRESET_MODE
        | ClimateEntityFeature.TURN_OFF
        | ClimateEntityFeature.TURN_ON
    )

    def __init__(self, hub: MaxHub, dev: MaxDevice) -> None:
        super().__init__(hub, dev, "climate")
        self._preset = PRESET_NONE
        self._last_on_temp = 20.0

    # Immer verfügbar, solange das Gerät angelernt ist: Fehlende Werte zeigen sich als „unbekannt“,
    # die Bedienung bleibt aber erreichbar (z. B. direkt nach einem Neustart).

    @property
    def current_temperature(self) -> float | None:
        return self.hub.room_temperature(self.dev)

    @property
    def target_temperature(self) -> float | None:
        return self.dev.state.target

    @property
    def hvac_mode(self) -> HVACMode | None:
        s = self.dev.state
        if s.mode is None:
            # Modus noch nicht gemeldet (Wandthermostate senden ihn selten): aus der Solltemperatur schließen
            if s.target is not None and s.target <= OFF_TEMP:
                return HVACMode.OFF
            return HVACMode.HEAT
        if s.mode == P.MODE_AUTO:
            return HVACMode.AUTO
        if s.target is not None and s.target <= OFF_TEMP:
            return HVACMode.OFF
        return HVACMode.HEAT

    @property
    def hvac_action(self) -> HVACAction | None:
        if self.hvac_mode == HVACMode.OFF:
            return HVACAction.OFF
        if self.dev.state.valve is None:
            return None
        return HVACAction.HEATING if self.dev.state.valve > 0 else HVACAction.IDLE

    @property
    def preset_mode(self) -> str:
        if self.dev.state.mode == P.MODE_BOOST:
            return PRESET_BOOST
        return self._preset if self._preset != PRESET_BOOST else PRESET_NONE

    @property
    def extra_state_attributes(self) -> dict[str, Any]:
        attrs: dict[str, Any] = {"adresse": f"{self.dev.address:06X}"}
        if self.dev.vwt:
            attrs["virtuelles_wandthermostat"] = f"{self.dev.vwt['address']:06X}"
            attrs["raumtemperatur_von"] = self.dev.vwt["entity_id"]
            attrs["verknuepft"] = self.dev.vwt.get("linked", False)
        if self.dev.vwc:
            attrs["virtueller_fensterkontakt"] = f"{self.dev.vwc['address']:06X}"
            attrs["fensterkontakte_von"] = self.dev.vwc.get("entity_ids", [])
        return attrs

    async def async_set_temperature(self, **kwargs: Any) -> None:
        temp = kwargs.get(ATTR_TEMPERATURE)
        mode = kwargs.get(ATTR_HVAC_MODE) or self.hvac_mode or HVACMode.HEAT
        if temp is None:
            return
        self._preset = PRESET_NONE
        if mode == HVACMode.AUTO:
            await self.hub.async_set_temperature(self.dev.address, P.MODE_AUTO, temp)
        else:
            await self.hub.async_set_temperature(self.dev.address, P.MODE_MANUAL, temp)

    async def async_set_hvac_mode(self, hvac_mode: HVACMode) -> None:
        self._preset = PRESET_NONE
        target = self.dev.state.target
        if hvac_mode == HVACMode.OFF:
            if target and target > OFF_TEMP:
                self._last_on_temp = target
            await self.hub.async_set_temperature(self.dev.address, P.MODE_MANUAL, OFF_TEMP)
        elif hvac_mode == HVACMode.HEAT:
            t = target if target and target > OFF_TEMP else self._last_on_temp
            await self.hub.async_set_temperature(self.dev.address, P.MODE_MANUAL, t)
        elif hvac_mode == HVACMode.AUTO:
            # Temperatur 0 = zurück zum Wochenprogramm im Thermostat
            await self.hub.async_set_temperature(self.dev.address, P.MODE_AUTO, 0)

    async def async_set_preset_mode(self, preset_mode: str) -> None:
        self._preset = preset_mode
        if preset_mode == PRESET_COMFORT:
            await self.hub.async_comfort(self.dev.address)
        elif preset_mode == PRESET_ECO:
            await self.hub.async_eco(self.dev.address)
        elif preset_mode == PRESET_BOOST:
            await self.hub.async_set_temperature(self.dev.address, P.MODE_BOOST, self.dev.state.target or 0)
        self.async_write_ha_state()

    async def async_turn_on(self) -> None:
        await self.async_set_hvac_mode(HVACMode.HEAT)

    async def async_turn_off(self) -> None:
        await self.async_set_hvac_mode(HVACMode.OFF)
