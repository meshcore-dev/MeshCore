#pragma once

#include <helpers/radiolib/CustomLR1110.h>

class T1000eLR1110 : public CustomLR1110 {
  bool degraded = false;

  // Semtech UM.LR1110.W.APP rev 1.0, table 2-7. Encoded in 4 MHz steps.
  struct Window { uint8_t low, high; };
  static Window window(float mhz, bool channel) {
    if (!channel) {
      if (mhz >= 430 && mhz <= 440) return {0x6B, 0x6E};
      if (mhz >= 470 && mhz <= 510) return {0x75, 0x81};
      if (mhz >= 779 && mhz <= 787) return {0xC1, 0xC5};
      if (mhz >= 863 && mhz <= 870) return {0xD7, 0xDB};
      if (mhz >= 902 && mhz <= 928) return {0xE1, 0xE9};
    }
    // RadioLib uses +/-4 MHz plus a 1 MHz guard. Keep only the guard on retry.
    const float margin = channel ? 1.0f : 5.0f;
    return {(uint8_t)floorf((mhz - margin) / 4), (uint8_t)ceilf((mhz + margin) / 4)};
  }

  // RadioLib returns the status left by the previous command before that of the
  // command it sends, so one stale CMD_FAIL can hide the real result. Send again
  // once; only for commands that are safe to repeat.
  template <typename F> static int16_t settled(F command) {
    const int16_t rc = command();
    return rc == RADIOLIB_ERR_SPI_CMD_FAILED ? command() : rc;
  }

  int16_t calibrateWindow(Window w, bool& imageOnly) {
    imageOnly = false;
    // SetStandby 0x011C, UM p.120. RadioLib 7.8.1 defines both modes as 0.
    constexpr uint8_t xosc = 1;
    int16_t rc = settled([&] { return standby(xosc, false); });
    if (rc) return rc;
    rc = settled([&] { return clearErrors(); });
    if (rc) return rc;

    uint8_t bytes[] = {w.low, w.high};
    rc = SPIcommand(RADIOLIB_LR11X0_CMD_CALIB_IMAGE, true, bytes, sizeof(bytes));
    if (rc && rc != RADIOLIB_ERR_SPI_CMD_FAILED) return rc;
    uint16_t errors = 0;
    const int16_t readResult = settled([&] { return getErrors(&errors); });
    if (readResult) return readResult;
    imageOnly = errors == RADIOLIB_LR11X0_ERROR_STAT_IMG_CALIB_ERR;
    return imageOnly ? RADIOLIB_ERR_SPI_CMD_FAILED : rc;
  }

public:
  using CustomLR1110::CustomLR1110;
  using CustomLR1110::setFrequency;
  bool imageCalibrationDegraded() const { return degraded; }

  int16_t setFrequency(float mhz) override {
    if (!isfinite(mhz) || mhz < 150 || mhz > 960) return RADIOLIB_ERR_INVALID_FREQUENCY;
    bool imageOnly;
    int16_t rc = calibrateWindow(window(mhz, false), imageOnly);
    if (imageOnly) {
      // CalibImage returns to STDBY_RC. Re-enter XOSC for the channel attempt.
      rc = calibrateWindow(window(mhz, true), imageOnly);
      if (imageOnly) {
        rc = settled([&] { return clearErrors(); });
      }
    }
    if (rc) return rc;
    rc = LR1110::setFrequency(mhz, true);  // avoid a third calibration by RadioLib
    if (!rc) degraded = imageOnly;
    return rc;
  }
};
