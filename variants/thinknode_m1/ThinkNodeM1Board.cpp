#include <Arduino.h>
#include <Wire.h>

#include "ThinkNodeM1Board.h"

#ifdef THINKNODE_M1

// Frees the I2C bus if a device still holds SDA low. A reset in the middle of an I2C transfer
// (for example the reboot after a USB firmware update) can leave a device waiting for the rest of
// its byte; it then keeps SDA low across resets, even without the battery, and the first Wire
// transfer (the RTC probe in radio_init) never returns: the M1 stays on "Loading...".
// Standard recovery: clock SCL until the device releases SDA (at most 9 bits), then send a STOP.
static void recoverI2CBus() {
  pinMode(PIN_WIRE_SDA, INPUT_PULLUP);
  pinMode(PIN_WIRE_SCL, INPUT_PULLUP);
  delayMicroseconds(10);
  if (digitalRead(PIN_WIRE_SDA) == HIGH) return;   // bus free: nothing to do

  pinMode(PIN_WIRE_SCL, OUTPUT_S0D1);   // open drain, like the I2C peripheral
  for (int i = 0; i < 9 && digitalRead(PIN_WIRE_SDA) == LOW; i++) {
    digitalWrite(PIN_WIRE_SCL, LOW);
    delayMicroseconds(10);
    digitalWrite(PIN_WIRE_SCL, HIGH);
    delayMicroseconds(10);
  }
  // STOP: SDA goes high while SCL is high
  pinMode(PIN_WIRE_SDA, OUTPUT_S0D1);
  digitalWrite(PIN_WIRE_SDA, LOW);
  delayMicroseconds(10);
  digitalWrite(PIN_WIRE_SCL, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_WIRE_SDA, HIGH);
  delayMicroseconds(10);
  pinMode(PIN_WIRE_SDA, INPUT_PULLUP);
  pinMode(PIN_WIRE_SCL, INPUT_PULLUP);
}

void ThinkNodeM1Board::begin() {
  NRF52Board::begin();

  recoverI2CBus();   // before Wire takes the pins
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
