#include <gtest/gtest.h>
#include <vector>

#include <cmath>
#include <cstring>
#include "helpers/BatteryGauge.h"

static const uint32_t TICK_MS = 5000;
static const uint32_t HOLD_MS = 10 * 60 * 1000;
static const uint16_t CUTOFF_MV = 3300;

static GaugeConfig modelConfig(uint32_t nominal_mah = 2000) {
  GaugeConfig c;
  c.idle_ua = 8000;
  c.display_ua = 12000;
  c.gps_ua = 25000;
  c.tx_ua = 110000;
  c.nominal_mah = nominal_mah;
  c.cutoff_mv = CUTOFF_MV;
  c.shutdown_debounce = 3;
  c.done_hold_ms = HOLD_MS;
  c.adc_multiplier = 2.0f;
  return c;
}

struct SimCurrents {
  double idle_ua = 8000, display_ua = 12000, gps_ua = 25000, tx_ua = 110000;
};

// the cell as it really is, independently mis-settable against the gauge model
class SimBattery {
  static constexpr double OCV_MV[11] = { 0, 3670, 3730, 3770, 3800, 3840, 3880, 3950, 4020, 4110, 4200 };
  double _capacity_uams;
  double _remaining_uams;

public:
  SimCurrents cur;
  double empty_mv = CUTOFF_MV;
  double sag_mohm = 0;   // sag from load above the idle (RX) baseline
  double ocv_offset_mv = 0;
  bool display = false, gps = false, vbus = false;
  ChargerStatus charger = CHARGER_NEITHER;
  uint32_t tx_ms = 0;
  bool adc_ok = true;
  int noise_mv = 0;

  SimBattery(double capacity_mah, double soc) : _capacity_uams(capacity_mah * 3.6e9), _remaining_uams(soc * capacity_mah * 3.6e9) { }

  double soc() const { return _remaining_uams / _capacity_uams; }
  void setSoc(double soc) { _remaining_uams = soc * _capacity_uams; }

  double ocv() const {
    double x = soc() * 10;
    if (x <= 0) return empty_mv;
    if (x >= 10) return OCV_MV[10];
    int i = (int)x;
    double lo = i == 0 ? empty_mv : OCV_MV[i];
    return lo + (OCV_MV[i + 1] - lo) * (x - i) + ocv_offset_mv;
  }

  GaugeInputs step(uint32_t ms) {
    double steady_ua = cur.idle_ua + (display ? cur.display_ua : 0) + (gps ? cur.gps_ua : 0);
    if (!vbus && charger != CHARGER_CHARGING && charger != CHARGER_DONE) {
      _remaining_uams -= steady_ua * ms + cur.tx_ua * tx_ms;
      if (_remaining_uams < 0) _remaining_uams = 0;
    }
    GaugeInputs in;
    in.elapsed_ms = ms;
    in.batt_mv = (uint16_t)lround(ocv() - (steady_ua - cur.idle_ua) * sag_mohm / 1e6 + noise_mv);
    in.mv_valid = adc_ok;
    in.vbus = vbus;
    in.charger = charger;
    in.tx_ms = tx_ms;
    in.display_on_ms = display ? ms : 0;
    in.gps_on_ms = gps ? ms : 0;
    return in;
  }
};

constexpr double SimBattery::OCV_MV[11];

static void run(BatteryGauge& g, SimBattery& b, int ticks) {
  for (int i = 0; i < ticks; i++) g.tick(b.step(TICK_MS));
}

static void chargeToFullAndUnplug(BatteryGauge& g, SimBattery& b) {
  b.vbus = true;
  b.charger = CHARGER_DONE;
  b.setSoc(1.0);
  run(g, b, HOLD_MS / TICK_MS + 1);
  b.vbus = false;
  b.charger = CHARGER_NEITHER;
}

TEST(BatteryGaugeOcv, ZeroPercentIsTheCutoff) {
  BatteryGauge g;
  g.begin(modelConfig());
  EXPECT_EQ(0, g.ocvPermille(CUTOFF_MV));
  EXPECT_EQ(0, g.ocvPermille(3000));
  EXPECT_EQ(500, g.ocvPermille(3840));
  EXPECT_EQ(1000, g.ocvPermille(4200));
  EXPECT_EQ(1000, g.ocvPermille(4300));
  EXPECT_EQ(50, g.ocvPermille((CUTOFF_MV + 3670) / 2));
}

TEST(BatteryGaugeOcv, NoEstimateUntilFirstValidVoltage) {
  BatteryGauge g;
  g.begin(modelConfig());
  SimBattery b(2000, 0.5);
  b.adc_ok = false;
  run(g, b, 3);
  EXPECT_FALSE(g.hasEstimate());
  EXPECT_EQ(-1, g.displayPercent());

  b.adc_ok = true;
  run(g, b, 1);
  EXPECT_TRUE(g.hasEstimate());
  EXPECT_NEAR(50, g.socPercent(), 1);
}

TEST(BatteryGaugeIntegration, AdcRejectedDuringTxStillIntegrates) {
  BatteryGauge with_adc, without_adc;
  with_adc.begin(modelConfig());
  without_adc.begin(modelConfig());
  SimBattery a(2000, 1.0), b(2000, 1.0);
  chargeToFullAndUnplug(with_adc, a);
  chargeToFullAndUnplug(without_adc, b);

  a.tx_ms = b.tx_ms = 1500;
  b.adc_ok = false;
  run(with_adc, a, 720);
  run(without_adc, b, 720);

  // 1 h idle 8 mA + 720 * 1.5 s at 110 mA = 8 + 33 mAh
  EXPECT_EQ(2000 - 41, without_adc.remainingMah());
  EXPECT_EQ(with_adc.remainingMah(), without_adc.remainingMah());
}

TEST(BatteryGaugeIntegration, AdcRejectedAfterUnplugBeforeDoneStillIntegrates) {
  BatteryGauge g;
  g.begin(modelConfig());
  SimBattery b(2000, 0.5);
  run(g, b, 1);

  b.vbus = true;
  b.charger = CHARGER_CHARGING;
  b.setSoc(0.9);
  run(g, b, 1);
  EXPECT_EQ(1800u, g.remainingMah());

  b.vbus = false;
  b.charger = CHARGER_NEITHER;
  b.adc_ok = false;
  run(g, b, 720);
  EXPECT_EQ(1800u - 8, g.remainingMah());
}

TEST(BatteryGaugeIntegration, LongGapIntegratesLikeManyTicks) {
  BatteryGauge ticked, gapped;
  ticked.begin(modelConfig());
  gapped.begin(modelConfig());
  SimBattery a(2000, 1.0), b(2000, 1.0);
  chargeToFullAndUnplug(ticked, a);
  chargeToFullAndUnplug(gapped, b);

  a.display = b.display = true;
  run(ticked, a, 720);
  gapped.tick(b.step(720 * TICK_MS));
  EXPECT_EQ(2000 - 20, ticked.remainingMah());
  EXPECT_EQ(ticked.remainingMah(), gapped.remainingMah());
}

TEST(BatteryGaugeIntegration, HugeGapClampsAtEmptyWithoutWrapping) {
  BatteryGauge g;
  g.begin(modelConfig());
  SimBattery b(2000, 1.0);
  chargeToFullAndUnplug(g, b);

  b.gps = b.display = true;
  g.tick(b.step(0xFFFFFFFFu));
  EXPECT_EQ(0u, g.remainingMah());
  EXPECT_EQ(0, g.socPercent());
  EXPECT_EQ(0, g.displayPercent());
}

TEST(BatteryGaugeModel, CommonFactorErrorGivesCorrectSoc) {
  // model currents 25 % high across the board; the calibrated capacity absorbs the same factor
  BatteryGauge g;
  g.begin(modelConfig(2500));
  SimBattery b(2000, 1.0);
  b.cur.idle_ua = 8000 / 1.25;
  b.cur.display_ua = 12000 / 1.25;
  b.cur.gps_ua = 25000 / 1.25;
  b.cur.tx_ua = 110000 / 1.25;
  chargeToFullAndUnplug(g, b);

  for (int i = 0; b.soc() > 0.02; i++) {
    b.display = (i / 60) % 3 == 0;
    b.gps = (i / 200) % 4 == 0;
    b.tx_ms = i % 30 == 0 ? 400 : 0;
    g.tick(b.step(TICK_MS));
    ASSERT_NEAR(b.soc() * 100, g.socPercent(), 1.0) << "tick " << i;
  }
}

TEST(BatteryGaugeModel, WorkloadMixChangeErrorIsBounded) {
  // calibrated with the display off; display current overestimated by 25 %,
  // so with the display on all the time the modeled draw is 23 mA for a true 20 mA
  GaugeConfig c = modelConfig();
  c.display_ua = 15000;
  BatteryGauge g;
  g.begin(c);
  SimBattery b(2000, 1.0);
  chargeToFullAndUnplug(g, b);

  b.display = true;
  double worst = 0;
  while (b.soc() > 0.2) {
    g.tick(b.step(TICK_MS));
    double err = b.soc() * 100 - g.socPercent();
    double bound = 15.0 * (1 - b.soc()) + 1;
    ASSERT_LE(fabs(err), bound) << "true soc " << b.soc();
    if (err > worst) worst = err;
  }
  EXPECT_GT(worst, 10.0);
}

TEST(BatteryGaugeDisplay, NeverRisesWhileDischarging) {
  // boot sample taken under heavy load through a large internal resistance reads low
  BatteryGauge g;
  g.begin(modelConfig());
  SimBattery b(2000, 0.6);
  b.sag_mohm = 3000;
  b.display = b.gps = true;
  run(g, b, 1);
  int boot_display = g.displayPercent();
  EXPECT_LT(boot_display, 50);

  b.display = b.gps = false;
  b.noise_mv = 30;
  int prev = boot_display;
  for (int i = 0; i < 40; i++) {
    b.noise_mv = (i % 2) ? 30 : -30;
    run(g, b, 1);
    EXPECT_LE(g.displayPercent(), prev);
    prev = g.displayPercent();
  }
  EXPECT_GT(g.socPercent(), boot_display);
}

TEST(BatteryGaugeDisplay, ChargingNonDecreasingAndCappedUntilDebouncedDone) {
  BatteryGauge g;
  g.begin(modelConfig());
  SimBattery b(2000, 0.4);
  b.vbus = true;
  b.charger = CHARGER_CHARGING;

  int prev = -1;
  for (int i = 0; i <= 60; i++) {
    b.setSoc(0.4 + 0.6 * i / 60.0);
    b.noise_mv = (i % 2) ? 40 : -40;
    run(g, b, 1);
    EXPECT_GE(g.displayPercent(), prev);
    EXPECT_LE(g.displayPercent(), 99);
    prev = g.displayPercent();
  }
  EXPECT_EQ(99, g.displayPercent());

  // DONE shorter than the hold time, then back to CHARGING
  b.charger = CHARGER_DONE;
  run(g, b, HOLD_MS / TICK_MS - 1);
  b.charger = CHARGER_CHARGING;
  run(g, b, 1);
  b.charger = CHARGER_DONE;
  run(g, b, HOLD_MS / TICK_MS - 1);
  EXPECT_EQ(99, g.displayPercent());
  EXPECT_FALSE(g.isFull());

  run(g, b, 2);
  EXPECT_TRUE(g.isFull());
  EXPECT_EQ(100, g.displayPercent());
}

TEST(BatteryGaugeDisplay, ProvisionalEstimateNeverShowsFull) {
  BatteryGauge g;
  g.begin(modelConfig());
  SimBattery b(2000, 1.0);
  run(g, b, 1);
  EXPECT_EQ(100, g.socPercent());
  EXPECT_EQ(99, g.displayPercent());
}

TEST(BatteryGaugeCharger, NeitherIsNeverDone) {
  BatteryGauge g;
  g.begin(modelConfig());
  SimBattery b(2000, 0.8);
  b.charger = CHARGER_NEITHER;
  run(g, b, HOLD_MS / TICK_MS * 2);
  EXPECT_FALSE(g.isFull());
  EXPECT_FALSE(g.isExternallyPowered());
  EXPECT_NEAR(b.soc() * 100, g.socPercent(), 1);
}

TEST(BatteryGaugeCharger, InvalidInterruptsDoneDebounce) {
  BatteryGauge g;
  g.begin(modelConfig());
  SimBattery b(2000, 1.0);
  b.vbus = true;
  for (int round = 0; round < 3; round++) {
    b.charger = CHARGER_DONE;
    run(g, b, HOLD_MS / TICK_MS - 1);
    b.charger = CHARGER_INVALID;
    run(g, b, 1);
  }
  EXPECT_FALSE(g.isFull());
}

TEST(BatteryGaugeCharger, InvalidWithoutVbusStillIntegrates) {
  BatteryGauge g;
  g.begin(modelConfig());
  SimBattery b(2000, 1.0);
  chargeToFullAndUnplug(g, b);

  b.charger = CHARGER_INVALID;
  b.display = true;
  run(g, b, 720);
  EXPECT_FALSE(g.isExternallyPowered());
  EXPECT_EQ(2000 - 20, g.remainingMah());
}

TEST(BatteryGaugeRefine, RefinedOnceAfterQuietWindow) {
  BatteryGauge g;
  g.begin(modelConfig());
  SimBattery b(2000, 0.6);
  b.sag_mohm = 3000;
  b.display = b.gps = true;
  run(g, b, 1);
  int provisional = g.socPercent();
  EXPECT_LT(provisional, 50);

  b.display = b.gps = false;
  run(g, b, GAUGE_QUIET_TICKS);   // the first tick after the load change is not quiet
  EXPECT_LE(g.socPercent(), provisional);

  run(g, b, 1);
  EXPECT_NEAR(b.soc() * 100, g.socPercent(), 2);

  // later quiet windows are ignored: a voltage jump does not move the estimate
  int refined = g.socPercent();
  b.ocv_offset_mv = 150;
  run(g, b, GAUGE_QUIET_TICKS * 3);
  EXPECT_NEAR(refined, g.socPercent(), 1);
}

TEST(BatteryGaugeRefine, QuietWindowResetByTxRejectedSampleOrInvalidCharger) {
  BatteryGauge g;
  g.begin(modelConfig());
  SimBattery b(2000, 0.6);
  b.sag_mohm = 3000;
  b.display = b.gps = true;
  run(g, b, 1);
  int provisional = g.socPercent();
  b.display = b.gps = false;
  run(g, b, 1);

  for (int i = 0; i < 3; i++) {
    run(g, b, GAUGE_QUIET_TICKS - 1);
    if (i == 0) b.tx_ms = 300;
    if (i == 1) b.adc_ok = false;
    if (i == 2) b.charger = CHARGER_INVALID;
    run(g, b, 1);
    b.tx_ms = 0;
    b.adc_ok = true;
    b.charger = CHARGER_NEITHER;
    EXPECT_LE(g.socPercent(), provisional) << "interruption " << i;
  }
  run(g, b, GAUGE_QUIET_TICKS);
  EXPECT_NEAR(b.soc() * 100, g.socPercent(), 2);
}

TEST(BatteryGaugeRefine, UnplugBeforeDoneStartsProvisional) {
  BatteryGauge g;
  g.begin(modelConfig());
  SimBattery b(2000, 0.3);
  run(g, b, 1);

  b.vbus = true;
  b.charger = CHARGER_CHARGING;
  b.setSoc(0.7);
  run(g, b, 10);
  EXPECT_TRUE(g.isExternallyPowered());

  b.vbus = false;
  b.charger = CHARGER_NEITHER;
  run(g, b, 1);
  EXPECT_FALSE(g.isExternallyPowered());
  EXPECT_NEAR(70, g.socPercent(), 1);
  EXPECT_LE(g.displayPercent(), 99);
}

static void feed(BatteryGauge& g, int ticks, bool vbus, ChargerStatus charger, uint32_t ms = TICK_MS, uint16_t mv = 3900, bool valid = true) {
  GaugeInputs in = {};
  in.elapsed_ms = ms;
  in.batt_mv = mv;
  in.mv_valid = valid;
  in.vbus = vbus;
  in.charger = charger;
  for (int i = 0; i < ticks; i++) g.tick(in);
}

static void toReady(BatteryGauge& g) {
  feed(g, HOLD_MS / TICK_MS + 1, true, CHARGER_DONE);
  ASSERT_EQ(CAL_READY, g.calState());
}

// full-to-shutdown discharge at 60 s ticks against a cell whose true currents are the model's / scale
static void runCalibration(BatteryGauge& g, double true_mah, double scale = 1.0) {
  SimBattery b(true_mah, 1.0);
  b.empty_mv = 3200;
  b.cur.idle_ua /= scale;
  b.cur.display_ua /= scale;
  b.cur.gps_ua /= scale;
  b.cur.tx_ua /= scale;
  b.vbus = true;
  b.charger = CHARGER_DONE;
  run(g, b, HOLD_MS / TICK_MS + 1);
  ASSERT_EQ(CAL_READY, g.calState());
  b.vbus = false;
  b.charger = CHARGER_NEITHER;
  b.display = b.gps = true;
  for (int i = 0; i < 100000 && !g.shutdownNow(); i++) g.tick(b.step(60000));
  ASSERT_TRUE(g.shutdownNow());
}

static void reboot(BatteryGauge& g, BatteryGauge& rebooted) {
  uint8_t blob[GAUGE_STATE_SIZE];
  g.saveState(blob);
  rebooted.begin(modelConfig());
  rebooted.loadState(blob, sizeof(blob));
}

TEST(BatteryGaugeCal, DoneBounceRestartsHold) {
  BatteryGauge g;
  g.begin(modelConfig());
  feed(g, HOLD_MS / TICK_MS - 1, true, CHARGER_DONE);
  feed(g, 1, true, CHARGER_CHARGING);
  feed(g, HOLD_MS / TICK_MS - 1, true, CHARGER_DONE);
  EXPECT_EQ(CAL_IDLE, g.calState());
  feed(g, 2, true, CHARGER_DONE);
  EXPECT_EQ(CAL_READY, g.calState());
  EXPECT_FALSE(g.needsSave());
}

TEST(BatteryGaugeCal, UnplugBeforeFullStartsNoRun) {
  BatteryGauge g;
  g.begin(modelConfig());
  feed(g, HOLD_MS / TICK_MS - 1, true, CHARGER_DONE);
  feed(g, 10, false, CHARGER_NEITHER);
  EXPECT_EQ(CAL_IDLE, g.calState());
}

TEST(BatteryGaugeCal, DoneLostInReadyWithVbusPresentDisarms) {
  BatteryGauge g;
  g.begin(modelConfig());
  toReady(g);
  feed(g, 1, true, CHARGER_CHARGING);
  EXPECT_EQ(CAL_READY, g.calState());
  EXPECT_TRUE(g.isFull());
  feed(g, 1, true, CHARGER_CHARGING);
  EXPECT_EQ(CAL_IDLE, g.calState());
  EXPECT_FALSE(g.isFull());
  EXPECT_EQ(99, g.displayPercent());

  feed(g, HOLD_MS / TICK_MS + 1, true, CHARGER_DONE);
  ASSERT_EQ(CAL_READY, g.calState());
  feed(g, 1, true, CHARGER_NEITHER);
  feed(g, 1, true, CHARGER_DONE);
  EXPECT_EQ(CAL_IDLE, g.calState());
  EXPECT_FALSE(g.needsSave());
}

TEST(BatteryGaugeCal, FullIsShownOnlyWhileArmed) {
  BatteryGauge g;
  g.begin(modelConfig());
  toReady(g);
  feed(g, 2, true, CHARGER_CHARGING);
  feed(g, 1, true, CHARGER_DONE);
  EXPECT_FALSE(g.isFull());
  EXPECT_LT(g.displayPercent(), 100);
  feed(g, 1, false, CHARGER_NEITHER);
  EXPECT_EQ(CAL_IDLE, g.calState());
}

TEST(BatteryGaugeCal, UnplugWithDoneAndVbusInSameTick) {
  BatteryGauge g;
  g.begin(modelConfig());
  toReady(g);
  feed(g, 1, false, CHARGER_NEITHER);
  EXPECT_EQ(CAL_DISCHARGING, g.calState());
  feed(g, 720, false, CHARGER_NEITHER);
  EXPECT_EQ(8u, g.calibrationQMah());
}

TEST(BatteryGaugeCal, UnplugWithDoneDroppingFirst) {
  BatteryGauge g;
  g.begin(modelConfig());
  toReady(g);
  feed(g, 1, true, CHARGER_NEITHER);
  EXPECT_EQ(CAL_READY, g.calState());
  feed(g, 1, false, CHARGER_NEITHER);
  EXPECT_EQ(CAL_DISCHARGING, g.calState());
}

TEST(BatteryGaugeCal, UnplugWithVbusDroppingFirst) {
  BatteryGauge g;
  g.begin(modelConfig());
  toReady(g);
  feed(g, 1, false, CHARGER_DONE);
  EXPECT_EQ(CAL_DISCHARGING, g.calState());
  feed(g, 720, false, CHARGER_NEITHER);
  EXPECT_EQ(CAL_DISCHARGING, g.calState());
  EXPECT_EQ(8u, g.calibrationQMah());
}

TEST(BatteryGaugeCal, LongReadyDwellThenUnplug) {
  BatteryGauge g;
  g.begin(modelConfig());
  toReady(g);
  feed(g, 3 * 24 * 6, true, CHARGER_DONE, 600000);
  EXPECT_EQ(CAL_READY, g.calState());
  feed(g, 1, false, CHARGER_NEITHER);
  EXPECT_EQ(CAL_DISCHARGING, g.calState());
  EXPECT_EQ(0u, g.calibrationQMah());
}

TEST(BatteryGaugeCal, ChargingWithoutVbusEndsRun) {
  BatteryGauge g;
  g.begin(modelConfig());
  toReady(g);
  feed(g, 10, false, CHARGER_NEITHER);
  feed(g, 1, false, CHARGER_CHARGING);
  EXPECT_EQ(CAL_IDLE, g.calState());
}

TEST(BatteryGaugeCal, ReplugEndsRun) {
  BatteryGauge g;
  g.begin(modelConfig());
  toReady(g);
  feed(g, 10, false, CHARGER_NEITHER);
  feed(g, 1, true, CHARGER_NEITHER);
  EXPECT_EQ(CAL_IDLE, g.calState());
  feed(g, 10, false, CHARGER_NEITHER);
  EXPECT_EQ(CAL_IDLE, g.calState());
}

TEST(BatteryGaugeCal, TickGapOverSixtySecondsEndsRun) {
  BatteryGauge g;
  g.begin(modelConfig());
  toReady(g);
  feed(g, 1, false, CHARGER_NEITHER);
  feed(g, 1, false, CHARGER_NEITHER, 60000);
  EXPECT_EQ(CAL_DISCHARGING, g.calState());
  feed(g, 1, false, CHARGER_NEITHER, 60001);
  EXPECT_EQ(CAL_IDLE, g.calState());
}

TEST(BatteryGaugeCal, InterruptedRunKeepsPreviousCapacity) {
  BatteryGauge g;
  g.begin(modelConfig());
  runCalibration(g, 2000, 1.25);
  uint32_t cap = g.calibratedMah();
  ASSERT_GT(cap, 0u);

  BatteryGauge rebooted;
  reboot(g, rebooted);
  toReady(rebooted);
  feed(rebooted, 9000, false, CHARGER_NEITHER, 60000);   // 1200 mAh at 8 mA, within the accepted range
  ASSERT_GE(rebooted.calibrationQMah(), 1000u);
  feed(rebooted, 1, true, CHARGER_CHARGING);
  EXPECT_EQ(cap, rebooted.calibratedMah());

  toReady(rebooted);
  feed(rebooted, 9000, false, CHARGER_NEITHER, 60000);
  BatteryGauge again;
  reboot(rebooted, again);
  EXPECT_EQ(CAL_IDLE, again.calState());
  EXPECT_EQ(cap, again.calibratedMah());
}

TEST(BatteryGaugeCal, CommonFactorRunLearnsScaledCapacity) {
  BatteryGauge g;
  g.begin(modelConfig());
  runCalibration(g, 2000, 1.25);
  EXPECT_EQ(CAL_IDLE, g.calState());
  EXPECT_GE(g.calibratedMah(), 2400u);
  EXPECT_LE(g.calibratedMah(), 2500u);
}

TEST(BatteryGaugeCal, LearnedCapacityIsSavedAtShutdown) {
  BatteryGauge g;
  g.begin(modelConfig());
  toReady(g);
  feed(g, 15000, false, CHARGER_NEITHER, 60000);   // 2000 mAh at 8 mA
  g.saveDone(true);
  feed(g, 3, false, CHARGER_NEITHER, TICK_MS, CUTOFF_MV - 100);
  ASSERT_TRUE(g.shutdownNow());
  EXPECT_GE(g.calibratedMah(), 1999u);   // the unplug tick itself is not counted
  EXPECT_TRUE(g.saveDue());
}

TEST(BatteryGaugeCal, NextFullRunReplacesCapacity) {
  BatteryGauge g;
  g.begin(modelConfig());
  runCalibration(g, 2000, 1.25);
  ASSERT_GE(g.calibratedMah(), 2400u);

  BatteryGauge rebooted;
  reboot(g, rebooted);
  runCalibration(rebooted, 1600);
  EXPECT_GE(rebooted.calibratedMah(), 1550u);
  EXPECT_LE(rebooted.calibratedMah(), 1600u);
}

TEST(BatteryGaugeCal, RawQIsNotClampedBySoc) {
  BatteryGauge g;
  g.begin(modelConfig(1000));
  runCalibration(g, 1500);
  EXPECT_EQ(0, g.socPercent());
  EXPECT_GE(g.calibratedMah(), 1450u);
  EXPECT_LE(g.calibratedMah(), 1500u);
}

TEST(BatteryGaugeCal, ResultBelowHalfNominalRejected) {
  BatteryGauge g;
  g.begin(modelConfig());
  runCalibration(g, 800);
  EXPECT_EQ(CAL_IDLE, g.calState());
  EXPECT_EQ(0u, g.calibratedMah());
  EXPECT_GE(g.calibrationQMah(), 750u);
}

TEST(BatteryGaugeCal, ResultAboveTwiceNominalRejected) {
  BatteryGauge g;
  g.begin(modelConfig(1000));
  runCalibration(g, 2500);
  EXPECT_EQ(CAL_IDLE, g.calState());
  EXPECT_EQ(0u, g.calibratedMah());
}

TEST(BatteryGaugeCal, RejectedRunKeepsPreviousCapacity) {
  BatteryGauge g;
  g.begin(modelConfig());
  runCalibration(g, 2000);
  uint32_t cap = g.calibratedMah();
  ASSERT_GT(cap, 0u);

  BatteryGauge rebooted;
  reboot(g, rebooted);
  runCalibration(rebooted, 800);
  EXPECT_EQ(cap, rebooted.calibratedMah());
}

static void beginWithCorruptState(BatteryGauge& g) {
  g.begin(modelConfig());
  uint8_t junk[GAUGE_STATE_SIZE] = { 99 };
  g.loadState(junk, sizeof(junk));
}

TEST(BatteryGaugeSave, FailedSavesBackOffAndCap) {
  BatteryGauge g;
  beginWithCorruptState(g);
  uint32_t now = 0, last = 0;
  std::vector<uint32_t> gaps;
  for (int i = 0; i < 2 * 3600 * 1000 / TICK_MS; i++) {
    if (g.saveDue()) {
      if (now > 0) gaps.push_back(now - last);
      last = now;
      g.saveDone(false);
    }
    feed(g, 1, false, CHARGER_NEITHER);
    now += TICK_MS;
  }
  std::vector<uint32_t> expected = { 30000, 60000, 120000, 240000, 480000, 600000, 600000 };
  ASSERT_GE(gaps.size(), expected.size());
  for (size_t i = 0; i < expected.size(); i++) EXPECT_EQ(expected[i], gaps[i]) << "retry " << i;
  EXPECT_TRUE(g.needsSave());
}

TEST(BatteryGaugeSave, SuccessResetsBackoff) {
  BatteryGauge g;
  beginWithCorruptState(g);
  g.saveDone(false);
  EXPECT_FALSE(g.saveDue());
  feed(g, 6, false, CHARGER_NEITHER);
  ASSERT_TRUE(g.saveDue());
  g.saveDone(true);
  EXPECT_FALSE(g.needsSave());
  EXPECT_FALSE(g.saveFailed());

  feed(g, 1, false, CHARGER_NEITHER, 450000000);
  feed(g, 1, true, CHARGER_CHARGING);
  ASSERT_TRUE(g.needsSave());
  EXPECT_TRUE(g.saveDue());
}

TEST(BatteryGaugeSave, FinalSaveBypassesActiveBackoff) {
  BatteryGauge g;
  beginWithCorruptState(g);
  g.saveDone(false);
  ASSERT_FALSE(g.saveDue());
  feed(g, 3, false, CHARGER_NEITHER, TICK_MS, CUTOFF_MV - 100);
  ASSERT_TRUE(g.shutdownNow());
  EXPECT_TRUE(g.saveDue());
}

TEST(BatteryGaugeShutdown, SingleSagDoesNotTrigger) {
  BatteryGauge g;
  g.begin(modelConfig());
  for (int i = 0; i < 20; i++) {
    feed(g, 1, false, CHARGER_NEITHER, TICK_MS, 3250);
    feed(g, 1, false, CHARGER_NEITHER, TICK_MS, 3600);
  }
  EXPECT_FALSE(g.shutdownNow());

  feed(g, 2, false, CHARGER_NEITHER, TICK_MS, 3250);
  feed(g, 1, true, CHARGER_CHARGING, TICK_MS, 3250);
  feed(g, 2, false, CHARGER_NEITHER, TICK_MS, 3250);
  EXPECT_FALSE(g.shutdownNow());
}

TEST(BatteryGaugeShutdown, ConsecutiveValidReadingsTrigger) {
  BatteryGauge g;
  g.begin(modelConfig());
  feed(g, 2, false, CHARGER_NEITHER, TICK_MS, 3250);
  feed(g, 3, false, CHARGER_NEITHER, TICK_MS, 3600, false);
  EXPECT_FALSE(g.shutdownNow());
  feed(g, 1, false, CHARGER_NEITHER, TICK_MS, 3250);
  EXPECT_TRUE(g.shutdownNow());
}

TEST(BatteryGaugeCycles, CountsEquivalentCyclesAcrossDischarges) {
  BatteryGauge g;
  g.begin(modelConfig());
  for (int i = 0; i < 2; i++) {
    g.saveDone(true);
    feed(g, 1, false, CHARGER_NEITHER, 450000000);   // 1000 mAh at 8 mA
    EXPECT_EQ((i + 1) * 50u, g.cyclesX100());
    EXPECT_TRUE(g.needsSave());
    feed(g, 1, true, CHARGER_CHARGING);
    EXPECT_EQ((i + 1) * 50u, g.cyclesX100());
  }
}

TEST(BatteryGaugeCycles, DischargeSurvivesRebootWithoutCharging) {
  BatteryGauge g;
  g.begin(modelConfig());
  for (int i = 0; i < 1000; i++) {
    feed(g, 1, false, CHARGER_NEITHER, 450000);   // 1 mAh at 8 mA
  }
  uint8_t blob[GAUGE_STATE_SIZE];
  g.saveState(blob);

  BatteryGauge rebooted;
  rebooted.begin(modelConfig());
  rebooted.loadState(blob, sizeof(blob));
  EXPECT_EQ(50u, rebooted.cyclesX100());
}

TEST(BatteryGaugeState, RoundTrip) {
  BatteryGauge g;
  g.begin(modelConfig());
  runCalibration(g, 2000);
  feed(g, 1, true, CHARGER_CHARGING);
  feed(g, 1, false, CHARGER_NEITHER, 450000000);
  feed(g, 1, true, CHARGER_CHARGING);
  uint8_t blob[GAUGE_STATE_SIZE];
  g.saveState(blob);

  BatteryGauge loaded;
  loaded.begin(modelConfig());
  loaded.loadState(blob, sizeof(blob));
  EXPECT_EQ(CAL_IDLE, loaded.calState());
  EXPECT_EQ(g.calibratedMah(), loaded.calibratedMah());
  EXPECT_EQ(g.cyclesX100(), loaded.cyclesX100());
  EXPECT_FALSE(loaded.needsSave());

  feed(loaded, HOLD_MS / TICK_MS + 1, true, CHARGER_DONE);
  EXPECT_EQ(g.calibratedMah(), loaded.remainingMah());
}

TEST(BatteryGaugeState, NothingStoredIsFresh) {
  BatteryGauge g;
  g.begin(modelConfig());
  g.loadState(nullptr, 0);
  EXPECT_EQ(CAL_IDLE, g.calState());
  EXPECT_EQ(0u, g.calibratedMah());
  EXPECT_FALSE(g.needsSave());
}

TEST(BatteryGaugeState, CorruptOrShortBlobFallsBackToNominal) {
  BatteryGauge src;
  src.begin(modelConfig());
  runCalibration(src, 2000, 1.25);
  uint8_t blob[GAUGE_STATE_SIZE];
  src.saveState(blob);

  for (int variant = 0; variant < 3; variant++) {
    uint8_t copy[GAUGE_STATE_SIZE];
    memcpy(copy, blob, sizeof(copy));
    int len = sizeof(copy);
    if (variant == 0) copy[5] ^= 0x01;
    if (variant == 1) len = 10;
    if (variant == 2) copy[0] = 99;

    BatteryGauge g;
    g.begin(modelConfig());
    g.loadState(copy, len);
    EXPECT_EQ(0u, g.calibratedMah()) << "variant " << variant;
    EXPECT_EQ(0u, g.cyclesX100());
    EXPECT_TRUE(g.needsSave());
    feed(g, HOLD_MS / TICK_MS + 1, true, CHARGER_DONE);
    EXPECT_EQ(2000u, g.remainingMah());
  }
}

TEST(BatteryGaugeState, ConfigChangeInvalidatesCalibration) {
  BatteryGauge src;
  src.begin(modelConfig());
  runCalibration(src, 2000, 1.25);
  uint8_t blob[GAUGE_STATE_SIZE];
  src.saveState(blob);

  GaugeConfig changed = modelConfig();
  changed.display_ua = 13000;
  BatteryGauge g;
  g.begin(changed);
  g.loadState(blob, sizeof(blob));
  EXPECT_EQ(0u, g.calibratedMah());
  EXPECT_EQ(src.cyclesX100(), g.cyclesX100());
  EXPECT_TRUE(g.needsSave());

  uint8_t resaved[GAUGE_STATE_SIZE];
  g.saveState(resaved);
  BatteryGauge again;
  again.begin(changed);
  again.loadState(resaved, sizeof(resaved));
  EXPECT_EQ(src.cyclesX100(), again.cyclesX100());
  EXPECT_FALSE(again.needsSave());
}

TEST(BatteryGaugeState, ConfigTagCoversEveryField) {
  BatteryGauge base;
  base.begin(modelConfig());
  for (int field = 0; field < 9; field++) {
    GaugeConfig c = modelConfig();
    switch (field) {
    case 0: c.idle_ua++; break;
    case 1: c.display_ua++; break;
    case 2: c.gps_ua++; break;
    case 3: c.tx_ua++; break;
    case 4: c.nominal_mah++; break;
    case 5: c.cutoff_mv++; break;
    case 6: c.shutdown_debounce++; break;
    case 7: c.done_hold_ms++; break;
    case 8: c.adc_multiplier = 2.01f; break;
    }
    BatteryGauge g;
    g.begin(c);
    EXPECT_NE(base.configTag(), g.configTag()) << "field " << field;
  }
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
