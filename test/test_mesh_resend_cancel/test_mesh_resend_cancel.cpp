#include <gtest/gtest.h>
#include <string.h>

#include "Dispatcher.cpp"
#include "Mesh.cpp"
#include "helpers/StaticPoolPacketManager.cpp"
#include "helpers/SimpleMeshTables.h"

// Mesh.cpp references these; Identity.cpp is not part of the native test build.
namespace mesh {

Identity::Identity() {
  memset(pub_key, 0, sizeof(pub_key));
}

bool Identity::verify(const uint8_t*, const uint8_t*, int) const {
  return true;
}

LocalIdentity::LocalIdentity() : Identity() {
  memset(prv_key, 0, sizeof(prv_key));
}

void LocalIdentity::sign(uint8_t* sig, const uint8_t*, int) const {
  memset(sig, 0, SIGNATURE_SIZE);
}

void LocalIdentity::calcSharedSecret(uint8_t* secret, const uint8_t*) const {
  memset(secret, 0, PUB_KEY_SIZE);
}

}  // namespace mesh

namespace {

// Chain used below: Alice(0x0A) - R1(0x41) - R2(0x42) - R3(0x43) - R4(0x44) - Bob(0xB0)
class DummyRadio : public mesh::Radio {
public:
  int recvRaw(uint8_t*, int) override { return 0; }
  uint32_t getEstAirtimeFor(int) override { return 100; }
  float packetScore(float, int) override { return 1.0f; }
  bool startSendRaw(const uint8_t*, int) override { return true; }
  bool isSendComplete() override { return true; }
  void onSendFinished() override {}
  bool isInRecvMode() const override { return true; }
};

class DummyMillisecondClock : public mesh::MillisecondClock {
public:
  unsigned long getMillis() override { return 1000; }
};

class DummyRNG : public mesh::RNG {
public:
  void random(uint8_t* dest, size_t len) override { memset(dest, 0x42, len); }
};

class DummyRTCClock : public mesh::RTCClock {
public:
  uint32_t getCurrentTime() override { return 1700000000; }
  void setCurrentTime(uint32_t) override {}
};

class TestMesh : public mesh::Mesh {
public:
  TestMesh(mesh::Radio& radio, mesh::MillisecondClock& ms, mesh::RNG& rng, mesh::RTCClock& rtc,
           mesh::PacketManager& mgr, mesh::MeshTables& tables)
      : mesh::Mesh(radio, ms, rng, rtc, mgr, tables) {}

  bool allowPacketForward(const mesh::Packet*) override { return true; }

  using mesh::Mesh::onRecvPacket;
  using mesh::Dispatcher::noteResendTransmitted;
  using mesh::Dispatcher::resendAttemptsAllowed;
};

// The same TXT message (dest Bob, src Alice), addressed along the given remaining path.
static void fillTxtPacket(mesh::Packet* p, const uint8_t* path, uint8_t path_len) {
  memset(p->path, 0, sizeof(p->path));
  memset(p->payload, 0, sizeof(p->payload));
  p->header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT);
  p->payload[0] = 0xB0;
  p->payload[1] = 0x0A;
  p->payload[2] = 0x5A;
  p->payload_len = 16;
  p->path_len = path_len;
  memcpy(p->path, path, path_len);
}

struct MeshFixture {
  DummyRadio radio;
  DummyMillisecondClock ms;
  DummyRNG rng;
  DummyRTCClock rtc;
  StaticPoolPacketManager pool{16};
  SimpleMeshTables tables;
  TestMesh mesh{radio, ms, rng, rtc, pool, tables};

  explicit MeshFixture(uint8_t self_hash) {
    mesh.self_id.pub_key[0] = self_hash;
    memset(&mesh.self_id.pub_key[1], 0x77, PUB_KEY_SIZE - 1);
  }

  // A resend of the message sitting in our outbound queue, addressed along 'path'.
  mesh::Packet* queueResend(const uint8_t* path, uint8_t path_len) {
    mesh::Packet* p = pool.allocNew();
    fillTxtPacket(p, path, path_len);
    p->sending_attempts = 1;
    pool.queueOutbound(p, 1, 0);
    return p;
  }

  mesh::Packet overheard(const uint8_t* path, uint8_t path_len) {
    mesh::Packet p;
    fillTxtPacket(&p, path, path_len);
    return p;
  }
};

}  // namespace

// We are R3 with a queued resend for R4. R1 does not hear R2 and sends its resend (path R2,R3,R4).
// R3 hears it but is not the next hop: it is an UPSTREAM copy and must leave our resend alone.
TEST(MeshResendCancel, UpstreamResendDoesNotCancelQueuedResend) {
  MeshFixture f(0x43);
  const uint8_t ours[] = { 0x44 };
  const uint8_t upstream[] = { 0x42, 0x43, 0x44 };
  mesh::Packet* queued = f.queueResend(ours, 1);

  mesh::Packet copy = f.overheard(upstream, 3);
  EXPECT_EQ(ACTION_RELEASE, f.mesh.onRecvPacket(&copy));

  EXPECT_EQ(1, f.pool.getOutboundTotal());
  EXPECT_EQ(queued, f.pool.getOutboundByIdx(0));
}

// The originator's resend is heard from three hops back.
TEST(MeshResendCancel, OriginatorResendDoesNotCancelQueuedResend) {
  MeshFixture f(0x43);
  const uint8_t ours[] = { 0x44 };
  const uint8_t fromOrigin[] = { 0x41, 0x42, 0x43, 0x44 };
  mesh::Packet* queued = f.queueResend(ours, 1);

  mesh::Packet copy = f.overheard(fromOrigin, 4);
  EXPECT_EQ(ACTION_RELEASE, f.mesh.onRecvPacket(&copy));

  EXPECT_EQ(1, f.pool.getOutboundTotal());
  EXPECT_EQ(queued, f.pool.getOutboundByIdx(0));
}

// The final relay hop: nothing is downstream of an empty path, so no copy can cancel it.
TEST(MeshResendCancel, NoCopyCancelsAFinalHopResend) {
  MeshFixture f(0x44);
  const uint8_t none[] = { 0 };
  const uint8_t upstream[] = { 0x42, 0x43, 0x44 };
  mesh::Packet* queued = f.queueResend(none, 0);
  queued->final_hop_ack_resend = true;

  mesh::Packet copy = f.overheard(upstream, 3);
  EXPECT_EQ(ACTION_RELEASE, f.mesh.onRecvPacket(&copy));

  EXPECT_EQ(1, f.pool.getOutboundTotal());
  EXPECT_EQ(queued, f.pool.getOutboundByIdx(0));
}

// We are R2 with a queued resend (path R3,R4). R3 forwards it (path R4): the echo cancels the resend
// and returns the packet to the pool.
TEST(MeshResendCancel, DownstreamForwardCancelsQueuedResend) {
  MeshFixture f(0x42);
  const uint8_t ours[] = { 0x43, 0x44 };
  const uint8_t echo[] = { 0x44 };
  const int free_before = f.pool.getFreeCount();
  mesh::Packet* queued = f.queueResend(ours, 2);

  mesh::Packet copy = f.overheard(echo, 1);
  EXPECT_EQ(ACTION_RELEASE, f.mesh.onRecvPacket(&copy));

  EXPECT_EQ(0, f.pool.getOutboundTotal());
  EXPECT_EQ(free_before, f.pool.getFreeCount());
  EXPECT_EQ(0, queued->sending_attempts);   // reset for the next user of the pool slot
}

// A copy heard from the last relay (empty path) also cancels a resend that still has two hops left.
TEST(MeshResendCancel, CopyFromTheLastHopCancelsQueuedResend) {
  MeshFixture f(0x41);
  const uint8_t ours[] = { 0x42, 0x43, 0x44 };
  const uint8_t none[] = { 0 };
  f.queueResend(ours, 3);

  mesh::Packet copy = f.overheard(none, 0);
  EXPECT_EQ(ACTION_RELEASE, f.mesh.onRecvPacket(&copy));

  EXPECT_EQ(0, f.pool.getOutboundTotal());
}

// Only the matching resend is removed; a resend for another message stays queued.
TEST(MeshResendCancel, CancelRemovesOnlyTheMatchingResend) {
  MeshFixture f(0x42);
  const uint8_t ours[] = { 0x43, 0x44 };
  const uint8_t echo[] = { 0x44 };
  mesh::Packet* other = f.queueResend(ours, 2);
  other->payload[2] = 0xEE;   // a different message
  mesh::Packet* matching = f.queueResend(ours, 2);

  mesh::Packet copy = f.overheard(echo, 1);
  f.mesh.onRecvPacket(&copy);

  EXPECT_EQ(1, f.pool.getOutboundTotal());
  EXPECT_EQ(other, f.pool.getOutboundByIdx(0));
}

// ── echo feedback ──────────────────────────────────────────────────────────

// Three packets in a row went out with their second resend and the next hop was never heard
// forwarding: the hop is limited to one resend.
static void threePacketsWithoutEcho(MeshFixture& f, const uint8_t* path, uint8_t path_len) {
  for (int i = 0; i < 3; i++) {
    mesh::Packet* p = f.pool.allocNew();
    fillTxtPacket(p, path, path_len);
    p->sending_attempts = 2;
    f.mesh.noteResendTransmitted(p);
    f.pool.free(p);
  }
}

static uint8_t attemptsAllowed(MeshFixture& f, const uint8_t* path, uint8_t path_len) {
  mesh::Packet* p = f.pool.allocNew();
  fillTxtPacket(p, path, path_len);
  uint8_t allowed = f.mesh.resendAttemptsAllowed(p);
  f.pool.free(p);
  return allowed;
}

// We are R3. R4's forward cancels the queued resend and ends the limitation of R4.
TEST(MeshResendCancel, DownstreamForwardEndsTheLimitOfTheNextHop) {
  MeshFixture f(0x43);
  const uint8_t ours[] = { 0x44 };
  const uint8_t forward[] = { 0 };   // R4 is the last relay: empty path
  threePacketsWithoutEcho(f, ours, 1);
  EXPECT_EQ(1, attemptsAllowed(f, ours, 1));

  f.queueResend(ours, 1);
  mesh::Packet copy = f.overheard(forward, 0);
  EXPECT_EQ(ACTION_RELEASE, f.mesh.onRecvPacket(&copy));

  EXPECT_EQ(0, f.pool.getOutboundTotal());
  EXPECT_EQ(2, attemptsAllowed(f, ours, 1));
}

// An upstream copy is not an echo of our next hop: it neither cancels nor restores anything.
TEST(MeshResendCancel, UpstreamCopyIsNotAnEcho) {
  MeshFixture f(0x43);
  const uint8_t ours[] = { 0x44 };
  const uint8_t upstream[] = { 0x42, 0x43, 0x44 };
  threePacketsWithoutEcho(f, ours, 1);
  f.queueResend(ours, 1);

  mesh::Packet copy = f.overheard(upstream, 3);
  EXPECT_EQ(ACTION_RELEASE, f.mesh.onRecvPacket(&copy));

  EXPECT_EQ(1, f.pool.getOutboundTotal());
  EXPECT_EQ(1, attemptsAllowed(f, ours, 1));
}

// ── the same for TRACE ─────────────────────────────────────────────────────
// A TRACE carries its route (R1, R2, R3) in the payload and the SNRs collected so far in path[].

static void fillTracePacket(mesh::Packet* p, uint8_t hops_passed, uint8_t snr) {
  memset(p->path, 0, sizeof(p->path));
  memset(p->payload, 0, sizeof(p->payload));
  p->header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_TRACE << PH_TYPE_SHIFT);
  p->payload[8] = 0;                      // lower two bits: bytes per route entry = 1
  p->payload[9] = 0x41;
  p->payload[10] = 0x42;
  p->payload[11] = 0x43;
  p->payload_len = 12;
  p->path_len = hops_passed;
  for (uint8_t i = 0; i < hops_passed; i++) p->path[i] = snr;
}

static uint8_t traceAttemptsAllowed(MeshFixture& f) {
  mesh::Packet* p = f.pool.allocNew();
  fillTracePacket(p, 1, 0x10);
  uint8_t allowed = f.mesh.resendAttemptsAllowed(p);
  f.pool.free(p);
  return allowed;
}

// We are R1 with a queued resend of our forward (one SNR). The originator's copy is not an echo
// of R2; R2's forward (two SNRs, ours first) cancels the resend and ends the limitation of R2.
TEST(MeshResendCancel, TraceForwardOfTheNextHopEndsItsLimit) {
  MeshFixture f(0x41);
  for (int i = 0; i < 3; i++) {
    mesh::Packet* p = f.pool.allocNew();
    fillTracePacket(p, 1, 0x10);
    p->sending_attempts = 2;
    f.mesh.noteResendTransmitted(p);
    f.pool.free(p);
  }
  EXPECT_EQ(1, traceAttemptsAllowed(f));

  mesh::Packet* queued = f.pool.allocNew();
  fillTracePacket(queued, 1, 0x10);
  queued->sending_attempts = 1;
  f.pool.queueOutbound(queued, 1, 0);

  mesh::Packet fromOrigin;
  fillTracePacket(&fromOrigin, 0, 0);
  EXPECT_NE(ACTION_RELEASE, f.mesh.onRecvPacket(&fromOrigin));   // R1 would forward it
  EXPECT_EQ(1, f.pool.getOutboundTotal());
  EXPECT_EQ(1, traceAttemptsAllowed(f));

  mesh::Packet fromR2;
  fillTracePacket(&fromR2, 2, 0x10);   // our SNR, then R2's
  EXPECT_EQ(ACTION_RELEASE, f.mesh.onRecvPacket(&fromR2));
  EXPECT_EQ(0, f.pool.getOutboundTotal());
  EXPECT_EQ(2, traceAttemptsAllowed(f));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
