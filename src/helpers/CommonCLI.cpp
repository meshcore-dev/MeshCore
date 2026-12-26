#include <Arduino.h>
#include "CommonCLI.h"
#include "ArgParser.h"
#include "TxtDataHelpers.h"
#include "AdvertDataHelpers.h"
#include "TxtDataHelpers.h"
#include <RTClib.h>

#ifndef BRIDGE_MAX_BAUD
#define BRIDGE_MAX_BAUD 115200
#endif

// Temp radio params are reverted by futureMillis(int), after 2 seconds more
#define MAX_TEMP_RADIO_MINS   ((INT32_MAX - 2000) / 60000)

#define TO_STRING_(x)   #x
#define TO_STRING(x)    TO_STRING_(x)

#define ADVERT_LOC_NAMES     "none|share|prefs"   // in the order of ADVERT_LOC_*
#define FLOOD_ADVERT_RANGE   "Error: interval range is 3-168 hours"
#define LOCAL_ADVERT_RANGE   "Error: interval range is " TO_STRING(MIN_LOCAL_ADVERT_INTERVAL) "-240 minutes"
#define MISSING_VALUE        "Error, missing value"

static bool isValidName(const char *n) {
  while (*n) {
    if (*n == '[' || *n == ']' || *n == '\\' || *n == ':' || *n == ',' || *n == '?' || *n == '*') return false;
    n++;
  }
  return true;
}

void CommonCLI::loadPrefs(FILESYSTEM* fs) {
  if (fs->exists("/prefs.json")) {
#if defined(RP2040_PLATFORM)
    File file = fs->open("/prefs.json", "r");
#else
    File file = fs->open("/prefs.json");
#endif
    if (file) {
      _prefs->loadSerial(file);   // new Serial prefs
      file.close();
    }
  } else if (fs->exists("/com_prefs")) {
    loadPrefsInt(fs, "/com_prefs");
    if (savePrefs(fs)) {  // save to new Serial prefs
  //    fs->remove("/com_prefs");  // remove old
    }
  }
}

void CommonCLI::loadPrefsInt(FILESYSTEM* fs, const char* filename) {  // Legacy prefs loader
#if defined(RP2040_PLATFORM)
  File file = fs->open(filename, "r");
#else
  File file = fs->open(filename);
#endif
  if (file) {
    uint8_t pad[8];

    file.read((uint8_t *)&_prefs->airtime_factor, sizeof(_prefs->airtime_factor));    // 0
    file.read((uint8_t *)&_prefs->node_name, sizeof(_prefs->node_name));              // 4
    file.read(pad, 4);                                                                // 36
    file.read((uint8_t *)&_prefs->node_lat, sizeof(_prefs->node_lat));                // 40
    file.read((uint8_t *)&_prefs->node_lon, sizeof(_prefs->node_lon));                // 48
    file.read((uint8_t *)&_prefs->password[0], sizeof(_prefs->password));             // 56
    file.read((uint8_t *)&_prefs->freq, sizeof(_prefs->freq));                        // 72
    file.read((uint8_t *)&_prefs->tx_power_dbm, sizeof(_prefs->tx_power_dbm));        // 76
    file.read((uint8_t *)&_prefs->disable_fwd, sizeof(_prefs->disable_fwd));          // 77
    file.read((uint8_t *)&_prefs->advert_interval, sizeof(_prefs->advert_interval));  // 78
    file.read(pad, 1);                                                                // 79 : 1 byte unused (was rx_boosted_gain in v1.14.1, moved to end for upgrade compat)
    file.read((uint8_t *)&_prefs->rx_delay_base, sizeof(_prefs->rx_delay_base));      // 80
    file.read((uint8_t *)&_prefs->tx_delay_factor, sizeof(_prefs->tx_delay_factor));  // 84
    file.read((uint8_t *)&_prefs->guest_password[0], sizeof(_prefs->guest_password)); // 88
    file.read((uint8_t *)&_prefs->direct_tx_delay_factor, sizeof(_prefs->direct_tx_delay_factor)); // 104
    file.read(pad, 4); // 108 : 4 bytes unused
    file.read((uint8_t *)&_prefs->sf, sizeof(_prefs->sf));                                         // 112
    file.read((uint8_t *)&_prefs->cr, sizeof(_prefs->cr));                                         // 113
    file.read((uint8_t *)&_prefs->allow_read_only, sizeof(_prefs->allow_read_only));               // 114
    file.read((uint8_t *)&_prefs->multi_acks, sizeof(_prefs->multi_acks));                         // 115
    file.read((uint8_t *)&_prefs->bw, sizeof(_prefs->bw));                                         // 116
    file.read((uint8_t *)&_prefs->agc_reset_interval, sizeof(_prefs->agc_reset_interval));         // 120
    file.read((uint8_t *)&_prefs->path_hash_mode, sizeof(_prefs->path_hash_mode));                 // 121
    file.read((uint8_t *)&_prefs->loop_detect, sizeof(_prefs->loop_detect));                       // 122
    file.read(pad, 1);                                                                             // 123
    file.read((uint8_t *)&_prefs->flood_max, sizeof(_prefs->flood_max));                           // 124
    file.read((uint8_t *)&_prefs->flood_advert_interval, sizeof(_prefs->flood_advert_interval));   // 125
    file.read((uint8_t *)&_prefs->interference_threshold, sizeof(_prefs->interference_threshold)); // 126
    file.read((uint8_t *)&_prefs->bridge_enabled, sizeof(_prefs->bridge_enabled));                 // 127
    file.read((uint8_t *)&_prefs->bridge_delay, sizeof(_prefs->bridge_delay));                     // 128
    file.read((uint8_t *)&_prefs->bridge_pkt_src, sizeof(_prefs->bridge_pkt_src));                 // 130
    file.read((uint8_t *)&_prefs->bridge_baud, sizeof(_prefs->bridge_baud));                       // 131
    file.read((uint8_t *)&_prefs->bridge_channel, sizeof(_prefs->bridge_channel));                 // 135
    file.read((uint8_t *)&_prefs->bridge_secret, sizeof(_prefs->bridge_secret));                   // 136
    file.read((uint8_t *)&_prefs->powersaving_enabled, sizeof(_prefs->powersaving_enabled));       // 152
    file.read(pad, 3);                                                                             // 153
    file.read((uint8_t *)&_prefs->gps_enabled, sizeof(_prefs->gps_enabled));                       // 156
    file.read((uint8_t *)&_prefs->gps_interval, sizeof(_prefs->gps_interval));                     // 157
    file.read((uint8_t *)&_prefs->advert_loc_policy, sizeof (_prefs->advert_loc_policy));          // 161
    file.read((uint8_t *)&_prefs->discovery_mod_timestamp, sizeof(_prefs->discovery_mod_timestamp)); // 162
    file.read((uint8_t *)&_prefs->adc_multiplier, sizeof(_prefs->adc_multiplier));                 // 166
    file.read((uint8_t *)_prefs->owner_info, sizeof(_prefs->owner_info));                          // 170
    file.read((uint8_t *)&_prefs->rx_boosted_gain, sizeof(_prefs->rx_boosted_gain));               // 290
    file.read((uint8_t *)&_prefs->flood_max_unscoped, sizeof(_prefs->flood_max_unscoped));         // 291
    file.read((uint8_t *)&_prefs->flood_max_advert, sizeof(_prefs->flood_max_advert));             // 292
    file.read((uint8_t *)&_prefs->radio_fem_rxgain, sizeof(_prefs->radio_fem_rxgain));             // 293
    file.read((uint8_t *)&_prefs->cad_enabled, sizeof(_prefs->cad_enabled));                       // 294
    // next: 295

    // sanitise bad pref values
    _prefs->rx_delay_base = constrain(_prefs->rx_delay_base, 0, 20.0f);
    _prefs->tx_delay_factor = constrain(_prefs->tx_delay_factor, 0, 2.0f);
    _prefs->direct_tx_delay_factor = constrain(_prefs->direct_tx_delay_factor, 0, 2.0f);
    _prefs->airtime_factor = constrain(_prefs->airtime_factor, 0, 9.0f);
    _prefs->freq = constrain(_prefs->freq, 150.0f, 2500.0f);
    _prefs->bw = constrain(_prefs->bw, 7.8f, 500.0f);
    _prefs->sf = constrain(_prefs->sf, 5, 12);
    _prefs->cr = constrain(_prefs->cr, 5, 8);
    _prefs->tx_power_dbm = constrain(_prefs->tx_power_dbm, -9, 30);
    _prefs->multi_acks = constrain(_prefs->multi_acks, 0, 1);
    _prefs->adc_multiplier = constrain(_prefs->adc_multiplier, 0.0f, 10.0f);
    _prefs->path_hash_mode = constrain(_prefs->path_hash_mode, 0, 2);   // NOTE: mode 3 reserved for future

    // sanitise bad bridge pref values
    _prefs->bridge_enabled = constrain(_prefs->bridge_enabled, 0, 1);
    _prefs->bridge_delay = constrain(_prefs->bridge_delay, 0, 10000);
    _prefs->bridge_pkt_src = constrain(_prefs->bridge_pkt_src, 0, 1);
    _prefs->bridge_baud = constrain(_prefs->bridge_baud, 9600, BRIDGE_MAX_BAUD);
    _prefs->bridge_channel = constrain(_prefs->bridge_channel, 0, 14);

    _prefs->powersaving_enabled = constrain(_prefs->powersaving_enabled, 0, 1);

    _prefs->gps_enabled = constrain(_prefs->gps_enabled, 0, 1);
    _prefs->advert_loc_policy = constrain(_prefs->advert_loc_policy, 0, 2);

    // sanitise settings
    _prefs->rx_boosted_gain = constrain(_prefs->rx_boosted_gain, 0, 1); // boolean
    _prefs->radio_fem_rxgain = constrain(_prefs->radio_fem_rxgain, 0, 1); // boolean
    _prefs->radio_fem_txgain = constrain(_prefs->radio_fem_txgain, 0, 1); // boolean
    _prefs->cad_enabled = constrain(_prefs->cad_enabled, 0, 1); // boolean

    file.close();
  }
}

bool CommonCLI::savePrefs(FILESYSTEM* fs) {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  fs->remove("/prefs.json");
  File file = fs->open("/prefs.json", FILE_O_WRITE);
#elif defined(RP2040_PLATFORM)
  File file = fs->open("/prefs.json", "w");
#else
  File file = fs->open("/prefs.json", "w", true);
#endif
  if (file) {
    bool success = _prefs->saveSerial(file);
    file.close();
    return success;
  }
  return false;
}

#define MIN_LOCAL_ADVERT_INTERVAL   60

void CommonCLI::savePrefs() {
  if (_prefs->advert_interval * 2 < MIN_LOCAL_ADVERT_INTERVAL) {
    _prefs->advert_interval = 0;  // turn it off, now that device has been manually configured
  }
  _callbacks->savePrefs();
  _prefs->clearDirty();
}

uint8_t CommonCLI::buildAdvertData(uint8_t node_type, uint8_t* app_data) {
  if (_prefs->advert_loc_policy == ADVERT_LOC_NONE) {
    AdvertDataBuilder builder(node_type, _prefs->node_name);
    return builder.encodeTo(app_data);
  } else if (_prefs->advert_loc_policy == ADVERT_LOC_SHARE) {
    AdvertDataBuilder builder(node_type, _prefs->node_name, _sensors->node_lat, _sensors->node_lon);
    return builder.encodeTo(app_data);
  } else {
    AdvertDataBuilder builder(node_type, _prefs->node_name, _prefs->node_lat, _prefs->node_lon);
    return builder.encodeTo(app_data);
  }
}

void CommonCLI::handleCommand(uint32_t sender_timestamp, char* command, char* reply) {
    if (_prefs->getRadioPrefs()->handleCommand(command, sender_timestamp, reply)) {   // is a radio CLI command?
      if (_prefs->getRadioPrefs()->isDirty()) { savePrefs(); }
      return;
    }
    // hook for variant-specific CLI processing
    if (_board->handleCommand(command, sender_timestamp, reply)) {
      if (_prefs->isDirty()) { savePrefs(); }
      return;
    }

    CliCommand cmd(command, reply, 160);
    if (cmd.isGet() || cmd.isSet()) {
      if (!handleVar(sender_timestamp, cmd)) {
        cmd.replyf(cmd.isGet() ? "??: %s" : "unknown config: %s", &command[4]);
      }
    } else if (cmd.is("poweroff") || cmd.is("shutdown")) {
      _board->powerOff();  // doesn't return
    } else if (cmd.is("reboot")) {
      _board->reboot();  // doesn't return
    } else if (cmd.is("clkreboot")) {
      // Reset clock
      getRTCClock()->setCurrentTime(1715770351);  // 15 May 2024, 8:50pm
      _board->reboot();  // doesn't return
    } else if (cmd.isCommand("advert.zerohop")) {
      // send zerohop advert
      _callbacks->sendSelfAdvertisement(1500, false);  // longer delay, give CLI response time to be sent first
      strcpy(reply, "OK - zerohop advert sent");
    } else if (cmd.is("advert")) {
      // send flood advert
      _callbacks->sendSelfAdvertisement(1500, true);  // longer delay, give CLI response time to be sent first
      strcpy(reply, "OK - Advert sent");
    } else if (cmd.is("clock sync")) {
      uint32_t curr = getRTCClock()->getCurrentTime();
      if (sender_timestamp > curr) {
        getRTCClock()->setCurrentTime(sender_timestamp + 1);
        CommonGpsPrefs::onClockSetManually(*_sensors);
        uint32_t now = getRTCClock()->getCurrentTime();
        DateTime dt = DateTime(now);
        sprintf(reply, "OK - clock set: %02d:%02d - %d/%d/%d UTC", dt.hour(), dt.minute(), dt.day(), dt.month(), dt.year());
      } else {
        strcpy(reply, "ERR: clock cannot go backwards");
      }
    } else if (cmd.is("start ota")) {
      if (!_board->startOTAUpdate(_prefs->node_name, reply)) {
        strcpy(reply, "Error");
      }
    } else if (cmd.is("clock")) {
      uint32_t now = getRTCClock()->getCurrentTime();
      DateTime dt = DateTime(now);
      sprintf(reply, "%02d:%02d - %d/%d/%d UTC", dt.hour(), dt.minute(), dt.day(), dt.month(), dt.year());
    } else if (cmd.isCommand("time")) {  // set time (to epoch seconds)
      uint32_t secs;
      uint32_t curr = getRTCClock()->getCurrentTime();
      if (!ArgParser::parseUInt32(cmd.arg(), 0, UINT32_MAX, secs)) {
        strcpy(reply, "(ERR: invalid epoch seconds)");
      } else if (secs > curr) {
        getRTCClock()->setCurrentTime(secs);
        CommonGpsPrefs::onClockSetManually(*_sensors);
        uint32_t now = getRTCClock()->getCurrentTime();
        DateTime dt = DateTime(now);
        sprintf(reply, "OK - clock set: %02d:%02d - %d/%d/%d UTC", dt.hour(), dt.minute(), dt.day(), dt.month(), dt.year());
      } else {
        strcpy(reply, "(ERR: clock cannot go backwards)");
      }
    } else if (cmd.is("neighbors")) {
      _callbacks->formatNeighborsReply(reply);
    } else if (cmd.isCommand("neighbor.remove")) {
      uint8_t pubkey[PUB_KEY_SIZE];
      size_t pubkey_len;
      if (cmd.text() != NULL && ArgParser::parseHexBytes(cmd.arg(), pubkey, sizeof(pubkey), pubkey_len)) {   // blank prefix matches all
        _callbacks->removeNeighbor(pubkey, pubkey_len);
        strcpy(reply, "OK");
      } else {
        strcpy(reply, "ERR: bad pubkey");
      }
    } else if (cmd.isCommand("tempradio")) {
      float freq, bw;
      uint8_t sf, cr;
      uint32_t temp_timeout_mins;
      ArgParser::List args(cmd.arg());
      if (args.nextFloat(150.0f, 2500.0f, freq) && args.nextFloat(7.0f, 500.0f, bw) &&
          args.nextUInt(5, 12, sf) && args.nextUInt(5, 8, cr) &&
          args.nextUInt(1, MAX_TEMP_RADIO_MINS, temp_timeout_mins) && args.atEnd()) {
        _callbacks->applyTempRadioParams(freq, bw, sf, cr, temp_timeout_mins);
        sprintf(reply, "OK - temp params for %d mins", (int)temp_timeout_mins);
      } else {
        strcpy(reply, "Error, invalid params");
      }
    } else if (cmd.isCommand("password") && cmd.text() == NULL) {
      cmd.fail(MISSING_VALUE);
    } else if (cmd.isCommand("password")) {
      // change admin password
      char pw[sizeof(_prefs->password)];
      StrHelper::strncpy(pw, cmd.text(), sizeof(pw));
      if (strcmp(pw, _prefs->guest_password) == 0 || (_prefs->ro_password[0] && strcmp(pw, _prefs->ro_password) == 0)) {
        strcpy(reply, "Error, must differ from guest and ro passwords");
      } else {
        strcpy(_prefs->password, pw);
        cmd.ok("password now: %s", _prefs->password);   // echo back just to let admin know for sure!!
      }
    } else if (cmd.is("clear stats")) {
      _callbacks->clearStats();
      strcpy(reply, "(OK - stats reset)");
    } else if (sender_timestamp == 0 && cmd.is("erase")) {
      bool s = _callbacks->formatFileSystem();
      sprintf(reply, "File system erase: %s", s ? "OK" : "Err");
    } else if (cmd.is("ver")) {
      sprintf(reply, "%s (Build: %s)", _callbacks->getFirmwareVer(), _callbacks->getBuildDate());
    } else if (cmd.is("board")) {
      sprintf(reply, "%s", _board->getManufacturerName());
    } else if (cmd.is("power")) {
      const char* usb_state = _board->hasUsbPowerDetect()
                                  ? (_board->isUsbPowered() ? "yes" : "no")
                                  : "n/a";
      const char* solar_state = _board->hasSolarChargerDetect()
                                    ? (_board->isSolarChargerActive() ? "yes" : "no")
                                    : "n/a";
      snprintf(reply, 160, "batt:%u mV usb:%s solar_chg:%s ext:%s charger:%s",
              (unsigned)_board->getBattMilliVolts(),
              usb_state,
              solar_state,
              _board->isExternalPowered() ? "yes" : "no",
              _board->isChargerActive() ? "yes" : "no");
    } else if (cmd.isCommand("sensor get")) {
      const char* val = _sensors->getSettingByKey(cmd.arg());
      if (val != NULL) {
        cmd.replyf("> %s", val);
      } else {
        strcpy(reply, "null");
      }
    } else if (cmd.isCommand("sensor set") && strlen(cmd.arg()) >= sizeof(tmp)) {
      strcpy(reply, "can't find custom var");   // would not fit tmp
    } else if (cmd.isCommand("sensor set")) {
      strcpy(tmp, cmd.arg());
      const char *parts[2];
      int num = mesh::Utils::parseTextParts(tmp, parts, 2, ' ');
      const char *key = (num > 0) ? parts[0] : "";
      const char *value = (num > 1) ? parts[1] : "null";
      if (_sensors->setSettingValue(key, value)) {
        strcpy(reply, "ok");
      } else {
        strcpy(reply, "can't find custom var");
      }
    } else if (cmd.isCommand("sensor list")) {
      char* dp = reply;
      int32_t start = 0;
      int end = _sensors->getNumSettings();
      if (*cmd.arg() && !ArgParser::parseInt32(cmd.arg(), 0, INT32_MAX, start)) {
        strcpy(reply, "Error, invalid start index");
      } else if (start >= end) {
        strcpy(reply, "no custom var");
      } else {
        const int reply_max = 160;    // callers pass a 160-byte reply buffer
        const int next_reserve = 16;  // room for "... next:NNN"
        sprintf(dp, "%d vars\n", end);
        dp = strchr(dp, 0);
        int i;
        for (i = start; i < end; i++) {
          const char* name = _sensors->getSettingName(i);
          const char* value = _sensors->getSettingValue(i);
          if (name == NULL) name = "?";
          if (value == NULL) value = "";
          int room = reply_max - next_reserve - (int)(dp - reply);
          int need = snprintf(NULL, 0, "%s=%s\n", name, value);
          if (need >= room && i > start) break;   // continue on the next page
          snprintf(dp, room, "%s=%s\n", name, value);   // a single oversized entry is truncated
          dp = strchr(dp, 0);
          if (need >= room) { i++; break; }
        }
        if (i < end) {
          snprintf(dp, reply_max - (int)(dp - reply), "... next:%d", i);
        } else if (dp > reply && *(dp-1) == '\n') {
          *(dp-1) = 0; // remove last CR
        }
      }
    } else if (_prefs->getGpsPrefs()->handleCommand(command, *_sensors, reply)) {
      if (_prefs->getGpsPrefs()->isDirty()) savePrefs();
    } else if (cmd.isCommand("region")) {
      handleRegionCmd(command, reply);
#if ENV_INCLUDE_GPS == 1
    } else if (cmd.is("gps setloc")) {
      _prefs->node_lat = _sensors->node_lat;
      _prefs->node_lon = _sensors->node_lon;
      _prefs->getGpsPrefs()->applyGuardReference(*_sensors);
      cmd.ok();
    } else if (cmd.isCommand("gps advert")) {   // same as get/set advert.loc
      if (*cmd.arg() == 0) {
        cmd.showOption(_prefs->advert_loc_policy, ADVERT_LOC_NAMES, "Error, invalid policy");
      } else {
        cmd.parseOption(_prefs->advert_loc_policy, ADVERT_LOC_NAMES, "Error, invalid policy");
      }
#endif
    } else if (cmd.isCommand("powersaving")) {
      bool enable;
      if (*cmd.arg() == 0) {
        strcpy(reply, _prefs->powersaving_enabled ? "on" : "off");
      } else if (!ArgParser::parseOnOff(cmd.arg(), enable)) {
        strcpy(reply, "Error: state must be on or off");
      } else if (!enable) {
        _prefs->powersaving_enabled = 0;
        cmd.ok("off");
      } else {
#if defined(NRF52_PLATFORM)
        _prefs->powersaving_enabled = 1;
        cmd.ok("on - Immediate effect");
#elif defined(ESP32) && !defined(WITH_BRIDGE)
        _prefs->powersaving_enabled = 1;
        cmd.ok("on - After 2 minutes");
#elif defined(WITH_BRIDGE)
        strcpy(reply, "Bridge not supported");
#else
        strcpy(reply, "Board not supported");
#endif
      }
    } else if (cmd.is("log start")) {
      _callbacks->setLoggingOn(true);
      strcpy(reply, "   logging on");
    } else if (cmd.is("log stop")) {
      _callbacks->setLoggingOn(false);
      strcpy(reply, "   logging off");
    } else if (cmd.is("log erase")) {
      _callbacks->eraseLogFile();
      strcpy(reply, "   log erased");
    } else if (sender_timestamp == 0 && cmd.is("log")) {
      _callbacks->dumpLogFile();
      strcpy(reply, "   EOF");
    } else if (sender_timestamp == 0 && cmd.isCommand("stats-packets")) {
      _callbacks->formatPacketStatsReply(reply);
    } else if (sender_timestamp == 0 && cmd.isCommand("stats-radio")) {
      _callbacks->formatRadioStatsReply(reply);
    } else if (sender_timestamp == 0 && cmd.isCommand("stats-core")) {
      _callbacks->formatStatsReply(reply);
    } else {
      strcpy(reply, "Unknown command");
    }
    if (cmd.isChanged()) savePrefs();
}

// Handles 'get' and 'set'. The caller saves the prefs if they were changed.
bool CommonCLI::handleVar(uint32_t sender_timestamp, CliCommand& cmd) {
  bool enabled;

  enabled = _prefs->allow_read_only;
  if (cmd.var("allow.read.only", enabled)) {
    if (cmd.isChanged()) _prefs->allow_read_only = enabled;
    return true;
  }

  uint32_t interval = _prefs->flood_advert_interval;   // hours
  if (cmd.var("flood.advert.interval", interval, 0, 168, FLOOD_ADVERT_RANGE)) {
    if (cmd.isChanged() && interval > 0 && interval < 3) {
      cmd.fail(FLOOD_ADVERT_RANGE);
    } else if (cmd.isChanged()) {
      _prefs->flood_advert_interval = interval;
      _callbacks->updateFloodAdvertTimer();
    }
    return true;
  }

  interval = _prefs->advert_interval * 2;   // minutes
  if (cmd.var("advert.interval", interval, 0, 240, LOCAL_ADVERT_RANGE)) {
    if (cmd.isChanged() && interval > 0 && interval < MIN_LOCAL_ADVERT_INTERVAL) {
      cmd.fail(LOCAL_ADVERT_RANGE);
    } else if (cmd.isChanged()) {
      _prefs->advert_interval = interval / 2;
      _callbacks->updateAdvertTimer();
    }
    return true;
  }

  if (cmd.option("advert.loc", _prefs->advert_loc_policy, ADVERT_LOC_NAMES, "Error, invalid policy")) return true;

  if (cmd.isGet("guest.password")) {
    cmd.replyf("> %s", _prefs->guest_password);
    return true;
  }
  if (cmd.isSet("guest.password")) {
    if (cmd.text() == NULL) {
      cmd.fail(MISSING_VALUE);
      return true;
    }
    char pw[sizeof(_prefs->guest_password)];
    StrHelper::strncpy(pw, cmd.text(), sizeof(pw));
    if (pw[0] && (strcmp(pw, _prefs->password) == 0 || strcmp(pw, _prefs->ro_password) == 0)) {
      cmd.fail("Error, must differ from admin and ro passwords");
    } else {
      strcpy(_prefs->guest_password, pw);
      cmd.ok();
    }
    return true;
  }

  if (cmd.isGet("ro.password")) {
    cmd.replyf("> %s", _prefs->ro_password);
    return true;
  }
  if (cmd.isSet("ro.password")) {
    char pw[sizeof(_prefs->ro_password)];
    StrHelper::strncpy(pw, cmd.text() ? cmd.text() : "", sizeof(pw));   // no value clears it
    if (pw[0] && (strcmp(pw, _prefs->password) == 0 || strcmp(pw, _prefs->guest_password) == 0)) {
      cmd.fail("Error, must differ from admin and guest passwords");
    } else {
      strcpy(_prefs->ro_password, pw);   // blank disables read-only logins
      cmd.ok();
    }
    return true;
  }

  if (sender_timestamp == 0 && cmd.isGet("prv.key")) {  // from serial command line only
    uint8_t prv_key[PRV_KEY_SIZE];
    int len = _callbacks->getSelfId().writeTo(prv_key, PRV_KEY_SIZE);
    mesh::Utils::toHex(tmp, prv_key, len);
    cmd.replyf("> %s", tmp);
    return true;
  }
  if (cmd.isSet("prv.key")) {
    uint8_t prv_key[PRV_KEY_SIZE];
    size_t len;
    bool success = ArgParser::parseHexBytes(cmd.arg(), prv_key, sizeof(prv_key), len);
    // only allow rekey if key is valid
    if (success && len == PRV_KEY_SIZE && mesh::LocalIdentity::validatePrivateKey(prv_key)) {
      mesh::LocalIdentity new_id;
      new_id.readFrom(prv_key, PRV_KEY_SIZE);
      _callbacks->saveIdentity(new_id);
      mesh::Utils::toHex(tmp, new_id.pub_key, PUB_KEY_SIZE);
      cmd.replyf("OK, reboot to apply! New pubkey: %s", tmp);
    } else {
      cmd.fail("Error, bad key");
    }
    return true;
  }

  if (cmd.isGet("name")) {
    cmd.replyf("> %s", _prefs->node_name);
    return true;
  }
  if (cmd.isSet("name")) {
    if (cmd.text() == NULL) {
      cmd.fail(MISSING_VALUE);
    } else if (isValidName(cmd.text())) {
      StrHelper::strncpy(_prefs->node_name, cmd.text(), sizeof(_prefs->node_name));
      cmd.ok();
    } else {
      cmd.fail("Error, bad chars");
    }
    return true;
  }

  enabled = !_prefs->disable_fwd;
  if (cmd.var("repeat", enabled)) {
    if (cmd.isChanged()) {
      _prefs->disable_fwd = !enabled;
      cmd.ok(enabled ? "OK - repeat is now ON" : "OK - repeat is now OFF");
    }
    return true;
  }

  if (cmd.var("lat", _prefs->node_lat, -90, 90) || cmd.var("lon", _prefs->node_lon, -180, 180)) {
    if (cmd.isChanged()) _prefs->getGpsPrefs()->applyGuardReference(*_sensors);
    return true;
  }

  if (cmd.var("flood.max", _prefs->flood_max, 0, 64, "Error, max 64")) return true;
  if (cmd.var("flood.max.unscoped", _prefs->flood_max_unscoped, 0, 64, "Error, max 64")) return true;
  if (cmd.var("flood.max.advert", _prefs->flood_max_advert, 0, 64, "Error, max 64")) return true;

  if (cmd.isGet("owner.info")) {
    char info[sizeof(_prefs->owner_info)];
    strcpy(info, _prefs->owner_info);
    for (char* sp = info; *sp; sp++) {
      if (*sp == '\n') *sp = '|';    // translate newline back to orig '|'
    }
    cmd.replyf("> %s", info);
    return true;
  }
  if (cmd.isSet("owner.info")) {
    if (cmd.text() == NULL) {
      cmd.fail(MISSING_VALUE);
      return true;
    }
    StrHelper::strncpy(_prefs->owner_info, cmd.text(), sizeof(_prefs->owner_info));
    for (char* sp = _prefs->owner_info; *sp; sp++) {
      if (*sp == '|') *sp = '\n';    // translate '|' to newline chars
    }
    cmd.ok();
    return true;
  }

  if (cmd.option("loop.detect", _prefs->loop_detect, "off|minimal|moderate|strict",
                 "Error, must be: off, minimal, moderate, or strict")) return true;

  if (cmd.isGet("public.key")) {
    mesh::Utils::toHex(tmp, _callbacks->getSelfId().pub_key, PUB_KEY_SIZE);
    cmd.replyf("> %s", tmp);
    return true;
  }
  if (cmd.isGet("role")) {
    cmd.replyf("> %s", _callbacks->getRole());
    return true;
  }

  if (sender_timestamp == 0 && cmd.isSet("freq")) {   // 'get freq' is a radio command
    if (ArgParser::parseFloat(cmd.arg(), 150.0f, 2500.0f, _prefs->freq)) {
      cmd.ok("OK - reboot to apply");
    } else {
      cmd.fail("Error, must be 150-2500");
    }
    return true;
  }

  if (cmd.isGet("bridge.type")) {
#ifdef WITH_RS232_BRIDGE
    cmd.replyf("> rs232");
#elif WITH_ESPNOW_BRIDGE
    cmd.replyf("> espnow");
#else
    cmd.replyf("> none");
#endif
    return true;
  }
#ifdef WITH_BRIDGE
  enabled = _prefs->bridge_enabled;
  if (cmd.var("bridge.enabled", enabled)) {
    if (cmd.isChanged()) {
      _prefs->bridge_enabled = enabled;
      _callbacks->setBridgeState(enabled);
    }
    return true;
  }
  if (cmd.var("bridge.delay", _prefs->bridge_delay, 0, 10000, "Error: delay must be between 0-10000 ms")) return true;

  uint8_t source = _prefs->bridge_pkt_src ? 1 : 0;
  if (cmd.option("bridge.source", source, "logTx|logRx|tx|rx", "Error: source must be logRx or logTx")) {
    if (cmd.isChanged()) _prefs->bridge_pkt_src = source & 1;   // tx and rx are aliases
    return true;
  }
#endif
#ifdef WITH_RS232_BRIDGE
  if (cmd.var("bridge.baud", _prefs->bridge_baud, 9600, BRIDGE_MAX_BAUD,
              "Error: baud rate must be between 9600-" TO_STRING(BRIDGE_MAX_BAUD))) {
    if (cmd.isChanged()) _callbacks->restartBridge();
    return true;
  }
#endif
#ifdef WITH_ESPNOW_BRIDGE
  if (cmd.var("bridge.channel", _prefs->bridge_channel, 1, 14, "Error: channel must be between 1-14")) {
    if (cmd.isChanged()) _callbacks->restartBridge();
    return true;
  }
  if (cmd.isGet("bridge.secret")) {
    cmd.replyf("> %s", _prefs->bridge_secret);
    return true;
  }
  if (cmd.isSet("bridge.secret")) {
    if (cmd.text() == NULL) {
      cmd.fail(MISSING_VALUE);
    } else {
      StrHelper::strncpy(_prefs->bridge_secret, cmd.text(), sizeof(_prefs->bridge_secret));
      _callbacks->restartBridge();
      cmd.ok();
    }
    return true;
  }
#endif

  if (cmd.isGet("bootloader.ver")) {
#ifdef NRF52_PLATFORM
    char ver[32];
    cmd.replyf("> %s", _board->getBootloaderVersion(ver, sizeof(ver)) ? ver : "unknown");
#else
    cmd.fail("Error: unsupported");
#endif
    return true;
  }

  if (cmd.isGet("adc.multiplier")) {
    float adc_mult = _board->getAdcMultiplier();
    if (adc_mult == 0.0f) {
      cmd.fail("Error: unsupported");
    } else {
      cmd.replyf("> %.3f", adc_mult);
    }
    return true;
  }
  if (cmd.isSet("adc.multiplier")) {
    float mult;
    if (!ArgParser::parseFloat(cmd.arg(), 0, 10, mult)) {
      cmd.fail("Error, must be from 0 to 10");
    } else if (!_board->setAdcMultiplier(mult)) {
      _prefs->adc_multiplier = 0.0f;
      cmd.fail("Error: unsupported");
    } else {
      _prefs->adc_multiplier = mult;
      if (mult == 0.0f) {
        cmd.ok("OK - using default board multiplier");
      } else {
        cmd.ok("OK - multiplier set to %.3f", mult);
      }
    }
    return true;
  }

  // Power management commands
  if (cmd.isGet("pwrmgt.support")) {
#ifdef NRF52_POWER_MANAGEMENT
    cmd.replyf("> supported");
#else
    cmd.replyf("> unsupported");
#endif
    return true;
  }
  if (cmd.isGet("pwrmgt.source")) {
#ifdef NRF52_POWER_MANAGEMENT
    cmd.replyf(_board->isExternalPowered() ? "> external" : "> battery");
#else
    cmd.fail("ERROR: Power management not supported");
#endif
    return true;
  }
  if (cmd.isGet("pwrmgt.bootreason")) {
    cmd.replyf("> Reset: %s; Shutdown: %s",
      _board->getResetReasonString(_board->getResetReason()),
      _board->getShutdownReasonString(_board->getShutdownReason()));
    return true;
  }
  if (cmd.isGet("pwrmgt.bootmv")) {
#ifdef NRF52_POWER_MANAGEMENT
    cmd.replyf("> %u mV", _board->getBootVoltage());
#else
    cmd.fail("ERROR: Power management not supported");
#endif
    return true;
  }

  if (cmd.isGet("extra.sf")) {
    const uint8_t* sf = _prefs->extra_sf;
    if (sf[0] == 0) {
      cmd.replyf("No extra SF configured");
    } else if (sf[1] == 0) {
      cmd.replyf("%d", sf[0]);
    } else if (sf[2] == 0) {
      cmd.replyf("%d,%d", sf[0], sf[1]);
    } else {
      cmd.replyf("%d,%d,%d", sf[0], sf[1], sf[2]);
    }
    return true;
  }
#if defined(USE_LR2021)
  if (cmd.isSet("extra.sf")) {
    // separated by commas (as shown by 'get'), or by spaces. No SFs turns the side detectors off
    ArgParser::List args(cmd.arg(), strchr(cmd.arg(), ',') ? ',' : ' ');
    uint8_t sideDetSFs[4];
    int num = 0;
    while (num < 3 && args.nextUInt(5, 12, sideDetSFs[num])) num++;
    sideDetSFs[num] = 0;
    if (cmd.text() != NULL && args.atEnd() && _callbacks->configSideDetectors(sideDetSFs, num, _prefs->bw)) {
      for (int i = 0; i <= num; i++) _prefs->extra_sf[i] = sideDetSFs[i];
      cmd.ok("OK - extra SFs set");
    } else {
      cmd.fail("Invalid extra SF config");
    }
    return true;
  }
#endif

  return false;
}

static char* skipSpaces(char* s) {
  while (*s == ' ') s++;
  return s;
}

static void rtrimSpaces(char* s) {
  char* e = s + strlen(s);
  while (e > s && e[-1] == ' ') *--e = '\0';
}

static char* takeToken(char** cursor) {
  char* p = skipSpaces(*cursor);
  if (*p == '\0') { *cursor = p; return nullptr; }
  char* tok = p;
  while (*p && *p != ' ') p++;
  if (*p) *p++ = '\0';
  *cursor = p;
  return tok;
}

static char* splitNameJump(char* tok) {
  for (char* q = tok; *q; q++) {
    if (*q == '|' || *q == ',') {
      *q = '\0';
      char* jump = skipSpaces(q + 1);
      rtrimSpaces(jump);
      return jump;
    }
  }
  return nullptr;
}

static bool processRegionDefSegment(RegionMap* map, char* tok, RegionEntry** cursor, char* reply) {
  char* jump = splitNameJump(tok);
  char* name = skipSpaces(tok);
  if (*name == '\0') { snprintf(reply, 160, "Err - empty name"); return false; }
  if (jump && *jump == '\0') { snprintf(reply, 160, "Err - empty jump"); return false; }

  RegionEntry* r = map->putRegion(name, (*cursor)->id);
  if (r == NULL) { snprintf(reply, 160, "Err - put failed: %s", name); return false; }
  r->flags = 0;

  if (jump) {
    RegionEntry* j = map->findByNamePrefix(jump);
    if (j == NULL) { snprintf(reply, 160, "Err - unknown jump: %s", jump); return false; }
    *cursor = j;
  } else {
    *cursor = r;
  }
  return true;
}

void CommonCLI::handleRegionCmd(char* command, char* reply) {
  reply[0] = 0;

  // `region def`: must run before parseTextParts mutates the buffer
  char* cmd = skipSpaces(command);
  if (strncmp(cmd, "region def", 10) == 0 && (cmd[10] == ' ' || cmd[10] == '\0')) {
    char* payload = skipSpaces(cmd + 10);
    rtrimSpaces(payload);
    if (*payload == '\0') { snprintf(reply, 160, "Err - empty def"); return; }

    RegionEntry* cursor = &_region_map->getWildcard();
    for (char* tok; (tok = takeToken(&payload)) != nullptr; ) {
      if (!processRegionDefSegment(_region_map, tok, &cursor, reply)) return;
    }
    _region_map->exportTo(reply, 160);
    return;
  }

  const char* parts[4];
  int n = mesh::Utils::parseTextParts(command, parts, 4, ' ');
  if (n == 1) {
    _region_map->exportTo(reply, 160);
  } else if (n >= 2 && strcmp(parts[1], "load") == 0) {
    _callbacks->startRegionsLoad();
  } else if (n >= 2 && strcmp(parts[1], "save") == 0) {
    _prefs->discovery_mod_timestamp = getRTCClock()->getCurrentTime();   // this node is now 'modified' (for discovery info)
    savePrefs();
    bool success = _callbacks->saveRegions();
    strcpy(reply, success ? "OK" : "Err - save failed");
  } else if (n >= 3 && strcmp(parts[1], "allowf") == 0) {
    auto region = _region_map->findByNamePrefix(parts[2]);
    if (region) {
      region->flags &= ~REGION_DENY_FLOOD;
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Err - unknown region");
    }
  } else if (n >= 3 && strcmp(parts[1], "denyf") == 0) {
    auto region = _region_map->findByNamePrefix(parts[2]);
    if (region) {
      region->flags |= REGION_DENY_FLOOD;
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Err - unknown region");
    }
  } else if (n >= 3 && strcmp(parts[1], "get") == 0) {
    auto region = _region_map->findByNamePrefix(parts[2]);
    if (region) {
      auto parent = _region_map->findById(region->parent);
      if (parent && parent->id != 0) {
        sprintf(reply, " %s (%s) %s", region->name, parent->name, (region->flags & REGION_DENY_FLOOD) ? "" : "F");
      } else {
        sprintf(reply, " %s %s", region->name, (region->flags & REGION_DENY_FLOOD) ? "" : "F");
      }
    } else {
      strcpy(reply, "Err - unknown region");
    }
  } else if (n >= 3 && strcmp(parts[1], "home") == 0) {
    auto home = _region_map->findByNamePrefix(parts[2]);
    if (home) {
      _region_map->setHomeRegion(home);
      sprintf(reply, " home is now %s", home->name);
    } else {
      strcpy(reply, "Err - unknown region");
    }
  } else if (n == 2 && strcmp(parts[1], "home") == 0) {
    auto home = _region_map->getHomeRegion();
    sprintf(reply, " home is %s", home ? home->name : "*");
  } else if (n >= 3 && strcmp(parts[1], "default") == 0) {
    if (strcmp(parts[2], "<null>") == 0) {
      _region_map->setDefaultRegion(NULL);
      _callbacks->onDefaultRegionChanged(NULL);
      _callbacks->saveRegions();  // persist in one atomic step
      sprintf(reply, " default scope is now <null>");
    } else {
      auto def = _region_map->findByNamePrefix(parts[2]);
      if (def == NULL) {
        def = _region_map->putRegion(parts[2], 0);  // auto-create the default region
      }
      if (def) {
        def->flags = 0;   // make sure allow flood enabled
        _region_map->setDefaultRegion(def);
        _callbacks->onDefaultRegionChanged(def);
        _callbacks->saveRegions();  // persist in one atomic step
        sprintf(reply, " default scope is now %s", def->name);
      } else {
        strcpy(reply, "Err - region table full");
      }
    }
  } else if (n == 2 && strcmp(parts[1], "default") == 0) {
    auto def = _region_map->getDefaultRegion();
    sprintf(reply, " default scope is %s", def ? def->name : "<null>");
  } else if (n >= 3 && strcmp(parts[1], "put") == 0) {
    auto parent = n >= 4 ? _region_map->findByNamePrefix(parts[3]) : &(_region_map->getWildcard());
    if (parent == NULL) {
      strcpy(reply, "Err - unknown parent");
    } else {
      auto region = _region_map->putRegion(parts[2], parent->id);
      if (region == NULL) {
        strcpy(reply, "Err - unable to put");
      } else {
        region->flags = 0;   // New default: enable flood
        strcpy(reply, "OK - (flood allowed)");
      }
    }
  } else if (n >= 3 && strcmp(parts[1], "remove") == 0) {
    auto region = _region_map->findByName(parts[2]);
    if (region) {
      if (_region_map->removeRegion(*region)) {
        strcpy(reply, "OK");
      } else {
        strcpy(reply, "Err - not empty");
      }
    } else {
      strcpy(reply, "Err - not found");
    }
  } else if (n >= 3 && strcmp(parts[1], "list") == 0) {
    uint8_t mask = 0;
    bool invert = false;
    
    if (strcmp(parts[2], "allowed") == 0) {
      mask = REGION_DENY_FLOOD;
      invert = false;  // list regions that DON'T have DENY flag
    } else if (strcmp(parts[2], "denied") == 0) {
      mask = REGION_DENY_FLOOD;
      invert = true;   // list regions that DO have DENY flag
    } else {
      strcpy(reply, "Err - use 'allowed' or 'denied'");
      return;
    }
    
    int len = _region_map->exportNamesTo(reply, 160, mask, invert);
    if (len == 0) {
      strcpy(reply, "-none-");
    }
  } else {
    strcpy(reply, "Err - ??");
  }
}
