#pragma once

#include <stdint.h>

// Debounced link state for a USB link indication that drops out on isolated
// missed SOF ticks (ESP32 HWCDC): acting on a single false sample would retire
// a live session. Pure logic, no Arduino dependency -- the caller supplies the
// raw indication, the clock and the interface's completed-frame counter, and
// acts on the result (retiring the session on a confirmed loss is its job).
//
// Confirmation is measured over OBSERVED down samples, not as time since the
// link was last seen up. Those differ whenever nobody looked in between: a
// synchronous flash save can block for longer than the whole window, and
// "last seen up is old" would then make the very first false sample count as
// a sustained loss. So: start confirming at the first observed down sample,
// cancel on any observed up, and start over after a sampling gap that is
// itself longer than the window.
class UsbLinkDebounce {
  uint32_t _confirm_ms;
  bool _pending = false;
  uint32_t _since = 0;          // millis() of the first down sample of the suspicion
  uint32_t _frames = 0;         // frame count when the suspicion started
  uint32_t _last_sample_ms = 0;
  bool _sampled = false;

public:
  explicit UsbLinkDebounce(uint32_t confirm_ms) : _confirm_ms(confirm_ms) {}

  // One observation. raw_up = the transport's link indication now;
  // frame_count = the interface's completed-frame counter.
  // Returns true while the link counts as up, false once a loss is confirmed.
  bool sample(bool raw_up, uint32_t now_ms, uint32_t frame_count) {
    bool sampled_before = _sampled;
    uint32_t since_sample = now_ms - _last_sample_ms;
    _last_sample_ms = now_ms; _sampled = true;

    if (raw_up) { _pending = false; return true; }

    // no usable observation history -> this down sample is the first one
    if (!sampled_before || since_sample > _confirm_ms) {
      _pending = true; _since = now_ms; _frames = frame_count;
      return true;
    }
    if (!_pending) {
      _pending = true; _since = now_ms; _frames = frame_count;
    }

    // A frame that completed AFTER the suspicion started proves the link is
    // alive, whatever the SOF flag says: on resume the RX path can deliver
    // before the SOF tick publishes recovery, and retiring then would erase
    // activity newer than the doubt and drop the reply with it. Counted, not
    // timed: a timestamp compared across the 32-bit millis() half range makes
    // a frame from 25 days ago look newer than the doubt.
    if (frame_count != _frames) {
      _pending = false;
      return true;
    }
    if ((now_ms - _since) <= _confirm_ms) return true;

    // Confirmed loss.
    return false;
  }
};
