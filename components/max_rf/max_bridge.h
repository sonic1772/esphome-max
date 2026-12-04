#pragma once

#include "max_rf.h"

#ifdef USE_MAX_RF_BRIDGE
#include "esphome/components/api/custom_api_device.h"

namespace esphome::max_rf {

static const uint8_t MAX_BRIDGE_VIRTUAL = 32;
struct BridgeVirtualTable {
  uint8_t count;
  uint32_t addresses[MAX_BRIDGE_VIRTUAL];
};

// Schnittstelle für die Begleit-Integration in Home Assistant (Weg A).
// Der ESP übernimmt Funk, Timing, Quittungen, Weckruf und Sendezeit; die Gerätelogik liegt in HA.
//
// Aktionen (in HA: esphome.<gerät>_max_…):
//   max_send(dst, type, payload, wake, src, token)  – beliebiges Telegramm senden (Adressen/Nutzdaten hex)
//   max_pair(seconds)                               – Anlernfenster öffnen
//   max_add_virtual(address) / max_remove_virtual(address) – virtuelle Adresse, für die quittiert wird
//   max_forget(address)                             – Gerät aus der Liste der angelernten Geräte entfernen
//   max_list()                                      – Ereignis esphome.max_rf_devices auslösen
// Ereignisse:
//   esphome.max_rf_message {src, dst, type, cnt, flags, group, payload, rssi}
//   esphome.max_rf_tx      {token, src, dst, type, result: acked|failed|sent}
//   esphome.max_rf_paired  {address, device_type, serial}
//   esphome.max_rf_devices {paired: "addr:typ:serial,…", virtual: "addr,…", address}
class MaxApiBridge : public Component, public api::CustomAPIDevice {
 public:
  void set_parent(MaxRF *parent) { this->parent_ = parent; }
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

 protected:
  void on_max_send(std::string dst, int32_t type, std::string payload, bool wake, std::string src, std::string token);
  void on_max_pair(int32_t seconds);
  void on_max_add_virtual(std::string address);
  void on_max_remove_virtual(std::string address);
  void on_max_forget(std::string address);
  void on_max_list();
  void save_virtual_();

  MaxRF *parent_{nullptr};
  BridgeVirtualTable virtual_{};
  ESPPreferenceObject virtual_pref_;
};

}  // namespace esphome::max_rf

#endif
