#include "Marquee.h"

namespace ui {

bool marqueeNeeded(int text_width, int avail) {
  return avail > 0 && text_width > avail;
}

int marqueeOffset(int text_width, int avail, unsigned long elapsed) {
  if (!marqueeNeeded(text_width, avail)) {
    return 0;
  }
  const int max_off = text_width - avail + MARQUEE_GAP_PX;
  unsigned long t = elapsed % marqueeCycleMillis(text_width, avail);
  if (t < MARQUEE_HOLD_MILLIS) {
    return 0;
  }
  const unsigned long steps = (t - MARQUEE_HOLD_MILLIS) / MARQUEE_STEP_MILLIS;
  return steps > (unsigned long)max_off ? max_off : (int)steps;
}

unsigned long marqueeCycleMillis(int text_width, int avail) {
  if (!marqueeNeeded(text_width, avail)) {
    return 0;
  }
  const int max_off = text_width - avail + MARQUEE_GAP_PX;
  return 2UL * MARQUEE_HOLD_MILLIS + (unsigned long)max_off * MARQUEE_STEP_MILLIS;
}

}  // namespace ui
