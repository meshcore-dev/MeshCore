#pragma once

#include <helpers/radiolib/CustomSX1262Wrapper.h>
#include "WioTrackerL1Board.h"

// All power values are SX1262 settings, not calibrated module output in dBm.
class WioTrackerL1Radio : public CustomSX1262 {
  int8_t _requested = LORA_TX_POWER;
  bool _standbyOk = false;
  WioTrackerL1Board& _board;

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
  WioTrackerL1Radio(Module* mod, WioTrackerL1Board& board) : CustomSX1262(mod), _board(board) {}

  WioTrackerL1Board& board() { return _board; }

  // nRF52 builds use -Ofast, which can optimize away floating-point NaN checks.
  static bool finiteValue(float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return (bits & 0x7f800000U) != 0x7f800000U;
  }

  int16_t setFrequency(float mhz) override {
    // Let RadioLib validate the frequency. A failed retune invalidates the old channel.
    int16_t err = finiteValue(mhz) ? SX1262::setFrequency(mhz) : RADIOLIB_ERR_INVALID_FREQUENCY;
    _board.recordTune(err == RADIOLIB_ERR_NONE ? mhz : 0);
    return err;
  }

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
    if (drive < -9 || drive > WioTrackerL1Board::MAX_DRIVE) return false;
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
  explicit WioTrackerL1RadioWrapper(WioTrackerL1Radio& radio)
    : CustomSX1262Wrapper(radio, radio.board()), _lora(radio) {}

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
    auto& board = _lora.board();
    board.beginRadioConfig(WioTrackerL1Radio::finiteValue(freq) ? freq : 0);
    if (sf < 5 || sf > 12 || cr < 5 || cr > 8 || !validBandwidth(bw)) return;

    idle();
    if (!_lora.standbyOk()) {
      board.setRadioConfigError("blocked: standby");
      return;
    }
    if (_lora.setFrequency(freq) != RADIOLIB_ERR_NONE) {
      board.setRadioConfigError("blocked: tune");
      return;
    }
    const uint16_t preamble = preambleLengthForSF(sf);
    if (_lora.setSpreadingFactor(sf) != RADIOLIB_ERR_NONE ||
        _lora.setBandwidth(bw) != RADIOLIB_ERR_NONE ||
        _lora.setCodingRate(cr) != RADIOLIB_ERR_NONE ||
        _lora.setPreambleLength(preamble) != RADIOLIB_ERR_NONE) return;

    _preamble_sf = sf;
    clearNoiseFloor();
    PacketMillis pm = calcMaxPacketMillis(sf, bw, cr, preamble);
    _lora.setPreambleMillis(pm.preambleMillis);
    _lora.setMaxPayloadMillis(pm.payloadMillis);
    board.setRadioConfigError(nullptr);
  }

  bool startSendRaw(const uint8_t* bytes, int len) override {
    auto& board = _lora.board();
    auto& tx = board.beginTxAttempt();
    if (const char* error = board.radioConfigError()) {
      tx.result = error;
      return false;
    }

    idle();  // recvRaw() restarts RX even on a rejected transmission
    if (!_lora.standbyOk()) {
      tx.result = "blocked: standby";
      return false;
    }
#if WIO_L1_1W_TX_GUARD
    tx.mv = board.getBattMilliVolts();
    tx.sampled = true;
    if (tx.mv < 3300 || tx.mv > 4300) {
      _low = true;
      tx.result = "blocked: VBAT";
      return false;
    }
    if (tx.mv <= 3530) _low = true;
    if (tx.mv >= 3630) _low = false;
#else
    _low = false;
#endif

    const int8_t ceiling = WioTrackerL1Board::MAX_DRIVE;
    const int8_t requested = _lora.requested();
    if (requested < -9 || requested > 22) {
      tx.result = "blocked: drive";
      return false;
    }
    tx.drive = requested < ceiling ? requested : ceiling;
    if (!_lora.applyDrive(tx.drive)) {
      tx.result = "blocked: drive/OCP";
      return false;
    }

    bool started = CustomSX1262Wrapper::startSendRaw(bytes, len);
    if (!started) tx.result = "start failed";
    else if (_low) tx.result = "started: low";
    else tx.result = "started: capped";
    return started;
  }
};
