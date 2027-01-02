#include "BatteryGauge.h"
#include <string.h>

#define UAMS_PER_MAH  3600000000LL
#define GAUGE_STATE_VERSION  1

// generic LiPo OCV for 10 % .. 100 %; 0 % is the configured cutoff
static const uint16_t OCV_TABLE_MV[10] = { 3670, 3730, 3770, 3800, 3840, 3880, 3950, 4020, 4110, 4200 };

enum { LOAD_OFF, LOAD_PARTIAL, LOAD_ON, LOAD_UNKNOWN };

void BatteryGauge::begin(const GaugeConfig& cfg) {
  _cfg = cfg;
  _capacity_uams = (int64_t)cfg.nominal_mah * UAMS_PER_MAH;
  _remaining_uams = 0;
  _has_estimate = false;
  _need_ocv_init = true;
  _refine_pending = false;
  _quiet_count = 0;
  _external = false;
  _full = _full_lost = false;
  _was_done = false;
  _done_ms = 0;
  _display = -1;
  _prev_display_load = _prev_gps_load = LOAD_UNKNOWN;

  _cal_state = CAL_IDLE;
  _cal_q_uams = 0;
  _cal_capacity_mah = 0;
  _cycles_x100 = 0;
  _cycle_pending_uams = 0;
  _low_count = 0;
  _shutdown = false;
  _needs_save = false;
  _save_failed = false;
  _save_backoff_ms = _save_wait_ms = 0;
}

void BatteryGauge::useCapacity(uint32_t mah) {
  int64_t old_mah = _capacity_uams / UAMS_PER_MAH;
  _capacity_uams = (int64_t)mah * UAMS_PER_MAH;
  if (old_mah > 0) _remaining_uams = _remaining_uams * mah / old_mah;
}

uint16_t BatteryGauge::ocvPermille(uint16_t mv) const {
  if (mv <= _cfg.cutoff_mv) return 0;
  uint16_t lo_mv = _cfg.cutoff_mv;
  for (int i = 0; i < 10; i++) {
    uint16_t hi_mv = OCV_TABLE_MV[i];
    if (mv < hi_mv) {
      return i * 100 + (uint32_t)(mv - lo_mv) * 100 / (hi_mv - lo_mv);
    }
    lo_mv = hi_mv;
  }
  return 1000;
}

int64_t BatteryGauge::ocvCharge(uint16_t mv) const {
  return _capacity_uams * ocvPermille(mv) / 1000;
}

int64_t BatteryGauge::modeledCharge(const GaugeInputs& in) const {
  return (int64_t)_cfg.idle_ua * in.elapsed_ms
       + (int64_t)_cfg.display_ua * in.display_on_ms
       + (int64_t)_cfg.gps_ua * in.gps_on_ms
       + (int64_t)_cfg.tx_ua * in.tx_ms;
}

bool BatteryGauge::loadChanged(uint32_t on_ms, uint32_t elapsed_ms, uint8_t& prev) const {
  uint8_t load = on_ms == 0 ? LOAD_OFF : (on_ms >= elapsed_ms ? LOAD_ON : LOAD_PARTIAL);
  bool changed = load == LOAD_PARTIAL || load != prev;
  prev = load;
  return changed;
}

void BatteryGauge::tick(const GaugeInputs& in) {
  _save_wait_ms = in.elapsed_ms >= _save_wait_ms ? 0 : _save_wait_ms - in.elapsed_ms;

  bool done = in.charger == CHARGER_DONE;
  if (done && _was_done) {
    uint64_t t = (uint64_t)_done_ms + in.elapsed_ms;
    _done_ms = t > _cfg.done_hold_ms ? _cfg.done_hold_ms : t;
  } else {
    _done_ms = 0;
  }
  _was_done = done;

  bool display_changed = loadChanged(in.display_on_ms, in.elapsed_ms, _prev_display_load);
  bool gps_changed = loadChanged(in.gps_on_ms, in.elapsed_ms, _prev_gps_load);

  bool was_external = _external;
  _external = in.vbus || in.charger == CHARGER_CHARGING || done;
  if (_external) {
    if (!was_external) foldCycles();
    tickExternal(in);
  } else {
    _cycle_pending_uams += modeledCharge(in);
    foldCycles();   // a reboot or power-off would otherwise lose the discharge since the last charge
    bool quiet = in.mv_valid && in.tx_ms == 0 && !display_changed && !gps_changed && in.charger != CHARGER_INVALID;
    tickDischarging(in, quiet);
  }
  tickCalibration(in);
  tickShutdown(in);
}

void BatteryGauge::tickExternal(const GaugeInputs& in) {
  _refine_pending = false;
  _quiet_count = 0;
  if (_full_lost) {
    _full = _full_lost = false;
    if (_display > 99) _display = 99;
  } else if (_full && in.charger != CHARGER_DONE) {
    _full_lost = true;   // DONE drops a few ms before VBUS on unplug, so only a loss still on VBUS a tick later counts
  }
  if (!_full && _done_ms >= _cfg.done_hold_ms) _full = true;

  if (_full) {
    _remaining_uams = _capacity_uams;
    _has_estimate = true;
    _need_ocv_init = false;
    _display = 100;
    return;
  }

  _need_ocv_init = true;
  if (!in.mv_valid) return;
  int16_t soc = ocvPermille(in.batt_mv) / 10;
  if (soc > 99) soc = 99;
  if (soc > _display) _display = soc;
  _remaining_uams = _capacity_uams * _display / 100;
  _has_estimate = true;
}

void BatteryGauge::tickDischarging(const GaugeInputs& in, bool quiet) {
  _full = _full_lost = false;

  if (!_has_estimate && !in.mv_valid) return;

  if (_need_ocv_init && in.mv_valid) {
    _remaining_uams = ocvCharge(in.batt_mv);
    _has_estimate = true;
    _need_ocv_init = false;
    _refine_pending = true;
    _quiet_count = 0;
  } else {
    _remaining_uams -= modeledCharge(in);
    if (_remaining_uams < 0) _remaining_uams = 0;

    if (_refine_pending) {
      _quiet_count = quiet ? _quiet_count + 1 : 0;
      if (_quiet_count >= GAUGE_QUIET_TICKS) {
        _remaining_uams = ocvCharge(in.batt_mv);
        _refine_pending = false;
      }
    }
  }

  int16_t soc = socPercent();
  if (_display < 0) {
    _display = soc > 99 ? 99 : soc;    // 100 % comes only from a debounced DONE
  } else if (soc < _display) {
    _display = soc;
  }
}

uint8_t BatteryGauge::socPercent() const {
  if (!_has_estimate || _capacity_uams <= 0) return 0;
  return _remaining_uams * 100 / _capacity_uams;
}

uint32_t BatteryGauge::remainingMah() const {
  return _remaining_uams / UAMS_PER_MAH;
}

void BatteryGauge::foldCycles() {
  int64_t unit = _capacity_uams / 100;
  if (unit <= 0 || _cycle_pending_uams < unit) return;
  uint32_t add = _cycle_pending_uams / unit;
  _cycles_x100 += add;
  _cycle_pending_uams -= add * unit;
  _needs_save = true;
}

void BatteryGauge::tickCalibration(const GaugeInputs& in) {
  switch (_cal_state) {
  case CAL_IDLE:
    if (_full) _cal_state = CAL_READY;
    break;
  case CAL_READY:
    if (!in.vbus) {
      _cal_state = CAL_DISCHARGING;
      _cal_q_uams = 0;
    } else if (!_full) {
      _cal_state = CAL_IDLE;
    }
    break;
  case CAL_DISCHARGING:
    if (in.vbus || in.charger == CHARGER_CHARGING || in.elapsed_ms > GAUGE_MAX_CAL_GAP_MS) {
      _cal_state = CAL_IDLE;
    } else {
      _cal_q_uams += modeledCharge(in);
    }
    break;
  }
}

void BatteryGauge::tickShutdown(const GaugeInputs& in) {
  if (_external) {
    _low_count = 0;
  } else if (in.mv_valid) {
    if (in.batt_mv >= _cfg.cutoff_mv) _low_count = 0;
    else if (_low_count < 255) _low_count++;
  }
  if (_shutdown || _low_count < _cfg.shutdown_debounce) return;

  _shutdown = true;
  foldCycles();
  if (_cal_state == CAL_DISCHARGING) finishCalibration();
}

void BatteryGauge::finishCalibration() {
  _cal_state = CAL_IDLE;
  uint32_t q = calibrationQMah();
  if (q * 2 < _cfg.nominal_mah || q > _cfg.nominal_mah * 2) return;
  _cal_capacity_mah = q;
  useCapacity(q);
  _needs_save = true;
}

bool BatteryGauge::saveDue() const {
  // a failing flash is retried with backoff, but never at the cost of the final save
  return _needs_save && (_save_wait_ms == 0 || _shutdown);
}

void BatteryGauge::saveDone(bool ok) {
  _save_failed = !ok;
  if (ok) {
    _needs_save = false;
    _save_backoff_ms = _save_wait_ms = 0;
    return;
  }

  _save_backoff_ms = _save_backoff_ms == 0 ? GAUGE_SAVE_RETRY_MS : _save_backoff_ms * 2;
  if (_save_backoff_ms > GAUGE_SAVE_RETRY_MAX_MS) _save_backoff_ms = GAUGE_SAVE_RETRY_MAX_MS;
  _save_wait_ms = _save_backoff_ms;
}

uint32_t BatteryGauge::calibrationQMah() const {
  return _cal_q_uams / UAMS_PER_MAH;
}

static uint32_t fnv1a(uint32_t h, uint32_t v) {
  for (int i = 0; i < 4; i++) {
    h ^= (v >> (8 * i)) & 0xFF;
    h *= 16777619u;
  }
  return h;
}

uint32_t BatteryGauge::configTag() const {
  uint32_t adc_bits;
  memcpy(&adc_bits, &_cfg.adc_multiplier, sizeof(adc_bits));
  uint32_t h = 2166136261u;
  h = fnv1a(h, _cfg.idle_ua);
  h = fnv1a(h, _cfg.display_ua);
  h = fnv1a(h, _cfg.gps_ua);
  h = fnv1a(h, _cfg.tx_ua);
  h = fnv1a(h, _cfg.nominal_mah);
  h = fnv1a(h, _cfg.cutoff_mv);
  h = fnv1a(h, _cfg.shutdown_debounce);
  h = fnv1a(h, _cfg.done_hold_ms);
  h = fnv1a(h, adc_bits);
  return h;
}

static uint32_t crc32(const uint8_t* data, int len) {
  uint32_t crc = 0xFFFFFFFF;
  for (int i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
  }
  return ~crc;
}

static void put32(uint8_t* dest, uint32_t v) {
  for (int i = 0; i < 4; i++) dest[i] = v >> (8 * i);
}

static uint32_t get32(const uint8_t* src) {
  return src[0] | (src[1] << 8) | (src[2] << 16) | ((uint32_t)src[3] << 24);
}

void BatteryGauge::saveState(uint8_t* dest) const {
  dest[0] = GAUGE_STATE_VERSION;
  put32(&dest[1], configTag());
  put32(&dest[5], _cal_capacity_mah);
  put32(&dest[9], _cycles_x100);
  put32(&dest[13], crc32(dest, 13));
}

void BatteryGauge::loadState(const uint8_t* src, int len) {
  if (len <= 0) return;   // nothing stored yet

  _needs_save = true;
  if (len != GAUGE_STATE_SIZE || src[0] != GAUGE_STATE_VERSION || get32(&src[13]) != crc32(src, 13)) return;

  _cycles_x100 = get32(&src[9]);
  if (get32(&src[1]) != configTag()) return;   // the capacity was counted by a different model

  _needs_save = false;
  _cal_capacity_mah = get32(&src[5]);
  if (_cal_capacity_mah > 0) useCapacity(_cal_capacity_mah);
}
