#pragma once

#include "max_rf.h"

#ifdef USE_CLIMATE
#include "esphome/components/climate/climate.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/number/number.h"

namespace esphome::max_rf {

// Einstellungen eines Heizkörperthermostats. MAX! kann sie nicht auslesen –
// der ESP speichert sie und schickt sie mit ConfigTemperatures / ConfigValve.
enum MaxSetting : uint8_t {
  SETTING_COMFORT = 0,
  SETTING_ECO,
  SETTING_OFFSET,
  SETTING_WINDOW_TEMP,
  SETTING_WINDOW_DURATION,
  SETTING_BOOST_DURATION,
  SETTING_BOOST_VALVE,
  SETTING_MAX_TEMP,
  SETTING_MIN_TEMP,
  SETTING_DECALC_DAY,
  SETTING_DECALC_HOUR,
  SETTING_MAX_VALVE,
  SETTING_VALVE_OFFSET,
  SETTING_COUNT,
};

class MaxClimate;

// Zahlenfeld für eine Einstellung; merkt sich den Wert über Neustarts
class MaxSettingNumber : public number::Number, public Component {
 public:
  void set_climate(MaxClimate *c) { this->climate_ = c; }
  void set_setting(uint8_t s) { this->setting_ = s; }
  void set_initial_value(float v) { this->initial_value_ = v; }
  void setup() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  void control(float value) override;
  MaxClimate *climate_{nullptr};
  uint8_t setting_{0};
  float initial_value_{0.0f};
  ESPPreferenceObject pref_;
};

// Ein MAX!-Heizkörperthermostat als climate-Entität.
// Modi: Auto (Wochenprogramm im Thermostat), Heizen (= manuell), Aus (= manuell 4,5 °C).
// Presets: Komfort, Eco, Boost.
class MaxClimate : public climate::Climate, public Component, public MaxDeviceListener {
 public:
  void set_parent(MaxRF *parent) { this->parent_ = parent; }
  void set_address(uint32_t address) { this->address_ = address; }

  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA - 1.0f; }

  uint32_t get_max_address() const override { return this->address_; }
  void on_thermostat_info(const ThermostatInfo &info) override;
  void on_send_failed() override;
  void on_seen(float rssi) override;
  void on_setpoint_report(uint8_t mode, float target) override;
  void loop() override;

  // Virtuelles Wandthermostat: eigene Funkadresse + Temperaturquelle (z. B. Zigbee-Sensor aus HA)
  void set_vwt_address(uint32_t a) { this->vwt_address_ = a; }
  void set_vwt_source(sensor::Sensor *s) { this->vwt_source_ = s; }
  void set_vwt_interval(uint32_t ms) { this->vwt_interval_ms_ = ms; }
  // Verknüpft das Heizkörperthermostat mit dem virtuellen Wandthermostat (AddLinkPartner)
  void link_vwt();
  // Löst die Verknüpfung wieder (RemoveLinkPartner) – das Thermostat regelt dann nach seinem eigenen Fühler
  void unlink_vwt();

  void set_temperature_sensor(sensor::Sensor *s) { this->temperature_sensor_ = s; }
  void set_valve_sensor(sensor::Sensor *s) { this->valve_sensor_ = s; }
  void set_rssi_sensor(sensor::Sensor *s) { this->rssi_sensor_ = s; }
  void set_battery_low_sensor(binary_sensor::BinarySensor *s) { this->battery_low_sensor_ = s; }

  // Weckt das Thermostat; es antwortet mit Modus, Ventil, Soll und Batterie
  void request_status();

  // Einstellungen
  void set_setting_value(uint8_t s, float v) { this->settings_[s] = v; }
  float get_setting_value(uint8_t s) const { return this->settings_[s]; }
  // Wert geändert (z. B. Zahlenfeld in HA) – wird nach kurzer Pause gesendet
  void on_setting_changed(uint8_t s, float v);
  // Alle Einstellungen ans Thermostat schicken
  void send_settings();
  void on_paired() override;

 protected:
  climate::ClimateTraits traits() override;
  void control(const climate::ClimateCall &call) override;
  void send_set_temperature_(uint8_t max_mode, float temperature);
  void send_vwt_control_();
  std::vector<uint8_t> config_temperatures_payload_() const;
  std::vector<uint8_t> config_valve_payload_() const;

  // Standardwerte wie FHEM/MAX!-Werkseinstellung
  float settings_[SETTING_COUNT]{21.0f, 17.0f, 0.0f, 12.0f, 15.0f, 5.0f, 80.0f, 30.5f, 4.5f, 0.0f, 12.0f, 100.0f, 0.0f};
  bool settings_dirty_{false};
  uint32_t settings_changed_ms_{0};

  MaxRF *parent_{nullptr};
  uint32_t address_{0};
  float last_off_target_{20.0f};
  // Letzte gemessene Ist-Temperatur, über Neustarts gemerkt – das Thermostat meldet sie nur selten
  ESPPreferenceObject measured_pref_;

  uint32_t vwt_address_{0};
  sensor::Sensor *vwt_source_{nullptr};
  uint32_t vwt_interval_ms_{300000};
  float vwt_last_sent_temp_{NAN};
  uint32_t vwt_last_sent_ms_{0};
  bool vwt_sent_once_{false};
  bool vwt_linked_{false};
  ESPPreferenceObject vwt_linked_pref_;
  sensor::Sensor *temperature_sensor_{nullptr};
  sensor::Sensor *valve_sensor_{nullptr};
  sensor::Sensor *rssi_sensor_{nullptr};
  binary_sensor::BinarySensor *battery_low_sensor_{nullptr};
};

// Taste „Status abfragen“
class MaxStatusButton : public button::Button {
 public:
  void set_climate(MaxClimate *c) { this->climate_ = c; }

 protected:
  void press_action() override { this->climate_->request_status(); }
  MaxClimate *climate_{nullptr};
};

// Taste „Einstellungen senden“
class MaxSendSettingsButton : public button::Button {
 public:
  void set_climate(MaxClimate *c) { this->climate_ = c; }

 protected:
  void press_action() override { this->climate_->send_settings(); }
  MaxClimate *climate_{nullptr};
};

// Taste „Verknüpfung lösen“
class MaxUnlinkButton : public button::Button {
 public:
  void set_climate(MaxClimate *c) { this->climate_ = c; }

 protected:
  void press_action() override { this->climate_->unlink_vwt(); }
  MaxClimate *climate_{nullptr};
};

// Taste „Mit Wandthermostat verknüpfen“
class MaxLinkButton : public button::Button {
 public:
  void set_climate(MaxClimate *c) { this->climate_ = c; }

 protected:
  void press_action() override { this->climate_->link_vwt(); }
  MaxClimate *climate_{nullptr};
};

}  // namespace esphome::max_rf

#endif
