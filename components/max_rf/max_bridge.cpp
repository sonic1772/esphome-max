#include "max_bridge.h"

#ifdef USE_MAX_RF_BRIDGE
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>

namespace esphome::max_rf {

static const char *const TAG = "max_rf.bridge";

static bool parse_addr(const std::string &s, uint32_t &out) {
  if (s.empty())
    return false;
  char *end = nullptr;
  unsigned long v = strtoul(s.c_str(), &end, 16);
  if (end == s.c_str() || v > 0xFFFFFF)
    return false;
  out = uint32_t(v);
  return true;
}

static bool parse_hex(const std::string &s, std::vector<uint8_t> &out) {
  out.clear();
  int hi = -1;
  for (char c : s) {
    int v;
    if (c >= '0' && c <= '9')
      v = c - '0';
    else if (c >= 'a' && c <= 'f')
      v = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F')
      v = c - 'A' + 10;
    else if (c == ' ' || c == ':' || c == '-')
      continue;
    else
      return false;
    if (hi < 0) {
      hi = v;
    } else {
      out.push_back(uint8_t((hi << 4) | v));
      hi = -1;
    }
  }
  return hi < 0 && out.size() <= 50;
}

static std::string fmt_addr(uint32_t a) {
  char b[8];
  snprintf(b, sizeof(b), "%06" PRIX32, a);
  return b;
}

static std::string fmt_hex(const uint8_t *d, size_t n) {
  static const char HEX[] = "0123456789ABCDEF";
  std::string s;
  s.reserve(n * 2);
  for (size_t i = 0; i < n; i++) {
    s += HEX[d[i] >> 4];
    s += HEX[d[i] & 0x0F];
  }
  return s;
}

void MaxApiBridge::setup() {
  this->virtual_pref_ = global_preferences->make_preference<BridgeVirtualTable>(fnv1_hash("max_rf_bridge_virtual"));
  if (!this->virtual_pref_.load(&this->virtual_) || this->virtual_.count > MAX_BRIDGE_VIRTUAL)
    this->virtual_.count = 0;
  for (uint8_t i = 0; i < this->virtual_.count; i++)
    this->parent_->add_virtual_address(this->virtual_.addresses[i]);

  this->register_service(&MaxApiBridge::on_max_send, "max_send", {"dst", "type", "payload", "wake", "src", "token"});
  this->register_service(&MaxApiBridge::on_max_pair, "max_pair", {"seconds"});
  this->register_service(&MaxApiBridge::on_max_add_virtual, "max_add_virtual", {"address"});
  this->register_service(&MaxApiBridge::on_max_remove_virtual, "max_remove_virtual", {"address"});
  this->register_service(&MaxApiBridge::on_max_forget, "max_forget", {"address"});
  this->register_service(&MaxApiBridge::on_max_list, "max_list");

  // Ereignisse aus der Funkschicht an HA weiterreichen
  this->parent_->add_rx_callback([this](uint32_t src, uint32_t dst, uint8_t type, uint8_t cnt, uint8_t flags,
                                        uint8_t group, const uint8_t *payload, size_t len, float rssi) {
    if (!this->is_connected())
      return;
    char rs[8];
    snprintf(rs, sizeof(rs), "%.0f", rssi);
    this->fire_homeassistant_event("esphome.max_rf_message", {
                                                                 {"src", fmt_addr(src)},
                                                                 {"dst", fmt_addr(dst)},
                                                                 {"type", std::to_string(type)},
                                                                 {"cnt", std::to_string(cnt)},
                                                                 {"flags", std::to_string(flags)},
                                                                 {"group", std::to_string(group)},
                                                                 {"payload", fmt_hex(payload, len)},
                                                                 {"rssi", rs},
                                                             });
  });
  this->parent_->add_paired_callback([this](uint32_t address, uint8_t type, const char *serial) {
    if (!this->is_connected())
      return;
    this->fire_homeassistant_event("esphome.max_rf_paired", {
                                                                {"address", fmt_addr(address)},
                                                                {"device_type", std::to_string(type)},
                                                                {"serial", serial},
                                                            });
  });
}

void MaxApiBridge::dump_config() {
  ESP_LOGCONFIG(TAG, "MAX! Schnittstelle für die Begleit-Integration: %u virtuelle Adressen", this->virtual_.count);
}

void MaxApiBridge::on_max_send(std::string dst, int32_t type, std::string payload, bool wake, std::string src,
                               std::string token) {
  uint32_t d, s = 0;
  std::vector<uint8_t> p;
  if (!parse_addr(dst, d) || type < 0 || type > 255 || !parse_hex(payload, p) || (!src.empty() && !parse_addr(src, s))) {
    ESP_LOGW(TAG, "max_send: ungültige Angaben (dst=%s type=%d payload=%s src=%s)", dst.c_str(), (int) type,
             payload.c_str(), src.c_str());
    this->fire_homeassistant_event("esphome.max_rf_tx", {{"token", token}, {"dst", dst}, {"result", "invalid"}});
    return;
  }
  // Broadcasts (Ziel 000000) werden nicht quittiert
  bool needs_ack = d != 0;
  uint32_t src_used = s == 0 ? this->parent_->get_address() : s;
  bool ok = this->parent_->send(d, uint8_t(type), p, wake, needs_ack, 0x00, 0x00, s,
                                [this, token, d, src_used, type, needs_ack](bool acked) {
                                  if (!this->is_connected())
                                    return;
                                  this->fire_homeassistant_event(
                                      "esphome.max_rf_tx", {
                                                               {"token", token},
                                                               {"src", fmt_addr(src_used)},
                                                               {"dst", fmt_addr(d)},
                                                               {"type", std::to_string(type)},
                                                               {"result", !needs_ack ? "sent" : (acked ? "acked" : "failed")},
                                                           });
                                });
  if (!ok)
    this->fire_homeassistant_event("esphome.max_rf_tx", {{"token", token}, {"dst", dst}, {"result", "rejected"}});
}

void MaxApiBridge::on_max_pair(int32_t seconds) {
  if (seconds < 10)
    seconds = 10;
  if (seconds > 300)
    seconds = 300;
  this->parent_->start_pairing(uint32_t(seconds) * 1000);
}

void MaxApiBridge::save_virtual_() { this->virtual_pref_.save(&this->virtual_); }

void MaxApiBridge::on_max_add_virtual(std::string address) {
  uint32_t a;
  if (!parse_addr(address, a))
    return;
  for (uint8_t i = 0; i < this->virtual_.count; i++) {
    if (this->virtual_.addresses[i] == a)
      return;
  }
  if (this->virtual_.count >= MAX_BRIDGE_VIRTUAL) {
    ESP_LOGW(TAG, "Zu viele virtuelle Adressen");
    return;
  }
  this->virtual_.addresses[this->virtual_.count++] = a;
  this->parent_->add_virtual_address(a);
  this->save_virtual_();
  ESP_LOGI(TAG, "Virtuelle Adresse %06" PRIX32 " hinzugefügt", a);
}

void MaxApiBridge::on_max_remove_virtual(std::string address) {
  uint32_t a;
  if (!parse_addr(address, a))
    return;
  for (uint8_t i = 0; i < this->virtual_.count; i++) {
    if (this->virtual_.addresses[i] != a)
      continue;
    for (uint8_t j = i + 1; j < this->virtual_.count; j++)
      this->virtual_.addresses[j - 1] = this->virtual_.addresses[j];
    this->virtual_.count--;
    this->parent_->remove_virtual_address(a);
    this->save_virtual_();
    ESP_LOGI(TAG, "Virtuelle Adresse %06" PRIX32 " entfernt", a);
    return;
  }
}

void MaxApiBridge::on_max_forget(std::string address) {
  uint32_t a;
  if (parse_addr(address, a) && this->parent_->forget_device(a))
    ESP_LOGI(TAG, "Gerät %06" PRIX32 " aus der Liste entfernt", a);
}

void MaxApiBridge::on_max_list() {
  std::string paired, virt;
  const auto &t = this->parent_->get_paired();
  for (uint8_t i = 0; i < t.count; i++) {
    if (!paired.empty())
      paired += ',';
    paired += fmt_addr(t.devices[i].address) + ':' + std::to_string(t.devices[i].device_type) + ':' +
              t.devices[i].serial;
  }
  for (uint8_t i = 0; i < this->virtual_.count; i++) {
    if (!virt.empty())
      virt += ',';
    virt += fmt_addr(this->virtual_.addresses[i]);
  }
  this->fire_homeassistant_event("esphome.max_rf_devices", {
                                                               {"address", fmt_addr(this->parent_->get_address())},
                                                               {"paired", paired},
                                                               {"virtual", virt},
                                                           });
}

}  // namespace esphome::max_rf

#endif
