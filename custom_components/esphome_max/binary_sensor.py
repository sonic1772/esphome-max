"""Batterie schwach und Fensterkontakte."""

from __future__ import annotations

from homeassistant.components.binary_sensor import BinarySensorDeviceClass, BinarySensorEntity
from homeassistant.const import EntityCategory
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddEntitiesCallback

from . import MaxConfigEntry
from .const import TYPE_SHUTTER
from .entity import MaxEntity, setup_platform
from .hub import MaxDevice, MaxHub


async def async_setup_entry(hass: HomeAssistant, entry: MaxConfigEntry, async_add_entities: AddEntitiesCallback) -> None:
    def factory(hub: MaxHub, dev: MaxDevice):
        out = [MaxBattery(hub, dev)]
        if dev.device_type == TYPE_SHUTTER:
            out.append(MaxWindow(hub, dev))
        return out

    entry.async_on_unload(setup_platform(hass, entry.runtime_data, async_add_entities, factory))


class MaxBattery(MaxEntity, BinarySensorEntity):
    _attr_device_class = BinarySensorDeviceClass.BATTERY
    _attr_entity_category = EntityCategory.DIAGNOSTIC

    def __init__(self, hub, dev) -> None:
        super().__init__(hub, dev, "battery")

    @property
    def is_on(self):
        return self.dev.state.battery_low


class MaxWindow(MaxEntity, BinarySensorEntity):
    _attr_name = None
    _attr_device_class = BinarySensorDeviceClass.WINDOW

    def __init__(self, hub, dev) -> None:
        super().__init__(hub, dev, "window")

    @property
    def is_on(self):
        return self.dev.state.window_open
