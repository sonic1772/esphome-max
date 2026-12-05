#include "max_rf.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"

#include <algorithm>
#include <cstdlib>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace esphome::max_rf {

static const char *const TAG = "max_rf";

// Aufbau eines MAX!-Telegramms (ohne Längenbyte):
//   [0] Nachrichtenzähler  [1] Flags  [2] Typ  [3..5] Absender  [6..8] Empfänger  [9] Gruppe  [10..] Nutzdaten
static const size_t HEADER_LEN = 10;
static const size_t MAX_DEVICES = 32;
static const size_t TX_QUEUE_MAX = 16;

// 1 % Sendezeit im 868-MHz-Band = 36 s pro Stunde
static const uint32_t AIRTIME_LIMIT_MS = 36000;
static const uint32_t LONG_PREAMBLE_MS = 1000;
static const uint32_t ACK_TIMEOUT_MS = 1000;
static const uint8_t TX_RETRIES = 2;
// Pause, bevor wir auf ein Telegramm antworten (Ack/PairPong) – das Gerät muss erst auf Empfang umschalten
static const uint32_t REPLY_DELAY_MS = 15;

// --- CC1101 ---
static const uint8_t CC_IOCFG2 = 0x00;
static const uint8_t CC_IOCFG0 = 0x02;
static const uint8_t CC_PATABLE = 0x3E;
static const uint8_t CC_FIFO = 0x3F;
static const uint8_t CC_PARTNUM = 0x30;
static const uint8_t CC_VERSION = 0x31;
static const uint8_t CC_MARCSTATE = 0x35;
static const uint8_t CC_RXBYTES = 0x3B;
static const uint8_t CC_PKTSTATUS = 0x38;  // Bit 0 = Zustand von GDO0, Bit 2 = GDO2 (chipintern)

static const uint8_t CC_SRES = 0x30;
static const uint8_t CC_SCAL = 0x33;
static const uint8_t CC_SRX = 0x34;
static const uint8_t CC_STX = 0x35;
static const uint8_t CC_SIDLE = 0x36;
static const uint8_t CC_SFRX = 0x3A;
static const uint8_t CC_SFTX = 0x3B;

static const uint8_t MARC_IDLE = 0x01;
static const uint8_t MARC_RX = 0x0D;
static const uint8_t MARC_RXFIFO_OVERFLOW = 0x11;
static const uint8_t MARC_TX = 0x13;
static const uint8_t MARC_TX_END = 0x14;
static const uint8_t MARC_RXTX_SWITCH = 0x15;
static const uint8_t MARC_TXFIFO_UNDERFLOW = 0x16;

// Registerwerte aus culfw (rf_moritz.c), 868,3 MHz, 2-FSK, 10 kBaud, Sync 0xC626.
// Abweichung: GDO0 = 0x07 (Paket mit gültiger CRC empfangen), GDO2 ungenutzt.
static const uint8_t MORITZ_CFG[][2] = {
    {0x00, 0x07},  // IOCFG2   GDO2 wie GDO0 – egal, welcher der beiden Pins am ESP hängt
    {0x02, 0x07},  // IOCFG0   GDO0: Paket mit CRC OK im FIFO
    {0x04, 0xC6},  // SYNC1
    {0x05, 0x26},  // SYNC0
    {0x0B, 0x06},  // FSCTRL1
    {0x10, 0xC8},  // MDMCFG4  101 kHz Bandbreite
    {0x11, 0x93},  // MDMCFG3  9992 Baud
    {0x12, 0x03},  // MDMCFG2  2-FSK, 30/32 Sync-Bits
    {0x13, 0x22},  // MDMCFG1  4 Bytes Präambel
    {0x15, 0x34},  // DEVIATN  19 kHz
    {0x17, 0x3F},  // MCSM1    nach RX/TX zurück in RX
    {0x18, 0x28},  // MCSM0
    {0x19, 0x16},  // FOCCFG
    {0x1B, 0x43},  // AGCCTRL2
    {0x21, 0x56},  // FREND1
    {0x23, 0xE9},  // FSCAL3   wie culfw/SmartRF für 868 MHz
    {0x24, 0x2A},  // FSCAL2   hoher VCO-Kern (für 868 MHz; Vorgabe 0x0A = niedriger Kern)
    {0x25, 0x00},  // FSCAL1
    {0x26, 0x11},  // FSCAL0
    {0x0D, 0x21},  // FREQ2    868,3 MHz
    {0x0E, 0x65},  // FREQ1
    {0x0F, 0x6A},  // FREQ0
    {0x07, 0x0C},  // PKTCTRL1 CRC-Autoflush, Statusbytes anhängen
    {0x08, 0x45},  // PKTCTRL0 Whitening, CRC, variable Länge
    {0x16, 0x07},  // MCSM2
    {0x20, 0xF8},  // WORCTRL
    {0x22, 0x10},  // FREND0
    {0x29, 0x59},  // FSTEST
    {0x2C, 0x81},  // TEST2
    {0x2D, 0x35},  // TEST1
};
static const uint8_t PA_TABLE_VALUE = 0xC3;  // wie culfw, etwa +10 dBm

static void to_hex(const uint8_t *data, size_t len, char *out, size_t out_size) {
  static const char HEX[] = "0123456789ABCDEF";
  size_t pos = 0;
  for (size_t i = 0; i < len && pos + 3 < out_size; i++) {
    out[pos++] = HEX[data[i] >> 4];
    out[pos++] = HEX[data[i] & 0x0F];
    if (i + 1 < len)
      out[pos++] = ' ';
  }
  out[pos] = '\0';
}

static uint32_t addr24(const uint8_t *p) { return (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | p[2]; }

static const char *mode_name(uint8_t mode) {
  switch (mode & 0x03) {
    case 0:
      return "auto";
    case 1:
      return "manuell";
    case 2:
      return "temporär";
    default:
      return "boost";
  }
}

const char *MaxRF::type_name(uint8_t type) {
  switch (type) {
    case PAIR_PING:
      return "PairPing";
    case PAIR_PONG:
      return "PairPong";
    case ACK:
      return "Ack";
    case TIME_INFORMATION:
      return "TimeInformation";
    case CONFIG_WEEK_PROFILE:
      return "ConfigWeekProfile";
    case CONFIG_TEMPERATURES:
      return "ConfigTemperatures";
    case CONFIG_VALVE:
      return "ConfigValve";
    case ADD_LINK_PARTNER:
      return "AddLinkPartner";
    case REMOVE_LINK_PARTNER:
      return "RemoveLinkPartner";
    case SET_GROUP_ID:
      return "SetGroupId";
    case REMOVE_GROUP_ID:
      return "RemoveGroupId";
    case SHUTTER_CONTACT_STATE:
      return "ShutterContactState";
    case SET_TEMPERATURE:
      return "SetTemperature";
    case WALL_THERMOSTAT_CONTROL:
      return "WallThermostatControl";
    case SET_COMFORT_TEMPERATURE:
      return "SetComfortTemperature";
    case SET_ECO_TEMPERATURE:
      return "SetEcoTemperature";
    case PUSH_BUTTON_STATE:
      return "PushButtonState";
    case THERMOSTAT_STATE:
      return "ThermostatState";
    case WALL_THERMOSTAT_STATE:
      return "WallThermostatState";
    case SET_DISPLAY_ACTUAL_TEMPERATURE:
      return "SetDisplayActualTemp";
    case RESET:
      return "Reset";
    case WAKE_UP:
      return "WakeUp";
    default:
      return "Unbekannt";
  }
}

const char *MaxRF::device_type_name(uint8_t type) {
  switch (type) {
    case 0:
      return "Cube";
    case 1:
      return "Heizkörperthermostat";
    case 2:
      return "Heizkörperthermostat+";
    case 3:
      return "Wandthermostat";
    case 4:
      return "Fensterkontakt";
    case 5:
      return "Eco-Taster";
    default:
      return "?";
  }
}


// ================================================================== Funkchip

uint8_t MaxRF::strobe_(uint8_t cmd) {
  this->enable();
  uint8_t status = this->transfer_byte(cmd);
  this->disable();
  return status;
}

void MaxRF::write_reg_(uint8_t reg, uint8_t value) {
  this->enable();
  this->transfer_byte(reg);
  this->transfer_byte(value);
  this->disable();
}

void MaxRF::write_burst_(uint8_t reg, const uint8_t *data, size_t len) {
  this->enable();
  this->transfer_byte(reg | 0x40);
  for (size_t i = 0; i < len; i++)
    this->transfer_byte(data[i]);
  this->disable();
}

uint8_t MaxRF::read_reg_(uint8_t reg) {
  this->enable();
  this->transfer_byte(reg | 0x80);
  uint8_t v = this->transfer_byte(0);
  this->disable();
  return v;
}

// Funkaktivität beobachten: alle 20 ms den Empfangspegel lesen. Liegt die Spitze einer Sekunde deutlich
// über dem Rauschen, kommt am Chip etwas an – auch wenn kein Telegramm erkannt wird (Diagnose).
void MaxRF::sample_rssi_(uint32_t now) {
  if (now - this->rssi_sample_ms_ < 20)
    return;
  this->rssi_sample_ms_ = now;
  float r = this->read_rssi_();
  if (r > this->rssi_peak_) {
    this->rssi_peak_ = r;
    // Geschätzte Frequenzabweichung des empfangenen Signals (FREQEST, 26 MHz / 2^14 ≈ 1,587 kHz je Schritt)
    this->freqest_peak_ = int8_t(this->read_status_(0x32));
  }
  if (r < this->rssi_floor_)
    this->rssi_floor_ = r;
  if (now - this->rssi_window_ms_ >= 1000) {
    // Nur zur Fehlersuche: sobald Telegramme ankommen, auf VERBOSE (sonst flutet es das Log)
    if (this->rssi_peak_ > -85.0f) {
      if (!this->rx_seen_) {
        ESP_LOGD(TAG, "Funkaktivität: Spitze %.0f dBm, Frequenzabweichung %+.1f kHz", this->rssi_peak_,
                 this->freqest_peak_ * 1.587f);
      } else {
        ESP_LOGV(TAG, "Funkaktivität: Spitze %.0f dBm, Frequenzabweichung %+.1f kHz", this->rssi_peak_,
                 this->freqest_peak_ * 1.587f);
      }
    }
    if (this->rssi_peak_ > this->rssi_peak_summary_)
      this->rssi_peak_summary_ = this->rssi_peak_;
    if (this->rssi_peak_ > -85.0f)
      this->auto_tune_(this->freqest_peak_);
    this->rssi_peak_ = -200.0f;
    this->rssi_window_ms_ = now;
  }
}

// Automatische Frequenzkorrektur: Solange noch kein gültiges Telegramm empfangen wurde, die geschätzte
// Abweichung kräftiger Signale sammeln. Sind 3 Messungen einig und liegt die Abweichung über ~6 kHz,
// wird sie auf FSCTRL0 aufaddiert (wie in TI DN015 beschrieben) und gespeichert. Das wiederholt sich,
// bis Telegramme durchkommen – auch wenn die erste Messung am Rand des Messbereichs liegt.
void MaxRF::auto_tune_(int8_t freqest) {
  if (this->rx_seen_)
    return;
  this->tune_samples_[this->tune_count_ % 3] = freqest;
  this->tune_count_++;
  if (this->tune_count_ < 3)
    return;
  int8_t a = this->tune_samples_[0], b = this->tune_samples_[1], c = this->tune_samples_[2];
  int8_t lo = std::min(a, std::min(b, c)), hi = std::max(a, std::max(b, c));
  if (hi - lo > 2)
    return;  // uneinig – vermutlich verschiedene Sender
  int8_t med = std::max(lo, std::min(int8_t(a + b + c - lo - hi), hi));
  if (med > -4 && med < 4)
    return;
  // Sicherheitsnetz: wird die Abweichung nach einer Korrektur nicht kleiner, war die Richtung falsch –
  // dann die letzte Korrektur zurücknehmen und künftig andersherum korrigieren.
  // (Messwerte um ±15 liegen am Rand des Messbereichs und sagen nur die Richtung, nicht die Größe.)
  if (this->tune_last_ != 0 && std::abs(int(med)) > std::abs(int(this->tune_last_)) &&
      (med > 0) == (this->tune_last_ > 0)) {
    this->tune_sign_ = -this->tune_sign_;
    this->freq_offset_ = int8_t(int(this->freq_offset_) - this->tune_step_);
    ESP_LOGW(TAG, "Frequenzkorrektur: Abweichung wurde größer – Richtung umgekehrt");
  } else if (std::abs(int(this->freq_offset_)) > 60) {
    // Mehr als ~95 kHz ist für einen Quarz unrealistisch: von vorn, andersherum
    this->tune_sign_ = -this->tune_sign_;
    this->freq_offset_ = 0;
    ESP_LOGW(TAG, "Frequenzkorrektur: keine Telegramme trotz großer Korrektur – neuer Versuch in der Gegenrichtung");
  }
  int step = this->tune_sign_ * med;
  int nv = std::max(-120, std::min(120, int(this->freq_offset_) + step));
  this->tune_step_ = nv - this->freq_offset_;
  this->tune_last_ = med;
  if (nv == this->freq_offset_)
    return;
  this->freq_offset_ = int8_t(nv);
  this->tune_count_ = 0;
  this->foff_pref_.save(&this->freq_offset_);
  this->strobe_(CC_SIDLE);
  this->write_reg_(0x0C, uint8_t(this->freq_offset_));
  this->strobe_(CC_SCAL);
  uint32_t start = millis();
  while (this->read_status_(CC_MARCSTATE) != MARC_IDLE && millis() - start < 10) {
  }
  this->enter_rx_();
  ESP_LOGW(TAG, "Frequenzkorrektur angepasst: %+.1f kHz (FSCTRL0=%d) – gemessene Abweichung war %+.1f kHz",
           this->freq_offset_ * 1.587f, this->freq_offset_, med * 1.587f);
}

float MaxRF::read_rssi_() {
  uint8_t raw = this->read_status_(0x34);  // RSSI
  return raw >= 128 ? (int(raw) - 256) / 2.0f - 74.0f : raw / 2.0f - 74.0f;
}

uint8_t MaxRF::read_status_(uint8_t reg) {
  // Statusregister brauchen das Burst-Bit. Laut Errata zweimal gleich lesen.
  uint8_t a, b;
  do {
    this->enable();
    this->transfer_byte(reg | 0xC0);
    a = this->transfer_byte(0);
    this->disable();
    this->enable();
    this->transfer_byte(reg | 0xC0);
    b = this->transfer_byte(0);
    this->disable();
  } while (a != b);
  return a;
}

void MaxRF::read_burst_(uint8_t reg, uint8_t *data, size_t len) {
  this->enable();
  this->transfer_byte(reg | 0xC0);
  for (size_t i = 0; i < len; i++)
    data[i] = this->transfer_byte(0);
  this->disable();
}

bool MaxRF::reset_radio_() {
  // Hinweis: disable() darf nie ohne vorheriges enable() aufgerufen werden – unter ESP-IDF
  // gibt der SPI-Treiber sonst einen Bus frei, den er nie belegt hat, und bricht ab (Abort).
  this->enable();
  delayMicroseconds(10);
  this->disable();
  delayMicroseconds(50);
  this->strobe_(CC_SRES);
  delay(5);
  uint8_t partnum = this->read_status_(CC_PARTNUM);
  this->chip_version_ = this->read_status_(CC_VERSION);
  ESP_LOGCONFIG(TAG, "CC1101: Teilenummer 0x%02X, Version 0x%02X", partnum, this->chip_version_);
  return this->chip_version_ == 0x14 || this->chip_version_ == 0x04 || this->chip_version_ == 0x07;
}

void MaxRF::configure_radio_() {
  for (const auto &rv : MORITZ_CFG)
    this->write_reg_(rv[0], rv[1]);
  // Zurücklesen: Kommen Schreibzugriffe wegen schlechter Verbindung nicht richtig an, liegt die
  // Frequenz daneben und es wird nichts empfangen – das soll im Log sichtbar sein.
  this->cfg_mismatch_ = 0;
  for (const auto &rv : MORITZ_CFG) {
    uint8_t got = this->read_reg_(rv[0]);
    if (got != rv[1]) {
      this->write_reg_(rv[0], rv[1]);
      got = this->read_reg_(rv[0]);
      if (got != rv[1]) {
        if (this->cfg_mismatch_ < 5)
          ESP_LOGW(TAG, "Register 0x%02X: geschrieben 0x%02X, gelesen 0x%02X", rv[0], rv[1], got);
        this->cfg_mismatch_++;
      }
    }
  }
  this->write_reg_(0x0C, uint8_t(this->freq_offset_));  // FSCTRL0: Frequenzkorrektur (Quarzabweichung)
  if (this->cfg_mismatch_)
    ESP_LOGE(TAG, "%u Register des CC1101 lassen sich nicht richtig setzen – SPI-Verbindung (MOSI/SCK/CSN) prüfen",
             this->cfg_mismatch_);
  this->write_reg_(CC_PATABLE, PA_TABLE_VALUE);
  // Frequenzsynthesizer einmal kalibrieren. MCSM0 = 0x28 kalibriert danach nur noch beim Wechsel
  // RX/TX -> IDLE; ohne diesen ersten Durchlauf liegt die Frequenz daneben und es kommt nichts an.
  this->strobe_(CC_SIDLE);
  this->strobe_(CC_SCAL);
  uint32_t start = millis();
  while (this->read_status_(CC_MARCSTATE) != MARC_IDLE && millis() - start < 10) {
  }
  // FSCAL1 = 0x3F nach der Kalibrierung heißt: Frequenzsynthesizer rastet nicht ein (TI-Errata)
  this->fscal1_ = this->read_reg_(0x25);
  if (this->fscal1_ == 0x3F)
    ESP_LOGE(TAG, "Frequenzsynthesizer rastet auf 868,3 MHz nicht ein (FSCAL1=0x3F) – Funkchip/Modul ungeeignet");
}

void MaxRF::enter_rx_() {
  this->strobe_(CC_SIDLE);
  uint32_t start = millis();
  while (this->read_status_(CC_MARCSTATE) != MARC_IDLE && millis() - start < 5) {
  }
  this->strobe_(CC_SFRX);
  this->strobe_(CC_SRX);
}

void MaxRF::check_rx_() {
  // Normalfall: nur den GDO0-Pin ansehen. Den Chip-Zustand nur alle 100 ms prüfen.
  // Kommt das Signal nicht am ESP an (Leitung fehlt/falscher Pin), wird es per SPI aus PKTSTATUS gelesen.
  bool pkt = this->gdo0_pin_->digital_read();
  if (!pkt && this->gdo_via_spi_)
    pkt = this->read_status_(CC_PKTSTATUS) & 0x05;
  uint32_t now = millis();
  if (!pkt && now - this->rx_check_ms_ < 100)
    return;
  this->rx_check_ms_ = now;
  if (!pkt && !this->gdo_via_spi_ && (this->read_status_(CC_PKTSTATUS) & 0x05) && !this->gdo0_pin_->digital_read()) {
    // Chip meldet „Paket da“, am Pin kommt aber nichts an
    this->gdo_via_spi_ = true;
    ESP_LOGW(TAG, "GDO0 meldet sich nicht am GPIO – Verkabelung GDO0/GDO2 prüfen. Empfang läuft vorerst über SPI-Abfrage.");
    pkt = true;
  }
  uint8_t marc = this->read_status_(CC_MARCSTATE);
  if (marc == MARC_RXFIFO_OVERFLOW) {
    this->rx_errors_++;
    this->enter_rx_();
    return;
  }
  if (marc != MARC_RX && marc != MARC_IDLE) {
    // Kalibrierung o. ä. läuft gerade
    return;
  }
  if (marc == MARC_IDLE) {
    this->strobe_(CC_SRX);
    return;
  }
  if (!pkt)
    return;

  uint8_t rxbytes = this->read_status_(CC_RXBYTES);
  if (rxbytes & 0x80) {
    this->rx_errors_++;
    this->enter_rx_();
    return;
  }
  uint8_t avail = rxbytes & 0x7F;
  if (avail < 3)
    return;
  uint8_t len = this->read_reg_(CC_FIFO);
  if (len < HEADER_LEN || len > 60 || len + 2 > avail - 1) {
    // ungültig oder unvollständig – verwerfen
    this->packets_short_++;
    this->enter_rx_();
    return;
  }
  uint8_t buf[64];
  this->read_burst_(CC_FIFO, buf, len + 2);
  uint8_t rssi_raw = buf[len];
  float rssi = rssi_raw >= 128 ? (int(rssi_raw) - 256) / 2.0f - 74.0f : rssi_raw / 2.0f - 74.0f;
  bool crc_ok = buf[len + 1] & 0x80;
  if (!crc_ok) {
    this->rx_errors_++;
    return;
  }
  this->rx_seen_ = true;
  this->handle_packet_(buf, len, rssi);
}

bool MaxRF::transmit_short_(const uint8_t *frame, size_t len) {
  this->strobe_(CC_SIDLE);
  uint32_t start = millis();
  while (this->read_status_(CC_MARCSTATE) != MARC_IDLE && millis() - start < 5) {
  }
  this->strobe_(CC_SFTX);
  this->write_burst_(CC_FIFO, frame, len);
  this->strobe_(CC_STX);
  // Erst warten, bis der Chip wirklich sendet, dann bis er fertig ist (danach geht er von selbst in RX)
  start = millis();
  bool started = false;
  bool ok = false;
  while (millis() - start < 200) {
    uint8_t m = this->read_status_(CC_MARCSTATE);
    if (m == MARC_TXFIFO_UNDERFLOW)
      break;
    if (m == MARC_TX || m == MARC_TX_END || m == MARC_RXTX_SWITCH) {
      started = true;
    } else if (started && (m == MARC_RX || m == MARC_IDLE)) {
      ok = true;
      break;
    } else if (!started && millis() - start > 10) {
      break;  // TX nicht erreicht
    }
    delayMicroseconds(100);
  }
  if (!ok)
    ESP_LOGW(TAG, "Kurzes Telegramm nicht gesendet (TX %s)", started ? "abgebrochen" : "nicht erreicht");
  this->enter_rx_();
  this->account_airtime_(airtime_ms_(len, false));
  return ok;
}

// ================================================================== Sendezeit

uint32_t MaxRF::airtime_ms_(size_t frame_len, bool long_preamble) {
  // 4 Bytes Präambel + 4 Bytes Sync + Rahmen (mit Längenbyte) + 2 Bytes CRC, 10 kBit/s = 0,8 ms pro Byte
  uint32_t bytes = 4 + 4 + frame_len + 2;
  uint32_t ms = (bytes * 8 + 9) / 10;
  if (long_preamble)
    ms += LONG_PREAMBLE_MS;
  return ms;
}

void MaxRF::roll_airtime_buckets_() {
  uint32_t minute = millis() / 60000;
  if (minute == this->airtime_minute_)
    return;
  uint32_t steps = minute - this->airtime_minute_;
  if (steps > 60)
    steps = 60;
  for (uint32_t i = 1; i <= steps; i++)
    this->airtime_buckets_[(this->airtime_minute_ + i) % 60] = 0;
  this->airtime_minute_ = minute;
}

void MaxRF::account_airtime_(uint32_t ms) {
  this->roll_airtime_buckets_();
  this->airtime_buckets_[this->airtime_minute_ % 60] += ms;
}

uint32_t MaxRF::airtime_used_ms_() {
  this->roll_airtime_buckets_();
  uint32_t sum = 0;
  for (uint32_t b : this->airtime_buckets_)
    sum += b;
  return sum;
}

void MaxRF::set_brake_enabled(bool enabled) {
  if (enabled == this->brake_enabled_)
    return;
  this->brake_enabled_ = enabled;
  if (enabled) {
    ESP_LOGI(TAG, "Sendezeitbremse eingeschaltet (max. 36 s pro Stunde)");
  } else {
    ESP_LOGW(TAG, "Sendezeitbremse AUS – die 1-%%-Grenze wird nicht mehr eingehalten. Nur kurz zum Testen!");
  }
  this->brake_warn_ms_ = millis();
}

// ================================================================== Senden

bool MaxRF::is_own_address_(uint32_t a) const {
  if (a == this->address_)
    return true;
  for (uint32_t v : this->virtual_addresses_) {
    if (v == a)
      return true;
  }
  return false;
}

bool MaxRF::send(uint32_t dst, uint8_t type, const std::vector<uint8_t> &payload, bool long_preamble, bool needs_ack,
                 uint8_t flags, uint8_t group, uint32_t src, std::function<void(bool)> on_done) {
  if (!this->radio_ok_) {
    ESP_LOGW(TAG, "Funkchip nicht bereit – %s an %06" PRIX32 " verworfen", type_name(type), dst);
    return false;
  }
  if (this->tx_queue_.size() >= TX_QUEUE_MAX) {
    ESP_LOGW(TAG, "Sendewarteschlange voll – %s an %06" PRIX32 " verworfen", type_name(type), dst);
    return false;
  }
  TxMessage m;
  m.src = src == 0 ? this->address_ : src;
  m.dst = dst;
  m.type = type;
  m.flags = flags;
  m.group = group;
  m.payload = payload;
  m.long_preamble = long_preamble;
  m.needs_ack = needs_ack;
  m.retries_left = needs_ack ? TX_RETRIES : 0;
  m.msg_cnt = this->msg_cnt_++;
  m.on_done = std::move(on_done);
  this->tx_queue_.push_back(std::move(m));
  return true;
}

size_t MaxRF::build_frame_(const TxMessage &m, uint8_t *out) {
  size_t n = 0;
  out[n++] = HEADER_LEN + m.payload.size();
  out[n++] = m.msg_cnt;
  out[n++] = m.flags;
  out[n++] = m.type;
  out[n++] = (m.src >> 16) & 0xFF;
  out[n++] = (m.src >> 8) & 0xFF;
  out[n++] = m.src & 0xFF;
  out[n++] = (m.dst >> 16) & 0xFF;
  out[n++] = (m.dst >> 8) & 0xFF;
  out[n++] = m.dst & 0xFF;
  out[n++] = m.group;
  for (uint8_t b : m.payload)
    out[n++] = b;
  return n;
}

void MaxRF::send_ack_(uint32_t dst, uint8_t msg_cnt, uint32_t src) {
  uint8_t f[12] = {11,
                   msg_cnt,
                   0x02,
                   ACK,
                   uint8_t(src >> 16),
                   uint8_t(src >> 8),
                   uint8_t(src),
                   uint8_t(dst >> 16),
                   uint8_t(dst >> 8),
                   uint8_t(dst),
                   0x00,
                   0x01};
  delay(REPLY_DELAY_MS);
  this->transmit_short_(f, sizeof(f));
  ESP_LOGD(TAG, "Ack %06" PRIX32 " -> %06" PRIX32 " gesendet", src, dst);
}

void MaxRF::send_pair_pong_(uint32_t dst, uint8_t msg_cnt) {
  uint8_t f[12] = {11,
                   msg_cnt,
                   0x00,
                   PAIR_PONG,
                   uint8_t(this->address_ >> 16),
                   uint8_t(this->address_ >> 8),
                   uint8_t(this->address_),
                   uint8_t(dst >> 16),
                   uint8_t(dst >> 8),
                   uint8_t(dst),
                   0x00,
                   0x00};
  delay(REPLY_DELAY_MS);
  this->transmit_short_(f, sizeof(f));
}

std::vector<uint8_t> MaxRF::time_information_payload_() {
  // Kodierung wie FHEM CUL_MAX: Jahr-2000, Tag, Stunde, Minute|Monat(Bit 2-3), Sekunde|Monat(Bit 0-1)
  time_t now = ::time(nullptr);
  struct tm t;
  localtime_r(&now, &t);
  if (t.tm_year + 1900 < 2024)
    return {};
  uint8_t mon = t.tm_mon + 1;
  return {uint8_t(t.tm_year - 100), uint8_t(t.tm_mday), uint8_t(t.tm_hour), uint8_t(t.tm_min | ((mon & 0x0C) << 4)),
          uint8_t(t.tm_sec | ((mon & 0x03) << 6))};
}

void MaxRF::finish_tx_(bool success) {
  if (!this->tx_queue_.empty()) {
    const TxMessage &m = this->tx_queue_.front();
    if (success) {
      ESP_LOGI(TAG, "%s an %06" PRIX32 " bestätigt", type_name(m.type), m.dst);
    } else {
      ESP_LOGW(TAG, "%s an %06" PRIX32 " ohne Bestätigung – aufgegeben", type_name(m.type), m.dst);
#ifdef USE_TEXT_SENSOR
      this->queue_line_("TX %06" PRIX32 ">%06" PRIX32 " %s FEHLGESCHLAGEN (kein Ack)", m.src, m.dst,
                        type_name(m.type));
#endif
      for (auto *l : this->device_listeners_) {
        if (l->get_max_address() == m.dst)
          l->on_send_failed();
      }
    }
    auto cb = std::move(this->tx_queue_.front().on_done);
    this->tx_queue_.pop_front();
    if (cb)
      cb(success);
  }
  this->tx_state_ = TxState::PAUSE;
  this->tx_state_since_ = millis();
}

void MaxRF::process_tx_() {
  uint32_t now = millis();
  switch (this->tx_state_) {
    case TxState::PAUSE:
      if (now - this->tx_state_since_ >= 50)
        this->tx_state_ = TxState::IDLE;
      return;

    case TxState::IDLE: {
      if (this->tx_queue_.empty())
        return;
      if (int32_t(now - this->tx_hold_until_) < 0)
        return;
      TxMessage &m = this->tx_queue_.front();
      uint8_t frame[64];
      size_t len = this->build_frame_(m, frame);
      uint32_t needed = airtime_ms_(len, m.long_preamble);
      if (this->brake_enabled_ && this->airtime_used_ms_() + needed > AIRTIME_LIMIT_MS) {
        if (now - this->brake_blocked_log_ms_ > 30000) {
          this->brake_blocked_log_ms_ = now;
          ESP_LOGW(TAG, "Sendezeitbremse: %.1f s in der letzten Stunde verbraucht, %s an %06" PRIX32 " wartet",
                   this->airtime_used_ms_() / 1000.0f, type_name(m.type), m.dst);
        }
        return;
      }
      char hex[3 * 64 + 1];
      to_hex(m.payload.data(), m.payload.size(), hex, sizeof(hex));
      ESP_LOGI(TAG, "Sende %s an %06" PRIX32 " (cnt=%02X, %s, %u ms Sendezeit) %s", type_name(m.type), m.dst,
               m.msg_cnt, m.long_preamble ? "mit Weckruf" : "direkt", (unsigned) needed, hex);
#ifdef USE_TEXT_SENSOR
      this->queue_line_("TX %06" PRIX32 ">%06" PRIX32 " %s%s | %s", m.src, m.dst, type_name(m.type),
                        m.long_preamble ? " (Weckruf)" : "", hex);
#endif
      if (!m.long_preamble) {
        this->transmit_short_(frame, len);
        if (m.needs_ack) {
          this->tx_state_ = TxState::WAIT_ACK;
          this->tx_state_since_ = millis();
          this->tx_acked_ = false;
        } else {
          this->finish_tx_(true);
        }
        return;
      }
      // Lange Präambel: TX ohne Daten im FIFO -> der CC1101 sendet so lange Präambel, bis Daten kommen
      this->strobe_(CC_SIDLE);
      uint32_t start = millis();
      while (this->read_status_(CC_MARCSTATE) != MARC_IDLE && millis() - start < 5) {
      }
      this->strobe_(CC_SFTX);
      this->strobe_(CC_STX);
      start = millis();
      uint8_t marc;
      while ((marc = this->read_status_(CC_MARCSTATE)) != MARC_TX && millis() - start < 10) {
      }
      if (marc != MARC_TX) {
        ESP_LOGW(TAG, "Funkchip geht nicht in TX (Status 0x%02X)", marc);
        this->enter_rx_();
        this->tx_state_ = TxState::PAUSE;
        this->tx_state_since_ = millis();
        return;
      }
      this->tx_frame_airtime_ = needed;
      this->tx_state_ = TxState::PREAMBLE;
      this->tx_state_since_ = now;
      return;
    }

    case TxState::PREAMBLE: {
      if (now - this->tx_state_since_ < LONG_PREAMBLE_MS)
        return;
      TxMessage &m = this->tx_queue_.front();
      uint8_t frame[64];
      size_t len = this->build_frame_(m, frame);
      this->write_burst_(CC_FIFO, frame, len);
      this->tx_state_ = TxState::SENDING;
      this->tx_state_since_ = now;
      return;
    }

    case TxState::SENDING: {
      uint8_t marc = this->read_status_(CC_MARCSTATE);
      bool done = marc == MARC_RX || marc == MARC_IDLE;
      bool failed = marc == MARC_TXFIFO_UNDERFLOW || (now - this->tx_state_since_ > 300);
      if (!done && !failed)
        return;
      this->enter_rx_();
      this->account_airtime_(this->tx_frame_airtime_);
      if (failed) {
        ESP_LOGW(TAG, "Senden fehlgeschlagen (Status 0x%02X)", marc);
      }
      TxMessage &m = this->tx_queue_.front();
      if (m.needs_ack && !failed) {
        this->tx_state_ = TxState::WAIT_ACK;
        this->tx_state_since_ = millis();
        this->tx_acked_ = false;
      } else if (failed && m.retries_left > 0) {
        m.retries_left--;
        this->tx_state_ = TxState::PAUSE;
        this->tx_state_since_ = millis();
      } else {
        this->finish_tx_(!failed);
      }
      return;
    }

    case TxState::WAIT_ACK: {
      if (this->tx_acked_) {
        this->finish_tx_(true);
        return;
      }
      if (now - this->tx_state_since_ < ACK_TIMEOUT_MS)
        return;
      TxMessage &m = this->tx_queue_.front();
      if (m.retries_left > 0) {
        m.retries_left--;
        m.long_preamble = true;  // beim nächsten Versuch auf jeden Fall wecken
        ESP_LOGW(TAG, "Keine Bestätigung von %06" PRIX32 " – neuer Versuch (%u übrig)", m.dst, m.retries_left);
        this->tx_state_ = TxState::PAUSE;
        this->tx_state_since_ = now;
      } else {
        this->finish_tx_(false);
      }
      return;
    }
  }
}

void MaxRF::start_pairing(uint32_t duration_ms) {
  this->pairing_active_ = true;
  this->pairing_until_ = millis() + duration_ms;
  ESP_LOGI(TAG, "Anlernmodus für %" PRIu32 " s aktiv – jetzt am Thermostat Boost ca. 3 s gedrückt halten",
           duration_ms / 1000);
#ifdef USE_TEXT_SENSOR
  this->queue_line_("Anlernmodus aktiv (%" PRIu32 " s), Zentrale %06" PRIX32, duration_ms / 1000, this->address_);
#endif
}

bool MaxRF::parse_thermostat_info(const uint8_t *p, size_t len, ThermostatInfo &out) {
  if (len < 3)
    return false;
  out.mode = p[0] & 0x03;
  out.locked = p[0] & 0x20;
  out.battery_low = p[0] & 0x80;
  out.valve = p[1];
  out.target = (p[2] & 0x7F) / 2.0f;
  out.measured = NAN;
  if (out.mode != 2 && len >= 5) {
    uint16_t raw = ((p[3] & 0x01) << 8) | p[4];
    if (raw != 0)
      out.measured = raw / 10.0f;
  }
  return true;
}


void MaxRF::remember_paired_(uint32_t address, uint8_t type, const char *serial) {
  PairedDevice *slot = nullptr;
  for (uint8_t i = 0; i < this->paired_.count; i++) {
    if (this->paired_.devices[i].address == address)
      slot = &this->paired_.devices[i];
  }
  if (slot == nullptr) {
    if (this->paired_.count >= MAX_PAIRED) {
      ESP_LOGW(TAG, "Liste der angelernten Geräte ist voll (%u)", MAX_PAIRED);
      return;
    }
    slot = &this->paired_.devices[this->paired_.count++];
  }
  slot->address = address;
  slot->device_type = type;
  strncpy(slot->serial, serial, 10);
  slot->serial[10] = '\0';
  this->paired_pref_.save(&this->paired_);
}

void MaxRF::note_configured_device(uint32_t address, uint8_t type) {
  for (uint8_t i = 0; i < this->paired_.count; i++) {
    if (this->paired_.devices[i].address == address)
      return;
  }
  this->remember_paired_(address, type, "");
}

bool MaxRF::forget_device(uint32_t address) {
  for (uint8_t i = 0; i < this->paired_.count; i++) {
    if (this->paired_.devices[i].address != address)
      continue;
    for (uint8_t j = i + 1; j < this->paired_.count; j++)
      this->paired_.devices[j - 1] = this->paired_.devices[j];
    this->paired_.count--;
    this->paired_pref_.save(&this->paired_);
    return true;
  }
  return false;
}

void MaxRF::setup() {
  this->paired_pref_ = global_preferences->make_preference<PairedTable>(fnv1_hash("max_rf_paired"));
  this->foff_pref_ = global_preferences->make_preference<int8_t>(fnv1_hash("max_rf_freq_offset"));
  if (!this->foff_pref_.load(&this->freq_offset_))
    this->freq_offset_ = 0;
  if (!this->paired_pref_.load(&this->paired_) || this->paired_.count > MAX_PAIRED)
    this->paired_.count = 0;
  this->last_summary_ms_ = millis();
  this->airtime_minute_ = millis() / 60000;
  this->gdo0_pin_->setup();
  this->gdo0_pin_->pin_mode(gpio::FLAG_INPUT);
  this->spi_setup();
  if (!this->reset_radio_()) {
    ESP_LOGE(TAG, "CC1101 antwortet nicht – Verkabelung prüfen");
    this->mark_failed();
    return;
  }
  this->configure_radio_();
  this->enter_rx_();
  this->radio_ok_ = true;
  // Schleife ohne Pause laufen lassen, damit Quittungen schnell rausgehen
  this->high_freq_.start();
}

void MaxRF::loop() {
  uint32_t now = millis();
  if (this->radio_ok_) {
    if (this->tx_state_ == TxState::IDLE || this->tx_state_ == TxState::WAIT_ACK ||
        this->tx_state_ == TxState::PAUSE) {
      this->check_rx_();
      this->sample_rssi_(now);
    }
    this->process_tx_();
  }
  if (this->pairing_active_ && int32_t(now - this->pairing_until_) >= 0) {
    this->pairing_active_ = false;
    ESP_LOGI(TAG, "Anlernmodus beendet");
  }
  if (!this->brake_enabled_ && now - this->brake_warn_ms_ >= 600000) {
    this->brake_warn_ms_ = now;
    ESP_LOGW(TAG, "Hinweis: Sendezeitbremse ist AUS (%.1f s in der letzten Stunde gesendet)",
             this->airtime_used_ms_() / 1000.0f);
  }
#ifdef USE_SENSOR
  if (this->airtime_sensor_ != nullptr && now - this->airtime_sensor_ms_ >= 30000) {
    this->airtime_sensor_ms_ = now;
    this->airtime_sensor_->publish_state(this->airtime_used_ms_() / 1000.0f);
  }
#endif
#ifdef USE_TEXT_SENSOR
  if (this->queue_count_ > 0 && now - this->last_publish_ms_ >= 250) {
    this->last_publish_ms_ = now;
    this->last_message_sensor_->publish_state(this->queue_[this->queue_head_]);
    this->queue_head_ = (this->queue_head_ + 1) % QUEUE_SIZE;
    this->queue_count_--;
  }
#endif
  if (this->summary_interval_ms_ != 0 && now - this->last_summary_ms_ >= this->summary_interval_ms_) {
    this->last_summary_ms_ = now;
    this->log_summary_();
  }
}

void MaxRF::dump_config() {
  ESP_LOGCONFIG(TAG,
                "eQ-3 MAX!\n"
                "  CC1101-Version: 0x%02X, Register %s, Synthesizer %s (FSCAL1=0x%02X)\n"
                "  Frequenzkorrektur: %+.1f kHz\n"
                "  Zentralenadresse: %06" PRIX32 "\n"
                "  Sendezeitbremse: %s\n"
                "  Übersicht alle: %" PRIu32 " s",
                this->chip_version_, this->cfg_mismatch_ ? "FEHLERHAFT" : "ok",
                this->fscal1_ == 0x3F ? "RASTET NICHT EIN" : "ok", this->fscal1_, this->freq_offset_ * 1.587f,
                this->address_, this->brake_enabled_ ? "an" : "AUS",
                this->summary_interval_ms_ / 1000);
  ESP_LOGCONFIG(TAG, "  Angelernte Geräte: %u", this->paired_.count);
  for (uint8_t i = 0; i < this->paired_.count; i++) {
    const auto &p = this->paired_.devices[i];
    ESP_LOGCONFIG(TAG, "    %06" PRIX32 "  %s  %s", p.address, device_type_name(p.device_type), p.serial);
  }
  LOG_PIN("  CS Pin: ", this->cs_);
  LOG_PIN("  GDO0 Pin: ", this->gdo0_pin_);
  if (this->is_failed())
    ESP_LOGE(TAG, "  CC1101 nicht gefunden!");
#ifdef USE_TEXT_SENSOR
  LOG_TEXT_SENSOR("  ", "Letztes Telegramm", this->last_message_sensor_);
#endif
#ifdef USE_SENSOR
  LOG_SENSOR("  ", "Sendezeit", this->airtime_sensor_);
#endif
}

#ifdef USE_TEXT_SENSOR
void MaxRF::queue_line_(const char *fmt, ...) {
  if (this->last_message_sensor_ == nullptr)
    return;
  if (this->queue_count_ >= QUEUE_SIZE) {
    this->queue_head_ = (this->queue_head_ + 1) % QUEUE_SIZE;
    this->queue_count_--;
    this->queue_dropped_++;
  }
  char *line = this->queue_[(this->queue_head_ + this->queue_count_) % QUEUE_SIZE];
  this->queue_count_++;
  va_list args;
  va_start(args, fmt);
  vsnprintf(line, 256, fmt, args);
  va_end(args);
}
#endif

SeenDevice *MaxRF::remember_(uint32_t address) {
  for (auto &d : this->devices_) {
    if (d.address == address)
      return &d;
  }
  if (this->devices_.size() >= MAX_DEVICES)
    return nullptr;
  SeenDevice d{};
  d.address = address;
  d.device_type = 0xFF;
  this->devices_.push_back(d);
  return &this->devices_.back();
}

void MaxRF::decode_payload_(uint8_t type, const uint8_t *p, size_t len, char *out, size_t out_size) {
  out[0] = '\0';
  switch (type) {
    case PAIR_PING:
      if (len >= 13) {
        char serial[11];
        memcpy(serial, p + 3, 10);
        serial[10] = '\0';
        snprintf(out, out_size, "Firmware %u.%u, %s, Seriennr. %s", p[0] >> 4, p[0] & 0x0F,
                 device_type_name(p[1]), serial);
      }
      break;

    case ACK:
      if (len >= 1) {
        if (len >= 4) {
          snprintf(out, out_size, "%s, Modus %s, Ventil %u %%, Soll %.1f °C", p[0] == 0x01 ? "OK" : "abgelehnt",
                   mode_name(p[1]), p[2], (p[3] & 0x7F) / 2.0f);
        } else {
          snprintf(out, out_size, "%s", p[0] == 0x01 ? "OK" : "abgelehnt");
        }
      }
      break;

    case SHUTTER_CONTACT_STATE:
      if (len >= 1) {
        snprintf(out, out_size, "%s%s%s", (p[0] & 0x02) ? "offen" : "geschlossen",
                 (p[0] & 0x80) ? ", Batterie schwach" : "", (p[0] & 0x40) ? ", Funkfehler" : "");
      }
      break;

    case SET_TEMPERATURE:
      if (len >= 1) {
        snprintf(out, out_size, "Soll %.1f °C, Modus %s", (p[0] & 0x3F) / 2.0f, mode_name(p[0] >> 6));
      }
      break;

    case WALL_THERMOSTAT_CONTROL:
      // So schickt ein Wandthermostat Soll- und Ist-Temperatur an die Heizkörperthermostate –
      // genau das soll später das virtuelle Wandthermostat senden.
      if (len >= 2) {
        float measured = (((p[0] & 0x80) << 1) | p[1]) / 10.0f;
        snprintf(out, out_size, "Soll %.1f °C, Ist %.1f °C", (p[0] & 0x7F) / 2.0f, measured);
      }
      break;

    case PUSH_BUTTON_STATE:
      if (len >= 2) {
        snprintf(out, out_size, "%s%s", p[1] ? "Komfort/Auto" : "Eco", (p[0] & 0x80) ? ", Batterie schwach" : "");
      }
      break;

    case THERMOSTAT_STATE:
      if (len >= 3) {
        uint8_t mode = p[0] & 0x03;
        int n = snprintf(out, out_size, "Modus %s, Ventil %u %%, Soll %.1f °C", mode_name(mode), p[1],
                         (p[2] & 0x7F) / 2.0f);
        // Ist-Temperatur steht nur drin, wenn nicht "temporär" (dann stehen dort Datum/Uhrzeit).
        // Vorläufige Auswertung – bitte mit eq3_max vergleichen.
        if (mode != 2 && len >= 5 && n > 0 && size_t(n) < out_size) {
          uint16_t raw = ((p[3] & 0x01) << 8) | p[4];
          if (raw != 0)
            n += snprintf(out + n, out_size - n, ", Ist %.1f °C", raw / 10.0f);
        }
        if (n > 0 && size_t(n) < out_size) {
          snprintf(out + n, out_size - n, "%s%s%s", (p[0] & 0x20) ? ", gesperrt" : "",
                   (p[0] & 0x80) ? ", Batterie schwach" : "", (p[0] & 0x40) ? ", Funkfehler" : "");
        }
      }
      break;

    case WALL_THERMOSTAT_STATE:
      if (len >= 3) {
        int n = snprintf(out, out_size, "Modus %s, Soll %.1f °C", mode_name(p[0] & 0x03), (p[2] & 0x7F) / 2.0f);
        // Ist-Temperatur: bei 7 Bytes im letzten Byte (Byte 6), bei der kurzen Form mit 5 Bytes in Byte 4
        // (z. B. "18 01 2F 00 E3" = 22,7 °C). Das oberste Bit steckt in Byte 2.
        uint8_t temp_idx = len >= 7 ? 6 : (len == 5 ? 4 : 0);
        if (temp_idx != 0 && n > 0 && size_t(n) < out_size) {
          float measured = (((p[2] & 0x80) << 1) | p[temp_idx]) / 10.0f;
          n += snprintf(out + n, out_size - n, ", Ist %.1f °C", measured);
        }
        if (n > 0 && size_t(n) < out_size) {
          snprintf(out + n, out_size - n, "%s%s", (p[0] & 0x80) ? ", Batterie schwach" : "",
                   (p[0] & 0x40) ? ", Funkfehler" : "");
        }
      }
      break;

    case SET_DISPLAY_ACTUAL_TEMPERATURE:
      if (len >= 1)
        snprintf(out, out_size, "Anzeige: %s", p[0] ? "Ist-Temperatur" : "Soll-Temperatur");
      break;

    default:
      break;
  }
}


void MaxRF::handle_packet_(const uint8_t *d, size_t len, float rssi) {
  char raw[3 * 64 + 1];
  this->packets_ok_++;

  uint8_t msg_cnt = d[0];
  uint8_t flags = d[1];
  uint8_t type = d[2];
  uint32_t src = addr24(d + 3);
  uint32_t dst = addr24(d + 6);
  uint8_t group = d[9];
  const uint8_t *payload = d + HEADER_LEN;
  size_t payload_len = len - HEADER_LEN;

  // --- Protokoll zuerst, damit Antworten schnell rausgehen ---
  bool for_us = this->is_own_address_(dst);
  if (type == PAIR_PING && this->pairing_active_ && (dst == 0 || dst == this->address_)) {
    this->send_pair_pong_(src, msg_cnt);
    ESP_LOGI(TAG, "Anlernen: PairPong an %06" PRIX32 " gesendet", src);
    if (payload_len >= 13) {
      char serial[11];
      memcpy(serial, payload + 3, 10);
      serial[10] = '\0';
      this->remember_paired_(src, payload[1], serial);
      for (auto &cb : this->paired_callbacks_)
        cb(src, payload[1], serial);
    }
#ifdef USE_TEXT_SENSOR
    this->queue_line_("TX %06" PRIX32 ">%06" PRIX32 " PairPong (Anlernen)", this->address_, src);
#endif
    // Das Gerät quittiert den PairPong – erst danach die Uhrzeit schicken
    this->tx_hold_until_ = millis() + 300;
    auto ti = this->time_information_payload_();
    if (!ti.empty())
      this->send(src, TIME_INFORMATION, ti, false, true);
    for (auto *l : this->device_listeners_) {
      if (l->get_max_address() == src)
        l->on_paired();
    }
  } else if (for_us && type == ACK) {
    if (this->tx_state_ == TxState::WAIT_ACK && !this->tx_queue_.empty()) {
      const TxMessage &m = this->tx_queue_.front();
      if (m.dst == src && m.src == dst && m.msg_cnt == msg_cnt)
        this->tx_acked_ = true;
    }
  } else if (dst == this->address_ && type == TIME_INFORMATION && payload_len == 0) {
    // Das Gerät fragt nach der Uhrzeit (z. B. direkt nach dem Anlernen) – mit der Uhrzeit antworten
    auto ti = this->time_information_payload_();
    if (!ti.empty()) {
      this->tx_hold_until_ = millis() + 100;
      this->send(src, TIME_INFORMATION, ti, false, true);
    } else {
      this->send_ack_(src, msg_cnt, dst);
    }
  } else if (for_us && type != PAIR_PING) {
    this->send_ack_(src, msg_cnt, dst);
  }

  // --- Zustand an zugehörige Entitäten weitergeben ---
  ThermostatInfo info;
  bool have_info = false;
  if (type == THERMOSTAT_STATE)
    have_info = parse_thermostat_info(payload, payload_len, info);
  else if (type == ACK && payload_len >= 4 && payload[0] == 0x01)
    have_info = parse_thermostat_info(payload + 1, payload_len - 1, info);
  for (auto *l : this->device_listeners_) {
    if (l->get_max_address() != src)
      continue;
    l->on_seen(rssi);
    l->on_message(type, dst, payload, payload_len);
    if (have_info)
      l->on_thermostat_info(info);
    // Meldung des Thermostats an sein (virtuelles) Wandthermostat
    if (type == SET_TEMPERATURE && for_us && payload_len >= 1)
      l->on_setpoint_report(payload[0] >> 6, (payload[0] & 0x3F) / 2.0f);
  }

  // --- Ausgabe ---
  char decoded[160];
  this->decode_payload_(type, payload, payload_len, decoded, sizeof(decoded));
  to_hex(payload, payload_len, raw, sizeof(raw));

  ESP_LOGI(TAG, "%06" PRIX32 " -> %06" PRIX32 "  %-21s cnt=%02X flags=%02X grp=%02X  RSSI %.0f dBm%s%s", src, dst,
           type_name(type), msg_cnt, flags, group, rssi, decoded[0] ? "  | " : "", decoded);
  if (payload_len > 0)
    ESP_LOGD(TAG, "  Nutzdaten: %s", raw);

  SeenDevice *dev = this->remember_(src);
  if (dev != nullptr) {
    dev->count++;
    dev->last_type = type;
    dev->last_rssi = rssi;
    dev->last_seen_ms = millis();
    if (type == PAIR_PING && payload_len >= 13) {
      dev->device_type = payload[1];
      memcpy(dev->serial, payload + 3, 10);
      dev->serial[10] = '\0';
    } else if (dev->device_type == 0xFF) {
      if (type == THERMOSTAT_STATE)
        dev->device_type = 1;
      else if (type == WALL_THERMOSTAT_STATE || type == WALL_THERMOSTAT_CONTROL)
        dev->device_type = 3;
      else if (type == SHUTTER_CONTACT_STATE)
        dev->device_type = 4;
      else if (type == PUSH_BUTTON_STATE)
        dev->device_type = 5;
    }
  }

#ifdef USE_TEXT_SENSOR
  // Laufende Nummer vorne, damit auch zwei gleiche Telegramme hintereinander im HA-Verlauf landen.
  this->queue_line_("#%" PRIu32 " %06" PRIX32 ">%06" PRIX32 " %s %.0fdBm%s%.110s | %.59s", this->packets_ok_, src, dst,
                    type_name(type), rssi, decoded[0] ? " | " : "", decoded, raw);
#endif

  for (auto &cb : this->rx_callbacks_)
    cb(src, dst, type, msg_cnt, flags, group, payload, payload_len, rssi);

  std::vector<uint8_t> payload_vec(payload, payload + payload_len);
  this->message_trigger_.trigger(src, dst, type, payload_vec, rssi);
}

void MaxRF::log_summary_() {
  uint32_t now = millis();
  ESP_LOGI(TAG,
           "Übersicht: %" PRIu32 " Telegramme, %" PRIu32 " ungültig, %" PRIu32 " Empfangsfehler, %u Absender gehört, "
           "%.1f s Sendezeit in der letzten Stunde",
           this->packets_ok_, this->packets_short_, this->rx_errors_, (unsigned) this->devices_.size(),
           this->airtime_used_ms_() / 1000.0f);
  if (this->radio_ok_) {
    ESP_LOGI(TAG, "  Empfangspegel: Rauschen %.0f dBm, höchste Spitze %.0f dBm (seit letzter Übersicht)",
             this->rssi_floor_, this->rssi_peak_summary_);
    ESP_LOGI(TAG, "  Funkchip-Status 0x%02X, GDO0 %s%s", this->read_status_(CC_MARCSTATE),
             this->gdo0_pin_->digital_read() ? "high" : "low",
             this->gdo_via_spi_ ? " (Pin meldet sich nicht – Empfang per SPI-Abfrage)" : "");
  }
  this->rssi_floor_ = 0.0f;
  this->rssi_peak_summary_ = -200.0f;
#ifdef USE_TEXT_SENSOR
  if (this->queue_dropped_ > 0)
    ESP_LOGW(TAG, "  %" PRIu32 " Telegramme nicht an HA übertragen (Puffer voll)", this->queue_dropped_);
#endif
  for (const auto &d : this->devices_) {
    ESP_LOGI(TAG, "  %06" PRIX32 "  %-22s %5" PRIu32 " Tel.  zuletzt vor %4" PRIu32 " s (%s), RSSI %.0f dBm%s%s",
             d.address, device_type_name(d.device_type), d.count, (now - d.last_seen_ms) / 1000,
             type_name(d.last_type), d.last_rssi, d.serial[0] ? ", Seriennr. " : "", d.serial);
  }
}

}  // namespace esphome::max_rf
