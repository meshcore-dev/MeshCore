#pragma once

#include <MeshCore.h>
#include <Arduino.h>
#include <helpers/NRF52Board.h>

#define  ADC_MULTIPLIER   (3 * 1.73 * 1.187 * 1000)

class RAKWismeshTapBoard : public NRF52BoardDCDC {
public:
  RAKWismeshTapBoard() : NRF52Board("WISMESHTAP_OTA") {}
  void begin();
  void shutdownPeripherals() override;
  void powerOff() override;

  #define BATTERY_SAMPLES 8

  uint16_t getBattMilliVolts() override {
    analogReadResolution(12);

    uint32_t raw = 0;
    for (int i = 0; i < BATTERY_SAMPLES; i++) {
      raw += analogRead(PIN_VBAT_READ);
    }
    raw = raw / BATTERY_SAMPLES;

    return (ADC_MULTIPLIER * raw) / 4096;
  }

  const char* getManufacturerName() const override {
    return "RAK WisMesh TAP";
  }
};
