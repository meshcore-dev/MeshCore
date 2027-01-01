#pragma once

#include <stdint.h>
#include <string.h>

namespace mesh {

/**
 * \brief  Airtime sent in the last hour, in 1 minute slots.
 *     Covers the current partial slot plus 60 full ones, so airtime is never forgotten early.
 *     All time math is unsigned deltas, so millis() wrap is safe.
*/
class DutyCycleWindow {
  static const uint32_t SLOTS = 61;
  static const uint32_t SLOT_MS = 60000;
  uint32_t slot_ms[SLOTS];
  uint32_t used_ms;
  uint32_t slot_start;
  uint32_t cur;

  void advance(uint32_t now) {
    if (now - slot_start >= SLOTS * SLOT_MS) {   // idle for longer than the window
      reset(now);
      return;
    }
    while (now - slot_start >= SLOT_MS) {
      slot_start += SLOT_MS;
      cur = (cur + 1) % SLOTS;
      used_ms -= slot_ms[cur];
      slot_ms[cur] = 0;
    }
  }

public:
  static const uint32_t WINDOW_MS = 3600000;

  DutyCycleWindow() { reset(0); }

  void reset(uint32_t now) {
    memset(slot_ms, 0, sizeof(slot_ms));
    used_ms = 0;
    slot_start = now;
    cur = 0;
  }

  void add(uint32_t now, uint32_t ms) { advance(now); slot_ms[cur] += ms; used_ms += ms; }
  uint32_t used(uint32_t now) { advance(now); return used_ms; }
  uint32_t msToNextSlot(uint32_t now) { advance(now); return SLOT_MS - (now - slot_start); }
};

}
