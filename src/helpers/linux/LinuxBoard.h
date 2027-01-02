#pragma once

#include <MeshCore.h>
#include <Arduino.h>
#include <helpers/KeyValueStore.h>
#include <time.h>

// A Linux computer with a LoRa radio on its SPI bus (a Raspberry Pi with a LoRa HAT, a
// CardputerZero with a LoRa Cap, ...). The node is a program; the operating system does the rest.
class LinuxBoard : public mesh::MainBoard {
  char _model[64];

public:
  LinuxBoard() { strcpy(_model, "Linux"); }

  void begin() {
    // the name of the computer, where the device tree gives it ("Raspberry Pi Zero 2 W Rev 1.0")
    FILE* f = fopen("/proc/device-tree/model", "r");
    if (f) {
      size_t n = fread(_model, 1, sizeof(_model) - 1, f);
      fclose(f);
      if (n > 0) _model[n] = 0;
      else strcpy(_model, "Linux");
    }
  }

  uint16_t getBattMilliVolts() override { return 0; }

  float getMCUTemperature() override {
    int millidegrees = 0;
    FILE* f = fopen("/sys/class/thermal/thermal_zone0/temp", "r");
    if (!f) return NAN;
    int n = fscanf(f, "%d", &millidegrees);
    fclose(f);
    return n == 1 ? millidegrees / 1000.0f : NAN;
  }

  const char* getManufacturerName() const override { return _model; }
  void reboot() override { linuxRestart(); }
  uint8_t getStartupReason() const override { return BD_STARTUP_NORMAL; }
  void attachDynamicPrefs(KeyValueStore* prefs) { }  // no-op
};

// The clock of the operating system. A time set by a client is kept as an offset to it,
// in memory only: the clock of the computer is never changed.
class LinuxRTCClock : public mesh::RTCClock {
  int64_t _offset = 0;

public:
  uint32_t getCurrentTime() override { return (uint32_t)(time(NULL) + _offset); }
  // Forward only. The shared code sets the clock at start from the newest contact, for
  // boards that have no clock; that must not put a correct system clock back.
  void setCurrentTime(uint32_t t) override {
    if (t > getCurrentTime()) _offset = (int64_t)t - (int64_t)time(NULL);
  }
};
