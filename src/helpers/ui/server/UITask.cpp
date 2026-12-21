#include "UITask.h"
#include <Arduino.h>
#include <target.h>
#include <helpers/CommonCLI.h>
#include "MyMesh.h"
extern MyMesh the_mesh;

#if defined(HAS_PACKET_FILTER) || defined(ROLE_REPEATER)
#define UI_SHOW_FILTER_PAGE 1
#else
#define UI_SHOW_FILTER_PAGE 0
#endif

#ifndef USER_BTN_PRESSED
#define USER_BTN_PRESSED LOW
#endif

#define AUTO_OFF_MILLIS      3600000  // 1 hour
#define BOOT_SCREEN_MILLIS   4000   // 4 seconds
#define PAGE_COUNT           2      // main + packet filter
#define LONG_PRESS_MILLIS    1000
#define POWEROFF_DELAY       3000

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

#if UI_SHOW_FILTER_PAGE
static uint32_t filterTotalDrops(const Counters& c) {
  uint32_t total = c.channel + c.hash + c.malformed + c.advert + c.path + c.sender + c.text + c.age;
  for (uint8_t i = 0; i < PAYLOAD_TYPE_COUNT; i++) {
    total += c.hops[i] + c.rate[i];
  }
  return total;
}
#endif

void UITask::begin(NodePrefs* node_prefs, const char* build_date, const char* firmware_version, const char* role_lbl) {
  _prevBtnState = HIGH;
  _cur_page = 0;
  _btn_down_at = 0;
  _long_handled = false;
  _auto_off = millis() + AUTO_OFF_MILLIS;
  _started_at = millis();
  _node_prefs = node_prefs;
  _display->turnOn();

#if defined(PIN_USER_BTN) && defined(DISPLAY_CLASS)
  user_btn.begin();
#endif

  // strip off dash and commit hash by changing dash to null terminator
  char *version = strdup(firmware_version);
  char *dash = strchr(version, '-');
  if (dash){
    *dash = 0;
  }

  // v1.2.3 (1 Jan 2025)
  snprintf(_version_info, sizeof(_version_info), "%s (%s)", version, build_date);
  free(version);

  _role_label = role_lbl;

#ifdef PIN_BUZZER
  buzzer.begin();
  buzzer.startup();
#endif
}

long UITask::renderCurrScreen() {
  if (millis() < _started_at + BOOT_SCREEN_MILLIS) { // boot screen
    // meshcore logo
    _display->setColor(UIColor::corp_blue);
    int logoWidth = 128;
    _display->drawXbm((_display->width() - logoWidth) / 2, 3, meshcore_logo, logoWidth, 13);

    // meshcore website
    const char* website = "https://meshcore.io";
    _display->setColor(UIColor::primary_txt);
    _display->setTextSize(1);
    _display->drawTextCentered(_display->width() / 2, 22, website);

    // version info
    _display->setTextSize(1);
    _display->drawTextCentered(_display->width() / 2, 35, _version_info);

    // node type
    _display->drawTextCentered(_display->width() / 2, 48, _role_label);
    return 1000;
  } else if (_powering_off_at > 0) {
    // meshcore logo
    _display->setColor(UIColor::corp_blue);
    int logoWidth = 128;
    _display->drawXbm((_display->width() - logoWidth) / 2, 3, meshcore_logo, logoWidth, 13);

    // meshcore website
    const char* website = "https://meshcore.io";
    _display->setColor(UIColor::primary_txt);
    _display->setTextSize(1);
    _display->drawTextCentered(_display->width()/ 2, 22, website);

    // Powering off
    const char* poweroff_string = "Turning OFF";
    _display->drawTextCentered(_display->width()/2, 48, poweroff_string);
    return 500;
#if UI_SHOW_FILTER_PAGE
  } else if (_cur_page == 1) {
    renderFilterPage();
    return 1000;
#endif
  } else {
    renderMainPage();
    return 1000;
  }
}

void UITask::renderMainPage() {
  char tmp[16];
  int w = _display->width();

  _display->setCursor(0, 0);
  _display->print(_node_prefs->node_name);

  _display->setCursor(0, 8);
  snprintf(tmp, sizeof(tmp), "RX:%lu", radio_driver.getPacketsRecv());
  _display->print(tmp);

  _display->setCursor(0, 16);
  snprintf(tmp, sizeof(tmp), "TX:%lu", radio_driver.getPacketsSent());
  _display->print(tmp);

  _display->setCursor(0, 24);
  snprintf(tmp, sizeof(tmp), "RSSI:%d", (int)radio_driver.getLastRSSI());
  _display->print(tmp);

  _display->setCursor(0, 32);
  snprintf(tmp, sizeof(tmp), "SNR:%d", (int)radio_driver.getLastSNR());
  _display->print(tmp);

  unsigned long air_ms = the_mesh.getTotalAirTime();
  unsigned long up_ms = millis();
  float dc = (up_ms > 0) ? 100.0f * (float)air_ms / (float)up_ms : 0.0f;
  snprintf(tmp, sizeof(tmp), "AirTX:%.1f%%", dc);
  _display->drawTextCentered(w / 2, 40, tmp);
}

#if UI_SHOW_FILTER_PAGE
void UITask::renderFilterPage() {
  char tmp[48];
  int w = _display->width();
  const Counters& c = the_mesh.getFilterCounters();
  bool on = the_mesh.isFilterEnabled();
  bool dry = the_mesh.isFilterDryRun();

  uint32_t hops = 0, rate = 0;
  for (uint8_t i = 0; i < PAYLOAD_TYPE_COUNT; i++) {
    hops += c.hops[i];
    rate += c.rate[i];
  }
  uint32_t total = filterTotalDrops(c);

  if (w >= 100 && _display->height() >= 56) {
    // Wide display: readable two-column layout.
    _display->setCursor(0, 0);
    snprintf(tmp, sizeof(tmp), "Filter: %s%s", on ? "ON" : "OFF", dry ? " (dry-run)" : "");
    _display->print(tmp);

    _display->setCursor(0, 8);
    snprintf(tmp, sizeof(tmp), "Blocked: %lu", (unsigned long)total);
    _display->print(tmp);

    _display->setCursor(0, 16);
    snprintf(tmp, sizeof(tmp), "Hops: %lu   Rate: %lu", (unsigned long)hops, (unsigned long)rate);
    _display->print(tmp);

    _display->setCursor(0, 24);
    snprintf(tmp, sizeof(tmp), "Chan: %lu   Hash: %lu", (unsigned long)c.channel, (unsigned long)c.hash);
    _display->print(tmp);

    _display->setCursor(0, 32);
    snprintf(tmp, sizeof(tmp), "Malformed: %lu   Advert: %lu", (unsigned long)c.malformed, (unsigned long)c.advert);
    _display->print(tmp);

    _display->setCursor(0, 40);
    snprintf(tmp, sizeof(tmp), "Path: %lu   Sender: %lu", (unsigned long)c.path, (unsigned long)c.sender);
    _display->print(tmp);

    _display->setCursor(0, 48);
    snprintf(tmp, sizeof(tmp), "Text: %lu   Age: %lu", (unsigned long)c.text, (unsigned long)c.age);
    _display->print(tmp);
  } else {
    // Narrow display (e.g. 64x48): status + total, then two counters per line.
    _display->setCursor(0, 0);
    snprintf(tmp, sizeof(tmp), "%s %lu", dry ? "DRY" : (on ? "ON" : "OFF"), (unsigned long)total);
    _display->print(tmp);

    _display->setCursor(0, 8);
    snprintf(tmp, sizeof(tmp), "H:%lu R:%lu", (unsigned long)hops, (unsigned long)rate);
    _display->print(tmp);

    _display->setCursor(0, 16);
    snprintf(tmp, sizeof(tmp), "C:%lu K:%lu", (unsigned long)c.channel, (unsigned long)c.hash);
    _display->print(tmp);

    _display->setCursor(0, 24);
    snprintf(tmp, sizeof(tmp), "M:%lu A:%lu", (unsigned long)c.malformed, (unsigned long)c.advert);
    _display->print(tmp);

    _display->setCursor(0, 32);
    snprintf(tmp, sizeof(tmp), "P:%lu S:%lu", (unsigned long)c.path, (unsigned long)c.sender);
    _display->print(tmp);

    _display->setCursor(0, 40);
    snprintf(tmp, sizeof(tmp), "T:%lu G:%lu", (unsigned long)c.text, (unsigned long)c.age);
    _display->print(tmp);
  }
  return 1000;   // 1 sec interval
}
#endif

void UITask::handleButton(bool btnDown) {
  if (btnDown && !_prevBtnState) {
    _btn_down_at = millis();
    _long_handled = false;
  } else if (btnDown && _prevBtnState) {
    if (!_long_handled && millis() - _btn_down_at >= LONG_PRESS_MILLIS) {
      _long_handled = true;
      if (_display->isOn()) {
        _cur_page = (_cur_page + 1) % PAGE_COUNT;
        _auto_off = millis() + AUTO_OFF_MILLIS;
      } else {
        _display->turnOn();
        _cur_page = 0;
        _auto_off = millis() + AUTO_OFF_MILLIS;
      }
#ifdef PIN_BUZZER
      buzzer.play("page:d=8,o=6,b=200:e,g");
#endif
    }
  } else if (!btnDown && _prevBtnState) {
    if (!_long_handled) {
      if (_display->isOn()) {
        _display->turnOff();
      } else {
        _display->turnOn();
        _cur_page = 0;
        _auto_off = millis() + AUTO_OFF_MILLIS;
      }
#ifdef PIN_BUZZER
      buzzer.play("btn:d=64,o=6,b=200:c");
#endif
    }
  }
  _prevBtnState = btnDown;
}

void UITask::loop() {
#if defined(PIN_USER_BTN)
  if (millis() >= _next_read) {
    handleButton(digitalRead(PIN_USER_BTN) == USER_BTN_PRESSED);
    _next_read = millis() + 50;
  }
#elif defined(PIN_USER_BTN_READ_FUNC)
  if (millis() >= _next_read) {
    handleButton(PIN_USER_BTN_READ_FUNC());
    _next_read = millis() + 50;
  }
#endif

#ifdef PIN_BUZZER
  if (buzzer.isPlaying()) buzzer.loop();
#endif

  BaseUITask::loop();

  board.tx_led_enabled = _display->isOn();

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
