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
  this->parent_->note_configured_device(this->address_, this->is_wall_ ? 3 : 1);
  if (this->vwc_address_ != 0) {
    this->parent_->add_virtual_address(this->vwc_address_);
    this->vwc_linked_pref_ = this->make_entity_preference<uint32_t>(0x4D415643);
    uint32_t linked_addr = 0;
    this->vwc_linked_ = this->vwc_linked_pref_.load(&linked_addr) && linked_addr == this->vwc_address_;
    this->vwc_boot_ms_ = millis();
    // Nach dem Start einmal den aktuellen Zustand schicken
    this->vwc_pending_ = this->vwc_linked_;
    if (this->vwc_source_ != nullptr) {
      this->vwc_source_->add_on_state_callback([this](bool) {
        if (this->vwc_linked_)
          this->vwc_pending_ = true;
      });
    }
  }
  if (this->vwt_address_ != 0) {
    this->parent_->add_virtual_address(this->vwt_address_);
    // Gemerkt wird, mit welcher virtuellen Adresse das Thermostat verknüpft wurde
    this->vwt_linked_pref_ = this->make_entity_preference<uint32_t>(0x4D41564C);
    uint32_t linked_addr = 0;
    this->vwt_linked_ = this->vwt_linked_pref_.load(&linked_addr) && linked_addr == this->vwt_address_;
    if (this->vwt_source_ != nullptr) {
      this->vwt_source_->add_on_state_callback([this](float v) {
        if (std::isnan(v) || !this->vwt_linked_)
          return;
        // Die Raumtemperatur im Thermostat-Element kommt jetzt vom Sensor
        this->current_temperature = v;
        this->publish_state();
      });
    }
  }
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
  LOG_CLIMATE("", this->is_wall_ ? "MAX! Wandthermostat" : "MAX! Heizkörperthermostat", this);
  ESP_LOGCONFIG(TAG, "  Adresse: %06" PRIX32, this->address_);
  if (this->vwt_address_ != 0) {
    ESP_LOGCONFIG(TAG,
                  "  Virtuelles Wandthermostat: %06" PRIX32 " (%s)\n"
                  "    Sendeabstand: %" PRIu32 " s",
                  this->vwt_address_, this->vwt_linked_ ? "verknüpft" : "noch nicht verknüpft",
                  this->vwt_interval_ms_ / 1000);
  }
  if (this->vwc_address_ != 0)
    ESP_LOGCONFIG(TAG, "  Virtueller Fensterkontakt: %06" PRIX32 " (%s)", this->vwc_address_,
                  this->vwc_linked_ ? "verknüpft" : "noch nicht verknüpft");
  for (uint32_t t : this->linked_thermostats_)
    ESP_LOGCONFIG(TAG, "  Heizkörper im Raum: %06" PRIX32, t);
}

void MaxClimateButton::press_action() {
  switch (this->action_) {
    case ACTION_STATUS:
      this->climate_->request_status();
      break;
    case ACTION_SEND_SETTINGS:
      this->climate_->send_settings();
      break;
    case ACTION_LINK_VWT:
      this->climate_->link_vwt();
      break;
    case ACTION_UNLINK_VWT:
      this->climate_->unlink_vwt();
      break;
    case ACTION_LINK_VWC:
      this->climate_->link_vwc();
      break;
    case ACTION_UNLINK_VWC:
      this->climate_->unlink_vwc();
      break;
    case ACTION_LINK_THERMOSTATS:
      this->climate_->link_thermostats();
      break;
    default:
      break;
  }
}

void MaxClimate::link_partner_(uint32_t target, uint32_t partner, uint8_t partner_type, bool add,
                               std::function<void(bool)> done) {
  // AddLinkPartner / RemoveLinkPartner: Partneradresse (3 Bytes) + Gerätetyp
  // (1 = Heizkörperthermostat, 3 = Wandthermostat, 4 = Fensterkontakt)
  this->parent_->send(target, add ? ADD_LINK_PARTNER : REMOVE_LINK_PARTNER,
                      {uint8_t(partner >> 16), uint8_t(partner >> 8), uint8_t(partner), partner_type}, true, true,
                      0x00, 0x00, 0, std::move(done));
}

// ------------------------------------------------------------ Virtueller Fensterkontakt

void MaxClimate::link_vwc() {
  if (this->vwc_address_ == 0)
    return;
  ESP_LOGI(TAG, "%06" PRIX32 ": verknüpfe mit virtuellem Fensterkontakt %06" PRIX32, this->address_,
           this->vwc_address_);
  this->link_partner_(this->address_, this->vwc_address_, 0x04, true, [this](bool ok) {
    if (!ok) {
      ESP_LOGW(TAG, "%06" PRIX32 ": Verknüpfen mit Fensterkontakt fehlgeschlagen", this->address_);
      return;
    }
    ESP_LOGI(TAG, "%06" PRIX32 ": mit Fensterkontakt %06" PRIX32 " verknüpft", this->address_, this->vwc_address_);
    this->vwc_linked_ = true;
    uint32_t a = this->vwc_address_;
    this->vwc_linked_pref_.save(&a);
    this->vwc_pending_ = true;
  });
}

void MaxClimate::unlink_vwc() {
  if (this->vwc_address_ == 0)
    return;
  this->vwc_linked_ = false;
  this->vwc_pending_ = false;
  uint32_t none = 0;
  this->vwc_linked_pref_.save(&none);
  this->link_partner_(this->address_, this->vwc_address_, 0x04, false, [this](bool ok) {
    ESP_LOGI(TAG, "%06" PRIX32 ": Fensterkontakt %s", this->address_,
             ok ? "gelöst" : "– Lösen nicht bestätigt");
  });
}

void MaxClimate::send_vwc_state_() {
  this->vwc_pending_ = false;
  if (this->vwc_source_ == nullptr || !this->vwc_source_->has_state())
    return;
  bool open = this->vwc_source_->state;
  // Wie ein echter MAX!-Fensterkontakt: 0x12 = offen, 0x10 = geschlossen
  ESP_LOGI(TAG, "%06" PRIX32 " -> %06" PRIX32 ": Fenster %s", this->vwc_address_, this->address_,
           open ? "offen" : "geschlossen");
  this->parent_->send(this->address_, SHUTTER_CONTACT_STATE, {uint8_t(open ? 0x12 : 0x10)}, true, true, 0x00, 0x00,
                      this->vwc_address_);
}

// ------------------------------------------------------------ Wandthermostat

void MaxClimate::link_thermostats() {
  if (!this->is_wall_ || this->linked_thermostats_.empty()) {
    ESP_LOGW(TAG, "%06" PRIX32 ": keine Heizkörperthermostate zum Verknüpfen eingetragen", this->address_);
    return;
  }
  for (uint32_t trv : this->linked_thermostats_) {
    ESP_LOGI(TAG, "Verknüpfe Wandthermostat %06" PRIX32 " <-> Heizkörper %06" PRIX32, this->address_, trv);
    this->link_partner_(trv, this->address_, 0x03, true, nullptr);
    this->link_partner_(this->address_, trv, 0x01, true, nullptr);
  }
}

void MaxClimate::set_display_actual(bool actual) {
  if (!this->is_wall_)
    return;
  ESP_LOGI(TAG, "%06" PRIX32 ": Anzeige %s", this->address_, actual ? "Ist-Temperatur" : "Soll-Temperatur");
  this->parent_->send(this->address_, SET_DISPLAY_ACTUAL_TEMPERATURE, {uint8_t(actual ? 0x04 : 0x00)});
}

void MaxClimate::on_message(uint8_t type, uint32_t dst, const uint8_t *p, size_t len) {
  if (!this->is_wall_)
    return;
  float target = NAN, measured = NAN;
  uint8_t bits = 0;
  bool have = false;
  if (type == WALL_THERMOSTAT_STATE && len >= 3) {
    bits = p[0];
    target = (p[2] & 0x7F) / 2.0f;
    uint8_t idx = len >= 7 ? 6 : (len == 5 ? 4 : 0);
    if (idx != 0)
      measured = (((p[2] & 0x80) << 1) | p[idx]) / 10.0f;
    have = true;
  } else if (type == WALL_THERMOSTAT_CONTROL && len >= 2) {
    // Das Wandthermostat schickt Soll/Ist an seine Heizkörper – Modus steht hier nicht drin
    target = (p[0] & 0x7F) / 2.0f;
    measured = (((p[0] & 0x80) << 1) | p[1]) / 10.0f;
    bits = uint8_t(this->mode == climate::CLIMATE_MODE_AUTO ? 0 : 1);
    have = true;
  } else if (type == ACK && len >= 4 && p[0] == 0x01) {
    // Quittung des Wandthermostats: Status-Bits, Anzeige, Soll
    bits = p[1];
    target = (p[3] & 0x7F) / 2.0f;
    have = true;
  }
  if (!have)
    return;
  uint8_t mode = bits & 0x03;
  if (mode == 0)
    this->mode = climate::CLIMATE_MODE_AUTO;
  else if (mode == 3)
    this->preset = climate::CLIMATE_PRESET_BOOST;
  else
    this->mode = target <= MAX_TEMP_MIN ? climate::CLIMATE_MODE_OFF : climate::CLIMATE_MODE_HEAT;
  if (mode != 3 && this->preset == climate::CLIMATE_PRESET_BOOST)
    this->preset = climate::CLIMATE_PRESET_NONE;
  this->target_temperature = target;
  if (!std::isnan(measured) && measured > 0.0f) {
    this->current_temperature = measured;
    if (this->temperature_sensor_ != nullptr)
      this->temperature_sensor_->publish_state(measured);
  }
  if (this->battery_low_sensor_ != nullptr && type != WALL_THERMOSTAT_CONTROL)
    this->battery_low_sensor_->publish_state(bits & 0x80);
  this->action = this->mode == climate::CLIMATE_MODE_OFF ? climate::CLIMATE_ACTION_OFF : climate::CLIMATE_ACTION_IDLE;
  this->publish_state();
}

void MaxClimate::link_vwt() {
  if (this->vwt_address_ == 0) {
    ESP_LOGW(TAG, "%06" PRIX32 ": kein virtuelles Wandthermostat konfiguriert", this->address_);
    return;
  }
  // AddLinkPartner: Partneradresse (3 Bytes) + Gerätetyp 3 = Wandthermostat
  ESP_LOGI(TAG, "%06" PRIX32 ": verknüpfe mit virtuellem Wandthermostat %06" PRIX32, this->address_,
           this->vwt_address_);
  this->parent_->send(this->address_, ADD_LINK_PARTNER,
                      {uint8_t(this->vwt_address_ >> 16), uint8_t(this->vwt_address_ >> 8),
                       uint8_t(this->vwt_address_), 0x03},
                      true, true, 0x00, 0x00, 0, [this](bool ok) {
                        if (!ok) {
                          ESP_LOGW(TAG, "%06" PRIX32 ": Verknüpfen fehlgeschlagen", this->address_);
                          return;
                        }
                        ESP_LOGI(TAG, "%06" PRIX32 ": mit virtuellem Wandthermostat %06" PRIX32 " verknüpft",
                                 this->address_, this->vwt_address_);
                        this->vwt_linked_ = true;
                        uint32_t a = this->vwt_address_;
                        this->vwt_linked_pref_.save(&a);
                        // Gleich die erste Temperatur schicken
                        this->vwt_sent_once_ = false;
                      });
}

void MaxClimate::unlink_vwt() {
  if (this->vwt_address_ == 0)
    return;
  ESP_LOGI(TAG, "%06" PRIX32 ": löse Verknüpfung mit %06" PRIX32, this->address_, this->vwt_address_);
  // Sofort aufhören zu senden, egal ob das Lösen bestätigt wird
  this->vwt_linked_ = false;
  uint32_t none = 0;
  this->vwt_linked_pref_.save(&none);
  this->parent_->send(this->address_, REMOVE_LINK_PARTNER,
                      {uint8_t(this->vwt_address_ >> 16), uint8_t(this->vwt_address_ >> 8),
                       uint8_t(this->vwt_address_), 0x03},
                      true, true, 0x00, 0x00, 0, [this](bool ok) {
                        if (ok) {
                          ESP_LOGI(TAG, "%06" PRIX32 ": Verknüpfung gelöst", this->address_);
                        } else {
                          ESP_LOGW(TAG, "%06" PRIX32 ": Lösen nicht bestätigt", this->address_);
                        }
                      });
}

void MaxClimate::send_vwt_control_() {
  float t = this->vwt_source_->state;
  float desired = this->target_temperature;
  if (std::isnan(t) || std::isnan(desired))
    return;
  // Wie ein echtes Wandthermostat: Byte 0 = Soll*2 (Bit 0-6) + Bit 8 der Ist-Temperatur (Bit 7),
  // Byte 1 = Ist-Temperatur*10 (untere 8 Bit)
  int t10 = int(std::round(t * 10.0f));
  if (t10 < 0)
    t10 = 0;
  if (t10 > 511)
    t10 = 511;
  uint8_t d2 = uint8_t(std::round(desired * 2.0f)) & 0x7F;
  uint8_t b0 = d2 | ((t10 >> 1) & 0x80);
  uint8_t b1 = t10 & 0xFF;
  ESP_LOGD(TAG, "%06" PRIX32 " -> %06" PRIX32 ": WallThermostatControl Soll %.1f, Ist %.1f", this->vwt_address_,
           this->address_, desired, t10 / 10.0f);
  this->parent_->send(this->address_, WALL_THERMOSTAT_CONTROL, {b0, b1}, true, true, 0x00, 0x00, this->vwt_address_);
  this->vwt_last_sent_temp_ = t;
  this->vwt_last_sent_ms_ = millis();
  this->vwt_sent_once_ = true;
}

// ------------------------------------------------------------ Einstellungen

void MaxSettingNumber::setup() {
  float v = this->initial_value_;
  this->pref_ = this->make_entity_preference<float>(0x4D415300 + this->setting_);
  float stored;
  if (this->pref_.load(&stored) && !std::isnan(stored))
    v = stored;
  this->climate_->set_setting_value(this->setting_, v);
  this->publish_state(v);
}

void MaxSettingNumber::control(float value) {
  this->pref_.save(&value);
  this->publish_state(value);
  this->climate_->on_setting_changed(this->setting_, value);
}

void MaxClimate::on_setting_changed(uint8_t s, float v) {
  this->settings_[s] = v;
  // Mehrere Änderungen kurz hintereinander zusammenfassen
  this->settings_dirty_ = true;
  this->settings_changed_ms_ = millis();
}

void MaxClimate::on_paired() {
  // Frisch angelernt (oder nach Werksreset): Einstellungen kurz danach übertragen
  ESP_LOGI(TAG, "%06" PRIX32 ": angelernt – Einstellungen folgen", this->address_);
  this->settings_dirty_ = true;
  this->settings_changed_ms_ = millis();
}

static uint8_t temp2(float t) {
  float v = std::round(t * 2.0f);
  if (v < 0)
    v = 0;
  if (v > 127)
    v = 127;
  return uint8_t(v);
}

std::vector<uint8_t> MaxClimate::config_temperatures_payload_() const {
  // Wie FHEM: Komfort, Eco, Max, Min, (Offset+3,5)*2, Fenster-auf-Temperatur, Fenster-auf-Dauer/5 min
  float offset = this->settings_[SETTING_OFFSET];
  if (offset < -3.5f)
    offset = -3.5f;
  if (offset > 3.5f)
    offset = 3.5f;
  int dur = int(std::round(this->settings_[SETTING_WINDOW_DURATION] / 5.0f));
  if (dur < 0)
    dur = 0;
  if (dur > 12)
    dur = 12;
  return {temp2(this->settings_[SETTING_COMFORT]),
          temp2(this->settings_[SETTING_ECO]),
          temp2(this->settings_[SETTING_MAX_TEMP]),
          temp2(this->settings_[SETTING_MIN_TEMP]),
          uint8_t(std::round((offset + 3.5f) * 2.0f)),
          temp2(this->settings_[SETTING_WINDOW_TEMP]),
          uint8_t(dur)};
}

std::vector<uint8_t> MaxClimate::config_valve_payload_() const {
  // Boost: Dauer-Code (0..7 = 0,5,10,15,20,25,30,60 min) << 5 | Ventil/5
  float bd = this->settings_[SETTING_BOOST_DURATION];
  uint8_t code;
  if (bd >= 45.0f) {
    code = 7;
  } else {
    int c5 = int(std::round(bd / 5.0f));
    code = uint8_t(c5 < 0 ? 0 : (c5 > 6 ? 6 : c5));
  }
  int bv = int(std::round(this->settings_[SETTING_BOOST_VALVE] / 5.0f));
  bv = bv < 0 ? 0 : (bv > 20 ? 20 : bv);
  // Entkalkung: Tag (0 = Samstag … 6 = Freitag) << 5 | Stunde
  int day = int(this->settings_[SETTING_DECALC_DAY]) % 7;
  int hour = int(this->settings_[SETTING_DECALC_HOUR]) % 24;
  int maxv = int(std::round(this->settings_[SETTING_MAX_VALVE] * 255.0f / 100.0f));
  int offv = int(std::round(this->settings_[SETTING_VALVE_OFFSET] * 255.0f / 100.0f));
  return {uint8_t((code << 5) | bv), uint8_t((day << 5) | hour), uint8_t(maxv < 0 ? 0 : (maxv > 255 ? 255 : maxv)),
          uint8_t(offv < 0 ? 0 : (offv > 255 ? 255 : offv))};
}

void MaxClimate::send_settings() {
  this->settings_dirty_ = false;
  if (this->is_wall_) {
    ESP_LOGW(TAG, "%06" PRIX32 ": Einstellungen für Wandthermostate sind noch nicht umgesetzt", this->address_);
    return;
  }
  ESP_LOGI(TAG,
           "%06" PRIX32 ": sende Einstellungen – Komfort %.1f, Eco %.1f, Offset %.1f, Fenster %.1f °C/%.0f min, "
           "Boost %.0f min/%.0f %%",
           this->address_, this->settings_[SETTING_COMFORT], this->settings_[SETTING_ECO],
           this->settings_[SETTING_OFFSET], this->settings_[SETTING_WINDOW_TEMP],
           this->settings_[SETTING_WINDOW_DURATION], this->settings_[SETTING_BOOST_DURATION],
           this->settings_[SETTING_BOOST_VALVE]);
  this->parent_->send(this->address_, CONFIG_TEMPERATURES, this->config_temperatures_payload_());
  this->parent_->send(this->address_, CONFIG_VALVE, this->config_valve_payload_());
}

void MaxClimate::loop() {
  if (this->settings_dirty_ && millis() - this->settings_changed_ms_ >= 5000)
    this->send_settings();
  // Fensterkontakt: Änderung schicken (nach dem Start erst nach 20 s, bis der HA-Sensor da ist)
  if (this->vwc_pending_ && this->vwc_linked_ && millis() - this->vwc_boot_ms_ >= 20000)
    this->send_vwc_state_();
  // Erst senden, wenn das Thermostat verknüpft ist – sonst ignoriert es die Telegramme und es kostet nur Sendezeit
  if (this->vwt_address_ == 0 || this->vwt_source_ == nullptr || !this->vwt_linked_)
    return;
  uint32_t now = millis();
  float t = this->vwt_source_->state;
  if (std::isnan(t) || std::isnan(this->target_temperature))
    return;
  bool due = !this->vwt_sent_once_ || now - this->vwt_last_sent_ms_ >= this->vwt_interval_ms_;
  // Bei deutlicher Änderung früher senden, aber höchstens einmal pro Minute
  bool changed = !std::isnan(this->vwt_last_sent_temp_) && std::fabs(t - this->vwt_last_sent_temp_) >= 0.2f &&
                 now - this->vwt_last_sent_ms_ >= 60000;
  if (due || changed)
    this->send_vwt_control_();
}

void MaxClimate::on_setpoint_report(uint8_t mode, float target) {
  // Am Thermostat wurde gedreht oder das Wochenprogramm hat umgeschaltet
  ESP_LOGI(TAG, "%06" PRIX32 ": meldet Soll %.1f °C (Modus %u)", this->address_, target, mode);
  this->mode = mode == 0 ? climate::CLIMATE_MODE_AUTO
                         : (target <= 4.5f ? climate::CLIMATE_MODE_OFF : climate::CLIMATE_MODE_HEAT);
  this->target_temperature = target;
  this->publish_state();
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
  if (this->is_wall_)
    return;  // Wandthermostate werten ihre Telegramme in on_message aus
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
    if (this->vwt_source_ == nullptr || !this->vwt_linked_) {
      if (this->current_temperature != info.measured)
        this->measured_pref_.save(&info.measured);
      this->current_temperature = info.measured;
    }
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
  // Ein verknüpftes Wandthermostat schickt die neue Solltemperatur beim nächsten Mal mit
  // Optimistisch anzeigen, die Bestätigung (Ack) des Thermostats korrigiert bei Bedarf
  this->mode = new_mode;
  if (!std::isnan(new_temp))
    this->target_temperature = new_temp;
  this->preset = climate::CLIMATE_PRESET_NONE;
  this->publish_state();
}

}  // namespace esphome::max_rf

#endif
