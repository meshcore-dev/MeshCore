#include <gtest/gtest.h>
#include <string.h>
#include "helpers/StaticPoolPacketManager.cpp"

// The queue behind Dispatcher::checkSend(): lower priority number = sent first, entries scheduled
// for the future are ignored until their time has come.

namespace {

class PacketQueueTest : public ::testing::Test {
protected:
  PacketQueue q{8};
  mesh::Packet a, b, c, d;
};

}  // namespace

TEST_F(PacketQueueTest, EmptyQueuePeeksAndGetsNull) {
  EXPECT_EQ(nullptr, q.peek(100));
  EXPECT_EQ(nullptr, q.get(100));
  EXPECT_EQ(0, q.count());
}

// The invariant checkSend() relies on: peek() selects exactly what get() would take.
TEST_F(PacketQueueTest, PeekReturnsWhatGetWouldReturnWithoutRemoving) {
  ASSERT_TRUE(q.add(&a, 0, 0));
  EXPECT_EQ(&a, q.peek(100));
  EXPECT_EQ(1, q.count());
  EXPECT_EQ(&a, q.get(100));
  EXPECT_EQ(0, q.count());
  EXPECT_EQ(nullptr, q.peek(100));
}

TEST_F(PacketQueueTest, LowerPriorityNumberIsSelectedFirst) {
  ASSERT_TRUE(q.add(&c, 2, 0));
  ASSERT_TRUE(q.add(&a, 0, 0));
  ASSERT_TRUE(q.add(&b, 1, 0));
  EXPECT_EQ(&a, q.peek(100));
  EXPECT_EQ(&a, q.get(100));
  EXPECT_EQ(&b, q.peek(100));
  EXPECT_EQ(&b, q.get(100));
  EXPECT_EQ(&c, q.get(100));
}

TEST_F(PacketQueueTest, AHigherPriorityPacketThatBecomesDuePreempts) {
  // a resend (priority 1) is due now, a routed first send (priority 0) becomes due at t=500
  ASSERT_TRUE(q.add(&b, 1, 100));
  ASSERT_TRUE(q.add(&a, 0, 500));
  EXPECT_EQ(&b, q.peek(100));
  EXPECT_EQ(&b, q.peek(499));
  EXPECT_EQ(&a, q.peek(500));   // at 500 the first send outranks the resend
  EXPECT_EQ(&a, q.get(500));
  EXPECT_EQ(&b, q.get(500));
}

TEST_F(PacketQueueTest, FutureEntriesAreIgnoredByPeekAndGet) {
  ASSERT_TRUE(q.add(&a, 0, 500));
  EXPECT_EQ(nullptr, q.peek(100));
  EXPECT_EQ(nullptr, q.get(100));
  EXPECT_EQ(0, q.countBefore(100));
  EXPECT_EQ(&a, q.peek(500));
  EXPECT_EQ(1, q.countBefore(500));
}

TEST_F(PacketQueueTest, SamePriorityIsFirstInFirstOut) {
  ASSERT_TRUE(q.add(&a, 1, 0));
  ASSERT_TRUE(q.add(&b, 1, 0));
  ASSERT_TRUE(q.add(&c, 1, 0));
  EXPECT_EQ(&a, q.get(0));
  EXPECT_EQ(&b, q.get(0));
  EXPECT_EQ(&c, q.get(0));
}

TEST_F(PacketQueueTest, RemoveByIdxReturnsTheEntryAndShiftsTheRest) {
  ASSERT_TRUE(q.add(&a, 0, 0));
  ASSERT_TRUE(q.add(&b, 1, 0));
  ASSERT_TRUE(q.add(&c, 2, 0));
  EXPECT_EQ(&b, q.removeByIdx(1));
  EXPECT_EQ(2, q.count());
  EXPECT_EQ(&a, q.itemAt(0));
  EXPECT_EQ(&c, q.itemAt(1));
  EXPECT_EQ(&a, q.get(0));
  EXPECT_EQ(&c, q.get(0));
}

TEST_F(PacketQueueTest, RemoveByIdxOutOfRangeReturnsNull) {
  ASSERT_TRUE(q.add(&a, 0, 0));
  EXPECT_EQ(nullptr, q.removeByIdx(-1));
  EXPECT_EQ(nullptr, q.removeByIdx(1));
  EXPECT_EQ(1, q.count());
}

TEST_F(PacketQueueTest, AddFailsWhenFull) {
  PacketQueue small{2};
  ASSERT_TRUE(small.add(&a, 0, 0));
  ASSERT_TRUE(small.add(&b, 0, 0));
  EXPECT_FALSE(small.add(&c, 0, 0));
  EXPECT_EQ(2, small.count());
}

// ── StaticPoolPacketManager ────────────────────────────────────────────────

TEST(StaticPoolPacketManager, PeekNextOutboundSelectsWithoutDequeuing) {
  StaticPoolPacketManager pool(4);
  mesh::Packet* p = pool.allocNew();
  ASSERT_NE(nullptr, p);
  p->header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT);
  p->sending_attempts = 1;
  pool.queueOutbound(p, 1, 0);

  EXPECT_EQ(p, pool.peekNextOutbound(0));   // the gate check must not consume the packet
  EXPECT_EQ(1, pool.getOutboundTotal());
  EXPECT_EQ(p, pool.getNextOutbound(0));
  EXPECT_EQ(nullptr, pool.peekNextOutbound(0));
}

TEST(StaticPoolPacketManager, FreeResetsPerSendResendStateAndCachedHash) {
  StaticPoolPacketManager pool(4);
  mesh::Packet* p = pool.allocNew();
  ASSERT_NE(nullptr, p);
  p->header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT);
  p->path_len = 0;
  p->payload_len = 4;
  memset(p->payload, 0x33, 4);
  uint8_t stale[MAX_HASH_SIZE];
  memcpy(stale, p->calculatePacketHash(), MAX_HASH_SIZE);
  p->sending_attempts = 2;
  p->no_retry = true;
  p->final_hop_ack_resend = true;

  pool.free(p);
  // free() appends to the end of the free list and allocNew() takes the front: drain until the slot returns
  mesh::Packet* q = NULL;
  for (int i = 0; i < 4 && q != p; i++) q = pool.allocNew();
  ASSERT_EQ(p, q);
  EXPECT_EQ(0, q->sending_attempts);
  EXPECT_FALSE(q->no_retry);
  EXPECT_FALSE(q->final_hop_ack_resend);

  // the next occupant must get a hash of its own, not the stale cached one
  memset(q->payload, 0x77, 4);
  mesh::Packet reference;
  reference.header = q->header;
  reference.path_len = 0;
  memset(reference.path, 0, sizeof(reference.path));
  memset(reference.payload, 0, sizeof(reference.payload));
  reference.payload_len = 4;
  memset(reference.payload, 0x77, 4);
  EXPECT_EQ(0, memcmp(reference.calculatePacketHash(), q->calculatePacketHash(), MAX_HASH_SIZE));
  EXPECT_NE(0, memcmp(stale, q->hash, MAX_HASH_SIZE));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
