#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/components/spi/spi.h"
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif

#include <cmath>
#include <deque>
#include <functional>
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

// Zustand eines Heizkörperthermostats, wie er in ThermostatState und im Ack steckt
struct ThermostatInfo {
  uint8_t mode;     // 0 auto, 1 manuell, 2 temporär, 3 boost
  uint8_t valve;    // Ventilstellung in %
  float target;     // Solltemperatur
  float measured;   // Ist-Temperatur, NAN wenn nicht enthalten
  bool battery_low;
  bool locked;
};

// Für Geräte-Entitäten (z. B. climate), die Telegramme ihres Thermostats auswerten
class MaxDeviceListener {
 public:
  virtual uint32_t get_max_address() const = 0;
  virtual void on_thermostat_info(const ThermostatInfo &info) = 0;
  virtual void on_send_failed() {}
  virtual void on_seen(float rssi) {}
  // Das Thermostat meldet seinem (virtuellen) Wandthermostat eine neue Solltemperatur,
  // z. B. weil jemand am Rad gedreht hat oder das Wochenprogramm umschaltet
  virtual void on_setpoint_report(uint8_t mode, float target) {}
  // Gerät wurde gerade an dieser Zentrale angelernt
  virtual void on_paired() {}
  // Jedes Telegramm dieses Absenders (für Gerätetypen mit eigener Auswertung)
  virtual void on_message(uint8_t type, uint32_t dst, const uint8_t *payload, size_t len) {}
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

// Ein an dieser Zentrale angelerntes Gerät (dauerhaft gespeichert – Grundlage für die spätere Begleit-Integration)
struct PairedDevice {
  uint32_t address;
  uint8_t device_type;
  char serial[11];
};
static const uint8_t MAX_PAIRED = 16;
struct PairedTable {
  uint8_t count;
  PairedDevice devices[MAX_PAIRED];
};

// Ein Telegramm in der Sendewarteschlange
struct TxMessage {
  uint32_t src;  // 0 = eigene Zentralenadresse, sonst z. B. ein virtuelles Wandthermostat
  uint32_t dst;
  uint8_t type;
  uint8_t flags;
  uint8_t group;
  std::vector<uint8_t> payload;
  bool long_preamble;  // 1 s Präambel, um schlafende Thermostate zu wecken
  bool needs_ack;
  uint8_t retries_left;
  uint8_t msg_cnt;
  std::function<void(bool)> on_done;  // wird mit true (bestätigt) oder false (aufgegeben) aufgerufen
};

class MaxRF : public Component,
              public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_LOW, spi::CLOCK_PHASE_LEADING,
                                    spi::DATA_RATE_1MHZ> {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  void set_gdo0_pin(InternalGPIOPin *pin) { this->gdo0_pin_ = pin; }
  void set_address(uint32_t address) { this->address_ = address; }
  uint32_t get_address() const { return this->address_; }
  void set_summary_interval(uint32_t ms) { this->summary_interval_ms_ = ms; }
  Trigger<uint32_t, uint32_t, uint8_t, std::vector<uint8_t>, float> *get_message_trigger() {
    return &this->message_trigger_;
  }
#ifdef USE_TEXT_SENSOR
  void set_last_message_text_sensor(text_sensor::TextSensor *s) { this->last_message_sensor_ = s; }
#endif
#ifdef USE_SENSOR
  void set_airtime_sensor(sensor::Sensor *s) { this->airtime_sensor_ = s; }
#endif

  // --- Senden ---
  // Reiht ein Telegramm in die Warteschlange ein. long_preamble = Thermostat erst wecken (1 s).
  bool send(uint32_t dst, uint8_t type, const std::vector<uint8_t> &payload, bool long_preamble = true,
            bool needs_ack = true, uint8_t flags = 0x00, uint8_t group = 0x00, uint32_t src = 0,
            std::function<void(bool)> on_done = nullptr);
  // Zusätzliche eigene Adressen (virtuelle Wandthermostate): dafür wird quittiert
  void add_virtual_address(uint32_t address) { this->virtual_addresses_.push_back(address); }
  void remove_virtual_address(uint32_t address) {
    for (auto it = this->virtual_addresses_.begin(); it != this->virtual_addresses_.end(); ++it) {
      if (*it == address) {
        this->virtual_addresses_.erase(it);
        return;
      }
    }
  }
  // Rückmeldungen für die Schnittstelle zu HA
  using RxCallback = std::function<void(uint32_t src, uint32_t dst, uint8_t type, uint8_t cnt, uint8_t flags,
                                        uint8_t group, const uint8_t *payload, size_t len, float rssi)>;
  void add_rx_callback(RxCallback cb) { this->rx_callbacks_.push_back(std::move(cb)); }
  using PairedCallback = std::function<void(uint32_t address, uint8_t type, const char *serial)>;
  void add_paired_callback(PairedCallback cb) { this->paired_callbacks_.push_back(std::move(cb)); }
  void register_device(MaxDeviceListener *dev) { this->device_listeners_.push_back(dev); }

  // --- Sendezeitbremse (1 % = 36 s pro Stunde) ---
  // Schaltet sich nie von selbst um – nur über den Schalter in HA.
  void set_brake_enabled(bool enabled);
  bool is_brake_enabled() const { return this->brake_enabled_; }
  float get_airtime_last_hour_s() { return this->airtime_used_ms_() / 1000.0f; }

  // --- Anlernen ---
  void start_pairing(uint32_t duration_ms = 60000);
  const PairedTable &get_paired() const { return this->paired_; }
  // Gerät aus der Liste der angelernten Geräte entfernen (nur Liste, am Gerät ändert sich nichts)
  bool forget_device(uint32_t address);
  // Gerät aus der YAML in die Liste aufnehmen, falls es dort noch fehlt (z. B. vor dieser Version angelernt)
  void note_configured_device(uint32_t address, uint8_t type);

  static const char *type_name(uint8_t type);
  static const char *device_type_name(uint8_t type);
  // p zeigt auf das Byte mit den Status-Bits (bei ThermostatState Byte 0, beim Ack Byte 1)
  static bool parse_thermostat_info(const uint8_t *p, size_t len, ThermostatInfo &out);

 protected:
  // Funkchip (CC1101, Einstellungen wie culfw rf_moritz)
  bool reset_radio_();
  void configure_radio_();
  uint8_t strobe_(uint8_t cmd);
  void write_reg_(uint8_t reg, uint8_t value);
  void write_burst_(uint8_t reg, const uint8_t *data, size_t len);
  uint8_t read_reg_(uint8_t reg);
  float read_rssi_();
  void sample_rssi_(uint32_t now);
  void auto_tune_(int8_t freqest);
  uint8_t read_status_(uint8_t reg);
  void read_burst_(uint8_t reg, uint8_t *data, size_t len);
  void enter_rx_();
  void check_rx_();
  bool transmit_short_(const uint8_t *frame, size_t len);

  // Protokoll
  void handle_packet_(const uint8_t *d, size_t len, float rssi);
  void send_ack_(uint32_t dst, uint8_t msg_cnt, uint32_t src);
  bool is_own_address_(uint32_t a) const;
  void send_pair_pong_(uint32_t dst, uint8_t msg_cnt);
  std::vector<uint8_t> time_information_payload_();
  size_t build_frame_(const TxMessage &m, uint8_t *out);
  void process_tx_();
  void finish_tx_(bool success);
  static uint32_t airtime_ms_(size_t frame_len, bool long_preamble);
  void account_airtime_(uint32_t ms);
  void roll_airtime_buckets_();
  uint32_t airtime_used_ms_();

  // Mithören / Ausgabe
  void decode_payload_(uint8_t type, const uint8_t *p, size_t len, char *out, size_t out_size);
  SeenDevice *remember_(uint32_t address);
  void log_summary_();

  InternalGPIOPin *gdo0_pin_{nullptr};
  uint32_t address_{0x4D4158};
  uint8_t msg_cnt_{0};
  bool radio_ok_{false};
  uint8_t chip_version_{0};
  HighFrequencyLoopRequester high_freq_;

  // Senden
  enum class TxState : uint8_t { IDLE, PREAMBLE, SENDING, WAIT_ACK, PAUSE };
  TxState tx_state_{TxState::IDLE};
  std::deque<TxMessage> tx_queue_;
  uint32_t tx_state_since_{0};
  uint32_t tx_frame_airtime_{0};
  bool tx_acked_{false};
  uint32_t brake_blocked_log_ms_{0};
  uint32_t tx_hold_until_{0};
  uint32_t rx_check_ms_{0};
  bool gdo_via_spi_{false};
  uint8_t cfg_mismatch_{0};
  uint8_t fscal1_{0};
  uint32_t rssi_sample_ms_{0};
  uint32_t rssi_window_ms_{0};
  float rssi_peak_{-200.0f};
  float rssi_floor_{0.0f};
  float rssi_peak_summary_{-200.0f};
  int8_t freqest_peak_{0};
  int8_t freq_offset_{0};      // FSCTRL0, gespeichert
  bool rx_seen_{false};        // mindestens ein gültiges Telegramm empfangen
  int8_t tune_samples_[3]{0, 0, 0};
  uint8_t tune_count_{0};
  int8_t tune_last_{0};   // gemessene Abweichung vor der letzten Korrektur
  int tune_step_{0};
  int tune_sign_{1};
  ESPPreferenceObject foff_pref_;  // Register, die sich nicht setzen ließen  // GDO-Leitung kommt nicht an: Empfang per PKTSTATUS

  // Sendezeit: 60 Eimer à 1 Minute
  uint32_t airtime_buckets_[60]{};
  uint32_t airtime_minute_{0};
  bool brake_enabled_{true};
  uint32_t brake_warn_ms_{0};

  // Anlernen
  void remember_paired_(uint32_t address, uint8_t type, const char *serial);
  PairedTable paired_{};
  ESPPreferenceObject paired_pref_;
  uint32_t pairing_until_{0};
  bool pairing_active_{false};

  std::vector<MaxDeviceListener *> device_listeners_;
  std::vector<uint32_t> virtual_addresses_;
  std::vector<RxCallback> rx_callbacks_;
  std::vector<PairedCallback> paired_callbacks_;
  std::vector<SeenDevice> devices_;
  uint32_t summary_interval_ms_{600000};
  uint32_t last_summary_ms_{0};
  uint32_t packets_ok_{0};
  uint32_t packets_short_{0};
  uint32_t rx_errors_{0};
  Trigger<uint32_t, uint32_t, uint8_t, std::vector<uint8_t>, float> message_trigger_;
#ifdef USE_SENSOR
  sensor::Sensor *airtime_sensor_{nullptr};
  uint32_t airtime_sensor_ms_{0};
#endif
#ifdef USE_TEXT_SENSOR
  void queue_line_(const char *fmt, ...);
  text_sensor::TextSensor *last_message_sensor_{nullptr};
  // ESPHome bündelt schnelle Zustandswechsel und schickt dann nur den letzten an HA.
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
