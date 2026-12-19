#pragma once

#include <SPI.h>
#include <Wire.h>

#define ENABLE_GxEPD2_GFX 0

#include <GxEPD2_BW.h>
#include <GxEPD2_3C.h>
#include <GxEPD2_4C.h>
#include <GxEPD2_7C.h>
#include <Fonts/FreeSans9pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSans18pt7b.h>
#include <CRC32.h>

#include "DisplayDriver.h"
#include <helpers/UTF8Helpers.h>

class GxEPDDisplay : public DisplayDriver {

#if defined(EINK_DISPLAY_MODEL)
  GxEPD2_BW<EINK_DISPLAY_MODEL, EINK_DISPLAY_MODEL::HEIGHT> display;
  const float scale_x  = EINK_SCALE_X; 
  const float scale_y  = EINK_SCALE_Y;
  const float offset_x = EINK_X_OFFSET;
  const float offset_y = EINK_Y_OFFSET;
#else
  GxEPD2_BW<GxEPD2_150_BN, 200> display;
  const float scale_x  = 1.5625f;
  const float scale_y  = 1.5625f;
  const float offset_x = 0;
  const float offset_y = 10;
#endif
  bool _init = false;
  bool _isOn = false;
  uint16_t _curr_color;
  CRC32 display_crc;
  int last_display_crc_value = 0;
  bool _force_full_refresh = false;
  int _partial_refresh_count = 0;
  int _max_partial_refresh = 0;
  void (*_busy_hook)() = NULL;

  static void busyCallback(const void* self) {
    ((const GxEPDDisplay*)self)->_busy_hook();
    delay(1);  // same as GxEPD2 does without a callback
  }

public:
#if defined(EINK_DISPLAY_MODEL)
  GxEPDDisplay() : DisplayDriver(128, 128), display(EINK_DISPLAY_MODEL(PIN_DISPLAY_CS, PIN_DISPLAY_DC, PIN_DISPLAY_RST, PIN_DISPLAY_BUSY)) {}
#else
  GxEPDDisplay() : DisplayDriver(128, 128), display(GxEPD2_150_BN(DISP_CS, DISP_DC, DISP_RST, DISP_BUSY)) {}
#endif

  bool begin();

  bool isOn() override { return _isOn; }
  bool isEink() override { return true; }
  void forceFullRefresh() override { _force_full_refresh = true; }
  void turnOn(int max_partial) override;
  void setBusyHook(void (*hook)()) override { _busy_hook = hook; }
  void turnOn() override;
  void turnOff(bool blank) override;
  void turnOff() override { turnOff(false); }
  virtual void blankScreen();
  virtual void setMaxPartialRefresh(int count) {_max_partial_refresh = count; }
  void clear() override;
  void startFrame(ColorVal bkg = UIColor::window_bkg) override;
  void setTextSize(int sz) override;
  void setColor(ColorVal c) override;
  void setCursor(int x, int y) override;
  void print(const char* str) override;
  // the GFX fonts have no block character: show accented letters without their accents
  void translateUTF8ToBlocks(char* dest, const char* src, size_t dest_size) override {
    mesh::utf8ToAscii(dest, src, dest_size);
  }
  void fillRect(int x, int y, int w, int h) override;
  void drawRect(int x, int y, int w, int h) override;
  void drawXbm(int x, int y, const uint8_t* bits, int w, int h) override;
  void drawSleepIcon();
  uint16_t getTextWidth(const char* str) override;
  void endFrame() override;
};
