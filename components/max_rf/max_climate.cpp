#include "max_climate.h"

#ifdef USE_CLIMATE
#include "esphome/core/log.h"

#include <cinttypes>
#include <cmath>

namespace esphome::max_rf {

static const char *const TAG = "max_rf.climate";

static const float MAX_TEMP_MIN = 4.5f;   // gilt beim MAX! als „Aus“
static const float MAX_TEMP_MAX = 30.5f;  // gilt beim MAX! als „Ein“ (Ventil ganz auf)

void MaxClimate::setup() {
  this->parent_->register_device(this);
  this->mode = climate::CLIMATE_MODE_AUTO;
  this->target_temperature = NAN;
  this->current_temperature = NAN;
  this->action = climate::CLIMATE_ACTION_IDLE;
  this->preset = climate::CLIMATE_PRESET_NONE;
  // Letzten bekannten Zustand anzeigen, bis das Thermostat sich meldet (nur Anzeige, es wird nichts gesendet)
  auto restore = this->restore_state_();
  if (restore.has_value())
    restore->apply(this);
  this->measured_pref_ = this->make_entity_preference<float>(0x4D415854);
  float measured;
  if (this->measured_pref_.load(&measured) && !std::isnan(measured) && measured > 0.0f && measured < 50.0f) {
    this->current_temperature = measured;
    if (this->temperature_sensor_ != nullptr)
      this->temperature_sensor_->publish_state(measured);
  }
  this->publish_state();
}

void MaxClimate::dump_config() {
  LOG_CLIMATE("", "MAX! Heizkörperthermostat", this);
  ESP_LOGCONFIG(TAG, "  Adresse: %06" PRIX32, this->address_);
}

climate::ClimateTraits MaxClimate::traits() {
  climate::ClimateTraits t;
  t.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE | climate::CLIMATE_SUPPORTS_ACTION);
  t.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT, climate::CLIMATE_MODE_AUTO});
  t.set_supported_presets({climate::CLIMATE_PRESET_NONE, climate::CLIMATE_PRESET_COMFORT, climate::CLIMATE_PRESET_ECO,
                           climate::CLIMATE_PRESET_BOOST});
  t.set_visual_min_temperature(MAX_TEMP_MIN);
  t.set_visual_max_temperature(MAX_TEMP_MAX);
  t.set_visual_target_temperature_step(0.5f);
  t.set_visual_current_temperature_step(0.1f);
  return t;
}

void MaxClimate::on_thermostat_info(const ThermostatInfo &info) {
  // MAX!-Modus -> HA
  if (info.mode == 0) {
    this->mode = climate::CLIMATE_MODE_AUTO;
  } else if (info.mode == 1 && info.target <= MAX_TEMP_MIN) {
    this->mode = climate::CLIMATE_MODE_OFF;
  } else if (info.mode == 1 || info.mode == 2) {
    this->mode = climate::CLIMATE_MODE_HEAT;
  }
  // Boost behält den vorherigen Modus und zeigt nur das Preset
  if (info.mode == 3) {
    this->preset = climate::CLIMATE_PRESET_BOOST;
  } else if (this->preset == climate::CLIMATE_PRESET_BOOST) {
    this->preset = climate::CLIMATE_PRESET_NONE;
  }
  this->target_temperature = info.target;
  if (!std::isnan(info.measured)) {
    if (this->current_temperature != info.measured)
      this->measured_pref_.save(&info.measured);
    this->current_temperature = info.measured;
    if (this->temperature_sensor_ != nullptr)
      this->temperature_sensor_->publish_state(info.measured);
  }
  if (this->valve_sensor_ != nullptr)
    this->valve_sensor_->publish_state(info.valve);
  if (this->battery_low_sensor_ != nullptr)
    this->battery_low_sensor_->publish_state(info.battery_low);
  if (this->mode == climate::CLIMATE_MODE_OFF) {
    this->action = climate::CLIMATE_ACTION_OFF;
  } else {
    this->action = info.valve > 0 ? climate::CLIMATE_ACTION_HEATING : climate::CLIMATE_ACTION_IDLE;
  }
  ESP_LOGD(TAG, "%06" PRIX32 ": Modus %u, Ventil %u %%, Soll %.1f, Ist %.1f", this->address_, info.mode, info.valve,
           info.target, info.measured);
  this->publish_state();
}

void MaxClimate::on_seen(float rssi) {
  if (this->rssi_sensor_ != nullptr)
    this->rssi_sensor_->publish_state(rssi);
}

void MaxClimate::request_status() {
  // WakeUp (0xF1) mit 0x3F wie FHEM: das Thermostat bleibt kurz wach und quittiert mit seinem Zustand
  ESP_LOGI(TAG, "%06" PRIX32 ": Status abfragen", this->address_);
  this->parent_->send(this->address_, WAKE_UP, {0x3F});
}

void MaxClimate::on_send_failed() {
  ESP_LOGW(TAG, "%06" PRIX32 ": Befehl kam nicht an", this->address_);
}

void MaxClimate::send_set_temperature_(uint8_t max_mode, float temperature) {
  float t = std::round(temperature * 2.0f) / 2.0f;
  if (t < 0.0f)
    t = 0.0f;
  if (t > MAX_TEMP_MAX)
    t = MAX_TEMP_MAX;
  uint8_t payload = uint8_t(max_mode << 6) | (uint8_t(t * 2.0f) & 0x3F);
  this->parent_->send(this->address_, SET_TEMPERATURE, {payload});
}

void MaxClimate::control(const climate::ClimateCall &call) {
  // Presets haben Vorrang
  if (call.get_preset().has_value()) {
    climate::ClimatePreset p = *call.get_preset();
    switch (p) {
      case climate::CLIMATE_PRESET_COMFORT:
        this->parent_->send(this->address_, SET_COMFORT_TEMPERATURE, {});
        break;
      case climate::CLIMATE_PRESET_ECO:
        this->parent_->send(this->address_, SET_ECO_TEMPERATURE, {});
        break;
      case climate::CLIMATE_PRESET_BOOST: {
        float t = std::isnan(this->target_temperature) ? 0.0f : this->target_temperature;
        this->send_set_temperature_(3, t);
        break;
      }
      default:
        break;
    }
    this->preset = p;
    this->publish_state();
    return;
  }

  climate::ClimateMode new_mode = call.get_mode().has_value() ? *call.get_mode() : this->mode;
  bool temp_given = call.get_target_temperature().has_value();
  float new_temp = temp_given ? *call.get_target_temperature() : this->target_temperature;

  switch (new_mode) {
    case climate::CLIMATE_MODE_OFF:
      if (!std::isnan(this->target_temperature) && this->target_temperature > MAX_TEMP_MIN)
        this->last_off_target_ = this->target_temperature;
      this->send_set_temperature_(1, MAX_TEMP_MIN);
      new_temp = MAX_TEMP_MIN;
      break;
    case climate::CLIMATE_MODE_HEAT:
      if (std::isnan(new_temp) || new_temp <= MAX_TEMP_MIN)
        new_temp = this->last_off_target_;
      this->send_set_temperature_(1, new_temp);
      break;
    case climate::CLIMATE_MODE_AUTO:
      // Ohne Temperatur: zurück zum Wochenprogramm. Mit Temperatur: bis zum nächsten Schaltpunkt.
      this->send_set_temperature_(0, temp_given ? new_temp : 0.0f);
      break;
    default:
      return;
  }
  // Optimistisch anzeigen, die Bestätigung (Ack) des Thermostats korrigiert bei Bedarf
  this->mode = new_mode;
  if (!std::isnan(new_temp))
    this->target_temperature = new_temp;
  this->preset = climate::CLIMATE_PRESET_NONE;
  this->publish_state();
}

}  // namespace esphome::max_rf

#endif
