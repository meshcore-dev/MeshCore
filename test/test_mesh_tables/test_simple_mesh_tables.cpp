#include <gtest/gtest.h>
#include <string.h>
#include "helpers/SimpleMeshTables.h"

using namespace mesh;

// Build a packet that calculatePacketHash() distinguishes by payload content.
// header selects ROUTE_TYPE_FLOOD so isRouteDirect() returns false.
static Packet makeFloodPacket(uint8_t seed) {
    Packet p;
    p.header = ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT);
    p.payload[0] = seed;
    p.payload_len = 1;
    p.path_len = 0;
    return p;
}

static Packet makeDirectPacket(uint8_t seed) {
    Packet p;
    p.header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT);
    p.payload[0] = seed;
    p.payload_len = 1;
    p.path_len = 0;
    return p;
}

// ── wasSeen: pure query ───────────────────────────────────────────────────────

TEST(SimpleMeshTables, WasSeen_ReturnsFalseForUnseen) {
    SimpleMeshTables t;
    Packet p = makeFloodPacket(0x01);
    EXPECT_FALSE(t.wasSeen(&p));
}

// wasSeen shouldn't change state
TEST(SimpleMeshTables, WasSeen_IsPureQuery_DoesNotInsert) {
    SimpleMeshTables t;
    Packet p = makeFloodPacket(0x01);
    EXPECT_FALSE(t.wasSeen(&p));
    EXPECT_FALSE(t.wasSeen(&p));
}

// ── markSeen + wasSeen ───────────────────────────────────────────────────────

TEST(SimpleMeshTables, MarkSeen_MakesWasSeenReturnTrue) {
    SimpleMeshTables t;
    Packet p = makeFloodPacket(0x01);
    t.markSeen(&p);
    EXPECT_TRUE(t.wasSeen(&p));
}

TEST(SimpleMeshTables, MarkSeen_DoesNotAffectOtherPackets) {
    SimpleMeshTables t;
    Packet p1 = makeFloodPacket(0x01);
    Packet p2 = makeFloodPacket(0x02);
    t.markSeen(&p1);
    EXPECT_FALSE(t.wasSeen(&p2));
}

// Canonical pattern used at every onRecvPacket call site:
//   if (!wasSeen(pkt)) { markSeen(pkt); process(pkt); }
TEST(SimpleMeshTables, QueryThenMark_WorksCorrectly) {
    SimpleMeshTables t;
    Packet p = makeFloodPacket(0x01);
    EXPECT_FALSE(t.wasSeen(&p));
    t.markSeen(&p);
    EXPECT_TRUE(t.wasSeen(&p));
}

// ── dup stats ────────────────────────────────────────────────────────────────

TEST(SimpleMeshTables, WasSeen_IncrementsFloodDupStat) {
    SimpleMeshTables t;
    Packet p = makeFloodPacket(0x01);
    t.markSeen(&p);
    t.wasSeen(&p);
    EXPECT_EQ(1u, t.getNumFloodDups());
    EXPECT_EQ(0u, t.getNumDirectDups());
}

TEST(SimpleMeshTables, WasSeen_IncrementsDirectDupStat) {
    SimpleMeshTables t;
    Packet p = makeDirectPacket(0x01);
    t.markSeen(&p);
    t.wasSeen(&p);
    EXPECT_EQ(0u, t.getNumFloodDups());
    EXPECT_EQ(1u, t.getNumDirectDups());
}

// ── clear ────────────────────────────────────────────────────────────────────

TEST(SimpleMeshTables, Clear_RemovesSeenPacket) {
    SimpleMeshTables t;
    Packet p = makeFloodPacket(0x01);
    t.markSeen(&p);
    ASSERT_TRUE(t.wasSeen(&p));
    t.clear(&p);
    EXPECT_FALSE(t.wasSeen(&p));
}

// ── ACK dedup table ─────────────────────────────────────────────────────────
// The 6-byte ACK a companion sends for a plain text message: ack_crc, extended attempt byte, random byte.

static Packet makeAck(uint8_t attempt, uint8_t rnd) {
    Packet p;
    p.header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT);
    uint8_t a[6] = {0xDE, 0xAD, 0xBE, 0xEF, attempt, rnd};
    memcpy(p.payload, a, 6); p.payload_len = 6; p.path_len = 0;
    return p;
}

// From the review of PR #2670 (marcelverdult, 2026-12-02).
TEST(AckDedup, RetryAckWithNewAttemptByteIsNotDuplicate) {
    SimpleMeshTables t;
    Packet first = makeAck(0, 0x11);
    t.markSeen(&first);
    Packet retry = makeAck(1, 0x22);
    EXPECT_FALSE(t.wasSeen(&retry));
}

TEST(AckDedup, SameCrcAndAttemptWithOtherRandomByteIsDuplicate) {
    SimpleMeshTables t;
    Packet first = makeAck(2, 0x33);
    t.markSeen(&first);
    Packet copy = makeAck(2, 0x44);
    EXPECT_TRUE(t.wasSeen(&copy));
    EXPECT_EQ(1u, t.getNumDirectDups());
    EXPECT_EQ(0u, t.getNumFloodDups());
}

TEST(AckDedup, FourByteAckIsKeyedByItsCrc) {
    SimpleMeshTables t;
    Packet a = makeAck(0xEE, 0x11);
    a.payload_len = 4;                       // the 4-byte ACK of signed messages and repeaters
    t.markSeen(&a);
    Packet same = a;
    EXPECT_TRUE(t.wasSeen(&same));
    Packet other = a;
    other.payload[3] ^= 0x01;
    EXPECT_FALSE(t.wasSeen(&other));
}

// ACKs shorter than the key length must not pick up bytes past their payload.
TEST(AckDedup, ShortAckDoesNotReadPastItsPayload) {
    SimpleMeshTables t;
    Packet a = makeAck(0, 0);
    a.payload[0] = 0x2A; a.payload[1] = 0xFF; a.payload[2] = 0xFF; a.payload[3] = 0xFF;
    a.payload_len = 1;
    t.markSeen(&a);
    Packet b = a; b.payload[0] = 0x2B;        // same garbage behind the payload, other key byte
    EXPECT_FALSE(t.wasSeen(&b));
    Packet c = a; c.payload[1] = 0x11; c.payload[2] = 0x22;   // same key, other garbage
    EXPECT_TRUE(t.wasSeen(&c));
}

TEST(AckDedup, AllZeroCrcIsNotSeenOnAFreshTable) {
    SimpleMeshTables t;
    Packet a = makeAck(0, 0);
    memset(a.payload, 0, 4);
    EXPECT_FALSE(t.wasSeen(&a));
}

TEST(AckDedup, FloodAndDirectDuplicatesAreCountedSeparately) {
    SimpleMeshTables t;
    Packet a = makeAck(1, 0x55);
    t.markSeen(&a);
    Packet overheard = a;
    overheard.header = ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT);
    EXPECT_TRUE(t.wasSeen(&overheard));
    EXPECT_EQ(0u, t.getNumDirectDups());
    EXPECT_EQ(1u, t.getNumFloodDups());
    EXPECT_TRUE(t.wasSeen(&a));
    EXPECT_EQ(1u, t.getNumDirectDups());
}

TEST(AckDedup, ClearRemovesOnlyTheMatchingAck) {
    SimpleMeshTables t;
    Packet a = makeAck(3, 0x01);
    Packet b = makeAck(4, 0x02);
    t.markSeen(&a);
    t.markSeen(&b);
    t.clear(&a);
    EXPECT_FALSE(t.wasSeen(&a));
    EXPECT_TRUE(t.wasSeen(&b));
}

TEST(AckDedup, TableWrapsAfterMaxPacketAcks) {
    SimpleMeshTables t;
    for (uint8_t i = 0; i < MAX_PACKET_ACKS; i++) {
        Packet a = makeAck(0, i);
        a.payload[3] = i;                     // distinct CRCs
        t.markSeen(&a);
    }
    Packet first = makeAck(0, 0);
    first.payload[3] = 0;
    EXPECT_TRUE(t.wasSeen(&first));
    Packet extra = makeAck(0, 0x7F);
    extra.payload[3] = 0x7F;
    t.markSeen(&extra);                       // evicts the oldest entry
    EXPECT_FALSE(t.wasSeen(&first));
    EXPECT_TRUE(t.wasSeen(&extra));
    Packet last = makeAck(0, MAX_PACKET_ACKS - 1);
    last.payload[3] = MAX_PACKET_ACKS - 1;
    EXPECT_TRUE(t.wasSeen(&last));
}

TEST(AckDedup, AckEntriesDoNotUseUpTheFloodTable) {
    SimpleMeshTables t;
    Packet flood;                            // a flood packet that is not an ACK: lives in the shared table
    flood.header = ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT);
    flood.payload[0] = 0x5C;
    flood.payload_len = 1;
    flood.path_len = 0;
    t.markSeen(&flood);
    for (uint8_t i = 0; i < MAX_PACKET_ACKS; i++) {
        Packet a = makeAck(0, i);
        a.payload[3] = i ^ 0xA5;
        t.markSeen(&a);
    }
    EXPECT_TRUE(t.wasSeen(&flood));
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
