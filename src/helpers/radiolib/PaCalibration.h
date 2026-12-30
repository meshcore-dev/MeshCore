#pragma once

#include <stddef.h>
#include <stdint.h>

// Each variant supplies {radio drive in dBm, measured connector output in 0.1 dBm}.
// List only safe drive settings. Steps can be sparse and gain need not be linear.
struct PaCalibrationPoint {
  int8_t driveDbm;
  int16_t outputTenthsDbm;
};

// No radio drive is safe when even the lowest measured output exceeds the request.
constexpr int8_t PA_NO_DRIVE = INT8_MIN;

template <size_t N>
const PaCalibrationPoint* paPointForOutput(int8_t dbm, const PaCalibrationPoint (&points)[N]) {
  const PaCalibrationPoint* best = nullptr;
  for (const auto& point : points) {
    if (point.outputTenthsDbm > 10 * dbm) continue;
    if (!best || point.outputTenthsDbm > best->outputTenthsDbm ||
        (point.outputTenthsDbm == best->outputTenthsDbm && point.driveDbm < best->driveDbm)) {
      best = &point;
    }
  }
  return best;
}

#if defined(LORA_PA_CALIBRATION) + defined(LORA_PA_GAIN_DB) + defined(LORA_PA_PROFILE) > 1
  #error "Select only one TX power mapping"
#endif

#if defined(LORA_PA_PROFILE) || defined(LORA_PA_CALIBRATION) || defined(LORA_PA_GAIN_DB)
  #define HAS_PA_MAPPING
#endif

#ifdef LORA_PA_PROFILE
// Only stage a gain change for a real transmission, never during validation.
int8_t boardPaDrive(int8_t dbm, bool forTx);
int8_t boardLegacyTxPower(int8_t drive, bool highGain);
#endif

// Keep preferences in connector dBm. Convert once at the RadioLib boundary.
inline int8_t radioDriveDbm(int8_t dbm) {
#if defined(LORA_PA_PROFILE)
  return boardPaDrive(dbm, false);
#elif defined(LORA_PA_CALIBRATION)
  static constexpr PaCalibrationPoint points[] = LORA_PA_CALIBRATION;
  const auto* point = paPointForOutput(dbm, points);
  return point ? point->driveDbm : PA_NO_DRIVE;
#elif defined(LORA_PA_GAIN_DB)
  constexpr int gain{LORA_PA_GAIN_DB};
  static_assert(gain >= 0 && gain <= 127, "Expected PA gain in whole dB");
  const int drive = dbm - gain;
  return drive < INT8_MIN ? PA_NO_DRIVE : drive;
#else
  return dbm;
#endif
}

// Find the old operating point, including drives above the last calibrated
// step (the GAT562 previously defaulted to 22 dBm drive).
template <size_t N>
const PaCalibrationPoint* paPointForDrive(int8_t drive, const PaCalibrationPoint (&points)[N]) {
  const PaCalibrationPoint* best = nullptr;
  for (const auto& point : points) {
    if (point.driveDbm <= drive && (!best || point.driveDbm > best->driveDbm)) best = &point;
  }
  return best;
}

// Round up only when the new selection still stays within the old output.
template <typename Select>
int8_t paLimitForPoint(const PaCalibrationPoint* old, Select select) {
  if (!old) return PA_NO_DRIVE;
  const int tenths = old->outputTenthsDbm;
  const int limit = (tenths + (tenths > 0 ? 9 : 0)) / 10;
  const auto* next = select(limit);
  return next && next->outputTenthsDbm > tenths ? limit - 1 : limit;
}

#ifdef HAS_PA_MAPPING
inline int8_t legacyTxPower(int8_t drive, bool highGain) {
#ifdef LORA_PA_LEGACY_MAX_DRIVE
  if (drive > LORA_PA_LEGACY_MAX_DRIVE) return drive;
#endif
#if defined(LORA_PA_PROFILE)
  return boardLegacyTxPower(drive, highGain);
#elif defined(LORA_PA_CALIBRATION)
  static constexpr PaCalibrationPoint points[] = LORA_PA_CALIBRATION;
  return paLimitForPoint(paPointForDrive(drive, points),
                         [](int8_t dbm) { return paPointForOutput(dbm, points); });
#else
  const int output = drive + LORA_PA_GAIN_DB;
  return output > INT8_MAX ? INT8_MAX : output;
#endif
}
#endif
