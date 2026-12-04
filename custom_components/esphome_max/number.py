"""Einstellungen der Heizkörperthermostate (werden in HA gespeichert und ans Gerät geschickt)."""

from __future__ import annotations

from dataclasses import dataclass

from homeassistant.components.number import NumberEntity, NumberEntityDescription, NumberMode
from homeassistant.const import PERCENTAGE, EntityCategory, UnitOfTemperature, UnitOfTime
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddEntitiesCallback

from . import MaxConfigEntry
from .entity import MaxEntity, setup_platform
from .hub import MaxDevice, MaxHub


@dataclass(frozen=True, kw_only=True)
class MaxNumberDescription(NumberEntityDescription):
    pass


SETTINGS: tuple[MaxNumberDescription, ...] = (
    MaxNumberDescription(key="comfort_temperature", translation_key="comfort_temperature", native_min_value=4.5,
                         native_max_value=30.5, native_step=0.5, native_unit_of_measurement=UnitOfTemperature.CELSIUS,
                         icon="mdi:sun-thermometer"),
    MaxNumberDescription(key="eco_temperature", translation_key="eco_temperature", native_min_value=4.5,
                         native_max_value=30.5, native_step=0.5, native_unit_of_measurement=UnitOfTemperature.CELSIUS,
                         icon="mdi:snowflake-thermometer"),
    MaxNumberDescription(key="temperature_offset", translation_key="temperature_offset", native_min_value=-3.5,
                         native_max_value=3.5, native_step=0.5, native_unit_of_measurement=UnitOfTemperature.CELSIUS,
                         icon="mdi:thermometer-plus"),
    MaxNumberDescription(key="window_open_temperature", translation_key="window_open_temperature",
                         native_min_value=4.5, native_max_value=30.5, native_step=0.5,
                         native_unit_of_measurement=UnitOfTemperature.CELSIUS, icon="mdi:window-open-variant"),
    MaxNumberDescription(key="window_open_duration", translation_key="window_open_duration", native_min_value=0,
                         native_max_value=60, native_step=5, native_unit_of_measurement=UnitOfTime.MINUTES,
                         icon="mdi:timer-outline"),
    MaxNumberDescription(key="boost_duration", translation_key="boost_duration", native_min_value=0,
                         native_max_value=60, native_step=5, native_unit_of_measurement=UnitOfTime.MINUTES,
                         icon="mdi:rocket-launch"),
    MaxNumberDescription(key="boost_valve", translation_key="boost_valve", native_min_value=0, native_max_value=100,
                         native_step=5, native_unit_of_measurement=PERCENTAGE, icon="mdi:valve-open"),
)


async def async_setup_entry(hass: HomeAssistant, entry: MaxConfigEntry, async_add_entities: AddEntitiesCallback) -> None:
    def factory(hub: MaxHub, dev: MaxDevice):
        if not dev.is_radiator:
            return []
        return [MaxSettingNumber(hub, dev, d) for d in SETTINGS]

    entry.async_on_unload(setup_platform(hass, entry.runtime_data, async_add_entities, factory))


class MaxSettingNumber(MaxEntity, NumberEntity):
    _attr_entity_category = EntityCategory.CONFIG
    _attr_mode = NumberMode.BOX

    def __init__(self, hub, dev, description: MaxNumberDescription) -> None:
        super().__init__(hub, dev, description.key)
        self.entity_description = description

    @property
    def native_value(self) -> float:
        return float(self.dev.settings[self.entity_description.key])

    async def async_set_native_value(self, value: float) -> None:
        await self.hub.async_update_setting(self.dev.address, self.entity_description.key, value)
        self.async_write_ha_state()
