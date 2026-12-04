"""Tasten: Status abfragen, Einstellungen senden, Uhrzeit senden; an der Brücke: Anlernen."""

from __future__ import annotations

from homeassistant.components.button import ButtonEntity
from homeassistant.const import EntityCategory
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddEntitiesCallback

from . import MaxConfigEntry
from .entity import MaxEntity, setup_platform
from .hub import MaxDevice, MaxHub


async def async_setup_entry(hass: HomeAssistant, entry: MaxConfigEntry, async_add_entities: AddEntitiesCallback) -> None:
    hub = entry.runtime_data

    def factory(hub: MaxHub, dev: MaxDevice):
        if not (dev.is_radiator or dev.is_wall):
            return []
        out = [MaxButton(hub, dev, "status"), MaxButton(hub, dev, "send_time")]
        if dev.is_radiator:
            out.append(MaxButton(hub, dev, "send_settings"))
        return out

    entry.async_on_unload(setup_platform(hass, hub, async_add_entities, factory))


class MaxButton(MaxEntity, ButtonEntity):
    def __init__(self, hub, dev, key: str) -> None:
        super().__init__(hub, dev, key)
        self._key = key
        self._attr_translation_key = key
        self._attr_entity_category = EntityCategory.DIAGNOSTIC if key == "status" else EntityCategory.CONFIG

    async def async_press(self) -> None:
        if self._key == "status":
            await self.hub.async_wakeup(self.dev.address)
        elif self._key == "send_settings":
            await self.hub.async_send_settings(self.dev.address)
        elif self._key == "send_time":
            await self.hub.async_send_time(self.dev.address)
