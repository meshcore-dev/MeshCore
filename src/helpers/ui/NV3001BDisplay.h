#pragma once

#include "DisplayDriver.h"
#include <helpers/RefCountedDigitalPin.h>

#ifndef NV3001B_USE_SOFTWARE_SPI
  #define NV3001B_USE_SOFTWARE_SPI 0
#endif

#ifndef NV3001B_USE_FAST_GPIO
  #define NV3001B_USE_FAST_GPIO 0
#endif

#if NV3001B_USE_FAST_GPIO && !NV3001B_USE_SOFTWARE_SPI
  #error "NV3001B_USE_FAST_GPIO requires NV3001B_USE_SOFTWARE_SPI"
#endif

#if !NV3001B_USE_SOFTWARE_SPI
  #include <cstddef>
  #include <SPI.h>
#endif

#ifndef NV3001B_LOGICAL_WIDTH
  #define NV3001B_LOGICAL_WIDTH 128
#endif

#ifndef NV3001B_LOGICAL_HEIGHT
  #define NV3001B_LOGICAL_HEIGHT 64
#endif

#ifndef NV3001B_PANEL_WIDTH
  #define NV3001B_PANEL_WIDTH 128
#endif

#ifndef NV3001B_PANEL_HEIGHT
  #define NV3001B_PANEL_HEIGHT 220
#endif

class NV3001BDisplay : public DisplayDriver {
#if !NV3001B_USE_SOFTWARE_SPI
#if defined(ESP_PLATFORM) || defined(ESP32_PLATFORM)
#ifndef NV3001B_SPI_HOST
  #define NV3001B_SPI_HOST HSPI
#endif
  SPIClass owned_spi;
#endif
  SPIClass& spi;
#endif
  RefCountedDigitalPin* periph_power;
  bool is_on = false;
  uint16_t color = 0xffff;
  uint8_t text_size = 1;
  int cursor_x = 0;
  int cursor_y = 0;
  bool nativePixels = false;

  int scaleX(int x) const;
  int scaleY(int y) const;
  int scaleWidth(int x, int w) const;
  int scaleHeight(int y, int h) const;
  int textPixelScaleY(uint8_t size) const;

  void beginTransport();
  void beginTransfer();
  void transferByte(uint8_t value);
  void endTransfer();
  void writeCommand(uint8_t cmd);
  void writeBytes(const uint8_t* data, size_t len);
  void writeCommandData(uint8_t cmd, const uint8_t* data, size_t len);
  void setAddrWindow(uint16_t x, uint16_t y, uint16_t w, uint16_t h);
  void writeColor(uint16_t rgb, uint32_t count);
  void fillPhysicalRect(int x, int y, int w, int h);
  void initPanel();
  void drawChar(int x, int y, char ch);

public:
#if NV3001B_USE_SOFTWARE_SPI
  NV3001BDisplay(RefCountedDigitalPin* power = nullptr) :
      DisplayDriver(NV3001B_LOGICAL_WIDTH, NV3001B_LOGICAL_HEIGHT), periph_power(power) { }
#elif defined(ESP_PLATFORM) || defined(ESP32_PLATFORM)
  NV3001BDisplay(RefCountedDigitalPin* power = nullptr) :
      DisplayDriver(NV3001B_LOGICAL_WIDTH, NV3001B_LOGICAL_HEIGHT),
      owned_spi(NV3001B_SPI_HOST), spi(owned_spi), periph_power(power) { }

  NV3001BDisplay(std::nullptr_t) : NV3001BDisplay() { }

  NV3001BDisplay(SPIClass* displaySpi, RefCountedDigitalPin* power = nullptr) :
      DisplayDriver(NV3001B_LOGICAL_WIDTH, NV3001B_LOGICAL_HEIGHT),
      owned_spi(NV3001B_SPI_HOST), spi(displaySpi ? *displaySpi : owned_spi), periph_power(power) { }
#else
  NV3001BDisplay(SPIClass* displaySpi = &SPI, RefCountedDigitalPin* power = nullptr) :
      DisplayDriver(NV3001B_LOGICAL_WIDTH, NV3001B_LOGICAL_HEIGHT), spi(displaySpi ? *displaySpi : SPI), periph_power(power) { }
#endif

  bool begin();
  void setNativePixels(bool enabled);
  static const char* driverName() { return "NV3001B"; }
  static uint16_t physicalWidth() { return NV3001B_PANEL_WIDTH; }
  static uint16_t physicalHeight() { return NV3001B_PANEL_HEIGHT; }

  bool isOn() override { return is_on; }
  void turnOn() override;
  void turnOff() override;
  void clear() override;
  void startFrame(ColorVal bkg = UIColor::window_bkg) override;
  void setTextSize(int sz) override;
  void setColor(ColorVal c) override;
  void setCursor(int x, int y) override;
  void print(const char* str) override;
  void fillRect(int x, int y, int w, int h) override;
  void drawRect(int x, int y, int w, int h) override;
  void drawXbm(int x, int y, const uint8_t* bits, int w, int h) override;
  uint16_t getTextWidth(const char* str) override;
  void endFrame() override;
};
