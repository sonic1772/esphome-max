#pragma once

#include "max_rf.h"

#ifdef USE_CLIMATE
#include "esphome/components/climate/climate.h"

namespace esphome::max_rf {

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

 protected:
  climate::ClimateTraits traits() override;
  void control(const climate::ClimateCall &call) override;
  void send_set_temperature_(uint8_t max_mode, float temperature);

  MaxRF *parent_{nullptr};
  uint32_t address_{0};
  float last_off_target_{20.0f};
};

}  // namespace esphome::max_rf

#endif
