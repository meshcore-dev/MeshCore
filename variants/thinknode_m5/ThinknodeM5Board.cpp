#include "ThinknodeM5Board.h"
#ifdef ENV_INCLUDE_GPS
#include <helpers/sensors/NmeaGpsDriver.h>
extern NmeaGpsDriver gps_driver;
#endif

PCA9557 expander (0x18, &Wire1);
int thinknode_m5_has_ag3352 = 0;

void ThinknodeM5Board::begin() {
    // Start expander and configure pins
    Wire1.begin(48, 47);
    expander.pinMode(EXP_PIN_POWER, OUTPUT); // eink
    expander.pinMode(EXP_PIN_BACKLIGHT, OUTPUT); // peripherals
    expander.pinMode(EXP_PIN_LED, OUTPUT); // peripherals
    expander.digitalWrite(EXP_PIN_POWER, HIGH);
    expander.digitalWrite(EXP_PIN_BACKLIGHT, LOW);
    expander.digitalWrite(EXP_PIN_LED, LOW);

    // Detect GPS hardware revision via PCA9557 IO7 (GPS_HIGHT):
    // HIGH = v2.0 AG3352, LOW = v1.0 L76K. Sample like Meshtastic does.
    expander.pinMode(EXP_PIN_GPS_VERSION, INPUT);
    delay(2);
    int high = 0;
    for (int i = 0; i < 10; i++)
        high += expander.digitalRead(EXP_PIN_GPS_VERSION) == HIGH;
    thinknode_m5_has_ag3352 = high >= 3;

#ifdef ENV_INCLUDE_GPS
    if (thinknode_m5_has_ag3352) {
        // v2.0 AG3352: switch GPIO18, CPU TX 19 / RX 20, enable = 0.8V
        // rail on GPIO10, RTC_INT GPIO11 rests LOW, reset GPIO13 active
        // HIGH, 115200 baud. NOTE: NmeaGpsDriver passes its tx/rx args to
        // HardwareSerial::setPins(rxPin, txPin), so the values here are
        // (CPU RX, CPU TX) despite the parameter names.
        pinMode(PIN_GPS_RTC_INT, OUTPUT);
        digitalWrite(PIN_GPS_RTC_INT, LOW);
        gps_driver.configurePins(20, 19, PIN_GPS_RESET, PIN_GPS_0V8_EN,
                                 HIGH, HIGH, 115200, PIN_GPS_SWITCH_V2, HIGH);
    } else {
        // v1.0 L76K: switch GPIO10, CPU TX 20 / RX 19, standby/enable
        // GPIO11, reset GPIO13 active LOW, 9600 baud. Pin args are (CPU RX, CPU TX),
        // see v2.0 note above.
        gps_driver.configurePins(19, 20, PIN_GPS_RESET, PIN_GPS_EN,
                                 HIGH, LOW, 9600, PIN_GPS_SWITCH, HIGH);
    }
#endif

    ESP32Board::begin();
  }

 uint16_t ThinknodeM5Board::getBattMilliVolts() {
    analogReadResolution(12);
    analogSetPinAttenuation(PIN_VBAT_READ, ADC_11db);

    uint32_t mv = 0;
      for (int i = 0; i < 8; ++i) {
        mv += analogReadMilliVolts(PIN_VBAT_READ);
        delayMicroseconds(200);
      }
    mv /= 8;

    analogReadResolution(10);  
    return static_cast<uint16_t>(mv * ADC_MULTIPLIER );
}

  const char* ThinknodeM5Board::getManufacturerName() const {
    return "Elecrow ThinkNode M5";
  }
