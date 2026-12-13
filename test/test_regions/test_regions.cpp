#include <gtest/gtest.h>
#include "helpers/RoutingPolicy.h"

struct File {
  operator bool() const { return false; }
  int read(void*, int) { return 0; }
  int write(const void*, int) { return 0; }
  void close() {}
};

struct FILESYSTEM {
  void mkdir(const char*) {}
  bool exists(const char*) { return false; }
  File open(const char*, const char* = "r", bool = false) { return {}; }
};

#include "helpers/TransportKeyStore.cpp"
#include "helpers/RegionMap.cpp"

void StrHelper::strncpy(char* dest, const char* src, size_t size) {
  snprintf(dest, size, "%s", src);
}

class Regions : public testing::Test {
protected:
  mesh::Packet pkt;
  TransportKeyStore store;
  RegionMap map{store};
  RegionEntry* bravo = map.putRegion("bravo", 0);
  RegionEntry* alpha = map.putRegion("#alpha", 0);
  TransportKey a, b;
  uint16_t bits;

  void SetUp() override {
    pkt.header = ROUTE_TYPE_TRANSPORT_FLOOD | (PAYLOAD_TYPE_GRP_TXT << PH_TYPE_SHIFT);
    memcpy(pkt.payload, "hello", 5);
    pkt.payload_len = 5;
    map.getTransportKeysFor(*alpha, &a, 1);
    map.getTransportKeysFor(*bravo, &b, 1);
    pkt.transport_codes[0] = a.calcTransportCode(&pkt);
    b.calcTransportCode(&pkt, &bits);
    pkt.transport_codes[1] = bits;
  }
};

TEST_F(Regions, WireFormat) {
  EXPECT_EQ(0x071a, pkt.transport_codes[0]);
  EXPECT_EQ(0xa088, bits);
  uint8_t raw[MAX_TRANS_UNIT];
  pkt.transport_codes[1] = 0;
  auto len = pkt.writeTo(raw);
  EXPECT_EQ(0, raw[3] | raw[4]);
  pkt.transport_codes[1] = bits;
  EXPECT_EQ(len, pkt.writeTo(raw));
  EXPECT_EQ(0, memcmp(raw + 1, "\x1a\x07\x88\xa0", 4));
}

TEST_F(Regions, AllowedExactMatchWinsRegardlessOfOrder) {
  EXPECT_EQ(nullptr, map.findMatch(&pkt, REGION_DENY_FLOOD));
  alpha->flags = bravo->flags = 0;
  EXPECT_EQ(alpha, map.findMatch(&pkt, REGION_DENY_FLOOD, true));
  EXPECT_EQ(0x071a, pkt.transport_codes[0]);
}

TEST_F(Regions, SecondaryNeedsAllBitsAndCanBecomePrimary) {
  bravo->flags = 0;
  pkt.transport_codes[1] = 0;
  EXPECT_EQ(nullptr, map.findMatch(&pkt, REGION_DENY_FLOOD));
  pkt.transport_codes[1] = bits & (bits - 1);
  EXPECT_EQ(nullptr, map.findMatch(&pkt, REGION_DENY_FLOOD));
  pkt.transport_codes[1] = bits | 0x0ac0;
  pkt.setPathHashCount(1);
  EXPECT_EQ(bravo, map.findMatch(&pkt, REGION_DENY_FLOOD));
  EXPECT_EQ(0x071a, pkt.transport_codes[0]);
  EXPECT_EQ(bravo, map.findMatch(&pkt, REGION_DENY_FLOOD, true));
  EXPECT_EQ(b.calcTransportCode(&pkt), pkt.transport_codes[0]);
  EXPECT_EQ(0xaac8, pkt.transport_codes[1]);
  pkt.payload[0]++;
  EXPECT_EQ(nullptr, map.findMatch(&pkt, REGION_DENY_FLOOD));
}

TEST_F(Regions, ZeroPrimaryUsesWildcardOnly) {
  bravo->flags = 0;
  pkt.transport_codes[0] = 0;
  EXPECT_EQ(&map.getWildcard(), map.findMatch(&pkt, REGION_DENY_FLOOD));
  map.getWildcard().flags = REGION_DENY_FLOOD;
  EXPECT_EQ(nullptr, map.findMatch(&pkt, REGION_DENY_FLOOD));
}

TEST_F(Regions, BitLimitAppliesOnlyToTransportFloods) {
  pkt.transport_codes[1] = 0xffff;
  EXPECT_FALSE(mesh::exceedsFloodBitLimit(&pkt, 0));
  EXPECT_TRUE(mesh::exceedsFloodBitLimit(&pkt, 15));
  EXPECT_FALSE(mesh::exceedsFloodBitLimit(&pkt, 16));
  pkt.header = ROUTE_TYPE_TRANSPORT_DIRECT;
  EXPECT_FALSE(mesh::exceedsFloodBitLimit(&pkt, 1));
}

int main(int argc, char** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
