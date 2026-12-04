import esphome.codegen as cg
from esphome.components import binary_sensor, sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_DEVICE_ID,
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_SIGNAL_STRENGTH,
    DEVICE_CLASS_WINDOW,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_DECIBEL_MILLIWATT,
)

from . import CONF_MAX_RF_ID, MaxRF, max_rf_ns

DEPENDENCIES = ["max_rf"]
AUTO_LOAD = ["sensor"]

CONF_BATTERY_LOW = "battery_low"
CONF_RSSI = "rssi"

MaxShutterContact = max_rf_ns.class_("MaxShutterContact", binary_sensor.BinarySensor, cg.Component)

# Echter MAX!-Fensterkontakt (hört mit, sendet nichts)
CONFIG_SCHEMA = (
    binary_sensor.binary_sensor_schema(MaxShutterContact, device_class=DEVICE_CLASS_WINDOW)
    .extend(
        {
            cv.GenerateID(CONF_MAX_RF_ID): cv.use_id(MaxRF),
            cv.Required(CONF_ADDRESS): cv.hex_int_range(min=1, max=0xFFFFFF),
            cv.Optional(CONF_BATTERY_LOW): binary_sensor.binary_sensor_schema(
                device_class=DEVICE_CLASS_BATTERY,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_RSSI): sensor.sensor_schema(
                unit_of_measurement=UNIT_DECIBEL_MILLIWATT,
                accuracy_decimals=0,
                device_class=DEVICE_CLASS_SIGNAL_STRENGTH,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


def _inherit_device(config, sub):
    if CONF_DEVICE_ID not in sub and CONF_DEVICE_ID in config:
        sub = dict(sub)
        sub[CONF_DEVICE_ID] = config[CONF_DEVICE_ID]
    return sub


async def to_code(config):
    var = await binary_sensor.new_binary_sensor(config)
    await cg.register_component(var, config)
    parent = await cg.get_variable(config[CONF_MAX_RF_ID])
    cg.add(var.set_parent(parent))
    cg.add(var.set_address(config[CONF_ADDRESS]))
    if conf := config.get(CONF_BATTERY_LOW):
        s = await binary_sensor.new_binary_sensor(_inherit_device(config, conf))
        cg.add(var.set_battery_low_sensor(s))
    if conf := config.get(CONF_RSSI):
        s = await sensor.new_sensor(_inherit_device(config, conf))
        cg.add(var.set_rssi_sensor(s))
