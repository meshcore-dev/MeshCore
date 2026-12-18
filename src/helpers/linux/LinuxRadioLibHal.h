#pragma once

#include <RadioLib.h>
#include <SPI.h>

// RadioLib's Arduino HAL, with one change: a command goes to the kernel as a single SPI
// message, so the kernel can hold the chip select of the device for its whole length.
class LinuxRadioLibHal : public ArduinoHal {
  SPIClass* _spi;

public:
  LinuxRadioLibHal(SPIClass& spi) : ArduinoHal(spi), _spi(&spi) { }

  void spiTransfer(uint8_t* out, size_t len, uint8_t* in) override { _spi->transfer(out, in, len); }
};
