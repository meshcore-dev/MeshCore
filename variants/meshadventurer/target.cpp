#include <Arduino.h>
#include "target.h"
#include <helpers/ArgParser.h>

#include <helpers/sensors/MicroNMEALocationProvider.h>

MeshadventurerBoard board;

static SPIClass spi;
RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, spi);
WRAPPER_CLASS radio_driver(radio, board);

ESP32RTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);
NmeaGpsDriver gps_driver(Serial1);
MicroNMEALocationProvider nmea(gps_driver, &rtc_clock);
MASensorManager sensors = MASensorManager(nmea);

#ifdef DISPLAY_CLASS
  DISPLAY_CLASS display;
  MomentaryButton user_btn(PIN_USER_BTN, 1000, true);
  UITask ui_task(&board, &display);
#endif

bool radio_init() {
  fallback_clock.begin();
  rtc_clock.begin(Wire);

#if defined(P_LORA_SCLK)
  return radio.std_init(&spi);
#else
  return radio.std_init();
#endif
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);  // create new random identity
}


void MASensorManager::start_gps() {
  MESH_DEBUG_PRINTLN("starting GPS");
  _location->setGpsOn(true);
}

void MASensorManager::stop_gps() {
  MESH_DEBUG_PRINTLN("stopping GPS");
  _location->setGpsOn(false);
}

bool MASensorManager::begin() {
  // the GPS UART (pins, baud rate) is now configured by gps_driver when the GPS is started
  return true;
}

bool MASensorManager::querySensors(uint8_t requester_permissions, CayenneLPP& telemetry) {
  if(requester_permissions & TELEM_PERM_LOCATION) {   // does requester have permission?
    telemetry.addGPS(TELEM_CHANNEL_SELF, node_lat, node_lon, node_altitude);
  }
  return true;
}

void MASensorManager::loop() {
  static long next_gps_update = 0;
  _location->loop();
  if(millis() > next_gps_update && _location->isGpsOn()) {
    if(_location->hasValidFix()) {
      node_lat = ((double)_location->getLatitude()) / 1000000.;
      node_lon = ((double)_location->getLongitude()) / 1000000.;
      node_altitude = ((double)_location->getAltitude()) / 1000.0;
      MESH_DEBUG_PRINTLN("lat %f lon %f", node_lat, node_lon);
    }
    next_gps_update = millis() + 1000;
  }
}

int MASensorManager::getNumSettings() const { return 1; }  // just one supported: "gps" (power switch)

const char* MASensorManager::getSettingName(int i) const {
  return i == 0 ? "gps" : NULL;
}
const char* MASensorManager::getSettingValue(int i) const {
  if(i == 0) {
    return _location->isGpsOn() ? "1" : "0";
  }
  return NULL;
}
bool MASensorManager::setSettingValue(const char* name, const char* value) {
  if(strcmp(name, "gps") == 0) {
    bool enabled;
    if (!ArgParser::parseBool(value, enabled)) return false;
    if (enabled) {
      start_gps();
    } else {
      stop_gps();
    }
    return true;
  }
  return false;  // not supported
}
