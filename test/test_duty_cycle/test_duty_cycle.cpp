#include <gtest/gtest.h>
#include <utility>
#include <vector>

#include "Dispatcher.cpp"
#include "helpers/StaticPoolPacketManager.cpp"

static const uint32_t HOUR = 3600000;
static const uint32_t AIRTIME = 1500;

struct FakeClock : public mesh::MillisecondClock {
  uint32_t now = 0;
  unsigned long getMillis() override { return now; }
};

struct FakeRadio : public mesh::Radio {
  FakeClock& clock;
  uint32_t started = 0;
  std::vector<uint32_t> sent;   // start times

  FakeRadio(FakeClock& c) : clock(c) { }
  int recvRaw(uint8_t*, int) override { return 0; }
  uint32_t getEstAirtimeFor(int) override { return AIRTIME; }
  float packetScore(float, int) override { return 0; }
  bool startSendRaw(const uint8_t*, int) override {
    started = clock.now;
    sent.push_back(started);
    return true;
  }
  bool isSendComplete() override { return clock.now - started >= AIRTIME; }
  void onSendFinished() override { }
  bool isInRecvMode() const override { return true; }
};

struct TestNode : public mesh::Dispatcher {
  float af;
  uint8_t reserve = 10;
  TestNode(FakeRadio& r, FakeClock& c, mesh::PacketManager& m, float af) : Dispatcher(r, c, m), af(af) { }
  float getAirtimeBudgetFactor() const override { return af; }
  uint8_t getTxReservePercent() const override { return reserve; }
  mesh::DispatcherAction onRecvPacket(mesh::Packet*) override { return ACTION_RELEASE; }
};

// Always has a packet waiting to be sent. Returns the start time of each transmission.
static std::vector<uint32_t> saturate(float af, uint32_t start, uint32_t duration) {
  FakeClock clock;
  clock.now = start;
  FakeRadio radio(clock);
  StaticPoolPacketManager mgr(4);
  TestNode node(radio, clock, mgr, af);
  node.begin();

  for (uint32_t t = 0; t < duration; t += 100) {
    if (mgr.getOutboundTotal() == 0) {
      mesh::Packet* pkt = node.obtainNewPacket();
      if (pkt) {
        pkt->header = 0;
        node.sendPacket(pkt, 0);
      }
    }
    node.loop();
    clock.now += 100;
  }
  for (auto& s : radio.sent) s -= start;
  return radio.sent;
}

static uint32_t maxHourlyAirtime(const std::vector<uint32_t>& sent) {
  size_t most = 0;
  for (size_t i = 0, j = 0; i < sent.size(); i++) {
    while (j < sent.size() && sent[j] - sent[i] < HOUR) j++;
    if (j - i > most) most = j - i;
  }
  return most * AIRTIME;
}

TEST(DutyCycle, NoHourExceedsLimit) {
  for (float af : {1.0f, 9.0f}) {
    uint32_t limit = HOUR / (1 + af);
    auto sent = saturate(af, 0, 5 * HOUR);
    EXPECT_LE(maxHourlyAirtime(sent), limit) << "af=" << af;
    EXPECT_GT(sent.size() * AIRTIME, 4 * limit) << "af=" << af;   // still uses most of the allowance
  }
}

TEST(DutyCycle, MillisWrap) {
  auto sent = saturate(9.0f, 0xFFFFFFFFu - HOUR / 2, 3 * HOUR);
  EXPECT_LE(maxHourlyAirtime(sent), HOUR / 10);
  EXPECT_GT(sent.back(), 2 * HOUR);   // keeps sending after the wrap
}

TEST(DutyCycle, ZeroFactorIsUnlimited) {
  auto sent = saturate(0.0f, 0, HOUR);
  EXPECT_GT(sent.size() * AIRTIME, HOUR * 8 / 10);
}

// Overload with flood forwards, then send one packet of our own. Is it sent within 10 seconds?
static bool ownPacketGetsOut(uint8_t reserve) {
  FakeClock clock;
  FakeRadio radio(clock);
  StaticPoolPacketManager mgr(8);
  TestNode node(radio, clock, mgr, 9.0f);
  node.reserve = reserve;
  node.begin();

  auto run = [&](uint32_t duration, bool forwards) {
    for (uint32_t t = 0; t < duration; t += 100) {
      if (forwards && mgr.getOutboundTotal() == 0) {
        mesh::Packet* pkt = node.obtainNewPacket();
        if (pkt) {
          pkt->header = ROUTE_TYPE_FLOOD;
          pkt->path_len = 1;   // has come through another node
          node.sendPacket(pkt, 1);
        }
      }
      node.loop();
      clock.now += 100;
    }
  };
  run(HOUR / 2, true);
  run(2 * 60000, false);   // let queued forwards expire
  size_t before = radio.sent.size();

  mesh::Packet* own = node.obtainNewPacket();
  own->header = ROUTE_TYPE_FLOOD;
  node.sendPacket(own, 1);
  run(10000, false);
  return radio.sent.size() == before + 1;
}

TEST(DutyCycle, ReserveKeepsRoomForOwnPackets) {
  EXPECT_TRUE(ownPacketGetsOut(10));
  EXPECT_FALSE(ownPacketGetsOut(0));
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
