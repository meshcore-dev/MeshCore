#include <gtest/gtest.h>
#include <helpers/ui/RecentAdverts.h>
#include <stdint.h>
#include <string.h>

namespace {

void makePubKey(uint8_t* out, uint8_t tag) {
  memset(out, 0, PUB_KEY_SIZE);
  out[0] = tag;
  out[PUB_KEY_SIZE - 1] = static_cast<uint8_t>(tag ^ 0xA5);
}

} // namespace

TEST(RecentAdverts, DeduplicatesByPubKeyAndMovesToNewest) {
  RecentAdvertList<4> recent;
  uint8_t kA[PUB_KEY_SIZE], kB[PUB_KEY_SIZE], kC[PUB_KEY_SIZE];
  makePubKey(kA, 1);
  makePubKey(kB, 2);
  makePubKey(kC, 3);

  recent.add(kA, "SW Repeater", 100);
  recent.add(kB, "Room", 120);
  recent.add(kA, "SW Repeater", 150);
  recent.add(kC, "NE Repeater", 180);
  recent.add(kA, "SW Repeater Renamed", 210);

  ASSERT_EQ(3, recent.count());
  EXPECT_STREQ("Room", recent[0].name);
  EXPECT_EQ(120u, recent[0].recv_timestamp);
  EXPECT_STREQ("NE Repeater", recent[1].name);
  EXPECT_EQ(180u, recent[1].recv_timestamp);
  EXPECT_STREQ("SW Repeater Renamed", recent[2].name);
  EXPECT_EQ(210u, recent[2].recv_timestamp);

  // Refreshing the already-newest entry updates it in place without duplicating.
  recent.add(kA, "SW Repeater Latest", 240);
  ASSERT_EQ(3, recent.count());
  EXPECT_STREQ("Room", recent[0].name);
  EXPECT_STREQ("NE Repeater", recent[1].name);
  EXPECT_STREQ("SW Repeater Latest", recent[2].name);
  EXPECT_EQ(240u, recent[2].recv_timestamp);
}

TEST(RecentAdverts, ComparesFullPubKeyBytesNotJustPrefixOrName) {
  RecentAdvertList<4> recent;
  uint8_t kA[PUB_KEY_SIZE], kB[PUB_KEY_SIZE], kZero[PUB_KEY_SIZE];
  memset(kA, 0x11, PUB_KEY_SIZE);
  memset(kB, 0x11, PUB_KEY_SIZE);
  kB[PUB_KEY_SIZE - 1] = 0x22; // differ only on final byte
  memset(kZero, 0, PUB_KEY_SIZE);

  // All-zero pub_key is stored cleanly and does not collide with empty unused slots.
  recent.add(kZero, "ZeroKey", 5);
  recent.add(kA, "Relay", 10);
  recent.add(kB, "Relay", 20);

  ASSERT_EQ(3, recent.count());
  EXPECT_EQ(0, memcmp(kZero, recent[0].pub_key, PUB_KEY_SIZE));
  EXPECT_EQ(0, memcmp(kA, recent[1].pub_key, PUB_KEY_SIZE));
  EXPECT_EQ(10u, recent[1].recv_timestamp);
  EXPECT_EQ(0, memcmp(kB, recent[2].pub_key, PUB_KEY_SIZE));
  EXPECT_EQ(20u, recent[2].recv_timestamp);

  // Re-hearing the all-zero key moves it to newest without colliding with empty slots.
  recent.add(kZero, "ZeroKeyUpdated", 25);
  ASSERT_EQ(3, recent.count());
  EXPECT_EQ(0, memcmp(kA, recent[0].pub_key, PUB_KEY_SIZE));
  EXPECT_EQ(0, memcmp(kB, recent[1].pub_key, PUB_KEY_SIZE));
  EXPECT_EQ(0, memcmp(kZero, recent[2].pub_key, PUB_KEY_SIZE));
  EXPECT_STREQ("ZeroKeyUpdated", recent[2].name);
  EXPECT_EQ(25u, recent[2].recv_timestamp);
}

TEST(RecentAdverts, RefreshesOldestBeforeEvictingLRUWhenFull) {
  RecentAdvertList<3> recent;
  uint8_t kA[PUB_KEY_SIZE], kB[PUB_KEY_SIZE], kC[PUB_KEY_SIZE], kD[PUB_KEY_SIZE], kE[PUB_KEY_SIZE];
  makePubKey(kA, 1);
  makePubKey(kB, 2);
  makePubKey(kC, 3);
  makePubKey(kD, 4);
  makePubKey(kE, 5);

  recent.add(kA, "NodeA", 10);
  recent.add(kB, "NodeB", 20);
  recent.add(kC, "NodeC", 30);
  // Refresh oldest (A), so B becomes oldest and C stays middle: [B, C, A].
  recent.add(kA, "NodeA", 40);
  // Refresh middle (C) while full, moving C to newest: [B, A, C].
  recent.add(kC, "NodeC2", 42);
  ASSERT_EQ(3, recent.count());
  EXPECT_EQ(0, memcmp(kB, recent[0].pub_key, PUB_KEY_SIZE));
  EXPECT_EQ(0, memcmp(kA, recent[1].pub_key, PUB_KEY_SIZE));
  EXPECT_EQ(0, memcmp(kC, recent[2].pub_key, PUB_KEY_SIZE));
  EXPECT_STREQ("NodeC2", recent[2].name);
  EXPECT_EQ(42u, recent[2].recv_timestamp);

  // Self-aliasing update referencing recent[0] (B) moves B to newest: [A, C, B].
  recent.add(recent[0].pub_key, recent[0].name, 45);
  // Inserting D then E evicts oldest in LRU order (A first, then C): [B, D, E].
  recent.add(kD, "NodeD", 50);
  recent.add(kE, "NodeE", 60);

  ASSERT_EQ(3, recent.count());
  EXPECT_EQ(0, memcmp(kB, recent[0].pub_key, PUB_KEY_SIZE));
  EXPECT_STREQ("NodeB", recent[0].name);
  EXPECT_EQ(45u, recent[0].recv_timestamp);
  EXPECT_EQ(0, memcmp(kD, recent[1].pub_key, PUB_KEY_SIZE));
  EXPECT_STREQ("NodeD", recent[1].name);
  EXPECT_EQ(50u, recent[1].recv_timestamp);
  EXPECT_EQ(0, memcmp(kE, recent[2].pub_key, PUB_KEY_SIZE));
  EXPECT_STREQ("NodeE", recent[2].name);
  EXPECT_EQ(60u, recent[2].recv_timestamp);
}

TEST(RecentAdverts, HandlesTruncationBoundaryCapacitiesAndClearReuse) {
  RecentAdvertList<0> zeroCap;
  uint8_t kA[PUB_KEY_SIZE], kB[PUB_KEY_SIZE];
  makePubKey(kA, 1);
  makePubKey(kB, 2);

  zeroCap.add(kA, "Ignored", 1);
  EXPECT_EQ(0, zeroCap.count());

  RecentAdvertList<1> single;
  single.add(nullptr, "Ignored", 5);
  EXPECT_EQ(0, single.count());

  single.add(kA, "01234567890123456789012345678901EXTRA", 10);
  ASSERT_EQ(1, single.count());
  EXPECT_EQ(31u, strlen(single[0].name));
  EXPECT_STREQ("0123456789012345678901234567890", single[0].name);

  single.add(kA, nullptr, 15);
  ASSERT_EQ(1, single.count());
  EXPECT_STREQ("", single[0].name);
  EXPECT_EQ(15u, single[0].recv_timestamp);

  single.add(kB, "Next", 20);
  ASSERT_EQ(1, single.count());
  EXPECT_STREQ("Next", single[0].name);

  single.clear();
  EXPECT_EQ(0, single.count());
  single.add(kA, "Reused", 25);
  ASSERT_EQ(1, single.count());
  EXPECT_STREQ("Reused", single[0].name);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
