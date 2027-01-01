#pragma once

#include <Arduino.h>
#include <algorithm>

#define RADIOLIB_ERR_NONE                 0
#define RADIOLIB_ERR_LORA_HEADER_DAMAGED  (-24)
#define RADIOLIB_CHANNEL_FREE             (-15)

// the subset of RadioLib's PhysicalLayer that RadioLibWrapper uses
class PhysicalLayer {
public:
  void setPacketReceivedAction(void (*)(void)) {}
  int16_t setPreambleLength(size_t) { return RADIOLIB_ERR_NONE; }
  int16_t setOutputPower(int8_t) { return RADIOLIB_ERR_NONE; }
  int32_t random(int32_t) { return 0; }
  uint8_t randomByte() { return 0; }
  int16_t standby() { return RADIOLIB_ERR_NONE; }
  int16_t sleep() { return RADIOLIB_ERR_NONE; }
  int16_t startReceive() { return RADIOLIB_ERR_NONE; }
  int16_t startTransmit(uint8_t*, size_t) { return RADIOLIB_ERR_NONE; }
  int16_t finishTransmit() { return RADIOLIB_ERR_NONE; }
  int16_t readData(uint8_t*, size_t) { return RADIOLIB_ERR_NONE; }
  int16_t scanChannel() { return RADIOLIB_CHANNEL_FREE; }
  size_t getPacketLength() { return 0; }
  uint32_t getTimeOnAir(size_t) { return 0; }
  float getRSSI() { return 0; }
  float getSNR() { return 0; }
};
