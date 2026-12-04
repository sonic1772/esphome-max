"""Wandthermostat: Ist-Temperatur anzeigen."""

from __future__ import annotations

from typing import Any

from homeassistant.components.switch import SwitchEntity
from homeassistant.const import EntityCategory
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddEntitiesCallback
from homeassistant.helpers.restore_state import RestoreEntity

from . import MaxConfigEntry
from .entity import MaxEntity, setup_platform
from .hub import MaxDevice, MaxHub


async def async_setup_entry(hass: HomeAssistant, entry: MaxConfigEntry, async_add_entities: AddEntitiesCallback) -> None:
    def factory(hub: MaxHub, dev: MaxDevice):
        return [MaxDisplaySwitch(hub, dev)] if dev.is_wall else []

    entry.async_on_unload(setup_platform(hass, entry.runtime_data, async_add_entities, factory))


class MaxDisplaySwitch(MaxEntity, SwitchEntity, RestoreEntity):
    _attr_translation_key = "display_actual"
    _attr_entity_category = EntityCategory.CONFIG

    def __init__(self, hub, dev) -> None:
        super().__init__(hub, dev, "display_actual")
        self._attr_is_on = False

    async def async_added_to_hass(self) -> None:
        await super().async_added_to_hass()
        if (last := await self.async_get_last_state()) is not None:
            self._attr_is_on = last.state == "on"

    async def async_turn_on(self, **kwargs: Any) -> None:
        await self.hub.async_display_actual(self.dev.address, True)
        self._attr_is_on = True
        self.async_write_ha_state()

    async def async_turn_off(self, **kwargs: Any) -> None:
        await self.hub.async_display_actual(self.dev.address, False)
        self._attr_is_on = False
        self.async_write_ha_state()
