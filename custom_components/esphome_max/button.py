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
            out.append(MaxButton(hub, dev, "unlink_vwt"))
            out.append(MaxButton(hub, dev, "unlink_vwc"))
        return out

    entry.async_on_unload(setup_platform(hass, hub, async_add_entities, factory))


class MaxButton(MaxEntity, ButtonEntity):
    def __init__(self, hub, dev, key: str) -> None:
        super().__init__(hub, dev, key)
        self._key = key
        self._attr_translation_key = key
        self._attr_entity_category = EntityCategory.DIAGNOSTIC if key == "status" else EntityCategory.CONFIG

    @property
    def available(self) -> bool:
        # Trennen-Tasten nur, wenn es etwas zu trennen gibt
        if self._key == "unlink_vwt":
            return self.dev.vwt is not None
        if self._key == "unlink_vwc":
            return self.dev.vwc is not None
        return True

    async def async_press(self) -> None:
        if self._key == "status":
            await self.hub.async_wakeup(self.dev.address)
        elif self._key == "send_settings":
            await self.hub.async_send_settings(self.dev.address)
        elif self._key == "send_time":
            await self.hub.async_send_time(self.dev.address)
        elif self._key == "unlink_vwt":
            await self.hub.async_configure_vwt(self.dev.address, None, None)
        elif self._key == "unlink_vwc":
            await self.hub.async_configure_vwc(self.dev.address, None, None)
