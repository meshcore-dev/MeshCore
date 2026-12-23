#include <Arduino.h>
#include "target.h"

StationG3Board board;

#ifdef LORA_PA_PROFILE
// BQ35LORA900V1M typical connector measurements at 868 MHz.
// https://wiki.bqvoy.com/en/devkits/station-g3
// PL2 is a physical jumper. PL1 is controlled by GPIO at TX start.
namespace {
  static_assert(LORA_PA_PROFILE == 0 || LORA_PA_PROFILE == 1, "PL2 must be open (0) or short (1)");
  static constexpr PaCalibrationPoint levels[][21] = {
    { // Power level 1
      {2, 167}, {3, 178}, {4, 188}, {5, 198}, {6, 208}, {7, 218}, {8, 227},
      {9, 236}, {10, 245}, {11, 253}, {12, 262}, {13, 269}, {14, 277}, {15, 285},
      {16, 292}, {17, 299}, {18, 305}, {19, 312}, {20, 318}, {21, 324}, {22, 329},
    },
    { // Power level 2
      {2, 172}, {3, 183}, {4, 193}, {5, 204}, {6, 214}, {7, 223}, {8, 233},
      {9, 242}, {10, 251}, {11, 260}, {12, 269}, {13, 277}, {14, 285}, {15, 293},
      {16, 301}, {17, 308}, {18, 315}, {19, 322}, {20, 329}, {21, 335}, {22, 342},
    },
    { // Power level 3
      {2, 183}, {3, 194}, {4, 204}, {5, 214}, {6, 224}, {7, 234}, {8, 243},
      {9, 252}, {10, 261}, {11, 270}, {12, 279}, {13, 288}, {14, 296}, {15, 304},
      {16, 312}, {17, 320}, {18, 328}, {19, 335}, {20, 343}, {21, 350}, {22, 357},
    },
    { // Power level 4
      {2, 189}, {3, 198}, {4, 208}, {5, 217}, {6, 226}, {7, 236}, {8, 245},
      {9, 254}, {10, 263}, {11, 272}, {12, 282}, {13, 291}, {14, 300}, {15, 308},
      {16, 317}, {17, 326}, {18, 335}, {19, 344}, {20, 352}, {21, 361}, {22, 370},
    },
  };
  const auto& low = levels[LORA_PA_PROFILE];
  const auto& boosted = levels[LORA_PA_PROFILE + 2];
}

static const PaCalibrationPoint* stationPaPoint(int8_t dbm, bool forTx) {
  const auto* point = paPointForOutput(dbm, low);
  // Stay on the lower rail throughout its range. Above it, switch only
  // if the higher rail can improve the output without exceeding the limit.
  bool high = false;
  if (point == &low[sizeof(low) / sizeof(low[0]) - 1]) {
    const auto* candidate = paPointForOutput(dbm, boosted);
    if (candidate && candidate->outputTenthsDbm > point->outputTenthsDbm) {
      point = candidate;
      high = true;
    }
  }
  if (forTx) board.loRaFEMControl.setPAGainEnable(high);
  return point;
}

int8_t boardPaDrive(int8_t dbm, bool forTx) {
  const auto* point = stationPaPoint(dbm, forTx);
  return point ? point->driveDbm : PA_NO_DRIVE;
}

int8_t boardLegacyTxPower(int8_t drive, bool highGain) {
  return paLimitForPoint(paPointForDrive(drive, highGain ? boosted : low),
                         [](int8_t dbm) { return stationPaPoint(dbm, false); });
}
#endif

#if defined(P_LORA_SCLK)
  static SPIClass spi;
  RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, spi);
#else
  RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY);
#endif

WRAPPER_CLASS radio_driver(radio, board);

ESP32RTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);

#if ENV_INCLUDE_GPS
  #include <helpers/sensors/MicroNMEALocationProvider.h>
  NmeaGpsDriver gps_driver(Serial1);
  MicroNMEALocationProvider nmea(gps_driver, &rtc_clock);
  EnvironmentSensorManager sensors = EnvironmentSensorManager(nmea);
#else
  EnvironmentSensorManager sensors;
#endif

#ifdef DISPLAY_CLASS
  DISPLAY_CLASS display;
  MomentaryButton user_btn(PIN_USER_BTN, 1000, true);
  UITask ui_task(&board, &display);
#endif

bool radio_init() {
  fallback_clock.begin();
  rtc_clock.begin(Wire);

#if defined(P_LORA_SCLK)
  spi.begin(P_LORA_SCLK, P_LORA_MISO, P_LORA_MOSI);
  return radio.std_init(&spi);
#else
  return radio.std_init();
#endif
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);
}
