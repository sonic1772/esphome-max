import esphome.codegen as cg
from esphome.components import binary_sensor, button, climate, sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_DEVICE_ID,
    CONF_TEMPERATURE,
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_SIGNAL_STRENGTH,
    DEVICE_CLASS_TEMPERATURE,
    ENTITY_CATEGORY_CONFIG,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
    UNIT_DECIBEL_MILLIWATT,
    UNIT_PERCENT,
)

from . import CONF_MAX_RF_ID, MaxRF, max_rf_ns

DEPENDENCIES = ["max_rf"]
AUTO_LOAD = ["sensor", "binary_sensor", "button"]

CONF_VALVE = "valve"
CONF_RSSI = "rssi"
CONF_STATUS_BUTTON = "status_button"
CONF_BATTERY_LOW = "battery_low"
CONF_VIRTUAL_WALL_THERMOSTAT = "virtual_wall_thermostat"
CONF_TEMPERATURE_SOURCE = "temperature_source"
CONF_INTERVAL = "interval"
CONF_LINK_BUTTON = "link_button"
CONF_UNLINK_BUTTON = "unlink_button"

MaxClimate = max_rf_ns.class_("MaxClimate", climate.Climate, cg.Component)
MaxStatusButton = max_rf_ns.class_("MaxStatusButton", button.Button)
MaxLinkButton = max_rf_ns.class_("MaxLinkButton", button.Button)
MaxUnlinkButton = max_rf_ns.class_("MaxUnlinkButton", button.Button)

VWT_SCHEMA = cv.Schema(
    {
        # Eigene Funkadresse des virtuellen Wandthermostats – frei wählbar, aber eindeutig
        cv.Required(CONF_ADDRESS): cv.hex_int_range(min=1, max=0xFFFFFF),
        # Sensor mit der Raumtemperatur, z. B. ein homeassistant-Sensor mit dem Zigbee-Fühler
        cv.Required(CONF_TEMPERATURE_SOURCE): cv.use_id(sensor.Sensor),
        cv.Optional(CONF_INTERVAL, default="5min"): cv.All(
            cv.positive_time_period_milliseconds,
            cv.Range(min=cv.TimePeriod(minutes=2)),
        ),
        cv.Optional(CONF_LINK_BUTTON): button.button_schema(
            MaxLinkButton,
            entity_category=ENTITY_CATEGORY_CONFIG,
            icon="mdi:link-variant",
        ),
        cv.Optional(CONF_UNLINK_BUTTON): button.button_schema(
            MaxUnlinkButton,
            entity_category=ENTITY_CATEGORY_CONFIG,
            icon="mdi:link-variant-off",
        ),
    }
)

CONFIG_SCHEMA = (
    climate.climate_schema(MaxClimate)
    .extend(
        {
            cv.GenerateID(CONF_MAX_RF_ID): cv.use_id(MaxRF),
            # Funkadresse des Heizkörperthermostats (steht beim Anlernen im Log bzw. im Mithör-Protokoll)
            cv.Required(CONF_ADDRESS): cv.hex_int_range(min=1, max=0xFFFFFF),
            # Zusätzliche Entitäten. Ohne eigenes device_id landen sie beim selben Gerät wie das Thermostat.
            cv.Optional(CONF_TEMPERATURE): sensor.sensor_schema(
                unit_of_measurement=UNIT_CELSIUS,
                accuracy_decimals=1,
                device_class=DEVICE_CLASS_TEMPERATURE,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_VALVE): sensor.sensor_schema(
                unit_of_measurement=UNIT_PERCENT,
                accuracy_decimals=0,
                state_class=STATE_CLASS_MEASUREMENT,
                icon="mdi:valve",
            ),
            cv.Optional(CONF_RSSI): sensor.sensor_schema(
                unit_of_measurement=UNIT_DECIBEL_MILLIWATT,
                accuracy_decimals=0,
                device_class=DEVICE_CLASS_SIGNAL_STRENGTH,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_BATTERY_LOW): binary_sensor.binary_sensor_schema(
                device_class=DEVICE_CLASS_BATTERY,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_VIRTUAL_WALL_THERMOSTAT): VWT_SCHEMA,
            cv.Optional(CONF_STATUS_BUTTON): button.button_schema(
                MaxStatusButton,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
                icon="mdi:refresh",
            ),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


def _inherit_device(config, sub):
    """Untergeordnete Entitäten bekommen das Gerät des Thermostats, wenn sie kein eigenes haben."""
    if CONF_DEVICE_ID not in sub and CONF_DEVICE_ID in config:
        sub = dict(sub)
        sub[CONF_DEVICE_ID] = config[CONF_DEVICE_ID]
    return sub


async def to_code(config):
    var = await climate.new_climate(config)
    await cg.register_component(var, config)
    parent = await cg.get_variable(config[CONF_MAX_RF_ID])
    cg.add(var.set_parent(parent))
    cg.add(var.set_address(config[CONF_ADDRESS]))

    if conf := config.get(CONF_TEMPERATURE):
        s = await sensor.new_sensor(_inherit_device(config, conf))
        cg.add(var.set_temperature_sensor(s))
    if conf := config.get(CONF_VALVE):
        s = await sensor.new_sensor(_inherit_device(config, conf))
        cg.add(var.set_valve_sensor(s))
    if conf := config.get(CONF_RSSI):
        s = await sensor.new_sensor(_inherit_device(config, conf))
        cg.add(var.set_rssi_sensor(s))
    if conf := config.get(CONF_BATTERY_LOW):
        s = await binary_sensor.new_binary_sensor(_inherit_device(config, conf))
        cg.add(var.set_battery_low_sensor(s))
    if conf := config.get(CONF_STATUS_BUTTON):
        b = await button.new_button(_inherit_device(config, conf))
        cg.add(b.set_climate(var))
    if vwt := config.get(CONF_VIRTUAL_WALL_THERMOSTAT):
        cg.add(var.set_vwt_address(vwt[CONF_ADDRESS]))
        src = await cg.get_variable(vwt[CONF_TEMPERATURE_SOURCE])
        cg.add(var.set_vwt_source(src))
        cg.add(var.set_vwt_interval(vwt[CONF_INTERVAL]))
        if conf := vwt.get(CONF_LINK_BUTTON):
            b = await button.new_button(_inherit_device(config, conf))
            cg.add(b.set_climate(var))
        if conf := vwt.get(CONF_UNLINK_BUTTON):
            b = await button.new_button(_inherit_device(config, conf))
            cg.add(b.set_climate(var))
