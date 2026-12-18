#if defined(ESP32_PLATFORM)
#include "WifiBeaconTime.h"
#include "Utils.h"
#include "sensors/GpsGuard.h"

#include <Arduino.h>
#include <esp_wifi.h>
#include <algorithm>
#include <atomic>
#include <string.h>

namespace {
constexpr uint32_t DWELL_MS = 130;
uint8_t channels[] = {1, 6, 11, 2, 3, 4, 5, 7, 8, 9, 10, 12, 13};
uint8_t scan_index = 0, filter_bssid[6];
bool owned = false, pinned = false;
int32_t utc_offset = 0;
int16_t crystal_ppm = 0;
uint32_t next_hop = 0;
std::atomic<uint32_t> candidate{0};

uint32_t beaconTime(const uint8_t* f, size_t n) {
  if (n < 36 || f[0] != 0x80 || (f[1] & 0x40)) return 0;
  const uint8_t* bssid = f + 16;
  if (mesh::Utils::isZeroes(bssid, 6) || (bssid[0] & 1) ||
      (pinned && memcmp(bssid, filter_bssid, 6))) return 0;

  const uint8_t* value = nullptr;
  // Time Advertisement (69), capability 2 gives UTC when the beacon timer was zero.
  for (size_t i = 36; i < n; i += 2 + f[i + 1]) {
    if (i + 2 > n || i + 2 + f[i + 1] > n) return 0;
    if (f[i] == 69) {
      if (value || f[i + 1] != 17 || f[i + 2] != 2) return 0;
      value = f + i + 3;
    }
  }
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
  return utc >= GpsGuard::minEpoch() && utc <= GpsGuard::maxEpoch() ? uint32_t(utc) : 0;
}

void receive(void* buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT || !buf) return;
  auto* pkt = static_cast<wifi_promiscuous_pkt_t*>(buf);
  if (pkt->rx_ctrl.rx_state || pkt->rx_ctrl.sig_len < 4) return;
  uint32_t utc = beaconTime(pkt->payload, pkt->rx_ctrl.sig_len - 4);
  if (utc) candidate.store(utc, std::memory_order_relaxed);
}
}  // namespace

const char* wifiTimeStart(const uint8_t* bssid, int32_t offset, int16_t ppm) {
  if (owned) return "scanning";
  wifi_mode_t mode;
  if (esp_wifi_get_mode(&mode) != ESP_ERR_WIFI_NOT_INIT) return "busy";
  wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
  config.nvs_enable = false;
  if (esp_wifi_init(&config) != ESP_OK) return "error";
  owned = true;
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

uint32_t wifiTimePoll() {
  if (!owned) return 0;
  uint32_t utc = candidate.exchange(0, std::memory_order_relaxed);
  if (utc) {
    if (scan_index) std::swap(channels[0], channels[scan_index]);
    wifiTimeStop();
    return utc;
  }
  uint32_t now = millis();
  if (int32_t(now - next_hop) >= 0) {
    if (++scan_index == sizeof(channels) ||
        esp_wifi_set_channel(channels[scan_index], WIFI_SECOND_CHAN_NONE) != ESP_OK) wifiTimeStop();
    else next_hop = now + DWELL_MS;
  }
  return 0;
}

bool wifiTimeRunning() { return owned; }

void wifiTimeStop() {
  if (!owned) return;
  owned = false;
  esp_wifi_set_promiscuous(false);
  esp_wifi_set_promiscuous_rx_cb(nullptr);
  esp_wifi_stop();
  esp_wifi_deinit();
  candidate.store(0, std::memory_order_relaxed);
}
#endif
