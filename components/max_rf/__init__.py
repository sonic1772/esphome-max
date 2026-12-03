"""eQ-3 MAX! über einen CC1101 – Stufe 1: nur mithören und dekodieren."""

from esphome import automation
import esphome.codegen as cg
from esphome.components import cc1101
import esphome.config_validation as cv
from esphome.const import CONF_ID

CODEOWNERS = ["@sonic1772"]
DEPENDENCIES = ["cc1101"]

CONF_CC1101_ID = "cc1101_id"
CONF_ON_MESSAGE = "on_message"
CONF_SUMMARY_INTERVAL = "summary_interval"

max_rf_ns = cg.esphome_ns.namespace("max_rf")
MaxRF = max_rf_ns.class_("MaxRF", cg.Component, cc1101.CC1101Listener)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(MaxRF),
        cv.GenerateID(CONF_CC1101_ID): cv.use_id(cc1101.CC1101Component),
        # Wie oft die Liste aller gehörten Geräte ins Log geschrieben wird
        cv.Optional(
            CONF_SUMMARY_INTERVAL, default="10min"
        ): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_ON_MESSAGE): automation.validate_automation(single=True),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    radio = await cg.get_variable(config[CONF_CC1101_ID])
    cg.add(radio.register_listener(var))
    cg.add(var.set_summary_interval(config[CONF_SUMMARY_INTERVAL]))

    if CONF_ON_MESSAGE in config:
        await automation.build_automation(
            var.get_message_trigger(),
            [
                (cg.uint32, "src"),
                (cg.uint32, "dst"),
                (cg.uint8, "type"),
                (cg.std_vector.template(cg.uint8), "payload"),
                (cg.float_, "rssi"),
            ],
            config[CONF_ON_MESSAGE],
        )
