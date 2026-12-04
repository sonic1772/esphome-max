"""MAX!-Protokoll: Nachrichtentypen, Kodierung und Dekodierung der Nutzdaten.

Die Funkschicht (Präambel, Quittungen, Sendezeit) erledigt der ESP. Hier steckt nur,
was in den Nutzdaten der Telegramme steht.
"""

from __future__ import annotations

from dataclasses import dataclass
import datetime as dt

PAIR_PING = 0x00
PAIR_PONG = 0x01
ACK = 0x02
TIME_INFORMATION = 0x03
CONFIG_WEEK_PROFILE = 0x10
CONFIG_TEMPERATURES = 0x11
CONFIG_VALVE = 0x12
ADD_LINK_PARTNER = 0x20
REMOVE_LINK_PARTNER = 0x21
SET_GROUP_ID = 0x22
REMOVE_GROUP_ID = 0x23
SHUTTER_CONTACT_STATE = 0x30
SET_TEMPERATURE = 0x40
WALL_THERMOSTAT_CONTROL = 0x42
SET_COMFORT_TEMPERATURE = 0x43
SET_ECO_TEMPERATURE = 0x44
PUSH_BUTTON_STATE = 0x50
THERMOSTAT_STATE = 0x60
WALL_THERMOSTAT_STATE = 0x70
SET_DISPLAY_ACTUAL_TEMPERATURE = 0x82
WAKE_UP = 0xF1

MODE_AUTO = 0
MODE_MANUAL = 1
MODE_TEMPORARY = 2
MODE_BOOST = 3


@dataclass
class DeviceState:
    """Was ein Gerät von sich meldet. None = nicht in diesem Telegramm."""

    mode: int | None = None
    target: float | None = None
    measured: float | None = None
    valve: int | None = None
    battery_low: bool | None = None
    locked: bool | None = None
    window_open: bool | None = None


def parse_thermostat_bits(p: bytes, state: DeviceState) -> None:
    """Status-Bits wie in ThermostatState / Ack (Byte 0)."""
    state.mode = p[0] & 0x03
    state.locked = bool(p[0] & 0x20)
    state.battery_low = bool(p[0] & 0x80)


def decode(device_type: int, msg_type: int, p: bytes) -> DeviceState | None:
    """Zustand aus einem empfangenen Telegramm lesen."""
    s = DeviceState()
    if msg_type == THERMOSTAT_STATE and len(p) >= 3:
        parse_thermostat_bits(p, s)
        s.valve = p[1]
        s.target = (p[2] & 0x7F) / 2.0
        if s.mode != MODE_TEMPORARY and len(p) >= 5:
            raw = ((p[3] & 0x01) << 8) | p[4]
            if raw:
                s.measured = raw / 10.0
        return s
    if msg_type == WALL_THERMOSTAT_STATE and len(p) >= 3:
        parse_thermostat_bits(p, s)
        s.target = (p[2] & 0x7F) / 2.0
        idx = 6 if len(p) >= 7 else (4 if len(p) == 5 else None)
        if idx is not None:
            s.measured = (((p[2] & 0x80) << 1) | p[idx]) / 10.0
        return s
    if msg_type == WALL_THERMOSTAT_CONTROL and len(p) >= 2:
        s.target = (p[0] & 0x7F) / 2.0
        s.measured = (((p[0] & 0x80) << 1) | p[1]) / 10.0
        return s
    if msg_type == ACK and len(p) >= 4 and p[0] == 0x01:
        parse_thermostat_bits(p[1:], s)
        if device_type == 3:  # Wandthermostat: Bits, Anzeige, Soll
            s.target = (p[3] & 0x7F) / 2.0
        else:  # Heizkörper: Bits, Ventil, Soll
            s.valve = p[2]
            s.target = (p[3] & 0x7F) / 2.0
        return s
    if msg_type == SHUTTER_CONTACT_STATE and len(p) >= 1:
        s.window_open = bool(p[0] & 0x02)
        s.battery_low = bool(p[0] & 0x80)
        return s
    if msg_type == SET_TEMPERATURE and len(p) >= 1:
        # Meldung des Thermostats an sein (virtuelles) Wandthermostat
        s.mode = p[0] >> 6
        s.target = (p[0] & 0x3F) / 2.0
        return s
    return None


def _t2(t: float) -> int:
    return max(0, min(127, round(t * 2)))


def set_temperature(mode: int, temperature: float) -> bytes:
    """SetTemperature: Modus (Bit 6-7) + Temperatur*2 (Bit 0-5)."""
    return bytes([((mode & 0x03) << 6) | (_t2(min(temperature, 30.5)) & 0x3F)])


def wall_thermostat_control(desired: float, measured: float) -> bytes:
    """WallThermostatControl: Soll*2 + Bit 8 der Ist-Temperatur, dann Ist*10 (untere 8 Bit)."""
    t10 = max(0, min(511, round(measured * 10)))
    return bytes([(_t2(desired) & 0x7F) | ((t10 >> 1) & 0x80), t10 & 0xFF])


def shutter_contact(open_: bool) -> bytes:
    return bytes([0x12 if open_ else 0x10])


def link_partner(partner: int, partner_type: int) -> bytes:
    return bytes([(partner >> 16) & 0xFF, (partner >> 8) & 0xFF, partner & 0xFF, partner_type])


def config_temperatures(s: dict) -> bytes:
    offset = max(-3.5, min(3.5, float(s["temperature_offset"])))
    dur = max(0, min(12, round(float(s["window_open_duration"]) / 5)))
    return bytes(
        [
            _t2(s["comfort_temperature"]),
            _t2(s["eco_temperature"]),
            _t2(s["max_temperature"]),
            _t2(s["min_temperature"]),
            round((offset + 3.5) * 2),
            _t2(s["window_open_temperature"]),
            dur,
        ]
    )


def config_valve(s: dict) -> bytes:
    bd = float(s["boost_duration"])
    code = 7 if bd >= 45 else max(0, min(6, round(bd / 5)))
    bv = max(0, min(20, round(float(s["boost_valve"]) / 5)))
    day = int(s["decalcification_day"]) % 7
    hour = int(s["decalcification_hour"]) % 24
    maxv = max(0, min(255, round(float(s["max_valve"]) * 255 / 100)))
    offv = max(0, min(255, round(float(s["valve_offset"]) * 255 / 100)))
    return bytes([(code << 5) | bv, (day << 5) | hour, maxv, offv])


def time_information(now: dt.datetime) -> bytes:
    mon = now.month
    return bytes(
        [now.year - 2000, now.day, now.hour, now.minute | ((mon & 0x0C) << 4), now.second | ((mon & 0x03) << 6)]
    )
