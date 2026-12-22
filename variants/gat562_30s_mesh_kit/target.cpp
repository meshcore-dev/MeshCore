#include <Arduino.h>
#include "target.h"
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
  public:
    GAT56230SGpsDriver() : NmeaGpsDriver(Serial1) {}

    void stop() override {
      if (!isActive()) return;
      NmeaGpsDriver::stop();
      Serial1.end();  // Release the UART until the next GPS acquisition.
    }
  };

  GAT56230SGpsDriver gps_driver;
  MicroNMEALocationProvider location(gps_driver, &rtc_clock);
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
