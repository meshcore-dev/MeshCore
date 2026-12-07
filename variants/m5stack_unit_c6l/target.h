#pragma once

#define RADIOLIB_STATIC_ONLY 1
#include <RadioLib.h>
#include <UnitC6LBoard.h>
#include <helpers/radiolib/RadioLibWrappers.h>
#include <helpers/ESP32Board.h>
#include <helpers/radiolib/CustomSX1262Wrapper.h>
#include <helpers/AutoDiscoverRTCClock.h>
#include <helpers/SensorManager.h>

#ifdef DISPLAY_CLASS
  #include <helpers/ui/SSD1306SPIDisplay.h>
  #include <UITask.h>   // needs -I(nclude) path setting
  extern DISPLAY_CLASS display;
  extern UITask ui_task;
#endif

#if defined(P_LORA_SCLK)
  extern SPIClass spi;
#endif

extern UnitC6LBoard board;
extern WRAPPER_CLASS radio_driver;
extern AutoDiscoverRTCClock rtc_clock;
extern SensorManager sensors;

bool radio_init();
mesh::LocalIdentity radio_new_identity();
