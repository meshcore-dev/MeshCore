#include <gtest/gtest.h>
#include <algorithm>

// Arduino built-ins the wrapper uses, not provided by the mocks
using std::max;
using std::min;
inline long random(long, long) { return 0; }
#define LORA_SF 8

#include <helpers/radiolib/RadioLibWrappers.cpp>

namespace {

class FakeRadio : public PhysicalLayer {
public:
  bool powerChangeLeavesRx = false;
  bool in_rx = false, in_tx = false;
  int last_power = 0;

  int16_t standby() override { in_rx = in_tx = false; return RADIOLIB_ERR_NONE; }
  int16_t startReceive() override { standby(); in_rx = true; return RADIOLIB_ERR_NONE; }
  int16_t startTransmit(uint8_t*, size_t) override { standby(); in_tx = true; return RADIOLIB_ERR_NONE; }
  int16_t setOutputPower(int8_t dbm) override {
    last_power = dbm;
    if (powerChangeLeavesRx) standby();   // what RadioLib does on SX127x
    return RADIOLIB_ERR_NONE;
  }
};

class FakeBoard : public mesh::MainBoard {
public:
  uint16_t getBattMilliVolts() override { return 4200; }
  const char* getManufacturerName() const override { return "fake"; }
  void reboot() override {}
  uint8_t getStartupReason() const override { return BD_STARTUP_NORMAL; }
};

class FakeWrapper : public RadioLibWrapper {
public:
  using RadioLibWrapper::RadioLibWrapper;
  void setParams(float, float, uint8_t, uint8_t) override {}
  bool isReceivingPacket() override { return false; }
  float getCurrentRSSI() override { return -120; }
  void raiseIrq() { setFlag(); }   // unqualified: finds the ISR as a member or a file static
};

class StopsRxWrapper : public FakeWrapper {   // as on SX1276
public:
  using FakeWrapper::FakeWrapper;
  bool powerChangeStopsRx() const override { return true; }
};

}

TEST(RadioLibWrapperTxPower, RxRestartsWhenPowerChangeLeavesRx) {
  FakeRadio radio;
  radio.powerChangeLeavesRx = true;
  FakeBoard board;
  StopsRxWrapper wrapper(radio, board);
  uint8_t buf[8];

  wrapper.begin();
  wrapper.recvRaw(buf, sizeof(buf));
  ASSERT_TRUE(radio.in_rx);

  wrapper.setTxPower(14);
  wrapper.recvRaw(buf, sizeof(buf));
  EXPECT_TRUE(radio.in_rx);
}

TEST(RadioLibWrapperTxPower, OtherRadiosStayInRx) {
  FakeRadio radio;
  FakeBoard board;
  FakeWrapper wrapper(radio, board);
  uint8_t buf[8];

  wrapper.begin();
  wrapper.recvRaw(buf, sizeof(buf));

  wrapper.setTxPower(14);
  EXPECT_TRUE(wrapper.isInRecvMode());
}

TEST(RadioLibWrapperTxPower, PowerChangeDoesNotStopTransmit) {
  FakeRadio radio;
  radio.powerChangeLeavesRx = true;
  FakeBoard board;
  StopsRxWrapper wrapper(radio, board);
  uint8_t buf[8] = {};

  wrapper.begin();
  ASSERT_TRUE(wrapper.startSendRaw(buf, sizeof(buf)));

  wrapper.setTxPower(12);
  EXPECT_TRUE(radio.in_tx);
  wrapper.raiseIrq();  // TX interrupt arrived, but finishTransmit has yet to run
  wrapper.setTxPower(14);
  EXPECT_TRUE(radio.in_tx);
  EXPECT_EQ(0, radio.last_power);

  ASSERT_TRUE(wrapper.isSendComplete());
  wrapper.onSendFinished();
  EXPECT_EQ(14, radio.last_power);
  wrapper.recvRaw(buf, sizeof(buf));
  EXPECT_TRUE(radio.in_rx);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
