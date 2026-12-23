#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

// Each variant supplies {radio drive in dBm, measured connector output in 0.1 dBm}.
// List only safe drive settings. Steps can be sparse and gain need not be linear.
struct PaCalibrationPoint {
  int8_t driveDbm;
  int16_t outputTenthsDbm;
};

template <size_t N>
int8_t paDriveForOutput(int8_t dbm, const PaCalibrationPoint (&points)[N]) {
  static_assert(N > 0, "PA calibration requires at least one measurement");
  const int target = 10 * dbm;
  const PaCalibrationPoint* best = &points[0];
  int bestError = abs(target - best->outputTenthsDbm);
  for (size_t i = 1; i < N; ++i) {
    const auto& point = points[i];
    const int error = abs(target - point.outputTenthsDbm);
    if (error < bestError || (error == bestError && point.driveDbm < best->driveDbm)) {
      best = &point;
      bestError = error;
    }
  }
  return best->driveDbm;
}

#if defined(LORA_PA_CALIBRATION) + defined(LORA_PA_GAIN_DB) + defined(LORA_PA_PROFILE) > 1
  #error "Select only one TX power mapping"
#endif

#ifdef LORA_PA_PROFILE
// Implemented by the variant. Read the selected profile without changing hardware.
int8_t boardPaDrive(int8_t dbm);
#endif

// Keep preferences in connector dBm. Convert once at the RadioLib boundary.
inline int8_t radioDriveDbm(int8_t dbm) {
#if defined(LORA_PA_PROFILE)
  return boardPaDrive(dbm);
#elif defined(LORA_PA_CALIBRATION)
  static constexpr PaCalibrationPoint points[] = LORA_PA_CALIBRATION;
  return paDriveForOutput(dbm, points);
#elif defined(LORA_PA_GAIN_DB)
  constexpr int gain{LORA_PA_GAIN_DB};
  static_assert(gain >= 0 && gain <= 127, "Expected PA gain in whole dB");
  const int drive = dbm - gain;
  return drive < INT8_MIN ? INT8_MIN : drive;
#else
  return dbm;
#endif
}
