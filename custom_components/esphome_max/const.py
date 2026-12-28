"""Konstanten für eQ-3 MAX! (ESPHome)."""

DOMAIN = "esphome_max"

CONF_SERVICE_PREFIX = "service_prefix"

EVENT_MESSAGE = "esphome.max_rf_message"
EVENT_TX = "esphome.max_rf_tx"
EVENT_PAIRED = "esphome.max_rf_paired"
EVENT_DEVICES = "esphome.max_rf_devices"

SIGNAL_NEW_DEVICE = f"{DOMAIN}_new_device_{{entry_id}}"
SIGNAL_UPDATE = f"{DOMAIN}_update_{{entry_id}}_{{address}}"

# Gerätetypen (wie im PairPing)
TYPE_CUBE = 0
TYPE_RADIATOR = 1
TYPE_RADIATOR_PLUS = 2
TYPE_WALL = 3
TYPE_SHUTTER = 4
TYPE_BUTTON = 5

TYPE_NAMES = {
    TYPE_CUBE: "Cube",
    TYPE_RADIATOR: "Heizkörperthermostat",
    TYPE_RADIATOR_PLUS: "Heizkörperthermostat+",
    TYPE_WALL: "Wandthermostat",
    TYPE_SHUTTER: "Fensterkontakt",
    TYPE_BUTTON: "Eco-Taster",
}

RADIATOR_TYPES = (TYPE_RADIATOR, TYPE_RADIATOR_PLUS)

# Standard-Einstellungen (MAX!-Werkseinstellung)
DEFAULT_SETTINGS = {
    "comfort_temperature": 21.0,
    "eco_temperature": 17.0,
    "max_temperature": 30.5,
    "min_temperature": 4.5,
    "temperature_offset": 0.0,
    "window_open_temperature": 12.0,
    "window_open_duration": 15,
    "boost_duration": 5,
    "boost_valve": 80,
    "decalcification_day": 0,
    "decalcification_hour": 12,
    "max_valve": 100,
    "valve_offset": 0,
}

VWT_INTERVAL_S = 300
VWT_MIN_GAP_S = 60
VWT_DELTA = 0.2
# So viele Minuten vor einem Schaltpunkt des Wochenprogramms schickt das virtuelle Wandthermostat nichts
VWT_SWITCH_GUARD_MIN = 10

# Virtueller Fensterkontakt: bei fehlender Quittung später erneut senden
VWC_RETRIES = 3
VWC_RETRY_S = 30

# Täglicher Abgleich der Geräteuhren (lokale Zeit) und Abstand zwischen den Geräten
TIME_SYNC_HOUR = 3
TIME_SYNC_MINUTE = 17
TIME_SYNC_GAP_S = 5
# Ohne Quittung: so oft und in diesem Abstand (s) wiederholen
TIME_SYNC_RETRIES = 2
TIME_SYNC_RETRY_S = 60
