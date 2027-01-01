#include "RotaryInputIRQ.h"

// only ESP32 needs these placement attributes
#ifndef IRAM_ATTR
  #define IRAM_ATTR
#endif
#ifndef DRAM_ATTR
  #define DRAM_ATTR
#endif

#ifndef ESP32
RotaryInputIRQ* RotaryInputIRQ::_instance = nullptr;

void RotaryInputIRQ::onChangeSingle() {
  onChange(_instance);
}
#endif

bool RotaryInputIRQ::begin() {
  pinMode(_pin_a, _pull_a ? INPUT_PULLUP : INPUT);
  pinMode(_pin_b, _pull_b ? INPUT_PULLUP : INPUT);
  _state = (digitalRead(_pin_a) << 1) | digitalRead(_pin_b);
#ifdef ESP32
  attachInterruptArg(digitalPinToInterrupt(_pin_a), onChange, this, CHANGE);
  attachInterruptArg(digitalPinToInterrupt(_pin_b), onChange, this, CHANGE);
#else
  _instance = this;
  attachInterrupt(digitalPinToInterrupt(_pin_a), onChangeSingle, CHANGE);
  attachInterrupt(digitalPinToInterrupt(_pin_b), onChangeSingle, CHANGE);
#endif
  return true;
}

void IRAM_ATTR RotaryInputIRQ::onChange(void* arg) {
  // +1 (Next) / -1 (Prev) per Gray-code step, indexed by (previous state << 2 | new state)
  static const DRAM_ATTR int8_t STEP[16] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};

  RotaryInputIRQ* self = static_cast<RotaryInputIRQ*>(arg);
  const uint8_t prev = self->_state;
  const uint8_t state = (digitalRead(self->_pin_a) << 1) | digitalRead(self->_pin_b);
  if (state == prev) return;
  self->_state = state;

  // both bits changing means an edge was missed, so start the detent over
  self->_steps = (state ^ prev) == 3 ? 0 : self->_steps + STEP[(prev << 2) | state];

  if (self->_steps >= 4 || self->_steps <= -4) {
    self->_pending = self->_steps > 0 ? RotaryInputEvent::Next : RotaryInputEvent::Prev;
    self->_steps = 0;
  }
}

RotaryInputEvent RotaryInputIRQ::poll() {
  const RotaryInputEvent event = _pending;
  _pending = RotaryInputEvent::None;
  return event;
}
