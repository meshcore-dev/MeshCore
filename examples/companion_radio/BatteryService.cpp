#if BATT_GAUGE

#include <Arduino.h>
#include "MyMesh.h"
#include "BatteryService.h"

#if !defined(BATT_CAPACITY_MAH) || !defined(BATT_I_IDLE_UA) || !defined(BATT_I_DISPLAY_UA) \
    || !defined(BATT_I_GPS_UA) || !defined(BATT_I_TX_UA) || !defined(AUTO_SHUTDOWN_MILLIVOLTS)
  #error "BATT_GAUGE needs BATT_CAPACITY_MAH, BATT_I_*_UA and AUTO_SHUTDOWN_MILLIVOLTS"
#endif

#define BATT_TICK_MILLIS         5000
#define BATT_SAMPLE_MILLIS       500
#define BATT_SHUTDOWN_DEBOUNCE   3
#define BATT_DONE_HOLD_MILLIS    (60 * 1000UL)

static ChargerStatus readChargerStatus() {
#if defined(PIN_BATT_DONE) && defined(PIN_BATT_CHGING)
  #if BATT_CHARGER_ACTIVE_LOW
  bool done = digitalRead(PIN_BATT_DONE) == LOW;
  bool charging = digitalRead(PIN_BATT_CHGING) == LOW;
  #else
  bool done = digitalRead(PIN_BATT_DONE) == HIGH;
  bool charging = digitalRead(PIN_BATT_CHGING) == HIGH;
  #endif
  if (done && charging) return CHARGER_INVALID;
  if (done) return CHARGER_DONE;
  if (charging) return CHARGER_CHARGING;
#endif
  return CHARGER_NEITHER;
}

void BatteryService::begin(DataStore& store, mesh::Dispatcher& dispatcher) {
  _store = &store;
  _dispatcher = &dispatcher;

#if defined(PIN_BATT_DONE) && defined(PIN_BATT_CHGING)
  pinMode(PIN_BATT_DONE, INPUT);
  pinMode(PIN_BATT_CHGING, INPUT);
#endif

  GaugeConfig cfg;
  cfg.idle_ua = BATT_I_IDLE_UA;
  cfg.display_ua = BATT_I_DISPLAY_UA;
  cfg.gps_ua = BATT_I_GPS_UA;
  cfg.tx_ua = BATT_I_TX_UA;
  cfg.nominal_mah = BATT_CAPACITY_MAH;
  cfg.cutoff_mv = AUTO_SHUTDOWN_MILLIVOLTS;
  cfg.shutdown_debounce = BATT_SHUTDOWN_DEBOUNCE;
  cfg.done_hold_ms = BATT_DONE_HOLD_MILLIS;
#ifdef ADC_MULTIPLIER
  cfg.adc_multiplier = ADC_MULTIPLIER;
#else
  cfg.adc_multiplier = 0;
#endif
  _gauge.begin(cfg);

  uint8_t buf[GAUGE_STATE_SIZE];
  _gauge.loadState(buf, _store->loadBatteryState(buf, sizeof(buf)));
  saveIfDue();

  uint32_t now = millis();
  _last_tick_ms = _last_sample_ms = now;
  _sum_mv = 0;
  _num_samples = 0;
  _filtered_mv = board.getBattMilliVolts();
  _charger = readChargerStatus();
  _last_airtime = _dispatcher->getTotalAirTime();
  _display_on = _gps_on = false;
  _display_since_ms = _gps_since_ms = now;
  _display_on_ms = _gps_on_ms = 0;
  trackLoads(now);
}

void BatteryService::sample(uint32_t now) {
  if (now - _last_sample_ms < BATT_SAMPLE_MILLIS) return;
  _last_sample_ms = now;

  // a TX sag would read as a low cell; only trust readings taken entirely in RX
  if (!radio_driver.isInRecvMode()) return;
  uint16_t mv = board.getBattMilliVolts();
  if (!radio_driver.isInRecvMode()) return;
  _sum_mv += mv;
  _num_samples++;
}

static void accumulate(bool on, bool& was_on, uint32_t& since_ms, uint32_t& on_ms, uint32_t now) {
  if (was_on) on_ms += now - since_ms;
  since_ms = now;
  was_on = on;
}

void BatteryService::trackLoads(uint32_t now) {
#ifdef DISPLAY_CLASS
  bool display_on = display.isOn();
#else
  bool display_on = false;
#endif
#if ENV_INCLUDE_GPS == 1
  LocationProvider* gps = sensors.getLocationProvider();
  bool gps_on = gps != NULL && gps->isActive();
#else
  bool gps_on = false;
#endif
  if (display_on != _display_on) accumulate(display_on, _display_on, _display_since_ms, _display_on_ms, now);
  if (gps_on != _gps_on) accumulate(gps_on, _gps_on, _gps_since_ms, _gps_on_ms, now);
}

void BatteryService::tick(uint32_t now) {
  accumulate(_display_on, _display_on, _display_since_ms, _display_on_ms, now);
  accumulate(_gps_on, _gps_on, _gps_since_ms, _gps_on_ms, now);

  GaugeInputs in;
  in.elapsed_ms = now - _last_tick_ms;
  in.mv_valid = _num_samples > 0;
  in.batt_mv = in.mv_valid ? _sum_mv / _num_samples : 0;
  in.vbus = board.isExternalPowered();
  in.charger = _charger = readChargerStatus();
  uint32_t airtime = _dispatcher->getTotalAirTime();
  in.tx_ms = airtime - _last_airtime;
  in.display_on_ms = _display_on_ms;
  in.gps_on_ms = _gps_on_ms;

  _gauge.tick(in);

  if (in.mv_valid) _filtered_mv = in.batt_mv;
  _last_tick_ms = now;
  _last_airtime = airtime;
  _sum_mv = 0;
  _num_samples = 0;
  _display_on_ms = _gps_on_ms = 0;

  saveIfDue();

#if BATT_GAUGE_LOG
  Serial.printf("BATT_GAUGE ms=%lu dt=%lu mV=%u valid=%u vbus=%u chg=%u tx=%lu disp=%lu gps=%lu"
                " soc=%u disp_pct=%d rem=%lu full=%u cal=%u calQ=%lu cap=%lu cyc=%lu shut=%u unsaved=%u savefail=%u\n",
    (unsigned long)now, (unsigned long)in.elapsed_ms, (unsigned)in.batt_mv, (unsigned)in.mv_valid,
    (unsigned)in.vbus, (unsigned)in.charger, (unsigned long)in.tx_ms, (unsigned long)in.display_on_ms,
    (unsigned long)in.gps_on_ms, (unsigned)_gauge.socPercent(), _gauge.displayPercent(),
    (unsigned long)_gauge.remainingMah(), (unsigned)_gauge.isFull(), (unsigned)_gauge.calState(),
    (unsigned long)_gauge.calibrationQMah(),
    (unsigned long)_gauge.calibratedMah(), (unsigned long)_gauge.cyclesX100(), (unsigned)_gauge.shutdownNow(),
    (unsigned)_gauge.needsSave(), (unsigned)_gauge.saveFailed());
#endif
}

void BatteryService::saveIfDue() {
  if (!_gauge.saveDue()) return;
  uint8_t buf[GAUGE_STATE_SIZE];
  _gauge.saveState(buf);
  _gauge.saveDone(_store->saveBatteryState(buf, sizeof(buf)));
}

void BatteryService::addTelemetry(CayenneLPP& lpp) const {
  lpp.addVoltage(TELEM_CHANNEL_SELF, (float)_filtered_mv / 1000.0f);
  int pct = percent();
  if (pct >= 0) lpp.addPercentage(TELEM_CHANNEL_SELF, pct);
}

void BatteryService::loop() {
  uint32_t now = millis();
  sample(now);
  trackLoads(now);
  if (now - _last_tick_ms >= BATT_TICK_MILLIS) tick(now);
}

#endif
