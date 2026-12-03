import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_DURATION,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_SECOND,
)

from . import CONF_MAX_RF_ID, MaxRF

DEPENDENCIES = ["max_rf"]

CONF_AIRTIME = "airtime"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_MAX_RF_ID): cv.use_id(MaxRF),
        # Sendezeit der letzten Stunde in Sekunden (Grenze: 36 s)
        cv.Optional(CONF_AIRTIME): sensor.sensor_schema(
            unit_of_measurement=UNIT_SECOND,
            accuracy_decimals=1,
            device_class=DEVICE_CLASS_DURATION,
            state_class=STATE_CLASS_MEASUREMENT,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            icon="mdi:timer-outline",
        ),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_MAX_RF_ID])
    if conf := config.get(CONF_AIRTIME):
        sens = await sensor.new_sensor(conf)
        cg.add(parent.set_airtime_sensor(sens))
