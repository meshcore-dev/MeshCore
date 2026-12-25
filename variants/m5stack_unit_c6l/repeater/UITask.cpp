// C6L-specific server (repeater) UITask for 64x48 SSD1306 display.
// Implements the class declared in src/helpers/ui/server/UITask.h,
// replacing src/helpers/ui/server/UITask.cpp via build_src_filter.

#include <UITask.h>   // src/helpers/ui/server/UITask.h (via -I)
#include <target.h>
#include <Arduino.h>
#include <helpers/CommonCLI.h>

#define DISPLAY_AUTO_OFF_MILLIS  20000  // 20 seconds
#define BOOT_SCREEN_MILLIS       4000   // 4 seconds
#define SCROLL_SPEED_MS          50     // ms per pixel
#define SCROLL_PAUSE_MS          2000

#ifdef DISPLAY_CLASS
  UITask ui_task(&board, &display);
#endif

static MarqueeScroller s_scroller;
static bool s_scrolling = false;
static char s_disp_name[32];   // node name with non-ASCII (emoji etc) mapped to displayable blocks

void UITask::begin(NodePrefs* node_prefs, const char* build_date, const char* firmware_version, const char* role_lbl) {
  _prevBtnState = HIGH;
  _auto_off = millis() + DISPLAY_AUTO_OFF_MILLIS;
  _started_at = millis();
  _node_prefs = node_prefs;
  _role_label = role_lbl;
  s_scroller.reset();
  _display->turnOn();

  // strip off dash and commit hash, e.g: v1.2.3-abcdef -> v1.2.3
  char version[16];
  strncpy(version, firmware_version, sizeof(version) - 1);
  version[sizeof(version) - 1] = '\0';
  char *dash = strchr(version, '-');
  if (dash) *dash = '\0';
  snprintf(_version_info, sizeof(_version_info), "%s (%s)", version, build_date);
}

long UITask::renderCurrScreen() {
  char tmp[80];
  int w = _display->width();

  if (millis() < _started_at + BOOT_SCREEN_MILLIS) {
    _display->setColor(UIColor::primary_txt);
    _display->setTextSize(1);
    _display->drawTextCentered(w / 2, 3, "MeshCore");

    char short_ver[16];
    strncpy(short_ver, _version_info, sizeof(short_ver) - 1);
    short_ver[sizeof(short_ver) - 1] = '\0';
    char* paren = strchr(short_ver, ' ');
    if (paren) *paren = '\0';
    _display->drawTextCentered(w / 2, 20, short_ver);
    _display->drawTextCentered(w / 2, 34, "Repeater");
  } else {
    _display->setTextSize(1);

    // Line 1: Node name with marquee (y=0)
    _display->setColor(UIColor::title_txt);
    int nameW = _display->getTextWidth(s_disp_name);
    if (nameW <= w) {
      _display->setCursor(0, 0);
      _display->print(s_disp_name);
    } else {
      _display->setCursor(-s_scroller.offset, 0);
      _display->print(s_disp_name);
    }

    // Line 2: Frequency (y=12)
    _display->setColor(UIColor::secondary_txt);
    sprintf(tmp, "%.3f", _node_prefs->freq);
    _display->setCursor(0, 12);
    _display->print(tmp);

    // Line 3: SF CR (y=24)
    sprintf(tmp, "SF%d CR%d", _node_prefs->sf, _node_prefs->cr);
    _display->setCursor(0, 24);
    _display->print(tmp);

    // Line 4: BW (y=36)
    sprintf(tmp, "BW%.1f", _node_prefs->bw);
    _display->setCursor(0, 36);
    _display->print(tmp);
  }
  return s_scrolling ? SCROLL_SPEED_MS : 200;   // while the name scrolls, redraw every step
}

void UITask::loop() {
  // C6L button is on I2C expander, not a GPIO pin
  if (millis() >= _next_read) {
    if (board.isButtonPressed()) {
      if (!_display->isOn()) {
        _display->turnOn();
      }
      _auto_off = millis() + DISPLAY_AUTO_OFF_MILLIS;
    }
    _next_read = millis() + 200;
  }

  if (_display->isOn() && _node_prefs != NULL) {
    // The built-in font has no emoji/UTF-8 glyphs: map them to block characters
    _display->translateUTF8ToBlocks(s_disp_name, _node_prefs->node_name, sizeof(s_disp_name));

    // Update marquee scroll
    s_scrolling = s_scroller.update(_display->getTextWidth(s_disp_name),
                                    _display->width(), millis(), SCROLL_SPEED_MS, SCROLL_PAUSE_MS);
  }

  BaseUITask::loop();   // renders the frame and handles auto-off
}
