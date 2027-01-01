#pragma once

#include <Arduino.h>
#include "RotaryInput.h"

// Interrupt-driven, one full quadrature cycle per detent.
class RotaryInputIRQ : public RotaryInput {
  const int8_t _pin_a, _pin_b;
  const bool _pull_a, _pull_b;
  volatile uint8_t _state = 0;
  volatile int8_t _steps = 0;
  volatile RotaryInputEvent _pending = RotaryInputEvent::None;

  static void onChange(void* arg);
#ifndef ESP32
  // no attachInterruptArg (nRF52: adafruit/Adafruit_nRF52_Arduino#881), so one instance only
  static RotaryInputIRQ* _instance;
  static void onChangeSingle();
#endif

public:
  RotaryInputIRQ(int8_t pin_a, int8_t pin_b, bool pull_a = false, bool pull_b = false)
      : _pin_a(pin_a), _pin_b(pin_b), _pull_a(pull_a), _pull_b(pull_b) {}

  bool begin() override;
  RotaryInputEvent poll() override;
  bool isReady() const override { return true; }
};
