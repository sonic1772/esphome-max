#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/components/cc1101/cc1101.h"
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif

#include <vector>

namespace esphome::max_rf {

// MAX!-Nachrichtentypen (Byte 3 des Telegramms)
enum MaxMsgType : uint8_t {
  PAIR_PING = 0x00,
  PAIR_PONG = 0x01,
  ACK = 0x02,
  TIME_INFORMATION = 0x03,
  CONFIG_WEEK_PROFILE = 0x10,
  CONFIG_TEMPERATURES = 0x11,
  CONFIG_VALVE = 0x12,
  ADD_LINK_PARTNER = 0x20,
  REMOVE_LINK_PARTNER = 0x21,
  SET_GROUP_ID = 0x22,
  REMOVE_GROUP_ID = 0x23,
  SHUTTER_CONTACT_STATE = 0x30,
  SET_TEMPERATURE = 0x40,
  WALL_THERMOSTAT_CONTROL = 0x42,
  SET_COMFORT_TEMPERATURE = 0x43,
  SET_ECO_TEMPERATURE = 0x44,
  PUSH_BUTTON_STATE = 0x50,
  THERMOSTAT_STATE = 0x60,
  WALL_THERMOSTAT_STATE = 0x70,
  SET_DISPLAY_ACTUAL_TEMPERATURE = 0x82,
  RESET = 0xF0,
  WAKE_UP = 0xF1,
};

// Ein Gerät, das wir gehört haben (nur für die Übersicht im Log)
struct SeenDevice {
  uint32_t address;
  uint8_t device_type;  // aus PairPing, 0xFF = unbekannt
  uint8_t last_type;
  uint32_t count;
  float last_rssi;
  uint32_t last_seen_ms;
  char serial[11];
};

class MaxRF : public Component, public cc1101::CC1101Listener {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  void on_packet(const std::vector<uint8_t> &packet, float freq_offset, float rssi, uint8_t lqi) override;

  void set_summary_interval(uint32_t ms) { this->summary_interval_ms_ = ms; }
#ifdef USE_TEXT_SENSOR
  void set_last_message_text_sensor(text_sensor::TextSensor *s) { this->last_message_sensor_ = s; }
#endif
  Trigger<uint32_t, uint32_t, uint8_t, std::vector<uint8_t>, float> *get_message_trigger() {
    return &this->message_trigger_;
  }

  static const char *type_name(uint8_t type);
  static const char *device_type_name(uint8_t type);

 protected:
  void decode_payload_(uint8_t type, const uint8_t *p, size_t len, char *out, size_t out_size);
  SeenDevice *remember_(uint32_t address);
  void log_summary_();

  std::vector<SeenDevice> devices_;
  uint32_t summary_interval_ms_{600000};
  uint32_t last_summary_ms_{0};
  uint32_t packets_ok_{0};
  uint32_t packets_short_{0};
  Trigger<uint32_t, uint32_t, uint8_t, std::vector<uint8_t>, float> message_trigger_;
#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *last_message_sensor_{nullptr};
  // ESPHome bündelt schnelle Zustandswechsel und schickt dann nur den letzten an HA.
  // Telegramme, die direkt hintereinander kommen (Befehl + Ack), würden so verloren gehen.
  // Deshalb puffern und höchstens alle 250 ms einen Zustand veröffentlichen.
  static const uint8_t QUEUE_SIZE = 16;
  char queue_[QUEUE_SIZE][256];
  uint8_t queue_head_{0};
  uint8_t queue_count_{0};
  uint32_t last_publish_ms_{0};
  uint32_t queue_dropped_{0};
#endif
};

}  // namespace esphome::max_rf
