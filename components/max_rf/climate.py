import esphome.codegen as cg
from esphome.components import binary_sensor, button, climate, number, sensor, switch
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_DEVICE_ID,
    CONF_TEMPERATURE,
    CONF_TYPE,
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
AUTO_LOAD = ["sensor", "binary_sensor", "button", "number", "switch"]

CONF_VALVE = "valve"
CONF_RSSI = "rssi"
CONF_STATUS_BUTTON = "status_button"
CONF_BATTERY_LOW = "battery_low"
CONF_VIRTUAL_WALL_THERMOSTAT = "virtual_wall_thermostat"
CONF_VIRTUAL_WINDOW_CONTACT = "virtual_window_contact"
CONF_TEMPERATURE_SOURCE = "temperature_source"
CONF_CONTACT_SOURCE = "contact_source"
CONF_INTERVAL = "interval"
CONF_LINK_BUTTON = "link_button"
CONF_UNLINK_BUTTON = "unlink_button"
CONF_INITIAL_VALUE = "initial_value"
CONF_SEND_SETTINGS_BUTTON = "send_settings_button"
CONF_LINKED_THERMOSTATS = "linked_thermostats"
CONF_DISPLAY_ACTUAL_TEMPERATURE = "display_actual_temperature"

TYPE_RADIATOR = "radiator_thermostat"
TYPE_WALL = "wall_thermostat"

MaxClimate = max_rf_ns.class_("MaxClimate", climate.Climate, cg.Component)
MaxClimateButton = max_rf_ns.class_("MaxClimateButton", button.Button)
MaxSettingNumber = max_rf_ns.class_("MaxSettingNumber", number.Number, cg.Component)
MaxDisplaySwitch = max_rf_ns.class_("MaxDisplaySwitch", switch.Switch, cg.Component)

# Reihenfolge wie enum MaxClimateAction in max_climate.h
ACTION_STATUS = 0
ACTION_SEND_SETTINGS = 1
ACTION_LINK_VWT = 2
ACTION_UNLINK_VWT = 3
ACTION_LINK_VWC = 4
ACTION_UNLINK_VWC = 5
ACTION_LINK_THERMOSTATS = 6

# Einstellungen mit Zahlenfeld in HA: Schlüssel -> (Index, min, max, Schritt, Standard, Einheit, Symbol)
SETTING_NUMBERS = {
    "comfort_temperature": (0, 4.5, 30.5, 0.5, 21.0, UNIT_CELSIUS, "mdi:sun-thermometer"),
    "eco_temperature": (1, 4.5, 30.5, 0.5, 17.0, UNIT_CELSIUS, "mdi:snowflake-thermometer"),
    "temperature_offset": (2, -3.5, 3.5, 0.5, 0.0, UNIT_CELSIUS, "mdi:thermometer-plus"),
    "window_open_temperature": (3, 4.5, 30.5, 0.5, 12.0, UNIT_CELSIUS, "mdi:window-open-variant"),
    "window_open_duration": (4, 0, 60, 5, 15.0, "min", "mdi:timer-outline"),
    "boost_duration": (5, 0, 60, 5, 5.0, "min", "mdi:rocket-launch"),
    "boost_valve": (6, 0, 100, 5, 80.0, UNIT_PERCENT, "mdi:valve-open"),
}
# Selten geänderte Einstellungen nur als feste Werte in der YAML
SETTING_CONSTANTS = {
    "max_temperature": (7, cv.float_range(min=4.5, max=30.5), 30.5),
    "min_temperature": (8, cv.float_range(min=4.5, max=30.5), 4.5),
    # 0 = Samstag, 1 = Sonntag, … 6 = Freitag
    "decalcification_day": (9, cv.int_range(min=0, max=6), 0),
    "decalcification_hour": (10, cv.int_range(min=0, max=23), 12),
    "max_valve": (11, cv.int_range(min=0, max=100), 100),
    "valve_offset": (12, cv.int_range(min=0, max=100), 0),
}


def _button(icon, category=ENTITY_CATEGORY_CONFIG):
    return button.button_schema(MaxClimateButton, entity_category=category, icon=icon)


def _setting_number_schema(key):
    _, mn, mx, step, default, unit, icon = SETTING_NUMBERS[key]
    return (
        number.number_schema(
            MaxSettingNumber,
            unit_of_measurement=unit,
            icon=icon,
            entity_category=ENTITY_CATEGORY_CONFIG,
        )
        .extend({cv.Optional(CONF_INITIAL_VALUE, default=default): cv.float_range(min=mn, max=mx)})
        .extend(cv.COMPONENT_SCHEMA)
    )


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
        cv.Optional(CONF_LINK_BUTTON): _button("mdi:link-variant"),
        cv.Optional(CONF_UNLINK_BUTTON): _button("mdi:link-variant-off"),
    }
)

VWC_SCHEMA = cv.Schema(
    {
        # Eigene Funkadresse des virtuellen Fensterkontakts – frei wählbar, aber eindeutig
        cv.Required(CONF_ADDRESS): cv.hex_int_range(min=1, max=0xFFFFFF),
        # Kontakt aus HA (an = offen), z. B. ein homeassistant-binary_sensor mit dem Zigbee-Kontakt
        cv.Required(CONF_CONTACT_SOURCE): cv.use_id(binary_sensor.BinarySensor),
        cv.Optional(CONF_LINK_BUTTON): _button("mdi:link-variant"),
        cv.Optional(CONF_UNLINK_BUTTON): _button("mdi:link-variant-off"),
    }
)


def _validate(config):
    if config[CONF_TYPE] == TYPE_WALL:
        for key in (CONF_VALVE, CONF_VIRTUAL_WALL_THERMOSTAT, CONF_VIRTUAL_WINDOW_CONTACT):
            if key in config:
                raise cv.Invalid(f"'{key}' gibt es nur beim Heizkörperthermostat")
    else:
        for key in (CONF_LINKED_THERMOSTATS, CONF_DISPLAY_ACTUAL_TEMPERATURE, CONF_LINK_BUTTON):
            if key in config:
                raise cv.Invalid(f"'{key}' gibt es nur beim Wandthermostat")
    return config


CONFIG_SCHEMA = cv.All(
    climate.climate_schema(MaxClimate)
    .extend(
        {
            cv.GenerateID(CONF_MAX_RF_ID): cv.use_id(MaxRF),
            # Funkadresse des Geräts (steht beim Anlernen im Log bzw. im Mithör-Protokoll)
            cv.Required(CONF_ADDRESS): cv.hex_int_range(min=1, max=0xFFFFFF),
            cv.Optional(CONF_TYPE, default=TYPE_RADIATOR): cv.one_of(TYPE_RADIATOR, TYPE_WALL, lower=True),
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
            cv.Optional(CONF_STATUS_BUTTON): _button("mdi:refresh", ENTITY_CATEGORY_DIAGNOSTIC),
            cv.Optional(CONF_VIRTUAL_WALL_THERMOSTAT): VWT_SCHEMA,
            cv.Optional(CONF_VIRTUAL_WINDOW_CONTACT): VWC_SCHEMA,
            # Wandthermostat: Heizkörper im Raum + Taste zum gegenseitigen Verknüpfen
            cv.Optional(CONF_LINKED_THERMOSTATS): cv.ensure_list(cv.hex_int_range(min=1, max=0xFFFFFF)),
            cv.Optional(CONF_LINK_BUTTON): _button("mdi:link-variant"),
            cv.Optional(CONF_DISPLAY_ACTUAL_TEMPERATURE): switch.switch_schema(
                MaxDisplaySwitch,
                default_restore_mode="RESTORE_DEFAULT_OFF",
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon="mdi:thermometer",
            ).extend(cv.COMPONENT_SCHEMA),
            **{cv.Optional(k): _setting_number_schema(k) for k in SETTING_NUMBERS},
            **{cv.Optional(k, default=d): v for k, (_, v, d) in SETTING_CONSTANTS.items()},
            cv.Optional(CONF_SEND_SETTINGS_BUTTON): _button("mdi:upload"),
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    _validate,
)


def _inherit_device(config, sub):
    """Untergeordnete Entitäten bekommen das Gerät des Thermostats, wenn sie kein eigenes haben."""
    if CONF_DEVICE_ID not in sub and CONF_DEVICE_ID in config:
        sub = dict(sub)
        sub[CONF_DEVICE_ID] = config[CONF_DEVICE_ID]
    return sub


async def _new_button(config, conf, var, action):
    b = await button.new_button(_inherit_device(config, conf))
    cg.add(b.set_climate(var))
    cg.add(b.set_action(action))


async def to_code(config):
    var = await climate.new_climate(config)
    await cg.register_component(var, config)
    parent = await cg.get_variable(config[CONF_MAX_RF_ID])
    cg.add(var.set_parent(parent))
    cg.add(var.set_address(config[CONF_ADDRESS]))
    cg.add(var.set_wall_thermostat(config[CONF_TYPE] == TYPE_WALL))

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
        await _new_button(config, conf, var, ACTION_STATUS)

    if vwt := config.get(CONF_VIRTUAL_WALL_THERMOSTAT):
        cg.add(var.set_vwt_address(vwt[CONF_ADDRESS]))
        src = await cg.get_variable(vwt[CONF_TEMPERATURE_SOURCE])
        cg.add(var.set_vwt_source(src))
        cg.add(var.set_vwt_interval(vwt[CONF_INTERVAL]))
        if conf := vwt.get(CONF_LINK_BUTTON):
            await _new_button(config, conf, var, ACTION_LINK_VWT)
        if conf := vwt.get(CONF_UNLINK_BUTTON):
            await _new_button(config, conf, var, ACTION_UNLINK_VWT)

    if vwc := config.get(CONF_VIRTUAL_WINDOW_CONTACT):
        cg.add(var.set_vwc_address(vwc[CONF_ADDRESS]))
        src = await cg.get_variable(vwc[CONF_CONTACT_SOURCE])
        cg.add(var.set_vwc_source(src))
        if conf := vwc.get(CONF_LINK_BUTTON):
            await _new_button(config, conf, var, ACTION_LINK_VWC)
        if conf := vwc.get(CONF_UNLINK_BUTTON):
            await _new_button(config, conf, var, ACTION_UNLINK_VWC)

    for addr in config.get(CONF_LINKED_THERMOSTATS, []):
        cg.add(var.add_linked_thermostat(addr))
    if conf := config.get(CONF_LINK_BUTTON):
        await _new_button(config, conf, var, ACTION_LINK_THERMOSTATS)
    if conf := config.get(CONF_DISPLAY_ACTUAL_TEMPERATURE):
        sw = await switch.new_switch(_inherit_device(config, conf))
        await cg.register_component(sw, conf)
        cg.add(sw.set_climate(var))

    for key, (idx, _, _) in SETTING_CONSTANTS.items():
        cg.add(var.set_setting_value(idx, config[key]))
    for key, (idx, mn, mx, step, _, _, _) in SETTING_NUMBERS.items():
        if conf := config.get(key):
            n = await number.new_number(_inherit_device(config, conf), min_value=mn, max_value=mx, step=step)
            await cg.register_component(n, conf)
            cg.add(n.set_climate(var))
            cg.add(n.set_setting(idx))
            cg.add(n.set_initial_value(conf[CONF_INITIAL_VALUE]))
            cg.add(var.set_setting_value(idx, conf[CONF_INITIAL_VALUE]))
    if conf := config.get(CONF_SEND_SETTINGS_BUTTON):
        await _new_button(config, conf, var, ACTION_SEND_SETTINGS)
