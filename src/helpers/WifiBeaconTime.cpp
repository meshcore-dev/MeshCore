#if defined(ESP32_PLATFORM)
#include "WifiBeaconTime.h"
#include "Utils.h"
#include "UTF8Helpers.h"
#include "sensors/GpsGuard.h"

#include <Arduino.h>
#include <RTClib.h>
#include <esp_wifi.h>
#include <algorithm>
#include <atomic>
#include <string.h>

namespace {
constexpr uint32_t DWELL_MS = 130;
constexpr uint8_t MAX_SCAN_APS = 128;
struct ScanAp { uint8_t bssid[6]; char ssid[33]; uint32_t utc; };
uint8_t channels[] = {1, 6, 11, 2, 3, 4, 5, 7, 8, 9, 10, 12, 13};
uint8_t scan_index = 0, filter_bssid[6];
bool owned = false, pinned = false;
bool remote_scan = false;
ScanAp* scan_aps = nullptr;
uint8_t scan_count = 0;
ScanAp* completed_aps = nullptr;
uint8_t completed_count = 0, completed_cursor = 0;
int32_t utc_offset = 0;
int16_t crystal_ppm = 0;
uint32_t next_hop = 0;
std::atomic<uint32_t> candidate{0};
ScanAp* findOrAdd(const uint8_t* bssid) {
  uint8_t slot = 0;
  while (slot < scan_count && memcmp(scan_aps[slot].bssid, bssid, 6)) ++slot;
  if (slot == scan_count) {
    if (scan_count == MAX_SCAN_APS) return nullptr;
    ++scan_count;
    memcpy(scan_aps[slot].bssid, bssid, 6);
    scan_aps[slot].utc = 0;
  }
  return &scan_aps[slot];
}

uint8_t ssidChars(const char* ssid, size_t limit = 32) {
  uint8_t count = 0;
  for (size_t i = 0; i < limit && ssid[i]; ++i)
    if (!mesh::isUtf8Continuation(static_cast<uint8_t>(ssid[i]))) ++count;
  return count;
}

uint32_t beaconTime(const uint8_t* f, size_t n) {
  if (n < 36 || f[0] != 0x80 || (f[1] & 0x40)) return 0;
  const uint8_t* bssid = f + 16;
  if (mesh::Utils::isZeroes(bssid, 6) || (bssid[0] & 1) ||
      (pinned && memcmp(bssid, filter_bssid, 6))) return 0;

  ScanAp* ap = scan_aps ? findOrAdd(bssid) : nullptr;
  const uint8_t* value = nullptr;
  // Time Advertisement (69), capability 2 gives UTC when the beacon timer was zero.
  for (size_t i = 36; i < n;) {
    if (i + 2 > n || i + 2 + f[i + 1] > n) return 0;
    if (f[i] == 0 && ap) {
      uint8_t len = f[i + 1] > 32 ? 32 : f[i + 1];
      memcpy(ap->ssid, f + i + 2, len);
      for (uint8_t j = 0; j < len; ++j) if ((uint8_t)ap->ssid[j] < 32 || (uint8_t)ap->ssid[j] == 127) ap->ssid[j] = ' ';
      ap->ssid[len] = 0;
    }
    if (f[i] == 69) {
      if (value || f[i + 1] != 17 || f[i + 2] != 2) return 0;
      value = f + i + 3;
    }
    i += 2 + f[i + 1];
  }
  if (scan_aps && !ap) return 0;
  if (!value) return 0;

  uint16_t year, millis;
  memcpy(&year, value, 2);
  memcpy(&millis, value + 7, 2);
  if (millis > 999 || value[6] > 59 || value[9]) return 0;
  uint32_t base = GpsGuard::epochFromFields(year, value[2], value[3], value[4], value[5], value[6]);
  if (!base) return 0;

  uint64_t tsf;
  memcpy(&tsf, f + 24, 8);
  if (tsf > uint64_t(UINT32_MAX) * 1000000ULL) return 0;
  int64_t elapsed = int64_t(tsf) + int64_t(tsf / 1000) * crystal_ppm / 1000 + int64_t(millis) * 1000;
  int64_t utc = int64_t(base) + elapsed / 1000000 + utc_offset;
  if (utc <= 0 || utc > 4102444799LL) return 0;
  if (ap) ap->utc = uint32_t(utc);
  if (scan_aps) return 0;
  return utc >= GpsGuard::minEpoch() && utc <= GpsGuard::maxEpoch() ? uint32_t(utc) : 0;
}

void printScanResults() {
  uint8_t widest = 0;
  for (uint8_t i = 0; i < scan_count; ++i) {
    uint8_t width = ssidChars(scan_aps[i].ssid);
    if (width > widest) widest = width;
  }
  for (uint8_t i = 0; i < scan_count; ++i) {
    ScanAp& ap = scan_aps[i];
    for (uint8_t j = 0; j < 6; ++j) Serial.printf(j ? ":%02X" : "%02X", ap.bssid[j]);
    Serial.print('\t');
    Serial.print(ap.ssid);
    for (uint8_t pad = ssidChars(ap.ssid); pad < widest; ++pad) Serial.print(' ');
    Serial.print('\t');
    if (ap.utc) {
      DateTime dt(ap.utc);
      Serial.printf("%04u-%02u-%02u %02u:%02u:%02u", dt.year(), dt.month(), dt.day(), dt.hour(), dt.minute(), dt.second());
    } else Serial.print("N/A");
    Serial.println();
  }
}

void receive(void* buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT || !buf) return;
  auto* pkt = static_cast<wifi_promiscuous_pkt_t*>(buf);
  if (pkt->rx_ctrl.rx_state || pkt->rx_ctrl.sig_len < 4) return;
  uint32_t utc = beaconTime(pkt->payload, pkt->rx_ctrl.sig_len - 4);
  if (utc) candidate.store(utc, std::memory_order_relaxed);
}
static void stop(bool print, bool keep = false) {
  if (!owned) return;
  owned = false;
  esp_wifi_set_promiscuous(false);
  esp_wifi_set_promiscuous_rx_cb(nullptr);
  esp_wifi_stop();
  esp_wifi_deinit();
  candidate.store(0, std::memory_order_relaxed);
  if (print) printScanResults();
  if (keep && remote_scan) {
    for (uint8_t i = 1; i < scan_count; ++i) {
      ScanAp value = scan_aps[i];
      uint8_t j = i;
      while (j && value.utc && !scan_aps[j - 1].utc) { scan_aps[j] = scan_aps[j - 1]; --j; }
      scan_aps[j] = value;
    }
    completed_aps = scan_aps; completed_count = scan_count; completed_cursor = 0;
    scan_aps = nullptr; scan_count = 0;
  } else {
    // Keep remote_scan set to report an interrupted scan on the next poll.
    free(scan_aps); scan_aps = nullptr; scan_count = 0;
  }
  if (keep) remote_scan = false;
}
}  // namespace

static const char* wifiStart(const uint8_t* bssid, int32_t offset, int16_t ppm, bool diagnostic_mode) {
  if (owned) return "scanning";
  wifi_mode_t mode;
  if (esp_wifi_get_mode(&mode) != ESP_ERR_WIFI_NOT_INIT) return "busy";
  wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
  config.nvs_enable = false;
  if (esp_wifi_init(&config) != ESP_OK) return "error";
  owned = true;
  if (diagnostic_mode) {
    scan_aps = static_cast<ScanAp*>(calloc(MAX_SCAN_APS, sizeof(ScanAp)));
    if (!scan_aps) { stop(false); return "error"; }
    scan_count = 0;
  }
  pinned = bssid != nullptr;
  if (pinned) memcpy(filter_bssid, bssid, 6);
  utc_offset = pinned ? offset : 0;
  crystal_ppm = pinned ? constrain(ppm, -1000, 1000) : 0;
  scan_index = 0;
  wifi_promiscuous_filter_t filter = {};
  filter.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT;
  if (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK ||
      esp_wifi_set_mode(WIFI_MODE_NULL) != ESP_OK || esp_wifi_start() != ESP_OK ||
      esp_wifi_set_channel(channels[0], WIFI_SECOND_CHAN_NONE) != ESP_OK ||
      esp_wifi_set_promiscuous_rx_cb(receive) != ESP_OK ||
      esp_wifi_set_promiscuous_filter(&filter) != ESP_OK || esp_wifi_set_promiscuous(true) != ESP_OK) {
      wifiTimeStop();
    return "error";
  }
  next_hop = millis() + DWELL_MS;
  return "scanning";
}

const char* wifiTimeStart(const uint8_t* bssid, int32_t offset, int16_t ppm) {
  return wifiStart(bssid, offset, ppm, false);
}

uint32_t wifiTimePoll() {
  if (!owned) return 0;
  uint32_t utc = scan_aps ? 0 : candidate.exchange(0, std::memory_order_relaxed);
  if (utc) {
    if (scan_index) std::swap(channels[0], channels[scan_index]);
    wifiTimeStop();
    return utc;
  }
  uint32_t now = millis();
  if (int32_t(now - next_hop) >= 0) {
    if (++scan_index == sizeof(channels) ||
        esp_wifi_set_channel(channels[scan_index], WIFI_SECOND_CHAN_NONE) != ESP_OK) {
      stop(scan_aps && !remote_scan, scan_aps && remote_scan);
    }
    else next_hop = now + DWELL_MS;
  }
  return 0;
}

bool wifiTimeRunning() { return owned; }

const char* wifiScanStart(bool remote) {
  if (owned || completed_aps || remote_scan) return "busy";
  const char* status = wifiStart(nullptr, 0, 0, true);
  if (strcmp(status, "scanning")) return status;
  remote_scan = remote;
  return remote ? "" : status;
}

bool wifiScanRunning() { return owned && scan_aps; }
bool wifiScanRemote() { return owned && scan_aps && remote_scan; }

void wifiScanDiscard() {
  free(completed_aps); completed_aps = nullptr; completed_count = completed_cursor = 0;
  remote_scan = false;
}

bool wifiScanNext(char* reply) {
  if (!reply) return false;
  reply[0] = 0;
  if (!completed_aps) {
    strcpy(reply, remote_scan ? "Scan interrupted" : "No networks");
    remote_scan = false;
    return false;
  }
  if (!completed_count) { strcpy(reply, "No networks"); wifiScanDiscard(); return false; }
  size_t used = 0;
  while (completed_cursor < completed_count) {
    ScanAp& ap = completed_aps[completed_cursor];
    char row[64];
    size_t ssid_len = mesh::validUtf8PrefixLength(ap.ssid, 10);
    uint8_t width = ssidChars(ap.ssid, ssid_len);
    int n = snprintf(row, sizeof(row), "%02X:%02X:%02X:%02X:%02X:%02X\t%.*s", ap.bssid[0], ap.bssid[1], ap.bssid[2], ap.bssid[3], ap.bssid[4], ap.bssid[5], (int)ssid_len, ap.ssid);
    while (width++ < 10) row[n++] = ' ';
    row[n++] = '\t'; row[n] = 0;
    if (ap.utc) {
      DateTime dt(ap.utc);
      n += snprintf(row + n, sizeof(row) - n, "%02u-%02u-%02u %02u:%02u:%02u", dt.year() % 100, dt.month(), dt.day(), dt.hour(), dt.minute(), dt.second());
    } else n += snprintf(row + n, sizeof(row) - n, "N/A");
    size_t sep = used ? 1 : 0;
    if (used + sep + size_t(n) > 159) break;
    if (sep) reply[used++] = '\n';
    memcpy(reply + used, row, n); used += n; ++completed_cursor;
  }
  reply[used] = 0;
  bool more = completed_cursor < completed_count;
  if (!more) wifiScanDiscard();
  return more;
}

void wifiTimeStop() { stop(false); }
#endif
