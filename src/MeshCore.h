#pragma once

#include <stdint.h>
#include <stddef.h>
#include <math.h>

#define MAX_HASH_SIZE        8
#define PUB_KEY_SIZE        32
#define PRV_KEY_SIZE        64
#define SEED_SIZE           32
#define SIGNATURE_SIZE      64
#define MAX_ADVERT_DATA_SIZE  32
#define SESSION_KEY_SIZE    32
#define CIPHER_KEY_SIZE     16
#define CIPHER_BLOCK_SIZE   16

// V1
#define CIPHER_MAC_SIZE      2
#define PATH_HASH_SIZE       1

// AEAD-4 (ChaChaPoly) encryption
#define AEAD_TAG_SIZE        4
#define AEAD_NONCE_SIZE      2
#define CONTACT_FLAG_AEAD    0x80   // bit 7 of ContactInfo.flags (bit 0 = favourite, bits 1-3 = telemetry perms)
#define FEAT1_AEAD_SUPPORT   0x0001 // bit 0 of feat1 uint16_t

// Nonce and session key records are matched to a peer on this many bytes of its public key.
// NOTE: must be too long to brute-force. With a 4 byte prefix, anyone could generate a key that
//   collides with another peer's and then share (overwrite) that peer's session key and nonce records.
#define PEER_KEY_PREFIX_SIZE    8

// AEAD nonce persistence: flash holds a per-peer 'ceiling'. A nonce is only used if it's <= the ceiling in
// flash, and every boot starts counting from that ceiling, so no reset (of any kind) can reuse a nonce.
#define NONCE_RESERVE           64   // nonces reserved per flash write (and at most this many skipped per boot)
#define NONCE_MAX_ORPHANS       64   // nonce records kept for peers we've since forgotten (the secret is the same if they return)

// Session key negotiation (Phase 2)
// NOTE: kept clear of the sequential REQ_TYPE_* values the firmwares define themselves (0x08 is REQ_TYPE_SUBSCRIBE)
#define REQ_TYPE_SESSION_KEY_INIT   0x80
#define RESP_TYPE_SESSION_KEY_ACCEPT 0x80  // response type byte in PAYLOAD_TYPE_RESPONSE

#define NONCE_REKEY_THRESHOLD       60000  // start renegotiation when nonce exceeds this
#define NONCE_INITIAL_MIN           1000   // min random nonce seed for new contacts
#define NONCE_INITIAL_MAX           50000  // max random nonce seed for new contacts
#define SESSION_KEY_TIMEOUT_MS      180000 // 3 minutes per attempt
#define SESSION_KEY_MAX_RETRIES     3      // attempts per negotiation round
#define MAX_SESSION_KEYS_RAM        8      // max concurrent session key entries in RAM (LRU cache)
#define MAX_SESSION_KEYS_FLASH     48     // max entries in flash file
#define SESSION_KEY_RECORD_MIN_SIZE (PEER_KEY_PREFIX_SIZE + 3 + SESSION_KEY_SIZE)   // [pub_prefix:8][flags:1][nonce:2][key:32]
#define SESSION_KEY_RECORD_SIZE    (SESSION_KEY_RECORD_MIN_SIZE + SESSION_KEY_SIZE)  // max bytes per record (with prev_key)
#define SESSION_FLAG_PREV_VALID   0x01   // prev_session_key is valid for dual-decode
#define SESSION_KEY_STALE_THRESHOLD 50     // sends without recv before fallback to static ECDH
#define SESSION_KEY_ECB_THRESHOLD  100    // sends without recv before fallback to ECB
#define SESSION_KEY_ABANDON_THRESHOLD 255 // sends without recv before clearing AEAD + session key

#define MAX_PACKET_PAYLOAD  184
#define MAX_GROUP_DATA_LENGTH  (MAX_PACKET_PAYLOAD - CIPHER_BLOCK_SIZE - 3)
#define MAX_PATH_SIZE        64
#define MAX_TRANS_UNIT      255

#if MESH_DEBUG && ARDUINO
  #include <Arduino.h>
  #define MESH_DEBUG_PRINT(F, ...) Serial.printf("DEBUG: " F, ##__VA_ARGS__)
  #define MESH_DEBUG_PRINTLN(F, ...) Serial.printf("DEBUG: " F "\n", ##__VA_ARGS__)
#else
  #define MESH_DEBUG_PRINT(...) {}
  #define MESH_DEBUG_PRINTLN(...) {}
#endif

#if BRIDGE_DEBUG && ARDUINO
#define BRIDGE_DEBUG_PRINTLN(F, ...) Serial.printf("%s BRIDGE: " F, getLogDateTime(), ##__VA_ARGS__)
#else
#define BRIDGE_DEBUG_PRINTLN(...) {}
#endif

namespace mesh {

#define  BD_STARTUP_NORMAL     0  // getStartupReason() codes
#define  BD_STARTUP_RX_PACKET  1

class MainBoard {
public:
  virtual uint16_t getBattMilliVolts() = 0;
  virtual float getMCUTemperature() { return NAN; }
  virtual bool setAdcMultiplier(float multiplier) { return false; };
  virtual float getAdcMultiplier() const { return 0.0f; }
  virtual const char* getManufacturerName() const = 0;
  virtual void onBeforeTransmit() { }
  virtual void onAfterTransmit() { }
  virtual void reboot() = 0;
  virtual void powerOff() { /* no op */ }
  // Called by example setup() functions to signal that boot is complete.
  // Boards may override to stop a boot-indicator LED sequence or similar.
  // Default no-op: boards that don't care need not implement anything.
  virtual void onBootComplete() { /* no op */ }
  virtual uint32_t getIRQGpio() { return -1; } // not supported. Returns DIO1 (SX1262) and DIO0 (SX127x)
  virtual void sleep(uint32_t secs)  { /* no op */ }
  virtual uint32_t getGpio() { return 0; }
  virtual void setGpio(uint32_t values) {}
  virtual uint8_t getStartupReason() const = 0;
  virtual bool getBootloaderVersion(char* version, size_t max_len) { return false; }
  virtual bool startOTAUpdate(const char* id, char reply[]) { return false; }   // not supported

  // Power management interface (boards with power management override these)
  virtual bool isPwrMgtInitialised() const { return false; }
  virtual bool isExternalPowered() { return false; }
  // True while a board can identify an active battery-charging source.
  virtual bool isChargerActive() { return false; }

  // Optional, source-specific power detection. Boards that can distinguish a USB
  // supply from a solar charger override these; defaults keep every other board
  // unaffected (the generic CLI prints "n/a" when a capability is absent).
  virtual bool hasUsbPowerDetect() const { return false; }
  virtual bool isUsbPowered() { return false; }
  virtual bool hasSolarChargerDetect() const { return false; }
  virtual bool isSolarChargerActive() { return false; }
  virtual uint16_t getBootVoltage() { return 0; }
  virtual bool getWakeLpcompSupported() const { return false; }
  virtual uint32_t getResetReason() const { return 0; }
  virtual const char* getResetReasonString(uint32_t reason) { return "Not available"; }
  virtual uint8_t getShutdownReason() const { return 0; }
  virtual const char* getShutdownReasonString(uint8_t reason) { return "Not available"; }

  virtual bool handleCommand(const char* command, uint32_t sender_timestamp, char* reply) { return false; }

  // Called from the example main loops. Lets a board feed its watchdog and
  // run periodic housekeeping. Default no-op.
  virtual void loop() { /* no op */ }
};

/**
 * An abstraction of the device's Realtime Clock.
*/
class RTCClock {
  uint32_t last_unique;
protected:
  RTCClock() { last_unique = 0; }

public:
  /**
   * \returns  the current time. in UNIX epoch seconds.
  */
  virtual uint32_t getCurrentTime() = 0;

  /**
   * \param time  current time in UNIX epoch seconds.
  */
  virtual void setCurrentTime(uint32_t time) = 0;

  /**
   * override in classes that need to periodically update internal state
   */
  virtual void tick() { /* no op */}

  uint32_t getCurrentTimeUnique() {
    uint32_t t = getCurrentTime();
    if (t <= last_unique) {
      return ++last_unique;
    }
    return last_unique = t;
  }
};

}
