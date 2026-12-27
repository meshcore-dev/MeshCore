#include "CommonRadioPrefs.h"
#include "ArgParser.h"
#include "CliCommand.h"
#include "TxtDataHelpers.h"
#include "target.h"
bool CommonRadioPrefs::getByKey(const char* key, char* value, size_t max_len) {
  if (strcmp(key, "fem_rxgain") == 0) {
    snprintf(value, max_len, "%d", (uint32_t)getFEMRxGain());
    return true;
  }
  if (strcmp(key, "fem_txgain") == 0) {
    snprintf(value, max_len, "%d", (uint32_t)getFEMTxGain());
    return true;
  }
  return false;
}
bool CommonRadioPrefs::setByKey(const char* key, const char* value) {
  if (strcmp(key, "fem_rxgain") == 0) {
    setFEMRxGain(atoi(value));
    markDirty();
    return true;
  }
  if (strcmp(key, "fem_txgain") == 0) {
    setFEMTxGain(atoi(value));
    markDirty();
    return true;
  }
  return false;
}

bool CommonRadioPrefs::handleCommand(const char* command, uint32_t sender_timestamp, char* reply) {
  CliCommand cmd(command, reply, 160);
  float f;
  uint8_t n;
  int8_t dbm;
  bool enabled;

  if (cmd.isGet("radio")) {
    char freq[16];
    strcpy(freq, StrHelper::ftoa(getFreq()));
    cmd.replyf("> %s,%s,%d,%d", freq, StrHelper::ftoa3(getBandwidth()), (int)getSpreadFactor(), (int)getCodingRate());
    return true;
  }
  if (cmd.isSet("radio")) {
    float freq, bw;
    uint8_t sf, cr;
    ArgParser::List args(cmd.arg());
    if (args.nextFloat(150.0f, 2500.0f, freq) && args.nextFloat(7.0f, 500.0f, bw) &&
        args.nextUInt(5, 12, sf) && args.nextUInt(5, 8, cr) && args.atEnd()) {
      setSpreadFactor(sf);
      setCodingRate(cr);
      setFreq(freq);
      setBandwidth(bw);
      cmd.replyf("OK - reboot to apply");
    } else {
      cmd.replyf("Error, invalid radio params");
    }
    return true;
  }

  if (cmd.isGet("freq")) {
    cmd.replyf("> %s", StrHelper::ftoa(getFreq()));
    return true;
  }

  f = getAirtimeFactor();
  if (cmd.var("af", f, 0, 9, "ERROR: af must be 0-9")) {
    if (cmd.isChanged()) setAirtimeFactor(f);
    return true;
  }

  if (cmd.isGet("dutycycle") || cmd.isSet("dutycycle")) {   // another view of the airtime factor
    bool is_set = cmd.isSet("dutycycle");
    if (is_set) {
      if (!ArgParser::parseFloat(cmd.arg(), 1, 100, f)) {
        cmd.replyf("ERROR: dutycycle must be 1-100");
        return true;
      }
      setAirtimeFactor((100.0f / f) - 1.0f);
    }
    float dc = 100.0f / (getAirtimeFactor() + 1.0f);
    int dc_int = (int)dc;
    int dc_frac = (int)((dc - dc_int) * 10.0f + 0.5f);
    cmd.replyf(is_set ? "OK - %d.%d%%" : "> %d.%d%%", dc_int, dc_frac);
    return true;
  }

  n = getIntThresh();
  if (cmd.var("int.thresh", n, 0, 255)) {
    if (cmd.isChanged()) setIntThresh(n);
    return true;
  }

  enabled = isCadEnabled();
  if (cmd.var("cad", enabled)) {
    if (cmd.isChanged()) setCadEnabled(enabled);
    return true;
  }

  enabled = getRxGain() != 0;
  if (cmd.var("radio.rxgain", enabled)) {
    if (cmd.isChanged()) {
      setRxGain(enabled);
      if (!radio_driver.setRxBoostedGainMode(enabled)) cmd.replyf("Error: unsupported");
    }
    return true;
  }

  dbm = getTxPower();
  if (cmd.var("tx", dbm, -9, 30)) {   // same range as when prefs are loaded
    if (cmd.isChanged()) {
      setTxPower(dbm);
      radio_driver.setTxPower(getTxPower());
    }
    return true;
  }

  f = getRxDelay();
  if (cmd.var("rxdelay", f, 0, 20)) {
    if (cmd.isChanged()) setRxDelay(f);
    return true;
  }

  if (cmd.isGet("agc.reset.interval")) {
    cmd.replyf("> %d", (int)getAgcResetInt());
    return true;
  }
  if (cmd.isSet("agc.reset.interval")) {
    int32_t secs;
    if (ArgParser::parseInt32(cmd.arg(), INT32_MIN, INT32_MAX, secs)) {
      setAgcResetInt((uint16_t) constrain(secs, 0, 255 * 4));
      cmd.replyf("OK - interval rounded to %d", (int)getAgcResetInt());
    } else {
      cmd.replyf("Error, must be 0-1020");
    }
    return true;
  }

  n = getHashMode();
  if (cmd.var("path.hash.mode", n, 0, 2, "Error, must be 0,1, or 2")) {
    if (cmd.isChanged()) setHashMode(n);
    return true;
  }

  n = getMultiAcks();
  if (cmd.var("multi.acks", n, 0, 1, "Error, must be 0 or 1")) {
    if (cmd.isChanged()) setMultiAcks(n);
    return true;
  }

  f = getFloodTxDelay();
  if (cmd.var("txdelay", f, 0, 2)) {
    if (cmd.isChanged()) setFloodTxDelay(f);
    return true;
  }

  f = getDirectTxDelay();
  if (cmd.var("direct.txdelay", f, 0, 2)) {
    if (cmd.isChanged()) setDirectTxDelay(f);
    return true;
  }

  return false; // not handled
}
