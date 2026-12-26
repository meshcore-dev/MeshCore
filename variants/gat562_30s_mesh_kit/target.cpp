#include <Arduino.h>
#include "target.h"
#include "GAT56230SRadio.h"
#include <helpers/ArduinoHelpers.h>

GAT56230SMeshKitBoard board;

#ifndef PIN_USER_BTN
  #define PIN_USER_BTN (-1)
#endif


#ifdef DISPLAY_CLASS
  DISPLAY_CLASS display;
  MomentaryButton user_btn(PIN_USER_BTN, 1000, true, false, false);
  MomentaryButton joystick_left(JOYSTICK_LEFT, 1000, true, false, false);
  MomentaryButton joystick_right(JOYSTICK_RIGHT, 1000, true, false, false);
  MomentaryButton back_btn(PIN_BACK_BTN, 1000, true, false, true);
  UITask ui_task(&board, &display);
#endif


RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, SPI);

WRAPPER_CLASS radio_driver(radio, board);

VolatileRTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);

#if ENV_INCLUDE_GPS
  #include <helpers/sensors/MicroNMEALocationProvider.h>

  // The onboard L76K uses Serial1. Probing for a RAK12500 would also toggle
  // the GPS supply (WB_IO2) and two buttons on this board.
  class GAT56230SGpsDriver : public NmeaGpsDriver {
    uint32_t poweredOffAt = 0;

  public:
    // Control the supply here so the UART is only connected while powered.
    GAT56230SGpsDriver() : NmeaGpsDriver(Serial1, PIN_GPS_TX, PIN_GPS_RX, GPS_RESET, -1) {}

    void begin() override {
      if (isActive()) return;
      // Give the L76K supply time to discharge on a quick off/on cycle.
      constexpr uint32_t minOffMs = 200;
      const uint32_t elapsed = millis() - poweredOffAt;
      if (elapsed < minOffMs) delay(minOffMs - elapsed);
      digitalWrite(PIN_GPS_EN, HIGH);
      NmeaGpsDriver::begin();
    }

    void stop() override {
      if (!isActive()) return;
      Serial1.end();
      NmeaGpsDriver::stop();
      digitalWrite(PIN_GPS_EN, LOW);
      poweredOffAt = millis();
    }
  };

  class GAT56230SLocationProvider : public MicroNMEALocationProvider {
  public:
    using MicroNMEALocationProvider::MicroNMEALocationProvider;

    // The receiver is fitted. Let the saved GPS preference power it up once.
    bool autoDetect() override { return true; }
  };

  GAT56230SGpsDriver gps_driver;
  GAT56230SLocationProvider location(gps_driver, &rtc_clock);
  EnvironmentSensorManager sensors(location);
#else
  EnvironmentSensorManager sensors;
#endif

bool radio_init() {
  rtc_clock.begin(Wire);
  return radio.std_init(&SPI);
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);  // create new random identity
}
