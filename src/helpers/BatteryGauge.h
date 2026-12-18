#pragma once

#include <stdint.h>

enum ChargerStatus : uint8_t {
  CHARGER_NEITHER,
  CHARGER_CHARGING,
  CHARGER_DONE,
  CHARGER_INVALID
};

struct GaugeConfig {
  uint32_t idle_ua;
  uint32_t display_ua;
  uint32_t gps_ua;
  uint32_t tx_ua;            // increment over idle (RX) current
  uint32_t nominal_mah;
  uint16_t cutoff_mv;
  uint8_t shutdown_debounce;  // consecutive valid readings below cutoff
  uint32_t done_hold_ms;
  float adc_multiplier;       // only identifies the calibration, see configTag()
};

struct GaugeInputs {
  uint32_t elapsed_ms;
  uint16_t batt_mv;
  bool mv_valid;
  bool vbus;
  ChargerStatus charger;
  uint32_t tx_ms;
  uint32_t display_on_ms;
  uint32_t gps_on_ms;
};

enum CalState : uint8_t {
  CAL_IDLE,
  CAL_READY,         // full; the next unplug starts a run
  CAL_DISCHARGING    // a run that sets the capacity if it reaches shutdown
};

#define GAUGE_QUIET_TICKS     6
#define GAUGE_MAX_CAL_GAP_MS  60000
#define GAUGE_STATE_SIZE      17
#define GAUGE_SAVE_RETRY_MS   30000
#define GAUGE_SAVE_RETRY_MAX_MS  600000

class BatteryGauge {
  GaugeConfig _cfg;
  int64_t _capacity_uams;
  int64_t _remaining_uams;
  bool _has_estimate;
  bool _need_ocv_init;
  bool _refine_pending;
  uint8_t _quiet_count;
  bool _external;
  bool _full;
  bool _full_lost;
  bool _was_done;
  uint32_t _done_ms;
  int16_t _display;     // -1 = unknown
  uint8_t _prev_display_load, _prev_gps_load;

  CalState _cal_state;
  int64_t _cal_q_uams;
  uint32_t _cal_capacity_mah;   // 0 = not calibrated
  uint32_t _cycles_x100;
  int64_t _cycle_pending_uams;
  uint8_t _low_count;
  bool _shutdown;
  bool _needs_save;
  bool _save_failed;
  uint32_t _save_backoff_ms, _save_wait_ms;

  int64_t modeledCharge(const GaugeInputs& in) const;
  int64_t ocvCharge(uint16_t mv) const;
  bool loadChanged(uint32_t on_ms, uint32_t elapsed_ms, uint8_t& prev) const;
  void tickExternal(const GaugeInputs& in);
  void tickDischarging(const GaugeInputs& in, bool quiet);
  void tickCalibration(const GaugeInputs& in);
  void tickShutdown(const GaugeInputs& in);
  void foldCycles();
  void finishCalibration();
  void useCapacity(uint32_t mah);

public:
  void begin(const GaugeConfig& cfg);
  void tick(const GaugeInputs& in);

  uint16_t ocvPermille(uint16_t mv) const;
  uint32_t configTag() const;

  void saveState(uint8_t* dest) const;    // GAUGE_STATE_SIZE bytes
  void loadState(const uint8_t* src, int len);
  bool needsSave() const { return _needs_save; }
  bool saveDue() const;
  void saveDone(bool ok);
  bool saveFailed() const { return _save_failed; }

  CalState calState() const { return _cal_state; }
  uint32_t calibratedMah() const { return _cal_capacity_mah; }
  uint32_t calibrationQMah() const;
  uint32_t cyclesX100() const { return _cycles_x100; }

  bool shutdownNow() const { return _shutdown; }

  bool hasEstimate() const { return _has_estimate; }
  uint8_t socPercent() const;
  int displayPercent() const { return _display; }   // -1 until the first estimate
  uint32_t remainingMah() const;
  bool isFull() const { return _full; }
  bool isExternallyPowered() const { return _external; }
};
