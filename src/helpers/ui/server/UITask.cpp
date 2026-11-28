#include "UITask.h"
#include "target.h"
#include <Arduino.h>
#include <helpers/CommonCLI.h>

#ifndef USER_BTN_PRESSED
#define USER_BTN_PRESSED LOW
#endif

#define AUTO_OFF_MILLIS      20000  // 20 seconds
#define BOOT_SCREEN_MILLIS   4000   // 4 seconds

#define POWEROFF_DELAY 3000

// 'meshcore', 128x13px
static const uint8_t meshcore_logo [] PROGMEM = {
    0x3c, 0x01, 0xe3, 0xff, 0xc7, 0xff, 0x8f, 0x03, 0x87, 0xfe, 0x1f, 0xfe, 0x1f, 0xfe, 0x1f, 0xfe, 
    0x3c, 0x03, 0xe3, 0xff, 0xc7, 0xff, 0x8e, 0x03, 0x8f, 0xfe, 0x3f, 0xfe, 0x1f, 0xff, 0x1f, 0xfe, 
    0x3e, 0x03, 0xc3, 0xff, 0x8f, 0xff, 0x0e, 0x07, 0x8f, 0xfe, 0x7f, 0xfe, 0x1f, 0xff, 0x1f, 0xfc, 
    0x3e, 0x07, 0xc7, 0x80, 0x0e, 0x00, 0x0e, 0x07, 0x9e, 0x00, 0x78, 0x0e, 0x3c, 0x0f, 0x1c, 0x00, 
    0x3e, 0x0f, 0xc7, 0x80, 0x1e, 0x00, 0x0e, 0x07, 0x1e, 0x00, 0x70, 0x0e, 0x38, 0x0f, 0x3c, 0x00, 
    0x7f, 0x0f, 0xc7, 0xfe, 0x1f, 0xfc, 0x1f, 0xff, 0x1c, 0x00, 0x70, 0x0e, 0x38, 0x0e, 0x3f, 0xf8, 
    0x7f, 0x1f, 0xc7, 0xfe, 0x0f, 0xff, 0x1f, 0xff, 0x1c, 0x00, 0xf0, 0x0e, 0x38, 0x0e, 0x3f, 0xf8, 
    0x7f, 0x3f, 0xc7, 0xfe, 0x0f, 0xff, 0x1f, 0xff, 0x1c, 0x00, 0xf0, 0x1e, 0x3f, 0xfe, 0x3f, 0xf0, 
    0x77, 0x3b, 0x87, 0x00, 0x00, 0x07, 0x1c, 0x0f, 0x3c, 0x00, 0xe0, 0x1c, 0x7f, 0xfc, 0x38, 0x00, 
    0x77, 0xfb, 0x8f, 0x00, 0x00, 0x07, 0x1c, 0x0f, 0x3c, 0x00, 0xe0, 0x1c, 0x7f, 0xf8, 0x38, 0x00, 
    0x73, 0xf3, 0x8f, 0xff, 0x0f, 0xff, 0x1c, 0x0e, 0x3f, 0xf8, 0xff, 0xfc, 0x70, 0x78, 0x7f, 0xf8, 
    0xe3, 0xe3, 0x8f, 0xff, 0x1f, 0xfe, 0x3c, 0x0e, 0x3f, 0xf8, 0xff, 0xfc, 0x70, 0x3c, 0x7f, 0xf8, 
    0xe3, 0xe3, 0x8f, 0xff, 0x1f, 0xfc, 0x3c, 0x0e, 0x1f, 0xf8, 0xff, 0xf8, 0x70, 0x3c, 0x7f, 0xf8, 
};

// Narrow displays (e.g. the 64x48 OLED of the M5Stack Unit C6L) cannot show the
// 128 px logo and do not fit the usual 21-character status lines: scroll the
// lines that overflow and drop the logo when there is no room for it.

#define MARQUEE_HOLD_MILLIS 1200
#define MARQUEE_STEP_MILLIS 80
#define MARQUEE_GAP_PX      16

static bool drawMarquee(DisplayDriver* display, int x, int y, int avail, const char* text, unsigned long now) {
  int tw = display->getTextWidth(text);
  if (tw <= avail) {
    display->setCursor(x, y);
    display->print(text);
    return false;
  }
  const int max_off = tw - avail + MARQUEE_GAP_PX;
  const unsigned long cycle = 2UL * MARQUEE_HOLD_MILLIS + (unsigned long)max_off * MARQUEE_STEP_MILLIS;
  unsigned long t = now % cycle;
  int off = 0;
  if (t >= MARQUEE_HOLD_MILLIS) {
    unsigned long k = (t - MARQUEE_HOLD_MILLIS) / MARQUEE_STEP_MILLIS;
    off = (k > (unsigned long)max_off) ? max_off : (int)k;
  }
  display->setCursor(x - off, y);
  display->print(text);
  return true;
}

void UITask::begin(NodePrefs* node_prefs, const char* build_date, const char* firmware_version, const char* role_lbl) {
  _prevBtnState = HIGH;
  _auto_off = millis() + AUTO_OFF_MILLIS;
  _started_at = millis();
  _node_prefs = node_prefs;
  _display->turnOn();

#if defined(PIN_USER_BTN) && defined(DISPLAY_CLASS)
  user_btn.begin();
#endif

  // strip off dash and commit hash by changing dash to null terminator
  // e.g: v1.2.3-abcdef -> v1.2.3
  char *version = strdup(firmware_version);
  char *dash = strchr(version, '-');
  if (dash){
    *dash = 0;
  }

  // v1.2.3 (1 Jan 2025)
  snprintf(_version_info, sizeof(_version_info), "%s (%s)", version, build_date);
  free(version);

  _role_label = role_lbl;
}

long UITask::renderCurrScreen() {
  char tmp[80];
  const int w = _display->width();
  const int h = _display->height();
  const bool narrow = w < 128;   // no room for the 128 px logo
  const unsigned long now = millis();
  bool scrolling = false;

  if (now < _started_at + BOOT_SCREEN_MILLIS) { // boot screen
    _display->setColor(UIColor::corp_blue);
    if (narrow) {
      // text size 2 is ~96 px wide for 8 chars: only use it if it fits
      _display->setTextSize(2);
      if (_display->getTextWidth("MeshCore") > w) {
        _display->setTextSize(1);
      }
      _display->drawTextCentered(w / 2, 4, "MeshCore");
    } else {
      // meshcore logo
      int logoWidth = 128;
      _display->drawXbm((w - logoWidth) / 2, 3, meshcore_logo, logoWidth, 13);
    }

    _display->setColor(UIColor::primary_txt);
    _display->setTextSize(1);
    if (narrow) {
      scrolling |= drawMarquee(_display, 0, 20, w, _version_info, now);
      scrolling |= drawMarquee(_display, 0, 32, w, _role_label, now);
    } else {
      // meshcore website
      const char* website = "https://meshcore.io";
      _display->drawTextCentered(w / 2, 22, website);
      _display->drawTextCentered(w / 2, 35, _version_info);
      _display->drawTextCentered(w / 2, 48, _role_label);
    }
  } else if (_powering_off_at > 0) {
    _display->setColor(UIColor::corp_blue);
    if (narrow) {
      _display->setTextSize(2);
      if (_display->getTextWidth("MeshCore") > w) {
        _display->setTextSize(1);
      }
      _display->drawTextCentered(w / 2, 4, "MeshCore");
    } else {
      // meshcore logo
      int logoWidth = 128;
      _display->drawXbm((w - logoWidth) / 2, 3, meshcore_logo, logoWidth, 13);
    }

    // Powering off
    const char* poweroff_string = "Turning OFF";
    _display->setColor(UIColor::primary_txt);
    _display->setTextSize(1);
    if (narrow) {
      drawMarquee(_display, 0, 24, w, poweroff_string, now);
    } else {
      // meshcore website
      const char* website = "https://meshcore.io";
      _display->drawTextCentered(w / 2, 22, website);
      _display->drawTextCentered(w / 2, 48, poweroff_string);
    }
  } else {
    const int y_freq = (h >= 64) ? 20 : 16;
    const int y_bw = (h >= 64) ? 30 : 26;

    _display->setTextSize(1);
    _display->setColor(UIColor::primary_txt);
    scrolling |= drawMarquee(_display, 0, 0, w, _node_prefs->node_name, now);

    // freq / sf
    sprintf(tmp, "FREQ: %06.3f SF%d", _node_prefs->freq, _node_prefs->sf);
    scrolling |= drawMarquee(_display, 0, y_freq, w, tmp, now);

    // bw / cr
    sprintf(tmp, "BW: %03.2f CR: %d", _node_prefs->bw, _node_prefs->cr);
    scrolling |= drawMarquee(_display, 0, y_bw, w, tmp, now);
  }
  return scrolling ? MARQUEE_STEP_MILLIS : 1000;
}

void UITask::loop() {
  // wake the display from a board-level button (e.g. behind an I/O expander)
  if (!_display->isOn() && _board->isButtonPressed()) {
    _display->turnOn();
    _auto_off = millis() + AUTO_OFF_MILLIS;
  }

#if defined(PIN_USER_BTN) && defined(DISPLAY_CLASS)
  int ev = user_btn.check();
  if (ev == BUTTON_EVENT_CLICK) {
    if (_display->isOn()) {
      // TODO: any action ?
    } else {
      _display->turnOn();
    }
    _auto_off = millis() + AUTO_OFF_MILLIS;   // extend auto-off timer
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
      _display->turnOn();
      Serial.println("Powering Off");
      _powering_off_at = millis() + POWEROFF_DELAY; 
  }
#endif

  BaseUITask::loop();

  if (_powering_off_at > 0) { // power off timer armed
#if defined(LED_PIN) && defined(LED_STATE_ON)
    digitalWrite(LED_PIN, LED_STATE_ON); // switch on the led until poweroff
    delay(1000);
    digitalWrite(LED_PIN, !LED_STATE_ON); // off LED
#endif
    if (millis() > _powering_off_at) {
      _board->powerOff();  // should not return
    }
  }
}
