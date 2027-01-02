#pragma once

#include <RadioLib.h>

// Full receiver reset for LR11x0-family chips (LR1110, LR1120, LR1121).
// Warm sleep powers down analog, calibrate(0x3F) refreshes all calibration blocks,
// then re-applies RX settings that calibration may reset.
inline void lr11x0ResetAGC(LR11x0* radio, float freqMHz, bool rx_boost_gain) {
  radio->sleep(true, 0);
  radio->standby(RADIOLIB_LR11X0_STANDBY_RC, true);

  radio->calibrate(RADIOLIB_LR11X0_CALIBRATE_ALL);

  // calibrate(0x3F) defaults image calibration to 902-928MHz band.
  // Re-calibrate for the actual operating frequency (band=4MHz matches RadioLib default).
  radio->calibrateImageRejection(freqMHz - 4.0f, freqMHz + 4.0f);

  // Semtech's high ACP workaround: after a warm sleep the LR1110 (fw 0x0303-0x0307) can transmit
  // with too much power in the adjacent channels, unless bit 30 of this register is cleared.
  radio->writeRegMemMask32(RADIOLIB_LR11X0_REG_LORA_HIGH_POWER_FIX, 1UL << 30, RADIOLIB_LR11X0_LORA_HIGH_POWER_FIX);

  // always reapply: the gain may have been changed at runtime even when no build default is set
  radio->setRxBoostedGainMode(rx_boost_gain);
}
