#include <Arduino.h>
#include <Wire.h>

#include "ThinkNodeM1Board.h"

#ifdef THINKNODE_M1

// The battery-backed RTC can leave SDA low across an MCU power cycle.
// Clock out its remaining bits before Wire starts a blocking transaction.
static void clearRtcBus() {
  pinMode(PIN_WIRE_SDA, INPUT_PULLUP);
  pinMode(PIN_WIRE_SCL, INPUT_PULLUP);
  delayMicroseconds(5);

  // Drive SCL low only. Release it to the pull-up so the RTC can stretch it.
  digitalWrite(PIN_WIRE_SCL, LOW);
  for (uint8_t pulses = 0; pulses < 9 && digitalRead(PIN_WIRE_SDA) == LOW &&
                           digitalRead(PIN_WIRE_SCL) == HIGH; ++pulses) {
    pinMode(PIN_WIRE_SCL, OUTPUT);
    delayMicroseconds(5);
    pinMode(PIN_WIRE_SCL, INPUT_PULLUP);
    delayMicroseconds(10);
  }
}

void ThinkNodeM1Board::begin() {
  NRF52Board::begin();

  clearRtcBus();
  Wire.begin();

#ifdef P_LORA_TX_LED
  pinMode(P_LORA_TX_LED, OUTPUT);
  digitalWrite(P_LORA_TX_LED, !LED_STATE_ON);
#endif

  pinMode(SX126X_POWER_EN, OUTPUT);
  digitalWrite(SX126X_POWER_EN, HIGH);
  delay(10); // give sx1262 some time to power up
}

uint16_t ThinkNodeM1Board::getBattMilliVolts() {
  int adcvalue = 0;

  analogReference(AR_INTERNAL_3_0);
  analogReadResolution(12);
  delay(10);

  // ADC range is 0..3000mV and resolution is 12-bit (0..4095)
  adcvalue = analogRead(PIN_VBAT_READ);
  // Convert the raw value to compensated mv, taking the resistor-
  // divider into account (providing the actual LIPO voltage)
  return (uint16_t)((float)adcvalue * REAL_VBAT_MV_PER_LSB);
}
#endif
