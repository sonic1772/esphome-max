#include "max_rf.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace esphome::max_rf {

static const char *const TAG = "max_rf";

// Aufbau eines MAX!-Telegramms (das Längenbyte hat der CC1101 schon entfernt):
//   [0] Nachrichtenzähler  [1] Flags  [2] Typ  [3..5] Absender  [6..8] Empfänger  [9] Gruppe  [10..] Nutzdaten
static const size_t HEADER_LEN = 10;
static const size_t MAX_DEVICES = 32;

static void to_hex(const uint8_t *data, size_t len, char *out, size_t out_size) {
  static const char HEX[] = "0123456789ABCDEF";
  size_t pos = 0;
  for (size_t i = 0; i < len && pos + 3 < out_size; i++) {
    out[pos++] = HEX[data[i] >> 4];
    out[pos++] = HEX[data[i] & 0x0F];
    if (i + 1 < len)
      out[pos++] = ' ';
  }
  out[pos] = '\0';
}

static uint32_t addr24(const uint8_t *p) { return (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | p[2]; }

static const char *mode_name(uint8_t mode) {
  switch (mode & 0x03) {
    case 0:
      return "auto";
    case 1:
      return "manuell";
    case 2:
      return "temporär";
    default:
      return "boost";
  }
}

const char *MaxRF::type_name(uint8_t type) {
  switch (type) {
    case PAIR_PING:
      return "PairPing";
    case PAIR_PONG:
      return "PairPong";
    case ACK:
      return "Ack";
    case TIME_INFORMATION:
      return "TimeInformation";
    case CONFIG_WEEK_PROFILE:
      return "ConfigWeekProfile";
    case CONFIG_TEMPERATURES:
      return "ConfigTemperatures";
    case CONFIG_VALVE:
      return "ConfigValve";
    case ADD_LINK_PARTNER:
      return "AddLinkPartner";
    case REMOVE_LINK_PARTNER:
      return "RemoveLinkPartner";
    case SET_GROUP_ID:
      return "SetGroupId";
    case REMOVE_GROUP_ID:
      return "RemoveGroupId";
    case SHUTTER_CONTACT_STATE:
      return "ShutterContactState";
    case SET_TEMPERATURE:
      return "SetTemperature";
    case WALL_THERMOSTAT_CONTROL:
      return "WallThermostatControl";
    case SET_COMFORT_TEMPERATURE:
      return "SetComfortTemperature";
    case SET_ECO_TEMPERATURE:
      return "SetEcoTemperature";
    case PUSH_BUTTON_STATE:
      return "PushButtonState";
    case THERMOSTAT_STATE:
      return "ThermostatState";
    case WALL_THERMOSTAT_STATE:
      return "WallThermostatState";
    case SET_DISPLAY_ACTUAL_TEMPERATURE:
      return "SetDisplayActualTemp";
    case RESET:
      return "Reset";
    case WAKE_UP:
      return "WakeUp";
    default:
      return "Unbekannt";
  }
}

const char *MaxRF::device_type_name(uint8_t type) {
  switch (type) {
    case 0:
      return "Cube";
    case 1:
      return "Heizkörperthermostat";
    case 2:
      return "Heizkörperthermostat+";
    case 3:
      return "Wandthermostat";
    case 4:
      return "Fensterkontakt";
    case 5:
      return "Eco-Taster";
    default:
      return "?";
  }
}

void MaxRF::setup() { this->last_summary_ms_ = millis(); }

void MaxRF::loop() {
  uint32_t now = millis();
#ifdef USE_TEXT_SENSOR
  if (this->queue_count_ > 0 && now - this->last_publish_ms_ >= 250) {
    this->last_publish_ms_ = now;
    this->last_message_sensor_->publish_state(this->queue_[this->queue_head_]);
    this->queue_head_ = (this->queue_head_ + 1) % QUEUE_SIZE;
    this->queue_count_--;
  }
#endif
  if (this->summary_interval_ms_ == 0)
    return;
  if (now - this->last_summary_ms_ >= this->summary_interval_ms_) {
    this->last_summary_ms_ = now;
    this->log_summary_();
  }
}

void MaxRF::dump_config() {
  ESP_LOGCONFIG(TAG,
                "eQ-3 MAX! (Stufe 1: nur mithören)\n"
                "  Übersicht alle: %" PRIu32 " s",
                this->summary_interval_ms_ / 1000);
#ifdef USE_TEXT_SENSOR
  LOG_TEXT_SENSOR("  ", "Letztes Telegramm", this->last_message_sensor_);
#endif
}

SeenDevice *MaxRF::remember_(uint32_t address) {
  for (auto &d : this->devices_) {
    if (d.address == address)
      return &d;
  }
  if (this->devices_.size() >= MAX_DEVICES)
    return nullptr;
  SeenDevice d{};
  d.address = address;
  d.device_type = 0xFF;
  this->devices_.push_back(d);
  return &this->devices_.back();
}

void MaxRF::decode_payload_(uint8_t type, const uint8_t *p, size_t len, char *out, size_t out_size) {
  out[0] = '\0';
  switch (type) {
    case PAIR_PING:
      if (len >= 13) {
        char serial[11];
        memcpy(serial, p + 3, 10);
        serial[10] = '\0';
        snprintf(out, out_size, "Firmware %u.%u, %s, Seriennr. %s", p[0] >> 4, p[0] & 0x0F,
                 device_type_name(p[1]), serial);
      }
      break;

    case ACK:
      if (len >= 1) {
        if (len >= 4) {
          snprintf(out, out_size, "%s, Modus %s, Ventil %u %%, Soll %.1f °C", p[0] == 0x01 ? "OK" : "abgelehnt",
                   mode_name(p[1]), p[2], (p[3] & 0x7F) / 2.0f);
        } else {
          snprintf(out, out_size, "%s", p[0] == 0x01 ? "OK" : "abgelehnt");
        }
      }
      break;

    case SHUTTER_CONTACT_STATE:
      if (len >= 1) {
        snprintf(out, out_size, "%s%s%s", (p[0] & 0x02) ? "offen" : "geschlossen",
                 (p[0] & 0x80) ? ", Batterie schwach" : "", (p[0] & 0x40) ? ", Funkfehler" : "");
      }
      break;

    case SET_TEMPERATURE:
      if (len >= 1) {
        snprintf(out, out_size, "Soll %.1f °C, Modus %s", (p[0] & 0x3F) / 2.0f, mode_name(p[0] >> 6));
      }
      break;

    case WALL_THERMOSTAT_CONTROL:
      // So schickt ein Wandthermostat Soll- und Ist-Temperatur an die Heizkörperthermostate –
      // genau das soll später das virtuelle Wandthermostat senden.
      if (len >= 2) {
        float measured = (((p[0] & 0x80) << 1) | p[1]) / 10.0f;
        snprintf(out, out_size, "Soll %.1f °C, Ist %.1f °C", (p[0] & 0x7F) / 2.0f, measured);
      }
      break;

    case PUSH_BUTTON_STATE:
      if (len >= 2) {
        snprintf(out, out_size, "%s%s", p[1] ? "Komfort/Auto" : "Eco", (p[0] & 0x80) ? ", Batterie schwach" : "");
      }
      break;

    case THERMOSTAT_STATE:
      if (len >= 3) {
        uint8_t mode = p[0] & 0x03;
        int n = snprintf(out, out_size, "Modus %s, Ventil %u %%, Soll %.1f °C", mode_name(mode), p[1],
                         (p[2] & 0x7F) / 2.0f);
        // Ist-Temperatur steht nur drin, wenn nicht "temporär" (dann stehen dort Datum/Uhrzeit).
        // Vorläufige Auswertung – bitte mit eq3_max vergleichen.
        if (mode != 2 && len >= 5 && n > 0 && size_t(n) < out_size) {
          uint16_t raw = ((p[3] & 0x01) << 8) | p[4];
          if (raw != 0)
            n += snprintf(out + n, out_size - n, ", Ist %.1f °C", raw / 10.0f);
        }
        if (n > 0 && size_t(n) < out_size) {
          snprintf(out + n, out_size - n, "%s%s%s", (p[0] & 0x20) ? ", gesperrt" : "",
                   (p[0] & 0x80) ? ", Batterie schwach" : "", (p[0] & 0x40) ? ", Funkfehler" : "");
        }
      }
      break;

    case WALL_THERMOSTAT_STATE:
      if (len >= 3) {
        int n = snprintf(out, out_size, "Modus %s, Soll %.1f °C", mode_name(p[0] & 0x03), (p[2] & 0x7F) / 2.0f);
        // Ist-Temperatur: bei 7 Bytes im letzten Byte (Byte 6), bei der kurzen Form mit 5 Bytes in Byte 4
        // (z. B. "18 01 2F 00 E3" = 22,7 °C). Das oberste Bit steckt in Byte 2.
        uint8_t temp_idx = len >= 7 ? 6 : (len == 5 ? 4 : 0);
        if (temp_idx != 0 && n > 0 && size_t(n) < out_size) {
          float measured = (((p[2] & 0x80) << 1) | p[temp_idx]) / 10.0f;
          n += snprintf(out + n, out_size - n, ", Ist %.1f °C", measured);
        }
        if (n > 0 && size_t(n) < out_size) {
          snprintf(out + n, out_size - n, "%s%s", (p[0] & 0x80) ? ", Batterie schwach" : "",
                   (p[0] & 0x40) ? ", Funkfehler" : "");
        }
      }
      break;

    case SET_DISPLAY_ACTUAL_TEMPERATURE:
      if (len >= 1)
        snprintf(out, out_size, "Anzeige: %s", p[0] ? "Ist-Temperatur" : "Soll-Temperatur");
      break;

    default:
      break;
  }
}

void MaxRF::on_packet(const std::vector<uint8_t> &packet, float freq_offset, float rssi, uint8_t lqi) {
  char raw[3 * 64 + 1];
  if (packet.size() < HEADER_LEN) {
    this->packets_short_++;
    to_hex(packet.data(), packet.size(), raw, sizeof(raw));
    ESP_LOGW(TAG, "Zu kurzes Paket (%u Bytes, RSSI %.0f dBm): %s", (unsigned) packet.size(), rssi, raw);
    return;
  }
  this->packets_ok_++;

  const uint8_t *d = packet.data();
  uint8_t msg_cnt = d[0];
  uint8_t flags = d[1];
  uint8_t type = d[2];
  uint32_t src = addr24(d + 3);
  uint32_t dst = addr24(d + 6);
  uint8_t group = d[9];
  const uint8_t *payload = d + HEADER_LEN;
  size_t payload_len = packet.size() - HEADER_LEN;

  char decoded[160];
  this->decode_payload_(type, payload, payload_len, decoded, sizeof(decoded));
  to_hex(payload, payload_len, raw, sizeof(raw));

  ESP_LOGI(TAG, "%06" PRIX32 " -> %06" PRIX32 "  %-21s cnt=%02X flags=%02X grp=%02X  RSSI %.0f dBm, Abw. %.1f kHz%s%s",
           src, dst, type_name(type), msg_cnt, flags, group, rssi, freq_offset / 1000.0f, decoded[0] ? "  | " : "",
           decoded);
  if (payload_len > 0)
    ESP_LOGD(TAG, "  Nutzdaten: %s", raw);

  SeenDevice *dev = this->remember_(src);
  if (dev != nullptr) {
    dev->count++;
    dev->last_type = type;
    dev->last_rssi = rssi;
    dev->last_seen_ms = millis();
    if (type == PAIR_PING && payload_len >= 13) {
      dev->device_type = payload[1];
      memcpy(dev->serial, payload + 3, 10);
      dev->serial[10] = '\0';
    } else if (dev->device_type == 0xFF) {
      // Gerätetyp aus der Nachricht ableiten, so gut es geht
      if (type == THERMOSTAT_STATE)
        dev->device_type = 1;
      else if (type == WALL_THERMOSTAT_STATE || type == WALL_THERMOSTAT_CONTROL)
        dev->device_type = 3;
      else if (type == SHUTTER_CONTACT_STATE)
        dev->device_type = 4;
      else if (type == PUSH_BUTTON_STATE)
        dev->device_type = 5;
    }
  }

#ifdef USE_TEXT_SENSOR
  if (this->last_message_sensor_ != nullptr) {
    // Laufende Nummer vorne, damit auch zwei gleiche Telegramme hintereinander im HA-Verlauf landen.
    // HA erlaubt höchstens 255 Zeichen pro Zustand.
    if (this->queue_count_ >= QUEUE_SIZE) {
      // Puffer voll: ältestes Telegramm verwerfen
      this->queue_head_ = (this->queue_head_ + 1) % QUEUE_SIZE;
      this->queue_count_--;
      this->queue_dropped_++;
    }
    char *line = this->queue_[(this->queue_head_ + this->queue_count_) % QUEUE_SIZE];
    this->queue_count_++;
    snprintf(line, 256, "#%" PRIu32 " %06" PRIX32 ">%06" PRIX32 " %s %.0fdBm%s%.110s | %.59s", this->packets_ok_, src,
             dst, type_name(type), rssi, decoded[0] ? " | " : "", decoded, raw);
  }
#endif

  std::vector<uint8_t> payload_vec(payload, payload + payload_len);
  this->message_trigger_.trigger(src, dst, type, payload_vec, rssi);
}

void MaxRF::log_summary_() {
  uint32_t now = millis();
  ESP_LOGI(TAG, "Übersicht: %" PRIu32 " Telegramme, %" PRIu32 " zu kurz, %u Absender gehört", this->packets_ok_,
           this->packets_short_, (unsigned) this->devices_.size());
#ifdef USE_TEXT_SENSOR
  if (this->queue_dropped_ > 0)
    ESP_LOGW(TAG, "  %" PRIu32 " Telegramme nicht an HA übertragen (Puffer voll)", this->queue_dropped_);
#endif
  for (const auto &d : this->devices_) {
    ESP_LOGI(TAG, "  %06" PRIX32 "  %-22s %5" PRIu32 " Tel.  zuletzt vor %4" PRIu32 " s (%s), RSSI %.0f dBm%s%s",
             d.address, device_type_name(d.device_type), d.count, (now - d.last_seen_ms) / 1000,
             type_name(d.last_type), d.last_rssi, d.serial[0] ? ", Seriennr. " : "", d.serial);
  }
}

}  // namespace esphome::max_rf
