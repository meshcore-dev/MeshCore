#pragma once

#include "BaseSerialInterface.h"
#include <Arduino.h>

// upper bound a frame waits for TX space under flow control; after a wait that
// ran out without any drain, frames that do not fit drop at once until one does
#ifndef SERIAL_TX_WAIT_MS
#define SERIAL_TX_WAIT_MS 20
#endif

class ArduinoSerialInterface : public BaseSerialInterface {
public:
  typedef bool (*ConnectedCheck)();

private:
  bool _isEnabled;
  bool _flow_ctl;
  uint8_t _state;
  uint16_t _frame_len;
  uint16_t rx_len;
  uint32_t _last_frame_ms;
  uint32_t _frame_count;
  bool _active;       // a frame arrived since boot or the last resetActivity()
  bool _frame_aged;   // that frame is older than any supported window
  // high-water mark of availableForWrite(): probes the stream's real TX buffer
  // capacity at runtime (Print's default is 0, USB-CDC reports 0 while nothing
  // is connected -- only the peak ever observed reveals the true ceiling)
  mutable int _max_afw;
  Stream* _serial;
  ConnectedCheck _conn_check;
  ConnectedCheck _estab_check;
  uint8_t rx_buf[MAX_FRAME_SIZE];

  // a wait for TX space ran out without any drain: the host is not reading, so
  // frames that do not fit drop at once instead of waiting again. _stall_avail
  // is the lowest headroom seen while latched. The latch ends when the buffer
  // drains (headroom above that level) and with the session, as seen by
  // writeFrame() or resetActivity(); a received frame does not end it, so
  // commands that were already buffered when it armed cost no further wait.
  bool _tx_stalled = false;
  int _stall_avail = 0;

  // the stream's current TX headroom, also folded into the _max_afw peak
  int probeTxHeadroom() const;

public:
  ArduinoSerialInterface() { _isEnabled = false; _flow_ctl = false; _state = 0; _last_frame_ms = 0; _frame_count = 0; _active = false; _frame_aged = false; _max_afw = 0; _conn_check = NULL; _estab_check = NULL; }

  void begin(Stream& serial) { 
    _serial = &serial; 
  #ifdef RAK_4631
    pinMode(WB_IO2, OUTPUT);
  #endif  
  }

  // optional: lets the target report the real link state (e.g. USB-CDC DTR).
  // Without this, isConnected() assumes true (plain UARTs have no way of knowing).
  void setConnectedCheck(ConnectedCheck fn) { _conn_check = fn; }

  // optional: reports whether a client session was ever established on a link
  // that is still up -- without the recent-traffic requirement isConnected()
  // may carry. Used for push notifications, so an idle listener is not cut off.
  void setEstablishedCheck(ConnectedCheck fn) { _estab_check = fn; }

  // optional: only write a frame when it fits into the stream's TX buffer as a
  // whole, waiting up to SERIAL_TX_WAIT_MS for room before dropping it (and
  // report busy to pace bulk streams like the contact sync).
  // A partially written frame permanently desyncs the length-prefixed framing
  // (no checksum/resync), so dropping whole frames is strictly better.
  void enableFlowControl(bool enable) { _flow_ctl = enable; }

  // number of completely received frames since boot; unlike the timestamp it
  // can neither wrap into looking newer than it is nor collide with "none"
  uint32_t getFrameCount() const { return _frame_count; }

  // a frame arrived since boot or the last resetActivity() -- a flag of its
  // own, because a frame completed at millis() == 0 is still a frame
  bool hasActivity() const { return _active; }

  // whether a frame arrived within the last window_ms (window_ms < 2^31).
  // Wrap-safe: loop() marks the frame as aged once it is 2^31 ms old, long
  // before millis() can come round to it again.
  bool frameWithin(uint32_t window_ms) const {
    return _active && !_frame_aged && (millis() - _last_frame_ms) < window_ms;
  }

  void loop() override {
    if (_active && !_frame_aged && (millis() - _last_frame_ms) >= 0x80000000UL) _frame_aged = true;
  }

  // Forget the activity mark, so a new session has to prove itself with a
  // fresh frame. Does NOT touch the parser or the queue -- see the definition.
  void resetActivity();

  // BaseSerialInterface methods
  void enable() override;
  void disable() override;
  bool isEnabled() const override { return _isEnabled; }

  bool isConnected() const override;
  bool isSessionEstablished() const override;

  bool isWriteBusy() const override;
  size_t writeFrame(const uint8_t src[], size_t len) override;
  size_t checkRecvFrame(uint8_t dest[]) override;
};