#pragma once

#include <stdint.h>

#if defined(ESP32_PLATFORM)
const char* wifiTimeStart(const uint8_t* bssid, int32_t offset, int16_t ppm);
uint32_t wifiTimePoll();
bool wifiTimeRunning();
void wifiTimeStop();
#endif
