#include <Arduino.h>
#include <Wire.h>
#include <bluefruit.h>

#include "RAKWismeshTapBoard.h"

void RAKWismeshTapBoard::begin() {
  NRF52BoardDCDC::begin();

  pinMode(PIN_VBAT_READ, INPUT);
  pinMode(PIN_USER_BTN, INPUT_PULLUP);

  Wire.setPins(PIN_BOARD_SDA, PIN_BOARD_SCL);
  Wire.begin();

  pinMode(SX126X_POWER_EN, OUTPUT);
  digitalWrite(SX126X_POWER_EN, HIGH);
  delay(10);   // give sx1262 some time to power up
}

void RAKWismeshTapBoard::shutdownPeripherals() {
  Bluefruit.autoConnLed(false);   // stop Bluefruit from turning the LED back on
  NRF52Board::shutdownPeripherals();
  digitalWrite(LED_BLUE, LOW);
  digitalWrite(LED_GREEN, LOW);
  digitalWrite(SX126X_POWER_EN, LOW);
  digitalWrite(PIN_3V3_EN, LOW);

  // wake up on button press
  nrf_gpio_cfg_sense_input(g_ADigitalPinMap[PIN_USER_BTN], NRF_GPIO_PIN_PULLUP, NRF_GPIO_PIN_SENSE_LOW);
}

void RAKWismeshTapBoard::powerOff() {
  // a button that is still held would wake the board right away
  while (digitalRead(PIN_USER_BTN) == LOW);

  NRF52Board::powerOff();
}
