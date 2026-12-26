#include <Arduino.h>
#include <Wire.h>

#include "WioTrackerL1Board.h"
#include <helpers/ArgParser.h>

void WioTrackerL1Board::begin() {
  NRF52BoardDCDC::begin();
  btn_prev_state = HIGH;

  pinMode(PIN_VBAT_READ, INPUT); // VBAT ADC input
  // Set all button pins to INPUT_PULLUP
  pinMode(PIN_BUTTON1, INPUT_PULLUP);
  pinMode(PIN_BUTTON2, INPUT_PULLUP);
  pinMode(PIN_BUTTON3, INPUT_PULLUP);
  pinMode(PIN_BUTTON4, INPUT_PULLUP);
  pinMode(PIN_BUTTON5, INPUT_PULLUP);
  pinMode(PIN_BUTTON6, INPUT_PULLUP);

  #if defined(PIN_WIRE_SDA) && defined(PIN_WIRE_SCL)
    Wire.setPins(PIN_WIRE_SDA, PIN_WIRE_SCL);
  #endif

  Wire.begin();

  pinMode(SX126X_POWER_EN, OUTPUT);
  digitalWrite(SX126X_POWER_EN, HIGH);  // D33 supplies radio and PA during radio_init()

  #ifdef P_LORA_TX_LED
    pinMode(P_LORA_TX_LED, OUTPUT);
    digitalWrite(P_LORA_TX_LED, LOW);
  #endif

  delay(10);   // give sx1262 some time to power up
}
 
void WioTrackerL1Board::attachDynamicPrefs(KeyValueStore* prefs) {
  // Do not import a saved high-drive setting or overwrite it on boot.
  _prefs = prefs;
}

const char* WioTrackerL1Board::radioConfigError() const {
  if (_configError) return _configError;
  return _tunedMHz == _requestedMHz ? nullptr : "blocked: tune";
}

void WioTrackerL1Board::describeLastTx(char* reply) const {
  char sample[16] = "n/a";
  char drive[8] = "n/a";
  if (_lastTx.sampled) snprintf(sample, sizeof(sample), "%u mV", (unsigned)_lastTx.mv);
  if (_lastTx.drive != INT8_MIN) snprintf(drive, sizeof(drive), "%d", (int)_lastTx.drive);
  const char* error = radioConfigError();
  // Keep CLI formatting defined even for a rejected, malformed request.
  const float khz = _requestedMHz * 1000.0f + 0.5f;
  const uint32_t freqKHz = khz > 0 && khz < float(UINT32_MAX) ? uint32_t(khz) : 0;
  // Board CLI callers reserve at least 160 bytes, including optional prefixes.
  snprintf(reply, 128, "> %s; sample=%s; target raw=%s; guard=%s; cfg=%s; req=%lu kHz; cap=%d",
           _lastTx.result, sample, drive, WIO_L1_1W_TX_GUARD ? "on" : "off",
           error ? error : "ready", (unsigned long)freqKHz, (int)MAX_DRIVE);
}

bool WioTrackerL1Board::handleCommand(const char* command, uint32_t sender_timestamp, char* reply) {
  if (strcmp(command, "get radio.txguard") == 0) {
    describeLastTx(reply);
    return true;
  }
  if (strcmp(command, "get radio.fem.rxgain") == 0) {
    strcpy(reply, "Error: unsupported");
    return true;
  }
  if (strncmp(command, "set radio.fem.rxgain ", 21) == 0) {
    strcpy(reply, "Error: unsupported");
    return true;
  }

  if (strcmp(command, "get radio.fem.txgain") == 0) {
    strcpy(reply, "> off");
    return true;
  }
  if (strncmp(command, "set radio.fem.txgain ", 21) == 0) {
    if (ArgParser::isWord(&command[21], "on")) {
      strcpy(reply, "Error: high drive locked off");
    } else if (ArgParser::isWord(&command[21], "off")) {
      if (_prefs) _prefs->setByKey("fem_txgain", "0");
      strcpy(reply, "OK - high drive disabled");
    } else {
      strcpy(reply, "Error: state must be on or off");
    }
    return true;
  }

  return false; // not handled
}
