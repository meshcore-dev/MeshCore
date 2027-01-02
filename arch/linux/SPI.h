#pragma once

#include <Arduino.h>

#define SPI_MODE0 0
#define SPI_MODE1 1
#define SPI_MODE2 2
#define SPI_MODE3 3

class SPISettings {
public:
  uint32_t clock;
  uint8_t bitOrder;
  uint8_t dataMode;
  SPISettings(uint32_t clock = 2000000, uint8_t bitOrder = MSBFIRST, uint8_t dataMode = SPI_MODE0)
    : clock(clock), bitOrder(bitOrder), dataMode(dataMode) { }
};

// An SPI device of the kernel (spidev). The kernel drives the chip select of the device
// for the length of each transfer() call.
class SPIClass {
  char _dev[64];
  int _fd = -1;
  SPISettings _settings;
public:
  SPIClass(const char* dev = "/dev/spidev0.0");
  void setDevice(const char* dev);   // call before begin()
  void begin();
  void end();
  void beginTransaction(SPISettings settings);
  void endTransaction() { }
  uint8_t transfer(uint8_t data);
  // full-duplex transfer of len bytes as one message; tx or rx may be NULL
  void transfer(const uint8_t* tx, uint8_t* rx, size_t len);
};
extern SPIClass SPI;
