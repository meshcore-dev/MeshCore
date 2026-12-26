#pragma once

#include <RadioLib.h>

// After SetSleep the SX126x does not react to an NSS edge for a short time (about 135 us measured, the datasheet 13.1.1
// gives about 500 us). An edge in that window is lost: the chip then finishes going to sleep and keeps BUSY high, and
// every following command runs into the 1 s BUSY timeout (6 s for the whole reset). RadioLib waits delay(1) after
// SetSleep, which on tick based cores (Adafruit nRF52, 1024 Hz) can return after any time from 0 to 977 us.
// So wait a fixed time after SetSleep, then wake the chip and check BUSY; try again with a new NSS edge if it did not come up.
inline bool sx126xWakeUp(SX126x* radio) {
  for (int attempt = 0; attempt < 3; attempt++) {
    radio->mod->SPIwriteStream(RADIOLIB_SX126X_CMD_NOP, NULL, 0, false, false);   // the NSS edge wakes the chip
    for (int i = 0; i < 60; i++) {   // warm start takes about 340 us, allow 3 ms
      if (!radio->mod->hal->digitalRead(radio->mod->getGpio())) return true;
      radio->mod->hal->delayMicroseconds(50);
    }
  }
  return false;
}

// Full receiver reset for all SX126x-family chips (SX1262, SX1268, LLCC68, STM32WLx).
// Warm sleep powers down analog, Calibrate(0x7F) refreshes ADC/PLL/image calibration,
// then re-applies RX settings that calibration may reset.
// Returns false if the chip did not wake up and nothing was reset.
inline bool sx126xResetAGC(SX126x* radio, bool rx_boost_gain) {
  radio->sleep(true);
  radio->mod->hal->delayMicroseconds(1000);   // delay(1) in sleep() can be much shorter than 1 ms
  if (!sx126xWakeUp(radio)) return false;   // the next startReceive() wakes the chip again
  radio->standby(RADIOLIB_SX126X_STANDBY_RC, false);   // already awake

  uint8_t calData = RADIOLIB_SX126X_CALIBRATE_ALL;
  radio->mod->SPIwriteStream(RADIOLIB_SX126X_CMD_CALIBRATE, &calData, 1, true, false);
  radio->mod->hal->delay(5);
  uint32_t start = millis();
  while (radio->mod->hal->digitalRead(radio->mod->getGpio())) {
    if (millis() - start > 50) break;
    radio->mod->hal->yield();
  }

  // Calibrate(0x7F) defaults image calibration to 902-928MHz band.
  // Re-calibrate for the actual operating frequency.
  radio->calibrateImage(radio->freqMHz);

#ifdef SX126X_DIO2_AS_RF_SWITCH
  radio->setDio2AsRfSwitch(SX126X_DIO2_AS_RF_SWITCH);
#endif
  // always reapply: the gain may have been changed at runtime even when no build default is set
  radio->setRxBoostedGainMode(rx_boost_gain);
  return true;
}
