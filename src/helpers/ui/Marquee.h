#pragma once

namespace ui {

// Horizontal scrolling of status lines that do not fit narrow displays.
// Pure arithmetic, so it can be exercised by the native unit tests.

constexpr unsigned long MARQUEE_HOLD_MILLIS = 1200;  // pause on both ends of the line
constexpr unsigned long MARQUEE_STEP_MILLIS = 80;    // time per pixel of movement
constexpr int MARQUEE_GAP_PX = 16;                   // blank gap before wrapping

// True when a text of `text_width` px does not fit an area of `avail` px.
bool marqueeNeeded(int text_width, int avail);

// X offset (px, to be subtracted from the draw position) `elapsed` ms after
// the start of the cycle. Returns 0 while the text fits. The cycle is: hold
// at the beginning, scroll the text plus a blank gap out to the left, hold
// again, then restart.
int marqueeOffset(int text_width, int avail, unsigned long elapsed);

// Length of one full cycle, in ms, for a text of `text_width` px in `avail` px.
unsigned long marqueeCycleMillis(int text_width, int avail);

}  // namespace ui
