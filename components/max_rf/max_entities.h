#pragma once

#include "max_rf.h"

#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif
#ifdef USE_BUTTON
#include "esphome/components/button/button.h"
#endif

namespace esphome::max_rf {

#ifdef USE_SWITCH
// Schalter „Sendezeitbremse“: behält den zuletzt gesetzten Zustand, auch über Neustarts.
// Es gibt keine automatische Wiedereinschaltung.
class MaxBrakeSwitch : public switch_::Switch, public Component {
 public:
  void set_parent(MaxRF *parent) { this->parent_ = parent; }
  void setup() override {
    bool initial = this->get_initial_state_with_restore_mode().value_or(true);
    this->parent_->set_brake_enabled(initial);
    this->publish_state(initial);
  }
  float get_setup_priority() const override { return setup_priority::DATA - 1.0f; }

 protected:
  void write_state(bool state) override {
    this->parent_->set_brake_enabled(state);
    this->publish_state(state);
  }
  MaxRF *parent_{nullptr};
};
#endif

#ifdef USE_BUTTON
// Taste „Anlernen starten“: öffnet ein Anlernfenster
class MaxPairButton : public button::Button {
 public:
  void set_parent(MaxRF *parent) { this->parent_ = parent; }
  void set_duration(uint32_t ms) { this->duration_ms_ = ms; }

 protected:
  void press_action() override { this->parent_->start_pairing(this->duration_ms_); }
  MaxRF *parent_{nullptr};
  uint32_t duration_ms_{60000};
};
#endif

}  // namespace esphome::max_rf
