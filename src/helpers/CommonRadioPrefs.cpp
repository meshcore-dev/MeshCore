#include "CommonRadioPrefs.h"
#include "ArgParser.h"
#include "TxtDataHelpers.h"
#include "Utils.h"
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
  if (strcmp(command, "get radio") == 0) {
    char freq[16], bw[16];
    strcpy(freq, StrHelper::ftoa(getFreq()));
    strcpy(bw, StrHelper::ftoa3(getBandwidth()));
    sprintf(reply, "> %s,%s,%d,%d", freq, bw, (uint32_t)getSpreadFactor(), (uint32_t)getCodingRate());
    return true;
  }
  if (memcmp(command, "set radio ", 10) == 0) {
    float freq, bw;
    uint8_t sf, cr;
    ArgParser::List args(&command[10]);
    if (args.nextFloat(150.0f, 2500.0f, freq) && args.nextFloat(7.0f, 500.0f, bw) &&
        args.nextUInt(5, 12, sf) && args.nextUInt(5, 8, cr) && args.atEnd()) {
      setSpreadFactor(sf);
      setCodingRate(cr);
      setFreq(freq);
      setBandwidth(bw);
      strcpy(reply, "OK - reboot to apply");
    } else {
      strcpy(reply, "Error, invalid radio params");
    }
    return true;
  }

  if (strcmp(command, "get freq") == 0) {
    sprintf(reply, "> %s", StrHelper::ftoa(getFreq()));
    return true;
  }

  if (strcmp(command, "get af") == 0) {
    sprintf(reply, "> %s", StrHelper::ftoa(getAirtimeFactor()));
    return true;
  }
  if (memcmp(command, "set af ", 7) == 0) {
    float af;
    if (!ArgParser::parseFloat(&command[7], 0, 9, af)) {
      strcpy(reply, "ERROR: af must be 0-9");
    } else {
      setAirtimeFactor(af);
      strcpy(reply, "OK");
    }
    return true;
  }

  if (strcmp(command, "get dutycycle") == 0) {
    float dc = 100.0f / (getAirtimeFactor() + 1.0f);
    int dc_int = (int)dc;
    int dc_frac = (int)((dc - dc_int) * 10.0f + 0.5f);
    sprintf(reply, "> %d.%d%%", dc_int, dc_frac);
    return true;
  }
  if (memcmp(command, "set dutycycle ", 14) == 0) {
    float dc;
    if (!ArgParser::parseFloat(&command[14], 1, 100, dc)) {
      strcpy(reply, "ERROR: dutycycle must be 1-100");
    } else {
      setAirtimeFactor((100.0f / dc) - 1.0f);
      float actual = 100.0f / (getAirtimeFactor() + 1.0f);
      int a_int = (int)actual;
      int a_frac = (int)((actual - a_int) * 10.0f + 0.5f);
      sprintf(reply, "OK - %d.%d%%", a_int, a_frac);
    }
    return true;
  }

  if (strcmp(command, "get int.thresh") == 0) {
    sprintf(reply, "> %d", (uint32_t) getIntThresh());
    return true;
  }
  if (memcmp(command, "set int.thresh ", 15) == 0) {
    uint8_t thresh;
    if (ArgParser::parseUInt(&command[15], 0, 255, thresh)) {
      setIntThresh(thresh);
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be 0-255");
    }
    return true;
  }

  if (strcmp(command, "get cad") == 0) {
    sprintf(reply, "> %s", isCadEnabled() ? "on" : "off");
    return true;
  }
  if (memcmp(command, "set cad ", 8) == 0) {
    bool enabled;
    if (ArgParser::parseOnOff(&command[8], enabled)) {
      setCadEnabled(enabled);
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error: state must be on or off");
    }
    return true;
  }

  if (strcmp(command, "get radio.rxgain") == 0) {
    sprintf(reply, "> %s", getRxGain() != 0 ? "on" : "off");
    return true;
  }
  if (memcmp(command, "set radio.rxgain ", 17) == 0) {
    bool enabled;
    if (!ArgParser::parseOnOff(&command[17], enabled)) {
      strcpy(reply, "Error: state must be on or off");
      return true;
    }
    setRxGain(enabled);
    if (radio_driver.setRxBoostedGainMode(enabled)) {
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error: unsupported");
    }
    return true;
  }

  if (memcmp(command, "get tx", 6) == 0 && (command[6] == 0 || command[6] == ' ')) {
    sprintf(reply, "> %d", (int32_t) getTxPower());
    return true;
  }
  if (memcmp(command, "set tx ", 7) == 0) {
    int8_t dbm;
    if (ArgParser::parseInt(&command[7], -9, 30, dbm)) {   // same range as when prefs are loaded
      setTxPower(dbm);
      radio_driver.setTxPower(getTxPower());
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be from -9 to 30");
    }
    return true;
  }

  if (strcmp(command, "get rxdelay") == 0) {
    sprintf(reply, "> %s", StrHelper::ftoa(getRxDelay()));
    return true;
  }
  if (memcmp(command, "set rxdelay ", 12) == 0) {
    float db;
    if (ArgParser::parseFloat(&command[12], 0, 20.0f, db)) {
      setRxDelay(db);
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be 0-20");
    }
    return true;
  }

  if (strcmp(command, "get agc.reset.interval") == 0) {
    sprintf(reply, "> %d", (uint32_t) getAgcResetInt());
    return true;
  }
  if (memcmp(command, "set agc.reset.interval ", 23) == 0) {
    int32_t secs;
    if (!ArgParser::parseInt32(&command[23], INT32_MIN, INT32_MAX, secs)) {
      strcpy(reply, "Error, must be 0-1020");
      return true;
    }
    secs = constrain(secs, 0, 255 * 4);
    setAgcResetInt((uint16_t) secs);
    sprintf(reply, "OK - interval rounded to %d", (uint32_t) getAgcResetInt());
    return true;
  }

  if (strcmp(command, "get path.hash.mode") == 0) {
    sprintf(reply, "> %d", (uint32_t)getHashMode());
    return true;
  }
  if (memcmp(command, "set path.hash.mode ", 19) == 0) {
    uint8_t mode;
    if (ArgParser::parseUInt(&command[19], 0, 2, mode)) {
      setHashMode(mode);
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be 0,1, or 2");
    }
    return true;
  }

  if (strcmp(command, "get multi.acks") == 0) {
    sprintf(reply, "> %d", (uint32_t) getMultiAcks());
    return true;
  }
  if (memcmp(command, "set multi.acks ", 15) == 0) {
    uint8_t acks;
    if (ArgParser::parse01(&command[15], acks)) {
      setMultiAcks(acks);
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be 0 or 1");
    }
    return true;
  }

  if (strcmp(command, "get txdelay") == 0) {
    sprintf(reply, "> %s", StrHelper::ftoa(getFloodTxDelay()));
    return true;
  }
  if (memcmp(command, "set txdelay ", 12) == 0) {
    float f;
    if (ArgParser::parseFloat(&command[12], 0, 2.0f, f)) {
      setFloodTxDelay(f);
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be 0-2");
    }
    return true;
  }

  if (strcmp(command, "get direct.txdelay") == 0) {
    sprintf(reply, "> %s", StrHelper::ftoa(getDirectTxDelay()));
    return true;
  }
  if (memcmp(command, "set direct.txdelay ", 19) == 0) {
    float f;
    if (ArgParser::parseFloat(&command[19], 0, 2.0f, f)) {
      setDirectTxDelay(f);
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be 0-2");
    }
    return true;
  }

  return false; // not handled
}
