#include <gtest/gtest.h>
#include <RadioLib.h>

// supplied by the variant and by Arduino.h in a firmware build
#define LORA_SF 9
using std::max;
using std::min;
inline long random(long, long) { return 0; }

#include "../../src/helpers/radiolib/RadioLibWrappers.cpp"

namespace {

class TestBoard : public mesh::MainBoard {
public:
  uint16_t getBattMilliVolts() override { return 0; }
  const char* getManufacturerName() const override { return "test"; }
  void reboot() override {}
  uint8_t getStartupReason() const override { return BD_STARTUP_NORMAL; }
};

class TestRadio : public RadioLibWrapper {
public:
  std::vector<int> script;   // reads returned first, then 'level'
  int level = -90;
  int reads = 0;

  using RadioLibWrapper::RadioLibWrapper;
  void setParams(float, float, uint8_t sf, uint8_t) override { updatePreamble(sf); }   // as the Custom*Wrapper classes do
  bool isReceivingPacket() override { return false; }
  float getCurrentRSSI() override {
    reads++;
    if (script.empty()) return level;
    int v = script.front();
    script.erase(script.begin());
    return v;
  }
};

class NoiseFloor : public ::testing::Test {
protected:
  PhysicalLayer phy;
  TestBoard board;
  TestRadio radio{phy, board};

  void SetUp() override {
    uint8_t buf[1];
    radio.begin();
    radio.recvRaw(buf, sizeof(buf));   // enters RX
    windows(1, -90);                   // seeds the floor
  }

  // one calibration window, as Dispatcher::loop() triggers every 2 s
  void windows(int n, int level) {
    radio.level = level;
    while (n-- > 0) {
      radio.triggerNoiseFloorCalibrate(6);
      for (int i = 0; i < 200; i++) radio.loop();
    }
  }
};

TEST_F(NoiseFloor, IgnoresStaleSamples) {
  windows(1, -90);
  radio.script.assign(32, -127);
  windows(1, -90);
  radio.script.assign(32, -127);
  windows(1, -90);
  EXPECT_EQ(-90, radio.getNoiseFloor());
}

TEST_F(NoiseFloor, ShortInterfererDoesNotRaiseTheFloor) {
  windows(30, -90);
  windows(2, -80);   // 4 s at +10 dB
  EXPECT_EQ(-90, radio.getNoiseFloor());
  EXPECT_TRUE(radio.isChannelActive());
}

TEST_F(NoiseFloor, PermanentLevelBecomesTheFloor) {
  windows(30, -90);
  windows(16, -80);
  EXPECT_EQ(-80, radio.getNoiseFloor());
  EXPECT_FALSE(radio.isChannelActive());
}

TEST_F(NoiseFloor, ResetAGCClearsTheHistory) {
  uint8_t buf[1];
  windows(30, -90);
  radio.resetAGC();
  radio.recvRaw(buf, sizeof(buf));
  windows(2, -80);
  EXPECT_EQ(-80, radio.getNoiseFloor());
}

TEST_F(NoiseFloor, BusyIfAnyOfThreeReadsIsOverTheThreshold) {
  radio.script = {-90, -90, -80};
  EXPECT_TRUE(radio.isChannelActive());
}

TEST_F(NoiseFloor, FreeAfterThreeQuietReads) {
  radio.reads = 0;
  EXPECT_FALSE(radio.isChannelActive());
  EXPECT_EQ(3, radio.reads);
}

TEST_F(NoiseFloor, NoReadsWhenDisabled) {
  radio.triggerNoiseFloorCalibrate(0);
  radio.reads = 0;
  EXPECT_FALSE(radio.isChannelActive());
  EXPECT_EQ(0, radio.reads);
}

TEST_F(NoiseFloor, QuietChannelNearTheStaleValue) {
  uint8_t buf[1];
  radio.begin();
  radio.recvRaw(buf, sizeof(buf));
  windows(3, -126);
  EXPECT_EQ(-120, radio.getNoiseFloor());   // clamped
  radio.level = -106;
  EXPECT_TRUE(radio.isChannelActive());
}

TEST_F(NoiseFloor, EvenCountTakesTheLowerMedian) {
  windows(1, -90);
  windows(1, -80);
  EXPECT_EQ(-90, radio.getNoiseFloor());
}

TEST_F(NoiseFloor, RadioChangeClearsTheHistory) {
  windows(30, -90);
  radio.setParams(433.175f, 62.5f, 9, 6);
  windows(1, -70);   // above SAMPLING_THRESHOLD, so the old floor would reject every sample
  EXPECT_EQ(-70, radio.getNoiseFloor());
  EXPECT_FALSE(radio.isChannelActive());
}

}  // namespace

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
