#pragma once

#include <helpers/radiolib/CustomSX1262Wrapper.h>
#include "WioTrackerL1Board.h"

#ifndef WIO_L1_1W_TX_GUARD
  #define WIO_L1_1W_TX_GUARD 0
#endif

// All power values are SX1262 settings, not calibrated module output in dBm.
class WioTrackerL1Radio : public CustomSX1262 {
  int8_t _requested = LORA_TX_POWER;
  bool _standbyOk = false;
  float _tunedMHz = 0;

  // Match the board's setCurrentLimit() setting (2.5 mA per step). Never
  // restore an unchecked register value after a partial SPI transaction.
  static constexpr uint8_t OCP = static_cast<uint8_t>(SX126X_CURRENT_LIMIT / 2.5f);
  static_assert(SX126X_CURRENT_LIMIT > 0 && SX126X_CURRENT_LIMIT <= 140, "Invalid SX1262 current limit");

  // RadioLib 7.8.1's register burst helpers discard the transfer status.
  // Use its checked stream calls for the same SX126x register transactions.
  bool readOcp(uint8_t& value) {
    const uint16_t reg = RADIOLIB_SX126X_REG_OCP_CONFIGURATION;
    const uint8_t cmd[] = {RADIOLIB_SX126X_CMD_READ_REGISTER, uint8_t(reg >> 8), uint8_t(reg)};
    return mod->SPIreadStream(cmd, sizeof(cmd), &value, 1) == RADIOLIB_ERR_NONE;
  }

  bool restoreOcp() {
    const uint16_t reg = RADIOLIB_SX126X_REG_OCP_CONFIGURATION;
    const uint8_t cmd[] = {RADIOLIB_SX126X_CMD_WRITE_REGISTER, uint8_t(reg >> 8), uint8_t(reg)};
    const uint8_t value = OCP;
    uint8_t actual = 0;
    return mod->SPIwriteStream(cmd, sizeof(cmd), &value, 1) == RADIOLIB_ERR_NONE
        && readOcp(actual) && actual == OCP;
  }

public:
  // LOW build: fixed ceiling for every voltage, profile and saved preference.
  // This is an SX1262 command value, not a calibrated RF output limit.
  static constexpr int8_t MAX_DRIVE = 2;

  WioTrackerL1Radio(Module* mod) : CustomSX1262(mod) {}

  // nRF52 builds use -Ofast, which can optimize away floating-point NaN checks.
  static bool finiteValue(float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return (bits & 0x7f800000U) != 0x7f800000U;
  }

  int16_t setFrequency(float mhz) override {
    // Let RadioLib validate the frequency. A failed retune invalidates the old channel.
    _tunedMHz = 0;
    if (!finiteValue(mhz)) return RADIOLIB_ERR_INVALID_FREQUENCY;
    int16_t err = SX1262::setFrequency(mhz);
    if (err == RADIOLIB_ERR_NONE) _tunedMHz = mhz;
    return err;
  }

  float tunedMHz() const { return _tunedMHz; }

  int16_t setOutputPower(int8_t dbm) override {
    // Defer both begin() and runtime requests until standby immediately before TX.
    _requested = dbm;
    return checkOutputPower(dbm, nullptr);
  }

  // RadioLibWrapper::idle() resets RX state but discards the return value.
  using SX1262::standby;
  int16_t standby() override {
    int16_t err = SX1262::standby();
    _standbyOk = err == RADIOLIB_ERR_NONE;
    return err;
  }

  bool standbyOk() const { return _standbyOk; }
  int8_t requested() const { return _requested; }

  bool applyDrive(int8_t drive) {
    if (drive < -9 || drive > MAX_DRIVE) return false;
    uint8_t before = 0;
    if (!readOcp(before)) return false;
    if (before != OCP) {
      // Repair the known board setting, but reject this attempt even if repaired.
      restoreOcp();
      return false;
    }

    // Same fixed PA and ramp as SX1262::setOutputPower(drive, false).
    // SetPaConfig can change OCP even if a subsequent command fails.
    bool configured = setPaConfig(0x04, RADIOLIB_SX126X_PA_CONFIG_SX1262, 0x07) == RADIOLIB_ERR_NONE
                   && setTxParams(uint8_t(drive), RADIOLIB_SX126X_PA_RAMP_200U) == RADIOLIB_ERR_NONE;
    bool restored = restoreOcp();
    return configured && restored;
  }
};

class WioTrackerL1RadioWrapper : public CustomSX1262Wrapper {
  WioTrackerL1Radio& _lora;
  bool _low = true;  // Report hysteresis without ever unlocking a higher ceiling.
  const char* _configError = "blocked: params";
  const char* _last = "not attempted";
  float _requestedMHz = 0;
  bool _sampled = false;
  uint16_t _mv = 0;
  int8_t _drive = -128;

  const char* configError() const {
    if (_configError) return _configError;
    return _lora.tunedMHz() == _requestedMHz ? nullptr : "blocked: tune";
  }

  static bool validBandwidth(float bw) {
    if (!WioTrackerL1Radio::finiteValue(bw)) return false;
    // RadioLib groups values into 2 kHz buckets. Accept the rounded and
    // fractional narrow-channel names, without accepting an adjacent value.
    const float narrow[] = {7.8f, 10.4f, 15.6f, 20.8f, 41.7f};
    for (float nominal : narrow) {
      if (fabsf(bw - nominal) < 0.05f) return true;
    }
    return bw == 31.25f || bw == 62.5f || bw == 125.0f || bw == 250.0f || bw == 500.0f;
  }

public:
  WioTrackerL1RadioWrapper(WioTrackerL1Radio& radio, WioTrackerL1Board& board)
    : CustomSX1262Wrapper(radio, board), _lora(radio) {}

  void begin() override {
    CustomSX1262Wrapper::begin();
    // KISS can send before the host provides its first configuration.
#ifdef LORA_CR
    setParams(LORA_FREQ, LORA_BW, LORA_SF, LORA_CR);
#else
    setParams(LORA_FREQ, LORA_BW, LORA_SF, 5);
#endif
  }

  void setParams(float freq, float bw, uint8_t sf, uint8_t cr) override {
    // Invalidate the previous channel before attempting any part of the new one.
    _requestedMHz = WioTrackerL1Radio::finiteValue(freq) ? freq : 0;
    _configError = "blocked: params";
    if (sf < 5 || sf > 12 || cr < 5 || cr > 8 || !validBandwidth(bw)) return;

    idle();
    if (!_lora.standbyOk()) {
      _configError = "blocked: standby";
      return;
    }
    if (_lora.setFrequency(freq) != RADIOLIB_ERR_NONE) {
      _configError = "blocked: tune";
      return;
    }
    const uint16_t preamble = preambleLengthForSF(sf);
    if (_lora.setSpreadingFactor(sf) != RADIOLIB_ERR_NONE ||
        _lora.setBandwidth(bw) != RADIOLIB_ERR_NONE ||
        _lora.setCodingRate(cr) != RADIOLIB_ERR_NONE ||
        _lora.setPreambleLength(preamble) != RADIOLIB_ERR_NONE) return;

    _preamble_sf = sf;
    PacketMillis pm = calcMaxPacketMillis(sf, bw, cr, preamble);
    _lora.setPreambleMillis(pm.preambleMillis);
    _lora.setMaxPayloadMillis(pm.payloadMillis);
    _configError = nullptr;
  }

  bool startSendRaw(const uint8_t* bytes, int len) override {
    _sampled = false;
    _drive = -128;
    if (const char* error = configError()) {
      _last = error;
      return false;
    }

    idle();  // recvRaw() restarts RX even on a rejected transmission
    if (!_lora.standbyOk()) {
      _last = "blocked: standby";
      return false;
    }
#if WIO_L1_1W_TX_GUARD
    _mv = _board->getBattMilliVolts();
    _sampled = true;
    if (_mv < 3300 || _mv > 4300) {
      _low = true;
      _last = "blocked: VBAT";
      return false;
    }
    if (_mv <= 3530) _low = true;
    if (_mv >= 3630) _low = false;
#else
    _low = false;
#endif

    const int8_t ceiling = WioTrackerL1Radio::MAX_DRIVE;
    const int8_t requested = _lora.requested();
    if (requested < -9 || requested > 22) {
      _last = "blocked: drive";
      return false;
    }
    _drive = requested < ceiling ? requested : ceiling;
    if (!_lora.applyDrive(_drive)) {
      _last = "blocked: drive/OCP";
      return false;
    }

    bool started = CustomSX1262Wrapper::startSendRaw(bytes, len);
    if (!started) _last = "start failed";
    else if (_low) _last = "started: low";
    else _last = "started: capped";
    return started;
  }

  void describeLastTx(char* reply) const {
    char sample[16] = "n/a";
    char drive[8] = "n/a";
    if (_sampled) snprintf(sample, sizeof(sample), "%u mV", (unsigned)_mv);
    if (_drive != -128) snprintf(drive, sizeof(drive), "%d", (int)_drive);
    const char* error = configError();
    // Keep CLI formatting defined even for a rejected, malformed request.
    const float khz = _requestedMHz * 1000.0f + 0.5f;
    const uint32_t freqKHz = khz > 0 && khz < float(UINT32_MAX) ? uint32_t(khz) : 0;
    // Board CLI callers reserve at least 160 bytes, including optional prefixes.
    snprintf(reply, 128, "> %s; sample=%s; target raw=%s; guard=%s; cfg=%s; req=%lu kHz; cap=%d",
             _last, sample, drive, WIO_L1_1W_TX_GUARD ? "on" : "off",
             error ? error : "ready", (unsigned long)freqKHz, (int)WioTrackerL1Radio::MAX_DRIVE);
  }
};
