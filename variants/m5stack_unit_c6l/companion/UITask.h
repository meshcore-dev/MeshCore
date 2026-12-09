#pragma once

#include <Arduino.h>
#include <MeshCore.h>
#include <helpers/ui/DisplayDriver.h>
#include <helpers/SensorManager.h>
#include <helpers/BaseChatMesh.h>
#include <helpers/MultiSerialInterface.h>
#include <helpers/ui/AbstractUITask.h>
#include <helpers/CompanionNodePrefs.h>

// Minimal UITask for 64x48 display - just shows PIN and basic status
class UITask : public AbstractUITask {
public:
  UITask(mesh::MainBoard* board) : AbstractUITask(board), _display(NULL), _node_prefs(NULL) {
    _ble_pin = 0;
    _msgcount = 0;
    _next_refresh = 0;
    _auto_off = 0;
    _started_at = 0;
    _version[0] = 0;
    _disp_name[0] = 0;
#ifdef ENABLE_WIFI_INTERFACE
    _status_text[0] = 0;
#endif
  }

  void begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs, MultiSerialInterface* serial,
             BaseChatMesh* mesh, uint32_t ble_pin, const char* ver, const char* build_date);

  // MeshEventListener
  void onMessageRecv(mesh::Packet *pkt, const ContactInfo &from, uint8_t txt_type, uint32_t sender_timestamp, const char* text) override;
  void onChannelMessageRecv(mesh::Packet *pkt, ChannelDetails& channel_details, const char* text) override;
  void onQueueSizeChanged(int offline_queue_size) override { _msgcount = offline_queue_size; }

  // from AbstractUITask
  void notify(UIEventType t = UIEventType::none) override {}
  void loop() override;

private:
  void renderScreen();
  void wakeDisplay();

  DisplayDriver* _display;
  NodePrefs* _node_prefs;
  uint32_t _ble_pin;
  int _msgcount;
  unsigned long _next_refresh;
  unsigned long _auto_off;
  unsigned long _started_at;
  char _version[16];
  char _disp_name[32];   // node name with non-ASCII (emoji etc) mapped to displayable blocks
  MarqueeScroller _scroller;
#ifdef ENABLE_WIFI_INTERFACE
  void updateWifiStatus();
  char _status_text[24];   // "USB Ready", "WiFi..." or "WiFi <ip>"
  MarqueeScroller _status_scroller;
#endif
};
