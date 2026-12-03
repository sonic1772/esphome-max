import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG

from . import CONF_MAX_RF_ID, MaxRF, max_rf_ns

DEPENDENCIES = ["max_rf"]

CONF_AIRTIME_BRAKE = "airtime_brake"

MaxBrakeSwitch = max_rf_ns.class_("MaxBrakeSwitch", switch.Switch, cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_MAX_RF_ID): cv.use_id(MaxRF),
        # Sendezeitbremse (1 %). Behält ihren Zustand über Neustarts, beim allerersten Start an.
        cv.Optional(CONF_AIRTIME_BRAKE): switch.switch_schema(
            MaxBrakeSwitch,
            default_restore_mode="RESTORE_DEFAULT_ON",
            entity_category=ENTITY_CATEGORY_CONFIG,
            icon="mdi:timer-sand",
        ).extend(cv.COMPONENT_SCHEMA),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_MAX_RF_ID])
    if conf := config.get(CONF_AIRTIME_BRAKE):
        sw = await switch.new_switch(conf)
        await cg.register_component(sw, conf)
        cg.add(sw.set_parent(parent))
