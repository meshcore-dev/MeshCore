#include "RotaryInputEC04.h"

static volatile int32_t encoderPos = 0;
static volatile uint8_t lastState  = 0;

static void encoderISR() {
  uint8_t state = (digitalRead(PIN_BUTTON1_A) << 1) | digitalRead(PIN_BUTTON1_B);
  uint8_t transition = (lastState << 2) | state;

  // Valid quadrature transitions
  if (transition == 0b1101 || transition == 0b0100) {
    encoderPos++; // Clockwise
  } else if (transition == 0b1110 || transition == 0b1000) {
     encoderPos--; // Counter-clockwise
  }
  lastState = state;
}

bool RotaryInputEC04::begin() {
  pinMode(PIN_BUTTON1_A, INPUT_PULLUP);
  pinMode(PIN_BUTTON1_B, INPUT_PULLUP);

  lastState = (digitalRead(PIN_BUTTON1_A) << 1) | digitalRead(PIN_BUTTON1_B);
  int r1 = attachInterrupt(digitalPinToInterrupt(PIN_BUTTON1_A), encoderISR, CHANGE);   // ISR doesn't work for some reason :-(
  int r2 = attachInterrupt(digitalPinToInterrupt(PIN_BUTTON1_B), encoderISR, CHANGE);
  if (r1 == 0 || r2 == 0) {
    //Serial.printf("EC04::begin()  ERROR, not interrupt channels!\n");
    return false;
  }
  return true;
}

RotaryInputEvent RotaryInputEC04::poll() {
  encoderISR();  // WORKAROUND:  ISR never fires. Some BSP problem

  int32_t currentPos = encoderPos;
  RotaryInputEvent ev;

  if (currentPos > lastReportedPos) {
    ev = RotaryInputEvent::Next;
    lastReportedPos++;
  } else if (currentPos < lastReportedPos) {
    ev = RotaryInputEvent::Prev;
    lastReportedPos--;
  } else {
    ev = RotaryInputEvent::None;
  }

  return ev;
}