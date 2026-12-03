import esphome.codegen as cg
from esphome.components import climate
import esphome.config_validation as cv
from esphome.const import CONF_ADDRESS

from . import CONF_MAX_RF_ID, MaxRF, max_rf_ns

DEPENDENCIES = ["max_rf"]

MaxClimate = max_rf_ns.class_("MaxClimate", climate.Climate, cg.Component)

CONFIG_SCHEMA = (
    climate.climate_schema(MaxClimate)
    .extend(
        {
            cv.GenerateID(CONF_MAX_RF_ID): cv.use_id(MaxRF),
            # Funkadresse des Heizkörperthermostats (steht im Log beim Anlernen bzw. im Mithör-Protokoll)
            cv.Required(CONF_ADDRESS): cv.hex_int_range(min=1, max=0xFFFFFF),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config):
    var = await climate.new_climate(config)
    await cg.register_component(var, config)
    parent = await cg.get_variable(config[CONF_MAX_RF_ID])
    cg.add(var.set_parent(parent))
    cg.add(var.set_address(config[CONF_ADDRESS]))
