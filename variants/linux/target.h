#pragma once

#define RADIOLIB_STATIC_ONLY 1
#include <Arduino.h>
#include <RadioLib.h>

// One program serves every board, so what other variants fix with build flags is read
// from the settings when the program starts (see README.md).
struct LinuxRadioSettings {
  bool dio2_as_rf_switch = false;
  float dio3_tcxo_voltage = 1.6f;
  bool rx_boosted_gain = true;
  uint32_t rxen = RADIOLIB_NC;
  uint32_t txen = RADIOLIB_NC;
  float current_limit = 140;
};
extern LinuxRadioSettings linux_radio;

#define SX126X_DIO2_AS_RF_SWITCH   (linux_radio.dio2_as_rf_switch)
#define SX126X_DIO3_TCXO_VOLTAGE   (linux_radio.dio3_tcxo_voltage)
#define SX126X_RX_BOOSTED_GAIN     (linux_radio.rx_boosted_gain)
#define SX126X_RXEN                (linux_radio.rxen)
#define SX126X_TXEN                (linux_radio.txen)
#define SX126X_CURRENT_LIMIT       (linux_radio.current_limit)

// The same for the build flags that give a new node its first values (the node stores
// them in its preferences, and a client or the CLI changes them there afterwards): the
// setting has the name of the flag in lower case, and the flag is its default.
static const double LINUX_BUILD_LORA_FREQ = LORA_FREQ;
static const double LINUX_BUILD_LORA_BW = LORA_BW;
static const long LINUX_BUILD_LORA_SF = LORA_SF;
static const long LINUX_BUILD_LORA_TX_POWER = LORA_TX_POWER;
#undef LORA_FREQ
#undef LORA_BW
#undef LORA_SF
#undef LORA_TX_POWER
#define LORA_FREQ       ((float)linuxConfigFloat("lora_freq", LINUX_BUILD_LORA_FREQ))
#define LORA_BW         ((float)linuxConfigFloat("lora_bw", LINUX_BUILD_LORA_BW))
#define LORA_SF         ((uint8_t)linuxConfigInt("lora_sf", LINUX_BUILD_LORA_SF))
#define LORA_TX_POWER   ((int8_t)linuxConfigInt("lora_tx_power", LINUX_BUILD_LORA_TX_POWER))
#ifndef LORA_CR
  #define LORA_CR       ((uint8_t)linuxConfigInt("lora_cr", 5))
#endif
#ifdef ADVERT_NAME
  static const char* const LINUX_BUILD_ADVERT_NAME = ADVERT_NAME;
  #undef ADVERT_NAME
  #define ADVERT_NAME   linuxConfig("advert_name", LINUX_BUILD_ADVERT_NAME)
#endif
#ifdef ADVERT_LAT
  static const double LINUX_BUILD_ADVERT_LAT = ADVERT_LAT;
  static const double LINUX_BUILD_ADVERT_LON = ADVERT_LON;
  #undef ADVERT_LAT
  #undef ADVERT_LON
  #define ADVERT_LAT    linuxConfigFloat("advert_lat", LINUX_BUILD_ADVERT_LAT)
  #define ADVERT_LON    linuxConfigFloat("advert_lon", LINUX_BUILD_ADVERT_LON)
#endif
#ifdef ADMIN_PASSWORD
  static const char* const LINUX_BUILD_ADMIN_PASSWORD = ADMIN_PASSWORD;
  #undef ADMIN_PASSWORD
  #define ADMIN_PASSWORD   linuxConfig("admin_password", LINUX_BUILD_ADMIN_PASSWORD)
#endif
#ifdef ROOM_PASSWORD
  static const char* const LINUX_BUILD_ROOM_PASSWORD = ROOM_PASSWORD;
  #undef ROOM_PASSWORD
  #define ROOM_PASSWORD    linuxConfig("room_password", LINUX_BUILD_ROOM_PASSWORD)
#endif

#include <helpers/radiolib/RadioLibWrappers.h>
#include <helpers/radiolib/CustomSX1262Wrapper.h>
#include <helpers/SensorManager.h>
#include <helpers/linux/LinuxBoard.h>

extern LinuxBoard board;
extern WRAPPER_CLASS radio_driver;
extern LinuxRTCClock rtc_clock;
extern SensorManager sensors;

bool radio_init();
mesh::LocalIdentity radio_new_identity();
