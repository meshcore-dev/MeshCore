#include <gtest/gtest.h>
#include <string.h>
#include "Dispatcher.cpp"
#include "helpers/StaticPoolPacketManager.cpp"

// Dispatcher send path: which channel check a packet gets, the resend window, and what happens
// when the resend gate reports the channel busy for the maximum duration.

namespace {

class FakeRadio : public mesh::Radio {
public:
  bool receiving = false;          // result of the normal carrier sense
  int receiving_checks = 0;        // how often the normal carrier sense was asked
  int tx_count = 0;
  uint8_t last_tx_header = 0;
  uint8_t last_tx_path_len = 0;

  int recvRaw(uint8_t*, int) override { return 0; }
  uint32_t getEstAirtimeFor(int) override { return airtime_ms; }
  float packetScore(float, int) override { return 1.0f; }
  bool startSendRaw(const uint8_t* raw, int) override {
    tx_count++;
    last_tx_header = raw[0];
    last_tx_path_len = raw[1];   // no transport codes in these packets: raw[1] is path_len
    return true;
  }
  bool isSendComplete() override { return true; }
  void onSendFinished() override {}
  bool isInRecvMode() const override { return true; }
  bool isReceiving() override { receiving_checks++; return receiving; }

  uint32_t airtime_ms = 100;
};

class FakeClock : public mesh::MillisecondClock {
public:
  uint32_t now = 1000;
  uint32_t step = 0;              // advance by this on every reading (0 = stand still)

  unsigned long getMillis() override {
    const uint32_t t = now;
    now += step;
    return t;
  }
};

class RecordingPool : public StaticPoolPacketManager {
public:
  RecordingPool(int size) : StaticPoolPacketManager(size) {}

  struct Queued {
    mesh::Packet* packet;
    uint8_t priority;
    uint32_t scheduled_for;
  } last_queued{};

  void queueOutbound(mesh::Packet* packet, uint8_t priority, uint32_t scheduled_for) override {
    last_queued = Queued{packet, priority, scheduled_for};
    StaticPoolPacketManager::queueOutbound(packet, priority, scheduled_for);
  }
};

class TestDispatcher : public mesh::Dispatcher {
public:
  TestDispatcher(FakeRadio& radio, FakeClock& clock, mesh::PacketManager& mgr)
      : mesh::Dispatcher(radio, clock, mgr), _clock(clock) {}

  mesh::DispatcherAction onRecvPacket(mesh::Packet*) override { return ACTION_RELEASE; }

  bool resend_gate_busy = false;
  int resend_gate_checks = 0;
  uint32_t clock_at_resend_gate = 0;   // value the NEXT clock reading will return

  bool isResendChannelActive() override {
    resend_gate_checks++;
    clock_at_resend_gate = _clock.now;
    return resend_gate_busy;
  }

  uint8_t max_resend_attempts = 2;
  uint8_t getMaxResendAttempts() const override { return max_resend_attempts; }

  uint16_t errFlags() const { return _err_flags; }

  using mesh::Dispatcher::noteResendTransmitted;
  using mesh::Dispatcher::noteResendEcho;
  using mesh::Dispatcher::resendAttemptsAllowed;

private:
  FakeClock& _clock;
};

// A direct-routed text message for Bob (0xB0) from Alice (0x0A), addressed along the given path.
static void fillDirectPacket(mesh::Packet* p, uint8_t path_hash_count) {
  memset(p->path, 0, sizeof(p->path));
  memset(p->payload, 0, sizeof(p->payload));
  p->header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT);
  p->payload[0] = 0xB0;
  p->payload[1] = 0x0A;
  p->payload_len = 16;
  p->path_len = path_hash_count;
  for (uint8_t i = 0; i < path_hash_count; i++) p->path[i] = (uint8_t)(0x41 + i);
}

struct Harness {
  FakeRadio radio;
  FakeClock clock;
  RecordingPool pool{16};
  TestDispatcher d{radio, clock, pool};

  Harness() {
    d.begin();          // arms next_tx_time with the current time
    clock.now += 10;    // the first send needs a later tick
  }

  mesh::Packet* queuePacket(uint8_t priority, uint32_t scheduled_for, uint8_t path_hash_count,
                            uint8_t sending_attempts) {
    mesh::Packet* p = pool.allocNew();
    fillDirectPacket(p, path_hash_count);
    p->sending_attempts = sending_attempts;
    pool.queueOutbound(p, priority, scheduled_for);
    return p;
  }

  // Transmits a first send and completes it: afterwards the first resend is queued.
  mesh::Packet* sendOnce(uint8_t path_hash_count = 2) {
    mesh::Packet* p = queuePacket(0, 0, path_hash_count, 0);
    d.loop();   // starts the transmission
    d.loop();   // completes it, queues the resend
    return p;
  }

  // A packet addressed to the given next hop, with 'sending_attempts' resends already sent.
  mesh::Packet* packetTo(uint8_t next_hop, uint8_t sending_attempts) {
    mesh::Packet* p = pool.allocNew();
    fillDirectPacket(p, 2);
    p->path[0] = next_hop;
    p->sending_attempts = sending_attempts;
    return p;
  }

  // A forwarded TRACE that has passed 'hops_passed' relays. A TRACE carries no text: after the
  // 9 header bytes the payload is the route (one-byte hashes R1, R2, R3), and path[] holds the
  // SNR collected at each relay passed.
  mesh::Packet* tracePassed(uint8_t hops_passed, uint8_t snr) {
    mesh::Packet* p = pool.allocNew();
    memset(p->path, 0, sizeof(p->path));
    memset(p->payload, 0, sizeof(p->payload));
    p->header = ROUTE_TYPE_DIRECT | (PAYLOAD_TYPE_TRACE << PH_TYPE_SHIFT);
    p->payload[8] = 0;                       // lower two bits: bytes per route entry = 1
    p->payload[9] = 0x41;
    p->payload[10] = 0x42;
    p->payload[11] = 0x43;
    p->payload_len = 12;
    p->path_len = hops_passed;
    for (uint8_t i = 0; i < hops_passed; i++) p->path[i] = snr;
    return p;
  }

  // Echo feedback by hand, without a radio. A resend of a packet to 'next_hop' went on air:
  void resendSent(uint8_t next_hop, uint8_t sending_attempts) {
    mesh::Packet* p = packetTo(next_hop, sending_attempts);
    d.noteResendTransmitted(p);
    pool.free(p);
  }
  // The same for a TRACE that has passed 'hops_passed' relays:
  void traceResendSent(uint8_t hops_passed) {
    mesh::Packet* p = tracePassed(hops_passed, 0x10);
    p->sending_attempts = 2;
    d.noteResendTransmitted(p);
    pool.free(p);
  }
  // The forward of 'next_hop' was overheard and cancelled our queued resend:
  void forwardHeard(uint8_t next_hop) {
    mesh::Packet* p = packetTo(next_hop, 1);
    d.noteResendEcho(p);
    pool.free(p);
  }
  // What resendPacket() allows now for a packet to 'next_hop': the configured value, or 1.
  uint8_t attemptsAllowed(uint8_t next_hop) {
    mesh::Packet* p = packetTo(next_hop, 0);
    uint8_t allowed = d.resendAttemptsAllowed(p);
    pool.free(p);
    return allowed;
  }
  uint8_t traceAttemptsAllowed(uint8_t hops_passed, uint8_t snr) {
    mesh::Packet* p = tracePassed(hops_passed, snr);
    uint8_t allowed = d.resendAttemptsAllowed(p);
    pool.free(p);
    return allowed;
  }
};

}  // namespace

// For TEST_F: same members, same names. (Instances of a testing::Test subclass can only be made by
// gtest itself, which is why the harness above is a separate type. Outside the anonymous namespace:
// gtest derives the test classes from it at global scope.)
class DispatcherFixture : public ::testing::Test {
protected:
  Harness h;
  FakeRadio& radio = h.radio;
  FakeClock& clock = h.clock;
  RecordingPool& pool = h.pool;
  TestDispatcher& d = h.d;

  mesh::Packet* queuePacket(uint8_t priority, uint32_t scheduled_for, uint8_t path_hash_count,
                            uint8_t sending_attempts) {
    return h.queuePacket(priority, scheduled_for, path_hash_count, sending_attempts);
  }
  mesh::Packet* sendOnce(uint8_t path_hash_count = 2) { return h.sendOnce(path_hash_count); }
  mesh::Packet* packetTo(uint8_t next_hop, uint8_t sending_attempts) {
    return h.packetTo(next_hop, sending_attempts);
  }
  void resendSent(uint8_t next_hop, uint8_t sending_attempts) {
    h.resendSent(next_hop, sending_attempts);
  }
  void traceResendSent(uint8_t hops_passed) { h.traceResendSent(hops_passed); }
  void forwardHeard(uint8_t next_hop) { h.forwardHeard(next_hop); }
  uint8_t attemptsAllowed(uint8_t next_hop) { return h.attemptsAllowed(next_hop); }
  uint8_t traceAttemptsAllowed(uint8_t hops_passed, uint8_t snr) {
    return h.traceAttemptsAllowed(hops_passed, snr);
  }
};

// ── resend window ──────────────────────────────────────────────────────────

TEST(ResendWindow, LongPacketFollowsTheFormula) {
  // W = 1500 + 2*1160 + 40 + (attempt-1)*100 ; ceiling 1500 + 3*1160 does not bind
  EXPECT_EQ(3860u, mesh::resendWindowFor(1160, 1));
  EXPECT_EQ(3960u, mesh::resendWindowFor(1160, 2));
  EXPECT_EQ(4060u, mesh::resendWindowFor(1160, 3));
}

TEST(ResendWindow, ShortPacketIsHeldByTheAirtimeProportionalCeiling) {
  // formula: 1740 / 1840 / 1940 ; ceiling: 1800
  EXPECT_EQ(1740u, mesh::resendWindowFor(100, 1));
  EXPECT_EQ(1800u, mesh::resendWindowFor(100, 2));
  EXPECT_EQ(1800u, mesh::resendWindowFor(100, 3));
}

TEST(ResendWindow, GrowsWithAirtimeAndWithTheAttempt) {
  EXPECT_GT(mesh::resendWindowFor(2000, 1), mesh::resendWindowFor(1000, 1));
  EXPECT_GT(mesh::resendWindowFor(800, 3), mesh::resendWindowFor(800, 1));
}

// The window scheduled by resendPacket() is the formula applied to the packet's airtime.
TEST_F(DispatcherFixture, QueuedResendWaitsForTheWindow) {
  radio.airtime_ms = 1160;
  sendOnce();
  ASSERT_EQ(1, pool.getOutboundTotal());
  EXPECT_EQ(3860u, pool.last_queued.scheduled_for - clock.now);
  EXPECT_EQ(1, pool.last_queued.priority);   // above flood forwards, below first sends
}

TEST_F(DispatcherFixture, WindowIsRecomputedForEveryAttempt) {
  radio.airtime_ms = 1160;
  mesh::Packet* p = sendOnce();          // resend 1 queued for now + 3860
  clock.now += 3860;
  d.loop();                              // resend 1 goes out
  d.loop();                              // completes, queues resend 2
  ASSERT_EQ(1, pool.getOutboundTotal());
  EXPECT_EQ(3960u, pool.last_queued.scheduled_for - clock.now);
  EXPECT_EQ(2, p->sending_attempts);
  EXPECT_EQ(1u, d.getNumResentDirect());

  clock.now += 3960;
  d.loop();                              // resend 2 goes out
  d.loop();                              // completes: max_resend_attempts reached
  EXPECT_EQ(0, pool.getOutboundTotal()); // nothing left to queue
  EXPECT_EQ(2u, d.getNumResentDirect());
  EXPECT_EQ(3, radio.tx_count);
}

// ── which channel check a packet gets ──────────────────────────────────────

TEST_F(DispatcherFixture, FirstSendUsesTheNormalCarrierSense) {
  queuePacket(0, 0, 2, 0);
  d.loop();
  EXPECT_EQ(1, radio.tx_count);
  EXPECT_EQ(1, radio.receiving_checks);
  EXPECT_EQ(0, d.resend_gate_checks);
}

TEST_F(DispatcherFixture, ResendUsesTheResendGateNotTheCarrierSense) {
  queuePacket(1, 0, 2, 1);   // a queued resend, due now
  d.loop();
  EXPECT_EQ(1, radio.tx_count);
  EXPECT_EQ(0, radio.receiving_checks);
  EXPECT_EQ(1, d.resend_gate_checks);
}

// The gate is chosen for the packet that peek() returns; the packet that is then taken off the
// queue must be the same one even if the clock advances in between. With two separate clock
// readings, a first send (priority 0) that becomes due between the two readings would be sent
// through the resend gate it never got.
TEST(DispatcherSendDecision, GateDecisionAndDequeueReferToTheSamePacket) {
  uint32_t due_between_readings;

  {  // dry run with only the resend queued, clock advancing on every reading: the value the next
     // clock reading returns at the moment the resend gate is consulted
    Harness probe;
    probe.clock.step = 1;
    probe.queuePacket(1, 0, 2, 1);
    probe.d.loop();
    ASSERT_EQ(1, probe.radio.tx_count);
    due_between_readings = probe.d.clock_at_resend_gate;
  }

  Harness real;
  real.clock.step = 1;                     // same sequence of clock readings up to the gate
  real.queuePacket(1, 0, 2, 1);            // the resend, due now
  real.queuePacket(0, due_between_readings, 3, 0);   // a first send that becomes due one reading later

  real.d.loop();

  EXPECT_EQ(1, real.radio.tx_count);
  EXPECT_EQ(2, real.radio.last_tx_path_len);   // the resend was sent, not the first send
  EXPECT_EQ(1, real.d.resend_gate_checks);
  EXPECT_EQ(0, real.radio.receiving_checks);
  EXPECT_EQ(1, real.pool.getOutboundTotal());  // the first send is still queued
}

// ── resend gate busy for the maximum duration ──────────────────────────────

// After the maximum busy duration a resend gets the check of a first send: channel clear -> send.
TEST_F(DispatcherFixture, BlockedResendIsSentOnceTheNormalCheckIsClear) {
  queuePacket(1, 0, 2, 1);
  d.resend_gate_busy = true;
  radio.receiving = false;

  for (int i = 0; i < 12; i++) {   // 12 x 500 ms > the 4 s maximum
    clock.now += 500;
    d.loop();
  }

  EXPECT_EQ(1, radio.tx_count);
  EXPECT_EQ(1, radio.receiving_checks);   // asked exactly once, after the maximum duration
  EXPECT_EQ(0, d.errFlags() & ERR_EVENT_CAD_TIMEOUT);
}

// ... channel still busy -> the resend is dropped instead of being forced onto the air.
TEST_F(DispatcherFixture, BlockedResendIsDroppedWhenTheChannelIsStillBusy) {
  mesh::Packet* resend = queuePacket(1, 0, 2, 1);
  d.resend_gate_busy = true;
  radio.receiving = true;
  const int free_before = pool.getFreeCount();

  for (int i = 0; i < 12; i++) {
    clock.now += 500;
    d.loop();
  }

  EXPECT_EQ(0, radio.tx_count);
  EXPECT_EQ(0, pool.getOutboundTotal());
  EXPECT_EQ(free_before + 1, pool.getFreeCount());   // back in the pool
  EXPECT_EQ(0, d.errFlags() & ERR_EVENT_CAD_TIMEOUT);
  EXPECT_EQ(0, resend->sending_attempts);            // reset for the next user of the slot

  // the node is not stuck: once the channel is clear again, a first send goes out as usual
  d.resend_gate_busy = false;
  radio.receiving = false;
  queuePacket(0, 0, 2, 0);
  clock.now += 1000;
  d.loop();
  EXPECT_EQ(1, radio.tx_count);
}

// First sends keep the previous behaviour: after the maximum duration they are sent regardless,
// and the error flag is set.
TEST_F(DispatcherFixture, BlockedFirstSendIsStillForcedAfterTheMaximumDuration) {
  queuePacket(0, 0, 2, 0);
  radio.receiving = true;

  for (int i = 0; i < 12; i++) {
    clock.now += 500;
    d.loop();
  }

  EXPECT_EQ(1, radio.tx_count);
  EXPECT_NE(0, d.errFlags() & ERR_EVENT_CAD_TIMEOUT);
}

// ── resendPacket() ─────────────────────────────────────────────────────────

TEST(DispatcherResendPacket, FloodPacketsAreNeverResent) {
  Harness f;
  mesh::Packet* p = f.pool.allocNew();
  fillDirectPacket(p, 2);
  p->header = ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT);
  EXPECT_FALSE(f.d.resendPacket(p));
}

TEST(DispatcherResendPacket, NoRetryPacketsAreNeverResent) {
  Harness f;
  mesh::Packet* p = f.pool.allocNew();
  fillDirectPacket(p, 2);
  p->no_retry = true;
  EXPECT_FALSE(f.d.resendPacket(p));
}

TEST(DispatcherResendPacket, ZeroHopPacketsAreNotResentExceptTheFinalHopFlag) {
  Harness f;
  mesh::Packet* p = f.pool.allocNew();
  fillDirectPacket(p, 0);
  EXPECT_FALSE(f.d.resendPacket(p));      // no relay in the path: no forward to overhear

  p->final_hop_ack_resend = true;
  EXPECT_TRUE(f.d.resendPacket(p));       // exactly one, the destination's ACK cancels it
  EXPECT_EQ(1, p->sending_attempts);
  EXPECT_FALSE(f.d.resendPacket(p));
}

TEST(DispatcherResendPacket, StopsAtTheConfiguredMaximum) {
  Harness f;
  f.d.max_resend_attempts = 3;
  mesh::Packet* p = f.pool.allocNew();
  fillDirectPacket(p, 2);
  EXPECT_TRUE(f.d.resendPacket(p));
  EXPECT_TRUE(f.d.resendPacket(p));
  EXPECT_TRUE(f.d.resendPacket(p));
  EXPECT_EQ(3, p->sending_attempts);
  EXPECT_FALSE(f.d.resendPacket(p));

  f.d.max_resend_attempts = 0;
  mesh::Packet* q = f.pool.allocNew();
  fillDirectPacket(q, 2);
  EXPECT_FALSE(f.d.resendPacket(q));
}

TEST(DispatcherResendPacket, ResendIsShedWhenThePoolRunsLow) {
  FakeRadio radio;
  FakeClock clock;
  RecordingPool pool{8};
  TestDispatcher d{radio, clock, pool};

  mesh::Packet* p = pool.allocNew();
  fillDirectPacket(p, 2);
  EXPECT_TRUE(d.resendPacket(p));     // 7 slots free

  p->sending_attempts = 0;
  pool.allocNew();                    // 6 slots free: the reserve for RX is reached
  EXPECT_FALSE(d.resendPacket(p));
}

// ── per-next-hop echo feedback ─────────────────────────────────────────────
// A next hop that is never heard forwarding gets one resend per packet instead of max.resend.
// A packet counts when its SECOND resend goes out without an overheard forward.

TEST_F(DispatcherFixture, SecondResendWithoutEchoLimitsTheHopToOneResend) {
  for (int i = 0; i < 3; i++) resendSent(0x41, 2);

  mesh::Packet* p = packetTo(0x41, 0);
  EXPECT_TRUE(d.resendPacket(p));        // one resend is still allowed
  EXPECT_EQ(1, p->sending_attempts);
  EXPECT_FALSE(d.resendPacket(p));       // but not a second one

  mesh::Packet* other = packetTo(0x42, 0);
  EXPECT_TRUE(d.resendPacket(other));    // another hop keeps the configured value
  EXPECT_TRUE(d.resendPacket(other));
}

TEST_F(DispatcherFixture, TwoPacketsWithoutEchoAreNotEnough) {
  resendSent(0x41, 2);
  resendSent(0x41, 2);
  EXPECT_EQ(2, attemptsAllowed(0x41));
}

// A first resend that nobody cancels only means the first send was lost: normal on any lossy link.
TEST_F(DispatcherFixture, FirstResendWithoutEchoDoesNotCount) {
  for (int i = 0; i < 5; i++) resendSent(0x41, 1);
  EXPECT_EQ(2, attemptsAllowed(0x41));
}

TEST_F(DispatcherFixture, OverheardForwardRestoresTheConfiguredValue) {
  for (int i = 0; i < 3; i++) resendSent(0x41, 2);
  EXPECT_EQ(1, attemptsAllowed(0x41));

  forwardHeard(0x41);                    // the forward of the next hop cancelled our resend
  EXPECT_EQ(2, attemptsAllowed(0x41));

  resendSent(0x41, 2);                   // and it takes three packets again
  EXPECT_EQ(2, attemptsAllowed(0x41));
}

TEST_F(DispatcherFixture, EchoOfAnotherHopDoesNotRestore) {
  for (int i = 0; i < 3; i++) resendSent(0x41, 2);
  forwardHeard(0x42);
  EXPECT_EQ(1, attemptsAllowed(0x41));
}

// A TRACE carries the collected SNRs in path[]; its next hop is the route entry of index path_len.
TEST_F(DispatcherFixture, TraceResendCountsForItsNextRouteEntry) {
  for (int i = 0; i < 3; i++) traceResendSent(1);        // passed R1, next: R2
  EXPECT_EQ(1, traceAttemptsAllowed(1, 0x7F));           // other SNRs, same next hop
  EXPECT_EQ(2, traceAttemptsAllowed(2, 0x10));           // next: R3
  EXPECT_EQ(1, attemptsAllowed(0x42));                   // a normal packet to the same hop
  EXPECT_EQ(2, attemptsAllowed(0x41));
}

TEST_F(DispatcherFixture, ResendsWithNoNextHopCarryNoFeedback) {
  for (int i = 0; i < 3; i++) traceResendSent(3);        // last leg of the route
  EXPECT_EQ(2, traceAttemptsAllowed(1, 0x10));
  EXPECT_EQ(2, attemptsAllowed(0x41));
}

TEST_F(DispatcherFixture, FullTableReusesTheEntryWithTheFewestMisses) {
  for (uint8_t hop = 0x41; hop <= 0x48; hop++) resendSent(hop, 2);   // 8 = table size
  for (int i = 0; i < 3; i++) resendSent(0x49, 2);   // the ninth hop

  EXPECT_EQ(1, attemptsAllowed(0x49));
  for (uint8_t hop = 0x41; hop <= 0x48; hop++) {
    EXPECT_EQ(2, attemptsAllowed(hop)) << (int)hop;
  }
}

// When every entry is at the limit, a new hop reuses one of them and that hop starts over:
// the feedback can only ever add resends, never lose one.
TEST_F(DispatcherFixture, FullTableOfLimitedHopsStillTakesANewHop) {
  for (uint8_t hop = 0x41; hop <= 0x48; hop++) {
    for (int i = 0; i < 3; i++) resendSent(hop, 2);
  }
  for (int i = 0; i < 3; i++) resendSent(0x49, 2);

  EXPECT_EQ(1, attemptsAllowed(0x49));
  int limited = 0;
  for (uint8_t hop = 0x41; hop <= 0x48; hop++) {
    if (attemptsAllowed(hop) == 1) limited++;
  }
  EXPECT_EQ(7, limited);
}

TEST_F(DispatcherFixture, FeedbackChangesNothingWhenOnlyOneResendIsConfigured) {
  d.max_resend_attempts = 1;
  for (int i = 0; i < 3; i++) resendSent(0x41, 2);
  mesh::Packet* p = packetTo(0x41, 0);
  EXPECT_TRUE(d.resendPacket(p));
  EXPECT_FALSE(d.resendPacket(p));
}

// Through the real send path: a hop that never echoes gets both resends for three packets,
// then a single one per packet.
TEST_F(DispatcherFixture, SendPathLimitsAHopThatNeverEchoesToOneResend) {
  for (int i = 0; i < 3; i++) {
    clock.now += 10;                     // a new send needs a tick after the previous one
    sendOnce();                          // first send done, first resend queued
    clock.now += 4000;
    d.loop();                            // first resend on air
    d.loop();                            // completed: second resend queued
    clock.now += 4000;
    d.loop();                            // second resend on air
    d.loop();                            // completed: a packet without echo
    EXPECT_EQ(2 * (i + 1), d.getNumResentDirect());
  }
  EXPECT_EQ(9, radio.tx_count);          // 3 packets, 3 transmissions each

  clock.now += 10;
  sendOnce();                            // fourth packet
  clock.now += 4000;
  d.loop();                              // first resend on air
  d.loop();                              // completed: no second resend for this hop any more
  EXPECT_EQ(7, d.getNumResentDirect());
  EXPECT_EQ(0, pool.getOutboundTotal());
  EXPECT_EQ(11, radio.tx_count);
}

// Same, but the forward of the next hop is overheard every time: the full number stays.
TEST_F(DispatcherFixture, SendPathKeepsTheFullNumberWhileTheHopEchoes) {
  for (int i = 0; i < 5; i++) {
    clock.now += 10;
    mesh::Packet* p = sendOnce();
    d.noteResendEcho(p);                             // what Mesh::onRecvPacket() does for the echo
    mesh::Packet* cancelled = pool.removeOutboundByIdx(0);   // ... it removes the queued resend
    ASSERT_EQ(p, cancelled);
    EXPECT_EQ(0, pool.getOutboundTotal());
    pool.free(cancelled);
  }
  EXPECT_EQ(5, radio.tx_count);
  EXPECT_EQ(0, d.getNumResentDirect());

  clock.now += 10;
  mesh::Packet* p = sendOnce();          // one packet whose forward is NOT overheard
  clock.now += 4000;
  d.loop();
  d.loop();                              // second resend queued: the hop has been echoing
  EXPECT_EQ(2, p->sending_attempts);
  EXPECT_EQ(1, pool.getOutboundTotal());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
