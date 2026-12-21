#pragma once

#include <helpers/ui/BaseUITask.h>
#include <helpers/CommonCLI.h>

#ifdef PIN_BUZZER
  #include <helpers/ui/buzzer.h>
#endif

class UITask : public BaseUITask {
  unsigned long _next_read;
  int _prevBtnState;
  NodePrefs* _node_prefs;
  char _version_info[32];
  const char* _role_label;
  unsigned long _powering_off_at = 0;
  unsigned long _started_at = 0;
  int _cur_page = 0;
  unsigned long _btn_down_at = 0;
  bool _long_handled = false;
#ifdef PIN_BUZZER
  genericBuzzer buzzer;
#endif

  void handleButton(bool btnDown);
  void renderMainPage();
#if defined(HAS_PACKET_FILTER) || defined(ROLE_REPEATER)
  void renderFilterPage();
#endif

protected:
  long renderCurrScreen() override;

public:
  UITask(mesh::MainBoard* board, DisplayDriver* display) : BaseUITask(board, display), _next_read(0), _prevBtnState(HIGH), _node_prefs(nullptr), _role_label("") { _version_info[0] = 0; }
  void begin(NodePrefs* node_prefs, const char* build_date, const char* firmware_version, const char* role_lbl);

  void loop() override;
};
