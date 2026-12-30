
#define RADIOLIB_STATIC_ONLY 1
#include "RadioLibWrappers.h"

#define STATE_IDLE       0
#define STATE_RX         1
#define STATE_TX_WAIT    3
#define STATE_TX_DONE    4
#define STATE_INT_READY 16

#define NUM_NOISE_FLOOR_SAMPLES  64
#define SAMPLING_THRESHOLD  14

// ambient CAD auto-calibration: a short run of CAD probes on the idle channel, raising detPeak
// from the radio's default so ambient activity (sub-decode-threshold distant traffic, interference) stops tripping LBT.
// Runs when CAD is enabled, radio params change, or on request. After that only a rare re-check.
#define CAD_PROBE_INTERVAL     2000   // millis between probes, while calibrating
#define CAD_RECALIB_INTERVAL  (30*60*1000UL)   // millis between end of calibration and next re-check
#define CAD_PROBE_WINDOW         16   // probes per evaluation window
#define CAD_PROBE_RAISE_HITS      5   // >= ~30% ambient detect rate -> desensitize
#define CAD_PEAK_MAX_STEPS        6   // max detPeak offset, in getCADDetPeakStep() units

static volatile uint8_t state = STATE_IDLE;

// this function is called when a complete packet
// is transmitted by the module
static
#if defined(ESP8266) || defined(ESP32)
  ICACHE_RAM_ATTR
#endif
void setFlag(void) {
  // we sent a packet, set the flag
  state |= STATE_INT_READY;
}

void RadioLibWrapper::begin() {
  _radio->setPacketReceivedAction(setFlag);  // this is also SentComplete interrupt
  _preamble_sf = getSpreadingFactor();
  _radio->setPreambleLength(preambleLengthForSF(_preamble_sf)); // longer preamble for lower SF improves reliability
  state = STATE_IDLE;

  if (_board->getStartupReason() == BD_STARTUP_RX_PACKET) {  // received a LoRa packet (while in deep sleep)
    setFlag(); // LoRa packet is already received
  }

  _noise_floor = 0;
  _threshold = 0;
  _cad_enabled = false;
  resetCADCalib();

  // start average out some samples
  _num_floor_samples = 0;
  _floor_sample_sum = 0;
}

void RadioLibWrapper::startCADCalib() {
  _cad_probe_count = _cad_probe_hits = 0;
  _cad_probe_offset = 0;   // always measure from the default, continuing from last offset would ratchet up
  _cad_calibrating = true;
  _last_cad_probe = millis();
}

void RadioLibWrapper::resetCADCalib() {
  _cad_peak_offset = 0;
  _cad_last_count = _cad_last_hits = 0;
  startCADCalib();
}

bool RadioLibWrapper::calibrateCAD() {
  if (!_cad_enabled || !isCADAutoTuned()) return false;
  resetCADCalib();
  return true;
}

bool RadioLibWrapper::setCADParams(uint8_t det_peak, uint8_t det_min) {
  if (getCADDetPeakBase() == 0) return false;
  _cad_det_peak = det_peak;
  _cad_det_min = det_min;
  resetCADCalib();
  return true;
}

bool RadioLibWrapper::getCADCalibState(mesh::CADCalibState& dest) const {
  uint8_t base = getCADDetPeakBase();
  if (base == 0) return false;
  dest.is_auto = isCADAutoTuned();
  dest.calibrating = _cad_enabled && dest.is_auto && _cad_calibrating;
  dest.det_peak = _cad_det_peak ? _cad_det_peak : base + _cad_peak_offset;
  dest.peak_offset = _cad_peak_offset;
  if (_cad_last_count > 0) {
    dest.hits = _cad_last_hits; dest.count = _cad_last_count;
  } else {   // no probe window evaluated yet, report the one in progress
    dest.hits = _cad_probe_hits; dest.count = _cad_probe_count;
  }
  return true;
}

void RadioLibWrapper::setCADEnabled(bool enable) {
  if (enable != _cad_enabled) {   // NOTE: Dispatcher calls this periodically
    _cad_enabled = enable;
    resetCADCalib();
  }
}

void RadioLibWrapper::updatePreamble(uint8_t sf) {
  _preamble_sf = sf;
  _radio->setPreambleLength(preambleLengthForSF(sf));
  resetCADCalib();   // called on every setParams(), old CAD measurements no longer apply
}

uint32_t RadioLibWrapper::getRngSeed() {
  return _radio->random(0x7FFFFFFF);
}

void RadioLibWrapper::setTxPower(int8_t dbm) {
#if defined(USE_LR2021)
  idle();
#endif
  _radio->setOutputPower(dbm);
}

void RadioLibWrapper::idle() {
  _radio->standby();
  state = STATE_IDLE;   // need another startReceive()
}

void RadioLibWrapper::triggerNoiseFloorCalibrate(int threshold) {
  _threshold = threshold;
  if (_num_floor_samples >= NUM_NOISE_FLOOR_SAMPLES) {  // ignore trigger if currently sampling
    _num_floor_samples = 0;
    _floor_sample_sum = 0;
  }
}

void RadioLibWrapper::doResetAGC() {
  _radio->sleep();  // warm sleep to reset analog frontend
}

void RadioLibWrapper::resetAGC() {
  // make sure we're not mid-receive of packet!
  if ((state & STATE_INT_READY) != 0 || isReceivingPacket()) return;

  doResetAGC();
  state = STATE_IDLE;   // trigger a startReceive()

  // Reset noise floor sampling so it reconverges from scratch.
  // Without this, a stuck _noise_floor of -120 makes the sampling threshold
  // too low (-106) to accept normal samples (~-105), self-reinforcing the
  // stuck value even after the receiver has recovered.
  _noise_floor = 0;
  _num_floor_samples = 0;
  _floor_sample_sum = 0;
}

void RadioLibWrapper::loop() {
  if (state == STATE_RX && _num_floor_samples < NUM_NOISE_FLOOR_SAMPLES) {
    if (!isReceivingPacket()) {
      int rssi = getCurrentRSSI();
      if (rssi < _noise_floor + SAMPLING_THRESHOLD) {  // only consider samples below current floor + sampling THRESHOLD
        _num_floor_samples++;
        _floor_sample_sum += rssi;
      }
    }
  } else if (_num_floor_samples >= NUM_NOISE_FLOOR_SAMPLES && _floor_sample_sum != 0) {
    _noise_floor = _floor_sample_sum / NUM_NOISE_FLOOR_SAMPLES;
    if (_noise_floor < -120) {
      _noise_floor = -120;    // clamp to lower bound of -120dBi
    }
    _floor_sample_sum = 0;

    #ifdef MESH_DEBUG_NOISE_FLOOR
    MESH_DEBUG_PRINTLN("RadioLibWrapper: noise_floor = %d", (int)_noise_floor);
    #endif
  }

  if (_cad_enabled && isCADAutoTuned()) {
    if (_cad_calibrating) {
      if (state == STATE_RX && millis() - _last_cad_probe >= CAD_PROBE_INTERVAL) probeCAD();
    } else if (millis() - _last_cad_probe >= CAD_RECALIB_INTERVAL) {
      startCADCalib();   // LBT keeps current offset until this settles
    }
  }
}

void RadioLibWrapper::probeCAD() {
  _last_cad_probe = millis();
  if (isReceivingPacket()) return;

  int16_t result = scanChannelWithOffset(_cad_probe_offset);
  // CAD-done DIO interrupt sets STATE_INT_READY via setFlag() ISR. Clear it
  // before restarting RX so recvRaw() doesn't try to read a non-existent packet.
  state = STATE_IDLE;
  startRecv();

  if (result == RADIOLIB_LORA_DETECTED || result == RADIOLIB_PREAMBLE_DETECTED) {
    _cad_probe_hits++;
  } else if (result != RADIOLIB_CHANNEL_FREE) {
    return;   // scan error, don't count the sample
  }
  _cad_probe_count++;

  uint8_t step = getCADDetPeakStep();
  bool too_high = _cad_probe_hits >= CAD_PROBE_RAISE_HITS;   // don't wait out the window
  if (!too_high && _cad_probe_count < CAD_PROBE_WINDOW) return;

  if (too_high && _cad_probe_offset < CAD_PEAK_MAX_STEPS*step) {
    _cad_probe_offset += step;
    if (_cad_probe_offset > _cad_peak_offset) _cad_peak_offset = _cad_probe_offset;   // current one is known to be too low
  } else {
    _cad_peak_offset = _cad_probe_offset;   // settled
    _cad_calibrating = false;
  }
  MESH_DEBUG_PRINTLN("RadioLibWrapper: CAD ambient %d/%d, detPeak offset = %d%s",
      (int)_cad_probe_hits, (int)_cad_probe_count, (int)_cad_probe_offset, _cad_calibrating ? "" : " (done)");

  _cad_last_hits = _cad_probe_hits; _cad_last_count = _cad_probe_count;
  _cad_probe_count = _cad_probe_hits = 0;
}

void RadioLibWrapper::startRecv() {
  #if defined(USE_LR2021)
  _radio->standby(); // without this LR2021 can throw -706 when calling startReceive after hardware CAD when side detectors are enabled
  #endif
  int err = _radio->startReceive();
  if (err == RADIOLIB_ERR_NONE) {
    state = STATE_RX;
  } else {
    MESH_DEBUG_PRINTLN("RadioLibWrapper: error: startReceive(%d)", err);
  }
}

bool RadioLibWrapper::isInRecvMode() const {
  return (state & ~STATE_INT_READY) == STATE_RX;
}

int RadioLibWrapper::recvRaw(uint8_t* bytes, int sz) {
  int len = 0;
  if (state & STATE_INT_READY) {
    len = _radio->getPacketLength();
    if (len > 0) {
      if (len > sz) { len = sz; }
      int err = _radio->readData(bytes, len);
      if (err == RADIOLIB_ERR_NONE && !lastRxHadCRC()) {
        err = RADIOLIB_ERR_LORA_HEADER_DAMAGED;  // header says no CRC, so the payload was never checked
      }
      if (err != RADIOLIB_ERR_NONE) {
        MESH_DEBUG_PRINTLN("RadioLibWrapper: error: readData(%d)", err);
        len = 0;
        n_recv_errors++;
      } else {
      //  Serial.print("  readData() -> "); Serial.println(len);
        n_recv++;
      }
    }
    #if defined(USE_LR2021)
    state = STATE_RX;     // LR2021 stays in Rx after readData, calling startReceive while still in Rx throws -706 errors
    #else
    state = STATE_IDLE;   // need another startReceive()
    #endif
  }

  if (state != STATE_RX) {
    int err = _radio->startReceive();
    if (err == RADIOLIB_ERR_NONE) {
      state = STATE_RX;
    } else {
      MESH_DEBUG_PRINTLN("RadioLibWrapper: error: startReceive(%d)", err);
    }
  }
  return len;
}

uint32_t RadioLibWrapper::getEstAirtimeFor(int len_bytes) {
  return _radio->getTimeOnAir(len_bytes) / 1000;
}

bool RadioLibWrapper::startSendRaw(const uint8_t* bytes, int len) {
  _board->onBeforeTransmit();
  int err = _radio->startTransmit((uint8_t *) bytes, len);
  if (err == RADIOLIB_ERR_NONE) {
    state = STATE_TX_WAIT;
    return true;
  }
  MESH_DEBUG_PRINTLN("RadioLibWrapper: error: startTransmit(%d)", err);
  idle();   // trigger another startRecv()
  _board->onAfterTransmit();
  return false;
}

bool RadioLibWrapper::isSendComplete() {
  if (state & STATE_INT_READY) {
    state = STATE_IDLE;
    n_sent++;
    return true;
  }
  return false;
}

void RadioLibWrapper::onSendFinished() {
  _radio->finishTransmit();
  _board->onAfterTransmit();
  state = STATE_IDLE;
}

int16_t RadioLibWrapper::performChannelScan() {
  return scanChannelWithOffset(_cad_peak_offset);
}

int16_t RadioLibWrapper::scanChannelWithOffset(uint8_t peak_offset) {
  uint8_t peak_base = getCADDetPeakBase();
  if (peak_base > 0 && (peak_offset > 0 || !isCADAutoTuned())) {
    ChannelScanConfig_t cfg = {
      .cad = {
        .symNum = 0xFF,    // 0xFF -> radio-specific default (RADIOLIB_*_CAD_PARAM_DEFAULT)
        .detPeak = _cad_det_peak ? _cad_det_peak : (uint8_t)(peak_base + peak_offset),
        .detMin = _cad_det_min ? _cad_det_min : (uint8_t)0xFF,
        .exitMode = 0xFF,
        .timeout = 0,
        .irqFlags = RADIOLIB_IRQ_CAD_DEFAULT_FLAGS,
        .irqMask = RADIOLIB_IRQ_CAD_DEFAULT_MASK,
      },
    };
    return _radio->scanChannel(cfg);
  }
  return _radio->scanChannel();
}

bool RadioLibWrapper::isChannelActive() {
  // int.thresh: RSSI-based interference detection (relative to noise floor)
  if (_threshold != 0 && getCurrentRSSI() > _noise_floor + _threshold) return true;

  // cad: hardware channel activity detection
  if (_cad_enabled) {
    int16_t result = performChannelScan();
    // scanChannel() triggers DIO interrupt (CAD done) which sets STATE_INT_READY
    // via setFlag() ISR. Clear it before restarting RX so recvRaw() doesn't
    // try to read a non-existent packet and count a spurious recv error.
    state = STATE_IDLE;
    startRecv();
    if (result != RADIOLIB_CHANNEL_FREE) return true;
  }

  return false;
}

float RadioLibWrapper::getLastRSSI() const {
  return _radio->getRSSI();
}
float RadioLibWrapper::getLastSNR() const {
  return _radio->getSNR();
}

// Approximate SNR threshold per SF for successful reception (based on Semtech datasheets)
static float snr_threshold[] = {
    -7.5,  // SF7 needs at least -7.5 dB SNR
    -10,   // SF8 needs at least -10 dB SNR
    -12.5, // SF9 needs at least -12.5 dB SNR
    -15,  // SF10 needs at least -15 dB SNR
    -17.5,// SF11 needs at least -17.5 dB SNR
    -20   // SF12 needs at least -20 dB SNR
};

float RadioLibWrapper::packetScoreInt(float snr, int sf, int packet_len) {
  if (sf < 7) return 0.0f;

  if (snr < snr_threshold[sf - 7]) return 0.0f;    // Below threshold, no chance of success

  auto success_rate_based_on_snr = (snr - snr_threshold[sf - 7]) / 10.0;
  auto collision_penalty = 1 - (packet_len / 256.0);   // Assuming max packet of 256 bytes

  return max(0.0, min(1.0, success_rate_based_on_snr * collision_penalty));
}

PacketMillis RadioLibWrapper::calcMaxPacketMillis(uint8_t sf, float bw, uint8_t cr, uint8_t preambleSymbols) {
  // based on RadioLib's calculateTimeOnAir()
  uint32_t tsym_us = ((uint32_t)10000 << sf) / (bw * 10);
  uint32_t sfCoeff1_x4 = (sf == 5 || sf == 6) ? 25 : 17; // 6.25 : 4.25, semtech magic numbers to account for sync word + sfd

  // preamble + syncword + sfd + header
  uint32_t preamble_us = (((preambleSymbols + 8) * 4 + sfCoeff1_x4) * tsym_us) / 4;

  // airtime for max packet at current radio settings
  uint32_t total_us   = _radio->getTimeOnAir(MAX_TRANS_UNIT);
  // airtime for payload only (no preamble, header or SOF)
  uint32_t payload_us = total_us > preamble_us ? total_us - preamble_us : 4000 - preamble_us; // fallback to 4 secs at worst case
  // rescale payload_us for max possible CR
  if (cr >= 5 && cr < 8) { payload_us = (payload_us * 8) / cr; }

  return PacketMillis {(preamble_us + 999) / 1000, (payload_us + 999) / 1000};
}
