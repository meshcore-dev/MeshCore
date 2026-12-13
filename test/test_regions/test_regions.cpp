#include <gtest/gtest.h>
#include <algorithm>
#include <random>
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
  uint32_t hash;

  void SetUp() override {
    pkt.header = ROUTE_TYPE_TRANSPORT_FLOOD | (PAYLOAD_TYPE_GRP_TXT << PH_TYPE_SHIFT);
    memcpy(pkt.payload, "hello", 5);
    pkt.payload_len = 5;
    map.getTransportKeysFor(*alpha, &a, 1);
    map.getTransportKeysFor(*bravo, &b, 1);
    pkt.transport_codes[0] = a.calcTransportCode(&pkt);
    b.calcTransportCode(&pkt, &hash);
    pkt.transport_codes[1] = RegionFilter::encode(&hash, 1);
  }
};

TEST_F(Regions, WireFormat) {
  ASSERT_EQ(0x071a, pkt.transport_codes[0]);
  EXPECT_EQ(0x6dc0de8fu, hash);
  EXPECT_EQ(0x1e90, pkt.transport_codes[1]);
  uint8_t raw[MAX_TRANS_UNIT];
  pkt.transport_codes[1] = 0;
  auto len = pkt.writeTo(raw);
  EXPECT_EQ(0, raw[3] | raw[4]);
  TransportKey c;
  store.getAutoKeyFor(99, "#charlie", c);
  uint32_t hashes[] = {hash, 0};
  c.calcTransportCode(&pkt, &hashes[1]);
  pkt.transport_codes[1] = RegionFilter::encode(hashes, 2);
  EXPECT_EQ(len, pkt.writeTo(raw));
  EXPECT_EQ(0, memcmp(raw + 1, "\x1a\x07\xb7\x53", 4));
}

TEST_F(Regions, AllowedExactMatchWinsRegardlessOfOrder) {
  EXPECT_EQ(nullptr, map.findMatch(&pkt, REGION_DENY_FLOOD));
  alpha->flags = bravo->flags = 0;
  EXPECT_EQ(alpha, map.findMatch(&pkt, REGION_DENY_FLOOD, true));
  EXPECT_EQ(0x071a, pkt.transport_codes[0]);
}

TEST_F(Regions, HandoffPreservesOtherDestinations) {
  bravo->flags = 0;
  pkt.transport_codes[1] = 0;
  EXPECT_EQ(nullptr, map.findMatch(&pkt, REGION_DENY_FLOOD));
  pkt.transport_codes[1] = 0x53b7;
  pkt.setPathHashCount(1);
  EXPECT_EQ(bravo, map.findMatch(&pkt, REGION_DENY_FLOOD));
  EXPECT_EQ(0x071a, pkt.transport_codes[0]);
  EXPECT_EQ(bravo, map.findMatch(&pkt, REGION_DENY_FLOOD, true));
  EXPECT_EQ(0xa579, pkt.transport_codes[0]);
  EXPECT_EQ(0x53b7, pkt.transport_codes[1]);
  bravo->flags = REGION_DENY_FLOOD;
  auto charlie = map.putRegion("charlie", 0);
  charlie->flags = 0;
  EXPECT_EQ(charlie, map.findMatch(&pkt, REGION_DENY_FLOOD));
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

TEST_F(Regions, RegionLimitCountsPrimaryAndExcludesDirect) {
  pkt.transport_codes[1] = 0x53b7;
  EXPECT_FALSE(mesh::exceedsFloodRegionLimit(&pkt, 0));
  EXPECT_TRUE(mesh::exceedsFloodRegionLimit(&pkt, 2));
  EXPECT_FALSE(mesh::exceedsFloodRegionLimit(&pkt, 3));
  pkt.header = ROUTE_TYPE_TRANSPORT_DIRECT;
  EXPECT_FALSE(mesh::exceedsFloodRegionLimit(&pkt, 1));
  bravo->flags = 0;
  EXPECT_EQ(nullptr, map.findMatch(&pkt, REGION_DENY_FLOOD));
}

TEST(RegionFilter, AllSizesAndDegenerateSets) {
  EXPECT_EQ(0, RegionFilter::encode(nullptr, 0));
  uint32_t hashes[RegionFilter::MAX_EXTRA] = {};
  std::mt19937 rng(42);
  for (unsigned trial = 0; trial < 1000; ++trial) {
    for (unsigned n = 1; n <= RegionFilter::MAX_EXTRA; ++n) {
      auto word = RegionFilter::encode(hashes, n);
      ASSERT_NE(0, word);
      ASSERT_FALSE(RegionFilter::exceedsLimit(word, n + 1));
      RegionFilter filter(word);
      for (unsigned i = 0; i < n; ++i) ASSERT_TRUE(filter.matches(hashes[i]));
      std::reverse(hashes, hashes + n);
      ASSERT_EQ(word, RegionFilter::encode(hashes, n));
    }
    for (auto& h : hashes) h = rng();
  }
}

TEST(RegionFilter, EveryWordHasBoundedCoverage) {
  EXPECT_FALSE(RegionFilter(0).matches(0));
  for (unsigned word = 1; word <= 16384; ++word) {
    RegionFilter filter(word);
    ASSERT_TRUE(filter.matches(word - 1));
    ASSERT_FALSE(filter.matches(word));
  }
  unsigned word = 16384;
  const unsigned tiers[][2] = {{131, 2}, {19, 3}, {11, 4}, {5, 5}, {3, 7}, {2, 9}};
  for (auto [q, dimensions] : tiers) {
    unsigned stride = 1;
    for (unsigned d = 1; d <= dimensions; ++d) {
      for (unsigned i = 0; i < stride * q; ++i) {
        RegionFilter filter(++word);
        unsigned hits = 0;
        for (unsigned x = 0; x < q; ++x) hits += filter.matches(x * stride + i % stride);
        ASSERT_EQ(1u, hits) << word;
      }
      stride *= q;
    }
  }
  EXPECT_EQ(65225u, word);
  while (++word <= 0xffff) ASSERT_FALSE(RegionFilter(word).matches(0));
}

int main(int argc, char** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
