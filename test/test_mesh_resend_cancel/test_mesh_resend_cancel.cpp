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
  bool receiving = false;          // what the channel checks report
  int tx_count = 0;                // transmissions started

  int recvRaw(uint8_t*, int) override { return 0; }
  uint32_t getEstAirtimeFor(int) override { return 100; }
  float packetScore(float, int) override { return 1.0f; }
  bool startSendRaw(const uint8_t*, int) override { tx_count++; return true; }
  bool isSendComplete() override { return true; }
  void onSendFinished() override {}
  bool isInRecvMode() const override { return true; }
  bool isReceiving() override { return receiving; }
};

class DummyMillisecondClock : public mesh::MillisecondClock {
public:
  uint32_t now = 1000;

  unsigned long getMillis() override { return now; }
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

  uint16_t errFlags() const { return _err_flags; }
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

  // A resend of a message we delivered as the final relay hop, waiting for the destination's ACK.
  mesh::Packet* queueFinalHopResend() {
    const uint8_t none[] = { 0 };
    mesh::Packet* p = pool.allocNew();
    fillTxtPacket(p, none, 0);
    p->final_hop_ack_resend = true;
    p->sending_attempts = 1;
    pool.queueOutbound(p, 1, 0);
    return p;
  }

  // A receipt ACK as a companion sends it (CRC, attempt byte, random byte), on the given route.
  static mesh::Packet makeAck(const uint8_t* path, uint8_t path_len, uint8_t route_type,
                              uint8_t payload_len = 6) {
    mesh::Packet p;
    memset(p.path, 0, sizeof(p.path));
    memset(p.payload, 0, sizeof(p.payload));
    p.header = route_type | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT);
    for (uint8_t i = 0; i < 6; i++) p.payload[i] = (uint8_t)(0x10 + i);
    p.payload_len = payload_len;
    p.path_len = path_len;
    if (path_len > 0) memcpy(p.path, path, path_len);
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

// ── the final relay hop: the destination's ACK cancels the queued resend ───
// We are R3 and delivered a message to Bob. Nothing is downstream of us, so no forward can
// cancel our resend; only Bob's ACK can.

// Bob has no return path to Alice, so he sends his ACK as a flood. It reaches us with no relay
// hashes and must cancel the resend; the ACK itself is passed on.
TEST(MeshFinalHopAck, FloodAckFromTheDestinationCancelsTheFinalHopResend) {
  MeshFixture f(0x43);
  mesh::Packet* queued = f.queueFinalHopResend();

  mesh::Packet ack = f.makeAck(NULL, 0, ROUTE_TYPE_FLOOD);
  EXPECT_NE(ACTION_RELEASE, f.mesh.onRecvPacket(&ack));

  EXPECT_EQ(0, f.pool.getOutboundTotal());     // the resend is gone ...
  EXPECT_EQ(0, queued->sending_attempts);      // ... and its slot is ready for the next user
  EXPECT_EQ(1, ack.getPathHashCount());        // the ACK was given to the flood routing
}

// The same with transport codes and two-byte path hashes: no hop yet, but path_len is 0x40.
TEST(MeshFinalHopAck, TransportFloodAckIsRecognisedByItsHopCount) {
  MeshFixture f(0x43);
  f.queueFinalHopResend();

  mesh::Packet ack = f.makeAck(NULL, 0, ROUTE_TYPE_TRANSPORT_FLOOD);
  ack.setPathHashSizeAndCount(2, 0);
  f.mesh.onRecvPacket(&ack);

  EXPECT_EQ(0, f.pool.getOutboundTotal());
}

// A copy that another relay has already passed on says nothing about who sent the ACK.
TEST(MeshFinalHopAck, ForwardedFloodAckDoesNotCancelTheFinalHopResend) {
  MeshFixture f(0x43);
  mesh::Packet* queued = f.queueFinalHopResend();

  const uint8_t via_relay[] = { 0x42 };
  mesh::Packet ack = f.makeAck(via_relay, 1, ROUTE_TYPE_FLOOD);
  f.mesh.onRecvPacket(&ack);

  EXPECT_EQ(queued, f.pool.getOutboundByIdx(0));
}

// The ACK of a repeater or room server, sent straight back to us: four bytes, no relay hashes.
TEST(MeshFinalHopAck, ZeroPathDirectAckCancelsTheFinalHopResend) {
  MeshFixture f(0x43);
  f.queueFinalHopResend();

  mesh::Packet ack = f.makeAck(NULL, 0, ROUTE_TYPE_DIRECT, 4);
  EXPECT_EQ(ACTION_RELEASE, f.mesh.onRecvPacket(&ack));

  EXPECT_EQ(0, f.pool.getOutboundTotal());
}

// A packet too short to be an ACK is no proof of anything.
TEST(MeshFinalHopAck, TruncatedAckDoesNotCancelTheFinalHopResend) {
  MeshFixture f(0x43);
  mesh::Packet* queued = f.queueFinalHopResend();

  mesh::Packet direct = f.makeAck(NULL, 0, ROUTE_TYPE_DIRECT, 3);
  f.mesh.onRecvPacket(&direct);
  mesh::Packet flood = f.makeAck(NULL, 0, ROUTE_TYPE_FLOOD, 2);
  f.mesh.onRecvPacket(&flood);

  EXPECT_EQ(queued, f.pool.getOutboundByIdx(0));
}

// Two messages of ours are waiting for their ACK, and the same ACK is heard twice (a neighbour's
// ACK, unrelated to both). It belongs to one message at most.
TEST(MeshFinalHopAck, AFloodAckCancelsOnlyOneFinalHopResend) {
  MeshFixture f(0x43);
  f.queueFinalHopResend();                          // for the message before ...
  mesh::Packet* second = f.queueFinalHopResend();   // ... and for this one

  mesh::Packet ack = f.makeAck(NULL, 0, ROUTE_TYPE_FLOOD);
  f.mesh.onRecvPacket(&ack);
  EXPECT_EQ(1, f.pool.getOutboundTotal());

  mesh::Packet again = f.makeAck(NULL, 0, ROUTE_TYPE_FLOOD);   // heard a second time
  f.mesh.onRecvPacket(&again);
  EXPECT_EQ(second, f.pool.getOutboundByIdx(0));
}

// The ACK comes back along the return path with us as the next hop. It cancels one resend and is
// queued for its way back; a second copy of it does not cancel another one.
TEST(MeshFinalHopAck, RelayedDirectAckCancelsOnceAndIgnoresTheDuplicate) {
  MeshFixture f(0x43);
  f.queueFinalHopResend();
  mesh::Packet* second = f.queueFinalHopResend();

  const uint8_t back[] = { 0x43, 0x42 };      // to us, on its way to Alice via R2
  mesh::Packet ack = f.makeAck(back, 2, ROUTE_TYPE_DIRECT);
  EXPECT_EQ(ACTION_RELEASE, f.mesh.onRecvPacket(&ack));
  EXPECT_EQ(2, f.pool.getOutboundTotal());
  EXPECT_EQ(second, f.pool.getOutboundByIdx(0));
  EXPECT_EQ(PAYLOAD_TYPE_ACK, f.pool.getOutboundByIdx(1)->getPayloadType());

  mesh::Packet again = f.makeAck(back, 2, ROUTE_TYPE_DIRECT);
  f.mesh.onRecvPacket(&again);
  EXPECT_EQ(2, f.pool.getOutboundTotal());
}

// With multi_ack on, the destination sends the ACK twice: wrapped in a multipart packet and, 300 ms
// later, plain. Only the plain copy is an ACK packet; the wrapped one is not mistaken for it.
TEST(MeshFinalHopAck, MultipartAckAndPlainAckCancelOneFinalHopResend) {
  MeshFixture f(0x43);
  f.queueFinalHopResend();
  mesh::Packet* second = f.queueFinalHopResend();

  const uint8_t back[] = { 0x43, 0x42 };
  mesh::Packet plain = f.makeAck(back, 2, ROUTE_TYPE_DIRECT);
  mesh::Packet wrapped = plain;
  wrapped.header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_MULTIPART << PH_TYPE_SHIFT);
  memmove(&wrapped.payload[1], &wrapped.payload[0], 6);
  wrapped.payload[0] = (1 << 4) | PAYLOAD_TYPE_ACK;   // one more part follows: an ACK
  wrapped.payload_len = 7;

  f.mesh.onRecvPacket(&wrapped);
  EXPECT_EQ(3, f.pool.getOutboundTotal());    // both resends, plus the unwrapped ACK on its way back

  f.mesh.onRecvPacket(&plain);
  EXPECT_EQ(3, f.pool.getOutboundTotal());    // one resend gone, the plain ACK queued
  EXPECT_EQ(second, f.pool.getOutboundByIdx(0));
}

// The forward of the message itself is flagged like its resend, as long as it waits for its first
// transmission. An ACK (here: one from before) must not take the delivery away.
TEST(MeshFinalHopAck, UnsentFinalHopForwardIsNotCancelled) {
  MeshFixture f(0x43);
  mesh::Packet* forward = f.queueFinalHopResend();
  forward->sending_attempts = 0;

  mesh::Packet ack = f.makeAck(NULL, 0, ROUTE_TYPE_FLOOD);
  f.mesh.onRecvPacket(&ack);

  EXPECT_EQ(forward, f.pool.getOutboundByIdx(0));
}

// A final-hop resend waits at the gate, the pool is exhausted, and the returning ACK cancels it and
// is forwarded in the same call: the forward gets the slot of the cancelled resend, before
// checkSend() runs again. It must not inherit the wait of the resend and be forced onto the busy
// channel at its first check.
TEST(MeshFinalHopAck, ForwardedAckDoesNotInheritTheWaitOfTheCancelledResend) {
  MeshFixture f(0x43);
  f.mesh.begin();
  f.queueFinalHopResend();
  while (f.pool.getFreeCount() > 0) f.pool.allocNew();   // the released slot is the next one handed out
  f.radio.receiving = true;
  f.ms.now += 10;
  f.mesh.loop();                                 // the resend finds the channel busy: its count starts here

  f.ms.now += 5000;                            // more than the maximum duration later ...
  const uint8_t back[] = { 0x43, 0x42 };
  mesh::Packet ack = f.makeAck(back, 2, ROUTE_TYPE_DIRECT);
  f.mesh.onRecvPacket(&ack);                     // ... the ACK cancels the resend and is queued
  ASSERT_EQ(1, f.pool.getOutboundTotal());

  f.mesh.loop();
  EXPECT_EQ(0, f.radio.tx_count);                // not forced at its first check
  EXPECT_EQ(0, f.mesh.errFlags() & ERR_EVENT_CAD_TIMEOUT);

  for (int i = 0; i < 15; i++) f.pool.free(f.pool.allocNew());   // return the slots held to exhaust the pool
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
