import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC

from . import MaxRF

CONF_MAX_RF_ID = "max_rf_id"
CONF_LAST_MESSAGE = "last_message"

DEPENDENCIES = ["max_rf"]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_MAX_RF_ID): cv.use_id(MaxRF),
        # Jedes empfangene Telegramm als eine Zeile – der Verlauf in HA ist dann das Mithör-Protokoll
        cv.Optional(CONF_LAST_MESSAGE): text_sensor.text_sensor_schema(
            icon="mdi:radio-tower",
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_MAX_RF_ID])
    if conf := config.get(CONF_LAST_MESSAGE):
        sens = await text_sensor.new_text_sensor(conf)
        cg.add(parent.set_last_message_text_sensor(sens))
