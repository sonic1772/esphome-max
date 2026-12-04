"""eQ-3 MAX! direkt über einen CC1101 am ESP32 – Mithören, Senden, Anlernen."""

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import spi
import esphome.config_validation as cv
from esphome.const import CONF_ADDRESS, CONF_ID

CODEOWNERS = ["@sonic1772"]
DEPENDENCIES = ["spi"]
MULTI_CONF = False

CONF_GDO0_PIN = "gdo0_pin"
CONF_ON_MESSAGE = "on_message"
CONF_SUMMARY_INTERVAL = "summary_interval"
CONF_MAX_RF_ID = "max_rf_id"
CONF_API_BRIDGE = "api_bridge"
CONF_BRIDGE_ID = "bridge_id"

max_rf_ns = cg.esphome_ns.namespace("max_rf")
MaxRF = max_rf_ns.class_("MaxRF", cg.Component, spi.SPIDevice)
MaxApiBridge = max_rf_ns.class_("MaxApiBridge", cg.Component)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(MaxRF),
            cv.Required(CONF_GDO0_PIN): pins.internal_gpio_input_pin_schema,
            # Eigene Funkadresse als Zentrale. Darf mit keiner anderen Zentrale (Cube, CUL, eq3_max) übereinstimmen.
            cv.Optional(CONF_ADDRESS, default=0x4D4158): cv.hex_int_range(min=1, max=0xFFFFFF),
            # Wie oft die Liste aller gehörten Geräte ins Log geschrieben wird
            cv.Optional(
                CONF_SUMMARY_INTERVAL, default="10min"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_ON_MESSAGE): automation.validate_automation(single=True),
            # Schnittstelle für die Begleit-Integration in HA (Aktionen max_* und Ereignisse esphome.max_rf_*).
            # In HA bei der ESPHome-Integration „Gerät darf Home-Assistant-Aktionen ausführen“ einschalten.
            cv.Optional(CONF_API_BRIDGE, default=False): cv.boolean,
            cv.GenerateID(CONF_BRIDGE_ID): cv.declare_id(MaxApiBridge),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(spi.spi_device_schema(cs_pin_required=True))
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await spi.register_spi_device(var, config)

    pin = await cg.gpio_pin_expression(config[CONF_GDO0_PIN])
    cg.add(var.set_gdo0_pin(pin))
    cg.add(var.set_address(config[CONF_ADDRESS]))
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

    if config[CONF_API_BRIDGE]:
        cg.add_define("USE_MAX_RF_BRIDGE")
        cg.add_define("USE_API_USER_DEFINED_ACTIONS")
        cg.add_define("USE_API_CUSTOM_SERVICES")
        cg.add_define("USE_API_HOMEASSISTANT_SERVICES")
        bridge = cg.new_Pvariable(config[CONF_BRIDGE_ID])
        await cg.register_component(bridge, {})
        cg.add(bridge.set_parent(var))


def _validate_bridge(config):
    if config.get(CONF_API_BRIDGE):
        import esphome.final_validate as fv

        if "api" not in fv.full_config.get():
            raise cv.Invalid("api_bridge braucht die api:-Komponente")
    return config


FINAL_VALIDATE_SCHEMA = _validate_bridge
