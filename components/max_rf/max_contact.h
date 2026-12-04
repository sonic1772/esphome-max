#pragma once

#include "max_rf.h"

#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif

namespace esphome::max_rf {

// Echter MAX!-Fensterkontakt. Wertet ShutterContactState nur aus (hört mit) –
// funktioniert auch, wenn der Kontakt an einer anderen Zentrale angelernt ist.
class MaxShutterContact : public binary_sensor::BinarySensor, public Component, public MaxDeviceListener {
 public:
  void set_parent(MaxRF *parent) { this->parent_ = parent; }
  void set_address(uint32_t a) { this->address_ = a; }
  void set_battery_low_sensor(binary_sensor::BinarySensor *s) { this->battery_low_ = s; }
#ifdef USE_SENSOR
  void set_rssi_sensor(sensor::Sensor *s) { this->rssi_ = s; }
#endif

  void setup() override { this->parent_->register_device(this); }
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA - 1.0f; }

  uint32_t get_max_address() const override { return this->address_; }
  void on_thermostat_info(const ThermostatInfo &) override {}
  void on_seen(float rssi) override {
#ifdef USE_SENSOR
    if (this->rssi_ != nullptr)
      this->rssi_->publish_state(rssi);
#endif
  }
  void on_message(uint8_t type, uint32_t dst, const uint8_t *p, size_t len) override {
    if (type != SHUTTER_CONTACT_STATE || len < 1)
      return;
    // Bit 1 = offen, Bit 7 = Batterie schwach
    this->publish_state(p[0] & 0x02);
    if (this->battery_low_ != nullptr)
      this->battery_low_->publish_state(p[0] & 0x80);
  }

 protected:
  MaxRF *parent_{nullptr};
  uint32_t address_{0};
  binary_sensor::BinarySensor *battery_low_{nullptr};
#ifdef USE_SENSOR
  sensor::Sensor *rssi_{nullptr};
#endif
};

}  // namespace esphome::max_rf

#endif
