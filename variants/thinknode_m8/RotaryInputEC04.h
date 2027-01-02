#pragma once

#include <Arduino.h>
#include "RotaryInput.h"

class RotaryInputEC04 : public RotaryInput {
  int32_t lastReportedPos = 0;
public:
  RotaryInputEC04() { }

  bool begin() override;
  RotaryInputEvent poll() override;
  bool isReady() const override { return true;}
};
