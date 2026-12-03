import esphome.codegen as cg
from esphome.components import button
import esphome.config_validation as cv
from esphome.const import CONF_DURATION, ENTITY_CATEGORY_CONFIG

from . import CONF_MAX_RF_ID, MaxRF, max_rf_ns

DEPENDENCIES = ["max_rf"]

CONF_PAIR = "pair"

MaxPairButton = max_rf_ns.class_("MaxPairButton", button.Button)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_MAX_RF_ID): cv.use_id(MaxRF),
        # Öffnet ein Anlernfenster. In dieser Zeit am Thermostat Boost ca. 3 s halten.
        cv.Optional(CONF_PAIR): button.button_schema(
            MaxPairButton,
            entity_category=ENTITY_CATEGORY_CONFIG,
            icon="mdi:link-variant-plus",
        ).extend(
            {cv.Optional(CONF_DURATION, default="60s"): cv.positive_time_period_milliseconds}
        ),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_MAX_RF_ID])
    if conf := config.get(CONF_PAIR):
        btn = await button.new_button(conf)
        cg.add(btn.set_parent(parent))
        cg.add(btn.set_duration(conf[CONF_DURATION]))
