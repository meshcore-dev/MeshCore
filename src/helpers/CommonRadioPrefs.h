#pragma once
#include "ConfigSerializer.h"
#include "KeyValueStore.h"
#include "radiolib/PaCalibration.h"

class CommonRadioPrefs : public ConfigSerializer, public KeyValueStore {
protected:
  CommonRadioPrefs() { }

#ifdef HAS_PA_MAPPING
  int8_t legacyDrive = PA_NO_DRIVE;
#endif
  void defTxPower(int8_t& dbm, uint8_t& gain) {
#ifdef HAS_PA_MAPPING
    if (_context->op() == READ) {
      def("fem_txgain", gain);
      def("tx", legacyDrive);
    }
    def("tx_out", dbm);
#else
    def("fem_txgain", gain);
    def("tx", dbm);
#endif
  }
public:
#ifdef HAS_PA_MAPPING
  // Wait for the whole file since fem_txgain can follow tx.
  bool migrateTxPower() {
    if (legacyDrive == PA_NO_DRIVE) return false;
    setTxPower(legacyTxPower(legacyDrive, getFEMTxGain() == 1));
    legacyDrive = PA_NO_DRIVE;
    return true;
  }
#endif

  virtual float getFreq() const = 0;
  virtual void setFreq(float f) = 0;

  virtual float getBandwidth() const = 0;
  virtual void setBandwidth(float bw) = 0;

  virtual uint8_t getSpreadFactor() const = 0;
  virtual void setSpreadFactor(uint8_t sf) = 0;

  virtual uint8_t getCodingRate() const = 0;
  virtual void setCodingRate(uint8_t cr) = 0;

  virtual float getAirtimeFactor() const = 0;
  virtual void setAirtimeFactor(float af) = 0;

  virtual bool isCadEnabled() const = 0;
  virtual void setCadEnabled(bool en) = 0;

  virtual uint8_t getIntThresh() const = 0;
  virtual void setIntThresh(uint8_t t) = 0;

  virtual uint8_t getRxGain() const = 0;
  virtual void setRxGain(uint8_t g) = 0;

  virtual int8_t getTxPower() const = 0;
  virtual void setTxPower(int8_t dbm) = 0;

  virtual float getRxDelay() const = 0;
  virtual void setRxDelay(float d) = 0;

  virtual uint16_t getAgcResetInt() const = 0;
  virtual void setAgcResetInt(uint16_t secs) = 0;

  virtual uint8_t getHashMode() const = 0;
  virtual void setHashMode(uint8_t m) = 0;

  virtual uint8_t getMultiAcks() const = 0;
  virtual void setMultiAcks(uint8_t m) = 0;

  virtual float getFloodTxDelay() const = 0;
  virtual void setFloodTxDelay(float d) = 0;

  virtual float getDirectTxDelay() const = 0;
  virtual void setDirectTxDelay(float d) = 0;

  virtual uint8_t getFEMRxGain() const = 0;
  virtual void setFEMRxGain(uint8_t g) = 0;

  virtual uint8_t getFEMTxGain() const = 0;
  virtual void setFEMTxGain(uint8_t g) = 0;

  bool handleCommand(const char* command, uint32_t sender_timestamp, char* reply);

  bool setByKey(const char* key, const char* value) override;   // for dynamic key/value access
  bool getByKey(const char* key, char* value, size_t max_len) override;
};
