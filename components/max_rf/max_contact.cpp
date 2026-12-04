#include "max_contact.h"

#ifdef USE_BINARY_SENSOR
#include "esphome/core/log.h"

#include <cinttypes>

namespace esphome::max_rf {

static const char *const TAG = "max_rf.contact";

void MaxShutterContact::dump_config() {
  LOG_BINARY_SENSOR("", "MAX! Fensterkontakt", this);
  ESP_LOGCONFIG(TAG, "  Adresse: %06" PRIX32, this->address_);
}

}  // namespace esphome::max_rf

#endif
