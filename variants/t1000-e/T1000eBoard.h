#pragma once

#include <MeshCore.h>
#include <Arduino.h>
#include <helpers/NRF52Board.h>

class T1000eBoard : public NRF52BoardDCDC {
protected:
  float adc_mult = ADC_MULTIPLIER;
  bool _tx_active = false;
  uint32_t _last_tx_end_ms = 0;
  uint32_t _last_saadc_cal_ms = 0;
  uint16_t _filtered_mv = 0;

  uint16_t sampleBattMilliVolts() {
  #ifdef BATTERY_PIN
   #ifdef PIN_3V3_EN
    digitalWrite(PIN_3V3_EN, HIGH);
   #endif
    // Match Seeed T1000-E SDK (smtc_hal_adc.c): 40 us acquisition for high-impedance
    // 1:2 divider + periodic hardware SAADC offset calibration.
    uint32_t now = millis();
    if (_last_saadc_cal_ms == 0 || (now - _last_saadc_cal_ms) >= 300000UL) {
      analogCalibrateOffset();
      _last_saadc_cal_ms = now;
    }
    analogSampleTime(40);
    analogReference(AR_INTERNAL_3_0);
    analogReadResolution(12);
    delay(10);

    // Discard first sample after changing reference/resolution
    (void)analogRead(BATTERY_PIN);

    uint16_t s[16];
    for (uint8_t i = 0; i < 16; i++) {
      s[i] = (uint16_t)analogRead(BATTERY_PIN);
      delayMicroseconds(200);
    }
    for (uint8_t i = 1; i < 16; i++) {
      uint16_t key = s[i];
      int8_t j = (int8_t)i - 1;
      while (j >= 0 && s[j] > key) {
        s[j + 1] = s[j];
        j--;
      }
      s[j + 1] = key;
    }
    uint32_t sum = 0;
    for (uint8_t i = 2; i < 14; i++) {
      sum += s[i];
    }
    float volts = ((sum / 12.0f) * getAdcMultiplier() * AREF_VOLTAGE) / 4096.0f;
   #ifdef PIN_3V3_EN
    digitalWrite(PIN_3V3_EN, LOW);
   #endif

    analogSampleTime(3);
    analogReference(AR_DEFAULT);  // put back to default
    analogReadResolution(10);

    return (uint16_t)(volts * 1000.0f + 0.5f);
  #else
    return 0;
  #endif
  }

public:
  T1000eBoard() : NRF52Board("T1000E_OTA") {}
  void begin();

  void onBeforeTransmit() override {
    _tx_active = true;
  }

  void onAfterTransmit() override {
    _tx_active = false;
    _last_tx_end_ms = millis();
  }

  bool setAdcMultiplier(float multiplier) override {
    adc_mult = (multiplier == 0.0f) ? ADC_MULTIPLIER : multiplier;
    return true;
  }

  float getAdcMultiplier() const override {
    return (adc_mult == 0.0f) ? ADC_MULTIPLIER : adc_mult;
  }

  uint16_t getBattMilliVolts() override {
  #ifdef BATTERY_PIN
    uint32_t now = millis();
    bool in_tx_sag = _tx_active || (_last_tx_end_ms != 0 && (now - _last_tx_end_ms) < 2000);
    if (in_tx_sag && _filtered_mv > 0) {
      return _filtered_mv;
    }
    uint16_t sample_mv = sampleBattMilliVolts();
    if (_filtered_mv == 0) {
      _filtered_mv = sample_mv;
    } else {
      _filtered_mv = (uint16_t)((((uint32_t)_filtered_mv * 3) + sample_mv + 2) / 4);
    }
    return _filtered_mv;
  #else
    return 0;
  #endif
  }

  const char* getManufacturerName() const override {
    return "Seeed Tracker T1000-E";
  }

  void powerOff() override {
    #ifdef HAS_GPS
        digitalWrite(GPS_VRTC_EN, LOW);
        digitalWrite(GPS_RESET, LOW);
        digitalWrite(GPS_SLEEP_INT, LOW);
        digitalWrite(GPS_RTC_INT, LOW);
        digitalWrite(GPS_EN, LOW);
    #endif

    #ifdef BUZZER_EN
        digitalWrite(BUZZER_EN, LOW);
    #endif

    #ifdef PIN_3V3_EN
        digitalWrite(PIN_3V3_EN, LOW);
    #endif

    #ifdef PIN_3V3_ACC_EN
        digitalWrite(PIN_3V3_ACC_EN, LOW);
    #endif
    // set led on and wait for button release before poweroff
    #ifdef LED_PIN
    digitalWrite(LED_PIN, HIGH);
    #endif
    #ifdef BUTTON_PIN
    while(digitalRead(BUTTON_PIN));
    #endif
    #ifdef LED_PIN
    digitalWrite(LED_PIN, LOW);
    #endif

    #ifdef BUTTON_PIN
    nrf_gpio_cfg_sense_input(BUTTON_PIN, NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_SENSE_HIGH);
    #endif

    NRF52Board::powerOff();
  }
};
