#pragma once

#include <Arduino.h>
#include <helpers/RefCountedDigitalPin.h>
#include <helpers/ESP32Board.h>

// built-ins
#ifndef PIN_VBAT_READ
  #define  PIN_VBAT_READ    1     // WB_AIN0
#endif
#define  ADC_MULTIPLIER   2.11f   // battery divider (calibrated mV -> battery mV)
#define  BATTERY_SAMPLES  8

class RAK3112Board : public ESP32Board {
public:
  RefCountedDigitalPin periph_power;

  RAK3112Board() : periph_power(PIN_VEXT_EN) { }

  void begin() {
    ESP32Board::begin();

    // GPIO4 powers the SX1262 RF switch (ANT_SW); DIO2 only selects TX/RX.
    // It is held HIGH through deep sleep so the radio can still receive.
    rtc_gpio_hold_dis((gpio_num_t)SX126X_POWER_EN);
    pinMode(SX126X_POWER_EN, OUTPUT);
    digitalWrite(SX126X_POWER_EN, HIGH);
    rtc_gpio_hold_en((gpio_num_t)SX126X_POWER_EN);

    periph_power.begin();
    // WB_IO2 (GPIO14) switches the 3V3_S rail that powers WisBlock sensor-slot
    // modules (GNSS, environment sensors). Nothing else claims it on this
    // board, so keep it on; otherwise those modules are never powered.
    periph_power.claim();

    esp_reset_reason_t reason = esp_reset_reason();
    if (reason == ESP_RST_DEEPSLEEP) {
      long wakeup_source = esp_sleep_get_ext1_wakeup_status();
      if (wakeup_source & (1 << P_LORA_DIO_1)) {  // received a LoRa packet (while in deep sleep)
        startup_reason = BD_STARTUP_RX_PACKET;
      }

      rtc_gpio_hold_dis((gpio_num_t)P_LORA_NSS);
      rtc_gpio_deinit((gpio_num_t)P_LORA_DIO_1);
    }
  }

  uint16_t getBattMilliVolts() override {
    analogReadResolution(12);

    uint32_t mv = 0;
    for (int i = 0; i < BATTERY_SAMPLES; i++) {
      mv += analogReadMilliVolts(PIN_VBAT_READ);
    }
    mv = mv / BATTERY_SAMPLES;

    return (uint16_t)(ADC_MULTIPLIER * mv);
  }

  const char* getManufacturerName() const override {
    return "RAK 3112";
  }
};
