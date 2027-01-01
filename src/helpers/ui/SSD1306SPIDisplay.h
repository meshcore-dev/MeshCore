#pragma once

#include "DisplayDriver.h"
#include <SPI.h>
#include <Adafruit_GFX.h>
#define SSD1306_NO_SPLASH
#include <Adafruit_SSD1306.h>

// SSD1306 OLED on a SPI bus that is owned by someone else (e.g. shared with the
// LoRa radio). The driver never calls spi.begin(). If the bus is brought up after
// display.begin() is called, pass a pointer to a flag the bus owner sets once the
// bus is ready: the display then initialises itself on first use after that.
class SSD1306SPIDisplay : public DisplayDriver {
  Adafruit_SSD1306 display;
  const bool* _bus_ready;
  bool _isOn;
  bool _initialized;
  uint8_t _color;

  bool lazyInit();  // Deferred init for SPI bus sharing

public:
  SSD1306SPIDisplay(SPIClass* spi, int16_t w, int16_t h, int8_t dc, int8_t rst, int8_t cs,
                    const bool* bus_ready = NULL)
    : DisplayDriver(w, h), display(w, h, spi, dc, rst, cs), _bus_ready(bus_ready) {
    _isOn = false;
    _initialized = false;
    _color = SSD1306_WHITE;
  }

  bool begin();

  bool isOn() override { return _isOn; }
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
