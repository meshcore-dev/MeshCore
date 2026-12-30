#pragma once

// Only what RadioLibWrappers needs to compile natively.

#include <stddef.h>
#include <stdint.h>

#define RADIOLIB_ERR_NONE                 0
#define RADIOLIB_ERR_LORA_HEADER_DAMAGED  (-24)
#define RADIOLIB_CHANNEL_FREE             (-15)

class PhysicalLayer {
public:
  virtual ~PhysicalLayer() = default;
  virtual int16_t standby() { return RADIOLIB_ERR_NONE; }
  virtual int16_t sleep() { return RADIOLIB_ERR_NONE; }
  virtual int16_t startReceive() { return RADIOLIB_ERR_NONE; }
  virtual int16_t startTransmit(uint8_t*, size_t) { return RADIOLIB_ERR_NONE; }
  virtual int16_t finishTransmit() { return RADIOLIB_ERR_NONE; }
  virtual int16_t readData(uint8_t*, size_t) { return RADIOLIB_ERR_NONE; }
  virtual int16_t scanChannel() { return RADIOLIB_CHANNEL_FREE; }
  virtual int16_t setOutputPower(int8_t) { return RADIOLIB_ERR_NONE; }
  virtual int16_t setPreambleLength(size_t) { return RADIOLIB_ERR_NONE; }
  virtual void setPacketReceivedAction(void (*)(void)) {}
  virtual size_t getPacketLength() { return 0; }
  virtual uint32_t getTimeOnAir(size_t) { return 0; }
  virtual float getRSSI() { return 0; }
  virtual float getSNR() { return 0; }
  virtual uint8_t randomByte() { return 0; }
  int32_t random(int32_t) { return 0; }
};
