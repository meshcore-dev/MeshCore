#include <gtest/gtest.h>
#include <helpers/ntp/NtpClock.h>

class TestClock : public mesh::RTCClock {
public:
  uint32_t now = 1000;
  int adjustments = 0;

  uint32_t getCurrentTime() override { return now; }
  void setCurrentTime(uint32_t time) override {
    now = time;
    ++adjustments;
  }
};

TEST(NtpClock, CorrectsAheadAndBehindClocks) {
  TestClock clock;
  ntp::LastReply reply;
  EXPECT_EQ(reply.received, 0U);

  reply.accept(clock, 900);
  EXPECT_EQ(reply.received, 900U);
  EXPECT_EQ(clock.now, 900U);
  EXPECT_EQ(clock.adjustments, 1);

  reply.accept(clock, 900);
  EXPECT_EQ(clock.adjustments, 1);

  reply.accept(clock, 1100);
  EXPECT_EQ(reply.received, 1100U);
  EXPECT_EQ(clock.now, 1100U);
  EXPECT_EQ(clock.adjustments, 2);
}

class NtpPacket : public ::testing::Test {
protected:
  ntp::Cookie cookie = {1, 2, 3, 4, 5, 6, 7, 8};
  uint8_t packet[ntp::packetSize] = {0x24, 1};
  static constexpr uint32_t epoch = 1800000000;

  void setTransmit(uint32_t unixSeconds) {
    const uint32_t seconds = unixSeconds + 2208988800U;
    for (int i = 0; i < 4; ++i) packet[40 + i] = seconds >> (24 - 8 * i);
  }

  void SetUp() override {
    memcpy(packet + 24, cookie, sizeof(cookie));
    setTransmit(epoch);
    memcpy(packet + 32, packet + 40, 8);
  }

  uint32_t read(size_t size = ntp::packetSize) {
    return ntp::replyEpoch(packet, size, cookie, epoch, 2100000000U);
  }
};

TEST_F(NtpPacket, AcceptsServerRepliesAcross2036Rollover) {
  EXPECT_EQ(read(), epoch);
  packet[0] = 0x1c;  // NTPv3
  for (uint32_t t : {2085978495U, 2085978496U, 2085978497U}) {
    setTransmit(t);
    packet[47] = 1;  // nonzero fraction even when the seconds field wraps to zero
    EXPECT_EQ(read(), t);
  }
}

TEST_F(NtpPacket, RejectsInvalidHeaderOrStratum) {
  EXPECT_EQ(read(47), 0U);
  for (uint8_t flags : {0xe4, 0x14, 0x2c, 0x23, 0x25}) {
    packet[0] = flags;
    EXPECT_EQ(read(), 0U);
  }
  packet[0] = 0x24;
  for (uint8_t stratum : {0, 16, 255}) {
    packet[1] = stratum;
    EXPECT_EQ(read(), 0U);
  }
}

TEST_F(NtpPacket, RequiresMatchingOriginAndPlausibleTimestamps) {
  packet[31] ^= 1;
  EXPECT_EQ(read(), 0U);
  packet[31] ^= 1;
  setTransmit(epoch - 1);
  EXPECT_EQ(read(), 0U);
  setTransmit(2100000001U);
  EXPECT_EQ(read(), 0U);
  memset(packet + 40, 0, 8);
  EXPECT_EQ(read(), 0U);
  setTransmit(epoch);
  memset(packet + 32, 0, 8);
  EXPECT_EQ(read(), 0U);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
