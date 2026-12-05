"""Sensoren: Temperatur am Gerät, Ventilstellung, Empfang."""

from __future__ import annotations

from homeassistant.components.sensor import SensorDeviceClass, SensorEntity, SensorStateClass
from homeassistant.const import PERCENTAGE, SIGNAL_STRENGTH_DECIBELS_MILLIWATT, EntityCategory, UnitOfTemperature
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddEntitiesCallback

from . import MaxConfigEntry
from .entity import MaxEntity, setup_platform
from .hub import MaxDevice, MaxHub


async def async_setup_entry(hass: HomeAssistant, entry: MaxConfigEntry, async_add_entities: AddEntitiesCallback) -> None:
    def factory(hub: MaxHub, dev: MaxDevice):
        out = [MaxRssi(hub, dev)]
        if dev.is_radiator or dev.is_wall:
            out.append(MaxDeviceTemperature(hub, dev))
            out.append(MaxLinks(hub, dev))
        if dev.is_radiator:
            out.append(MaxValve(hub, dev))
        return out

    entry.async_on_unload(setup_platform(hass, entry.runtime_data, async_add_entities, factory))


class MaxDeviceTemperature(MaxEntity, SensorEntity):
    _attr_translation_key = "device_temperature"
    _attr_device_class = SensorDeviceClass.TEMPERATURE
    _attr_state_class = SensorStateClass.MEASUREMENT
    _attr_native_unit_of_measurement = UnitOfTemperature.CELSIUS

    def __init__(self, hub, dev) -> None:
        super().__init__(hub, dev, "temperature")

    @property
    def native_value(self):
        return self.dev.state.measured


class MaxValve(MaxEntity, SensorEntity):
    _attr_translation_key = "valve"
    _attr_state_class = SensorStateClass.MEASUREMENT
    _attr_native_unit_of_measurement = PERCENTAGE
    _attr_icon = "mdi:valve"

    def __init__(self, hub, dev) -> None:
        super().__init__(hub, dev, "valve")

    @property
    def native_value(self):
        return self.dev.state.valve


class MaxRssi(MaxEntity, SensorEntity):
    _attr_translation_key = "rssi"
    _attr_device_class = SensorDeviceClass.SIGNAL_STRENGTH
    _attr_state_class = SensorStateClass.MEASUREMENT
    _attr_native_unit_of_measurement = SIGNAL_STRENGTH_DECIBELS_MILLIWATT
    _attr_entity_category = EntityCategory.DIAGNOSTIC

    def __init__(self, hub, dev) -> None:
        super().__init__(hub, dev, "rssi")

    @property
    def native_value(self):
        return self.dev.rssi


class MaxLinks(MaxEntity, SensorEntity):
    """Womit das Thermostat verknüpft ist – im Klartext (Raumtemperatur-Sensor, Fensterkontakte)."""

    _attr_translation_key = "links"
    _attr_icon = "mdi:link-variant"

    def __init__(self, hub, dev) -> None:
        super().__init__(hub, dev, "links")

    @property
    def native_value(self):
        return self.hub.link_text(self.dev)

    @property
    def extra_state_attributes(self):
        return self.hub.link_summary(self.dev)
