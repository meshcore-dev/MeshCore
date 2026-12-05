#include <gtest/gtest.h>
#include <string.h>
#include "Packet.h"

using namespace mesh;

// NOTE: the native test build links a non-cryptographic SHA256 stand-in (test/mocks/SHA256.h) whose
// 8-byte digest ignores payload bytes at offsets 7..29. Packets that must hash differently therefore
// differ in payload[1] (the src hash prefix).

// A direct-routed packet with 1-byte path hashes (path_len == hash count).
static Packet makeDirectPacket(uint8_t payload_type, uint8_t src_hash, uint8_t path_hash_count) {
  Packet p;
  memset(p.path, 0, sizeof(p.path));
  memset(p.payload, 0, sizeof(p.payload));
  p.header = ROUTE_TYPE_DIRECT | (payload_type << PH_TYPE_SHIFT);
  p.payload[0] = 0xD5;   // dest hash prefix
  p.payload[1] = src_hash;
  p.payload_len = 16;
  p.path_len = path_hash_count;
  for (uint8_t i = 0; i < path_hash_count; i++) p.path[i] = (uint8_t)(0x40 + i);
  return p;
}

// ── non-TRACE: same message, different position on the path ─────────────────

// The next hop forwarded our packet: one path hash fewer than our queued copy.
TEST(PacketRetryMatch, DownstreamCopyWithFewerRemainingHopsMatches) {
  Packet queued = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 2);   // path R2,R3
  Packet overheard = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 1);  // path R3
  overheard.path[0] = queued.path[1];
  EXPECT_TRUE(overheard.isRetryMatch(&queued));
}

// A copy heard much further down the path still proves that our hop was received.
TEST(PacketRetryMatch, DownstreamCopySeveralHopsFurtherMatches) {
  Packet queued = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 4);
  Packet overheard = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 1);
  overheard.path[0] = queued.path[3];
  EXPECT_TRUE(overheard.isRetryMatch(&queued));
}

// Same number of remaining hops = same stage of the path, not a forward of our copy.
TEST(PacketRetryMatch, CopyAtTheSamePathStageDoesNotMatch) {
  Packet queued = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 2);
  Packet overheard = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 2);
  EXPECT_FALSE(overheard.isRetryMatch(&queued));
}

// Chain A, R1, R2, R3, R4: R1 does not hear R2 and sends its resend (path R2,R3,R4). R3 has its own
// resend queued (path R4). R1's resend is UPSTREAM of R3's copy and must not cancel it.
TEST(PacketRetryMatch, UpstreamResendOfAnEarlierRelayDoesNotMatch) {
  Packet queued = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 1);     // R3's resend: path R4
  Packet overheard = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 3);  // R1's resend: path R2,R3,R4
  overheard.path[2] = queued.path[0];
  EXPECT_FALSE(overheard.isRetryMatch(&queued));
}

// The originator's resend is heard from two hops back.
TEST(PacketRetryMatch, OriginatorResendDoesNotMatch) {
  Packet queued = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 2);     // path R3,R4
  Packet overheard = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 4);  // path R1,R2,R3,R4
  overheard.path[2] = queued.path[0];
  overheard.path[3] = queued.path[1];
  EXPECT_FALSE(overheard.isRetryMatch(&queued));
}

// The final relay hop has an empty path; nothing can be downstream of it.
TEST(PacketRetryMatch, FinalHopResendNeverMatches) {
  Packet queued = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 0);
  Packet upstream = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 3);
  Packet sameStage = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 0);
  EXPECT_FALSE(upstream.isRetryMatch(&queued));
  EXPECT_FALSE(sameStage.isRetryMatch(&queued));
}

TEST(PacketRetryMatch, DifferentPayloadDoesNotMatch) {
  Packet queued = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 2);
  Packet other = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0B, 1);   // different message
  other.path[0] = queued.path[1];
  EXPECT_FALSE(other.isRetryMatch(&queued));
}

TEST(PacketRetryMatch, DifferentPayloadTypeDoesNotMatch) {
  Packet queued = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 2);
  Packet other = makeDirectPacket(PAYLOAD_TYPE_REQ, 0x0A, 1);   // same bytes, other type
  other.path[0] = queued.path[1];
  EXPECT_FALSE(other.isRetryMatch(&queued));
}

// The route bits are not part of the hash; a relay forwards with the plain DIRECT route type.
TEST(PacketRetryMatch, TransportRouteBitsDoNotPreventAMatch) {
  Packet queued = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 2);
  queued.header = ROUTE_TYPE_TRANSPORT_DIRECT | (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT);
  Packet overheard = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 1);
  overheard.path[0] = queued.path[1];
  EXPECT_TRUE(overheard.isRetryMatch(&queued));
}

// ── TRACE: payload equal, SNR path longer with ours as a prefix ─────────────

// A TRACE carries the collected SNRs in path[] (one byte per hop), not path hashes.
static Packet makeTracePacket(uint8_t src_hash, const uint8_t* snr_path, uint8_t path_len) {
  Packet p;
  memset(p.path, 0, sizeof(p.path));
  memset(p.payload, 0, sizeof(p.payload));
  p.header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_TRACE << PH_TYPE_SHIFT);
  p.payload[1] = src_hash;
  p.payload_len = 20;
  p.path_len = path_len;
  memcpy(p.path, snr_path, path_len);
  return p;
}

TEST(PacketRetryMatch, TraceForwardedByALaterHopMatches) {
  const uint8_t ours[] = { 0x10, 0x20 };
  const uint8_t later[] = { 0x10, 0x20, 0x30 };
  Packet queued = makeTracePacket(0x0A, ours, 2);
  Packet overheard = makeTracePacket(0x0A, later, 3);
  EXPECT_TRUE(overheard.isRetryMatch(&queued));
}

TEST(PacketRetryMatch, TraceWithSameOrShorterPathDoesNotMatch) {
  const uint8_t ours[] = { 0x10, 0x20 };
  const uint8_t same[] = { 0x10, 0x20 };
  const uint8_t shorter[] = { 0x10 };
  Packet queued = makeTracePacket(0x0A, ours, 2);
  EXPECT_FALSE(makeTracePacket(0x0A, same, 2).isRetryMatch(&queued));
  EXPECT_FALSE(makeTracePacket(0x0A, shorter, 1).isRetryMatch(&queued));
}

TEST(PacketRetryMatch, TraceWithDifferentPrefixOrPayloadDoesNotMatch) {
  const uint8_t ours[] = { 0x10, 0x20 };
  const uint8_t otherPrefix[] = { 0x10, 0x21, 0x30 };
  Packet queued = makeTracePacket(0x0A, ours, 2);
  EXPECT_FALSE(makeTracePacket(0x0A, otherPrefix, 3).isRetryMatch(&queued));
  EXPECT_FALSE(makeTracePacket(0x0B, ours, 3).isRetryMatch(&queued));
}

// ── the cached hash follows its inputs ─────────────────────────────────────

// A TRACE hop appends its SNR to path[] (path_len++) after the dedup lookup of that hop. path_len
// is part of the TRACE hash, so the cached value is stale afterwards and must be recomputed.
TEST(PacketHashCache, TraceHashFollowsTheAppendedSnr) {
  const uint8_t snrs[] = { 0x10, 0x20, 0x30 };
  Packet forwarded = makeTracePacket(0x0A, snrs, 2);
  uint8_t before[MAX_HASH_SIZE];
  memcpy(before, forwarded.calculatePacketHash(), MAX_HASH_SIZE);

  forwarded.path[forwarded.path_len++] = snrs[2];   // what Mesh::onRecvPacket() does before forwarding

  uint8_t after[MAX_HASH_SIZE];
  memcpy(after, forwarded.calculatePacketHash(), MAX_HASH_SIZE);
  EXPECT_NE(0, memcmp(before, after, MAX_HASH_SIZE));

  Packet reference = makeTracePacket(0x0A, snrs, 3);   // same inputs, never hashed before
  EXPECT_EQ(0, memcmp(reference.calculatePacketHash(), after, MAX_HASH_SIZE));
}

TEST(PacketHashCache, NonTraceHashDoesNotDependOnThePath) {
  Packet p = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 3);
  uint8_t before[MAX_HASH_SIZE];
  memcpy(before, p.calculatePacketHash(), MAX_HASH_SIZE);
  p.path_len = 1;            // removeSelfFromPath() before forwarding
  p.path[0] = 0x50;
  EXPECT_EQ(0, memcmp(before, p.calculatePacketHash(), MAX_HASH_SIZE));
}

TEST(PacketHashCache, RepeatedCallsReturnTheSameHash) {
  Packet p = makeDirectPacket(PAYLOAD_TYPE_TXT_MSG, 0x0A, 2);
  uint8_t first[MAX_HASH_SIZE];
  memcpy(first, p.calculatePacketHash(), MAX_HASH_SIZE);
  for (int i = 0; i < 3; i++) {
    EXPECT_EQ(0, memcmp(first, p.calculatePacketHash(), MAX_HASH_SIZE));
  }
}

// Two TRACEs that differ only in the number of collected SNRs are different packets to the dedup table.
TEST(PacketHashCache, TraceHashDiffersByPathLength) {
  const uint8_t snrs[] = { 0x10, 0x20 };
  Packet two = makeTracePacket(0x0A, snrs, 2);
  Packet three = makeTracePacket(0x0A, snrs, 3);   // third byte 0x00
  three.path[2] = 0x00;
  EXPECT_NE(0, memcmp(two.calculatePacketHash(), three.calculatePacketHash(), MAX_HASH_SIZE));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
