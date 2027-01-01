#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "helpers/ArduinoSerialInterface.h"

namespace {

// A stream that accepts only `capacity` more bytes, the way a CDC port with a
// stalled host or a nearly full TX ring answers a write with a short count.
class CappedStream : public Stream {
public:
  explicit CappedStream(size_t capacity) : _capacity(capacity) {}

  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t* buffer, size_t size) override {
    size_t n = size < _capacity ? size : _capacity;
    wire.insert(wire.end(), buffer, buffer + n);
    _capacity -= n;
    return n;
  }

  std::vector<uint8_t> wire;

private:
  size_t _capacity;
};

const uint8_t PAYLOAD[] = { 0x10, 0x20, 0x30, 0x40 };
const size_t LEN = sizeof(PAYLOAD);
const std::vector<uint8_t> FRAME_ON_WIRE = { '>', LEN, 0, 0x10, 0x20, 0x30, 0x40 };

// A stream that accepts only `first_cap` bytes of its FIRST write call and
// everything after that, and counts the calls: a payload write that was
// attempted after a short header shows up as a second call and as bytes on the
// wire, which a stream that is full after the header cannot show.
class FirstWriteCappedStream : public Stream {
public:
  explicit FirstWriteCappedStream(size_t first_cap) : _first_cap(first_cap) {}

  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t* buffer, size_t size) override {
    size_t n = (write_calls == 0 && size > _first_cap) ? _first_cap : size;
    write_calls++;
    wire.insert(wire.end(), buffer, buffer + n);
    return n;
  }

  int write_calls = 0;
  std::vector<uint8_t> wire;

private:
  size_t _first_cap;
};

template <typename S>
size_t writeTo(S& stream) {
  ArduinoSerialInterface iface;
  iface.begin(stream);
  iface.enable();
  return iface.writeFrame(PAYLOAD, LEN);
}

}  // namespace

TEST(ArduinoSerialInterface, WholeFrameIsTakenAndReportedAsLen) {
  CappedStream stream(64);
  EXPECT_EQ(writeTo(stream), LEN);
  EXPECT_EQ(stream.wire, FRAME_ON_WIRE);
}

TEST(ArduinoSerialInterface, NothingWrittenReportsZeroSoTheCallerMayRetry) {
  CappedStream stream(0);
  EXPECT_EQ(writeTo(stream), 0u);
  EXPECT_TRUE(stream.wire.empty());
}

TEST(ArduinoSerialInterface, TornHeaderCountsAsTaken) {
  FirstWriteCappedStream stream(2);   // header cut short; later writes would succeed
  EXPECT_EQ(writeTo(stream), LEN);
  EXPECT_EQ(stream.write_calls, 1);   // the payload write was never attempted
  EXPECT_EQ(stream.wire.size(), 2u);
}

TEST(ArduinoSerialInterface, OneByteHeaderCountsAsTakenWithoutAPayloadWrite) {
  FirstWriteCappedStream stream(1);
  EXPECT_EQ(writeTo(stream), LEN);
  EXPECT_EQ(stream.write_calls, 1);
  EXPECT_EQ(stream.wire.size(), 1u);
}

TEST(ArduinoSerialInterface, FullHeaderWithRefusedPayloadCountsAsTaken) {
  CappedStream stream(3);   // header fits, the payload write returns 0
  EXPECT_EQ(writeTo(stream), LEN);
  EXPECT_EQ(stream.wire.size(), 3u);
}

TEST(ArduinoSerialInterface, TornPayloadCountsAsTaken) {
  CappedStream stream(3 + LEN - 1);   // header out, payload one byte short
  EXPECT_EQ(writeTo(stream), LEN);
  EXPECT_EQ(stream.wire.size(), 3 + LEN - 1);
}

TEST(ArduinoSerialInterface, OversizedFrameIsRefusedWithoutWriting) {
  CappedStream stream(1024);
  uint8_t big[MAX_FRAME_SIZE + 1] = {0};
  ArduinoSerialInterface iface;
  iface.begin(stream);
  iface.enable();
  EXPECT_EQ(iface.writeFrame(big, sizeof(big)), 0u);
  EXPECT_TRUE(stream.wire.empty());
}

namespace {

// A CDC port whose RX side the test feeds, with complete frames or bytes.
class RxStream : public Stream {
public:
  int availableForWrite() override { return 4096; }
  size_t write(uint8_t b) override { return 1; }
  size_t write(const uint8_t* buffer, size_t size) override { return size; }
  int available() override { return (int)(rx.size() - rx_pos); }
  int read() override { return rx_pos < rx.size() ? rx[rx_pos++] : -1; }
  void feedFrame(const std::vector<uint8_t>& payload) {
    rx.push_back('<'); rx.push_back((uint8_t)payload.size()); rx.push_back(0);
    rx.insert(rx.end(), payload.begin(), payload.end());
  }
  std::vector<uint8_t> rx;
  size_t rx_pos = 0;
};

const std::vector<uint8_t> CMD = { 0x16 };
const uint32_t DAY_MS = 86400000u;

void receiveOne(ArduinoSerialInterface& iface, RxStream& stream) {
  uint8_t dest[MAX_FRAME_SIZE];
  stream.feedFrame(CMD);
  ASSERT_EQ(iface.checkRecvFrame(dest), CMD.size());
}

}  // namespace

TEST(ArduinoSerialInterface, FrameCountGrowsWithEveryCompletedFrame) {
  RxStream stream;
  ArduinoSerialInterface iface;
  iface.begin(stream);
  iface.enable();
  uint32_t before = iface.getFrameCount();
  receiveOne(iface, stream);
  receiveOne(iface, stream);
  EXPECT_EQ(iface.getFrameCount() - before, 2u);
}

TEST(ArduinoSerialInterface, FrameAtMillisZeroStillCountsAsActivity) {
  RxStream stream;
  ArduinoSerialInterface iface;
  iface.begin(stream);
  iface.enable();
  EXPECT_FALSE(iface.hasActivity());
  g_mock_millis = 0;                            // millis() just rolled over
  receiveOne(iface, stream);
  EXPECT_TRUE(iface.hasActivity());
  EXPECT_TRUE(iface.frameWithin(600000));
  iface.resetActivity();
  EXPECT_FALSE(iface.hasActivity());
  EXPECT_FALSE(iface.frameWithin(600000));
}

TEST(ArduinoSerialInterface, FrameWithinWindowIsTrueOnlyForARecentFrame) {
  RxStream stream;
  ArduinoSerialInterface iface;
  iface.begin(stream);
  iface.enable();
  EXPECT_FALSE(iface.frameWithin(600000));      // nothing received yet
  g_mock_millis = 1000;
  receiveOne(iface, stream);
  g_mock_millis += 599000;
  EXPECT_TRUE(iface.frameWithin(600000));
  g_mock_millis += 2000;
  EXPECT_FALSE(iface.frameWithin(600000));
}

TEST(ArduinoSerialInterface, FrameWithinWindowStaysFalseWhenMillisWrapsAround) {
  RxStream stream;
  ArduinoSerialInterface iface;
  iface.begin(stream);
  iface.enable();
  g_mock_millis = 1000;
  receiveOne(iface, stream);
  // ~50 days of silence with the main loop running: millis() comes round to
  // just after the old frame again
  for (int day = 0; day < 50; day++) { g_mock_millis += DAY_MS; iface.loop(); }
  g_mock_millis = 1000 + 100;
  iface.loop();
  EXPECT_FALSE(iface.frameWithin(600000));
  receiveOne(iface, stream);                    // a fresh frame counts again
  EXPECT_TRUE(iface.frameWithin(600000));
}

TEST(ArduinoSerialInterface, FrameWithinHonoursWindowsOfSeveralWeeks) {
  RxStream stream;
  ArduinoSerialInterface iface;
  iface.begin(stream);
  iface.enable();
  g_mock_millis = 1000;
  receiveOne(iface, stream);
  for (int day = 0; day < 20; day++) { g_mock_millis += DAY_MS; iface.loop(); }
  EXPECT_TRUE(iface.frameWithin(21 * DAY_MS));
  EXPECT_FALSE(iface.frameWithin(19 * DAY_MS));
}

namespace {

// A stream whose TX buffer headroom the test sets, and which takes every byte
// it is handed, so what ended up on the wire shows what the interface wrote
// (whether it checked availableForWrite() first is the interface's business).
// The RX side is that of RxStream, for tests that need both directions.
class ProbeStream : public RxStream {
public:
  int availableForWrite() override { return afw; }
  size_t write(uint8_t b) override { wire.push_back(b); return 1; }
  size_t write(const uint8_t* buffer, size_t size) override {
    wire.insert(wire.end(), buffer, buffer + size);
    return size;
  }

  int afw = 0;
  std::vector<uint8_t> wire;
};

bool g_connected = true;
bool g_session = true;
bool connectedCheck() { return g_connected; }
bool sessionCheck() { return g_session; }

const int HOLDS_MAX_FRAME = 4096;   // headroom that proves the buffer holds a max-size frame

// A ProbeStream whose headroom grows to `drained_afw` once mock time has
// advanced by `drain_after_ms` since drainAfter() was called (the interface's
// delay() advances the mock clock), the way a host that starts reading again
// frees TX buffer space.
class DrainingStream : public ProbeStream {
public:
  int availableForWrite() override {
    if (draining && (uint32_t)(g_mock_millis - armed_at) >= drain_after_ms) return drained_afw;
    return afw;
  }
  void drainAfter(uint32_t ms, int room) {
    draining = true;
    armed_at = g_mock_millis;
    drain_after_ms = ms;
    drained_afw = room;
  }

private:
  bool draining = false;
  uint32_t armed_at = 0;
  uint32_t drain_after_ms = 0;
  int drained_afw = 0;
};

// A ProbeStream whose headroom shrinks by every byte written, the way a real
// TX buffer fills up (a ProbeStream keeps whatever the test set).
class ConsumingStream : public ProbeStream {
public:
  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t* buffer, size_t size) override {
    size_t n = ProbeStream::write(buffer, size);
    afw = afw > (int)n ? afw - (int)n : 0;
    return n;
  }
};

// An interface on a stream of the test's choice with both link checks installed.
template <typename S>
struct BasicRig {
  S stream;
  ArduinoSerialInterface iface;

  explicit BasicRig(bool flow_control) {
    g_connected = true;
    g_session = true;
    iface.begin(stream);
    iface.enable();
    iface.setConnectedCheck(connectedCheck);
    iface.setEstablishedCheck(sessionCheck);
    iface.enableFlowControl(flow_control);
  }

  // lets the interface see what the stream's TX buffer can hold
  void probeBuffer() {
    stream.afw = HOLDS_MAX_FRAME;
    (void)iface.isWriteBusy();
  }
};

using Rig = BasicRig<ProbeStream>;
using DrainRig = BasicRig<DrainingStream>;
using ConsumeRig = BasicRig<ConsumingStream>;

}  // namespace

TEST(ArduinoSerialInterface, IsConnectedAssumesTrueWithoutACheck) {
  ProbeStream stream;
  ArduinoSerialInterface iface;
  iface.begin(stream);
  EXPECT_TRUE(iface.isConnected());
}

TEST(ArduinoSerialInterface, IsConnectedFollowsTheConnectedCheck) {
  ProbeStream stream;
  ArduinoSerialInterface iface;
  iface.begin(stream);
  iface.setConnectedCheck(connectedCheck);
  g_connected = false;
  EXPECT_FALSE(iface.isConnected());
  g_connected = true;
  EXPECT_TRUE(iface.isConnected());
}

TEST(ArduinoSerialInterface, SessionEstablishedFallsBackToIsConnected) {
  ProbeStream stream;
  ArduinoSerialInterface iface;
  iface.begin(stream);
  iface.setConnectedCheck(connectedCheck);   // no established check
  g_connected = false;
  EXPECT_EQ(iface.isSessionEstablished(), iface.isConnected());
  EXPECT_FALSE(iface.isSessionEstablished());
  g_connected = true;
  EXPECT_EQ(iface.isSessionEstablished(), iface.isConnected());
  EXPECT_TRUE(iface.isSessionEstablished());
}

TEST(ArduinoSerialInterface, SessionEstablishedFollowsItsOwnCheck) {
  Rig rig(false);
  g_connected = false;
  g_session = true;
  EXPECT_TRUE(rig.iface.isSessionEstablished());
  EXPECT_FALSE(rig.iface.isConnected());
}

TEST(ArduinoSerialInterface, EmptyFrameIsRefusedWithoutWriting) {
  Rig plain(false);
  EXPECT_EQ(plain.iface.writeFrame(PAYLOAD, 0), 0u);
  EXPECT_TRUE(plain.stream.wire.empty());

  Rig flow(true);
  flow.probeBuffer();
  EXPECT_EQ(flow.iface.writeFrame(PAYLOAD, 0), 0u);
  EXPECT_TRUE(flow.stream.wire.empty());
}

TEST(ArduinoSerialInterface, FlowControlOffWritesThroughAsOnDev) {
  Rig rig(false);
  rig.stream.afw = 0;
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), LEN);
  EXPECT_EQ(rig.stream.wire, FRAME_ON_WIRE);
  EXPECT_FALSE(rig.iface.isWriteBusy());
}

TEST(ArduinoSerialInterface, NoSessionDropsAndReportsZero) {
  Rig rig(true);
  rig.probeBuffer();
  ASSERT_FALSE(rig.iface.isWriteBusy());   // SETUP: with a session and room, not busy

  g_session = false;
  rig.stream.afw = 0;                      // the TX buffer sits full, nobody drains it
  EXPECT_FALSE(rig.iface.isWriteBusy());   // no session: never busy, it would starve the other sinks' stream
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_TRUE(rig.stream.wire.empty());
}

TEST(ArduinoSerialInterface, FrameThatDoesNotFitIsDroppedWholeAndReportsZero) {
  Rig rig(true);
  rig.probeBuffer();

  rig.stream.afw = (int)LEN + 2;           // one byte short of header + payload
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_TRUE(rig.stream.wire.empty());

  rig.stream.afw = (int)LEN + 3;           // exactly header + payload
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), LEN);
  EXPECT_EQ(rig.stream.wire, FRAME_ON_WIRE);
}

// A frame that does not fit waits for the host to drain the buffer, for at most
// SERIAL_TX_WAIT_MS, and goes out whole if the room comes in time.
TEST(ArduinoSerialInterface, FrameWaitsForTheBufferToDrainThenGoesOutWhole) {
  DrainRig rig(true);
  rig.probeBuffer();                       // the buffer has proven large

  g_mock_millis = 1000;
  const uint32_t start = g_mock_millis;
  rig.stream.afw = (int)LEN + 2;           // one byte short of header + payload
  rig.stream.drainAfter(5, (int)LEN + 3);  // the host frees the room after 5 ms
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), LEN);
  EXPECT_EQ(rig.stream.wire, FRAME_ON_WIRE);
  EXPECT_GE(g_mock_millis - start, 5u);
  EXPECT_LT(g_mock_millis - start, (uint32_t)SERIAL_TX_WAIT_MS);
}

TEST(ArduinoSerialInterface, FrameStillShortAfterTheWaitIsDroppedWhole) {
  Rig rig(true);
  rig.probeBuffer();

  g_mock_millis = 1000;
  const uint32_t start = g_mock_millis;
  rig.stream.afw = (int)LEN + 2;           // the host never drains
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_TRUE(rig.stream.wire.empty());
  EXPECT_GE(g_mock_millis - start, (uint32_t)SERIAL_TX_WAIT_MS);
  EXPECT_LE(g_mock_millis - start, (uint32_t)SERIAL_TX_WAIT_MS + 1);
}

// The wait is inclusive of its last millisecond and no longer than that.
TEST(ArduinoSerialInterface, RoomArrivingAtTheEndOfTheWaitStillCountsButNotAfterIt) {
  DrainRig rig(true);
  rig.probeBuffer();

  g_mock_millis = 1000;
  rig.stream.afw = (int)LEN + 2;
  rig.stream.drainAfter(SERIAL_TX_WAIT_MS, (int)LEN + 3);
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), LEN);
  EXPECT_EQ(rig.stream.wire, FRAME_ON_WIRE);

  rig.stream.wire.clear();
  g_mock_millis = 1000;
  rig.stream.drainAfter(SERIAL_TX_WAIT_MS + 1, (int)LEN + 3);
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_TRUE(rig.stream.wire.empty());
}

// The wait runs on the unsigned difference, so a millis() rollover mid-wait
// neither ends it early nor stretches it.
TEST(ArduinoSerialInterface, WaitSurvivesMillisRollingOverMidWait) {
  DrainRig rig(true);
  rig.probeBuffer();

  g_mock_millis = 0xFFFFFFFBu;             // rolls over 5 ms into the wait
  rig.stream.afw = (int)LEN + 2;
  rig.stream.drainAfter(10, (int)LEN + 3);
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), LEN);
  EXPECT_EQ(rig.stream.wire, FRAME_ON_WIRE);

  rig.stream.wire.clear();
  g_mock_millis = 0xFFFFFFFBu;
  rig.stream.afw = (int)LEN + 2;
  rig.stream.drainAfter(1000, (int)LEN + 3);   // never in time
  const uint32_t start = g_mock_millis;
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_TRUE(rig.stream.wire.empty());
  EXPECT_EQ((uint32_t)(g_mock_millis - start), (uint32_t)SERIAL_TX_WAIT_MS);
}

// A host that keeps the port open without reading does not cost every frame a
// wait: after a wait that ran out without any drain, frames that do not fit
// drop at once.
TEST(ArduinoSerialInterface, StalledHostCostsOneWaitThenDropsAtOnce) {
  Rig rig(true);
  rig.probeBuffer();                       // the buffer has proven large

  g_mock_millis = 1000;
  rig.stream.afw = (int)LEN + 2;           // the host never drains
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_GE(g_mock_millis - 1000u, (uint32_t)SERIAL_TX_WAIT_MS);
  EXPECT_LE(g_mock_millis - 1000u, (uint32_t)SERIAL_TX_WAIT_MS + 1);

  const uint32_t after_first = g_mock_millis;
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_EQ(g_mock_millis, after_first);
  EXPECT_TRUE(rig.stream.wire.empty());
}

// Any growth of the headroom shows that the host reads again, so the latch ends
// and the next frame that does not fit waits for its room, as before.
TEST(ArduinoSerialInterface, DrainAfterAStallEndsTheLatch) {
  Rig rig(true);
  rig.probeBuffer();

  g_mock_millis = 1000;
  rig.stream.afw = (int)LEN + 1;
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);   // the wait runs out: latched now
  const uint32_t after_stall = g_mock_millis;
  ASSERT_GE(after_stall - 1000u, (uint32_t)SERIAL_TX_WAIT_MS);
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);   // SETUP: dropped at once
  ASSERT_EQ(g_mock_millis, after_stall);

  rig.stream.afw = (int)LEN + 2;           // the host drained a byte: still too little
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_GE(g_mock_millis - after_stall, (uint32_t)SERIAL_TX_WAIT_MS);
  EXPECT_LE(g_mock_millis - after_stall, (uint32_t)SERIAL_TX_WAIT_MS + 1);
  EXPECT_TRUE(rig.stream.wire.empty());

  rig.stream.afw = HOLDS_MAX_FRAME;        // the host drained everything
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), LEN);
  EXPECT_EQ(rig.stream.wire, FRAME_ON_WIRE);

  // the latch is gone, not just stepped over: a new stall costs a wait again
  const uint32_t before_second_stall = g_mock_millis;
  rig.stream.afw = (int)LEN + 2;
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_GE(g_mock_millis - before_second_stall, (uint32_t)SERIAL_TX_WAIT_MS);
}

// A host that frees some room during the wait, if not enough, is slow but
// reading: the frame is dropped without latching, and the next one waits too.
TEST(ArduinoSerialInterface, SlowHostThatDrainsDuringTheWaitIsNotLatched) {
  DrainRig rig(true);
  rig.probeBuffer();

  g_mock_millis = 1000;
  rig.stream.afw = (int)LEN + 1;
  rig.stream.drainAfter(5, (int)LEN + 2);  // one byte of room, one byte short
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_GE(g_mock_millis - 1000u, (uint32_t)SERIAL_TX_WAIT_MS);
  EXPECT_TRUE(rig.stream.wire.empty());

  const uint32_t after_first = g_mock_millis;
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);   // not dropped at once
  EXPECT_GE(g_mock_millis - after_first, (uint32_t)SERIAL_TX_WAIT_MS);
  EXPECT_TRUE(rig.stream.wire.empty());

  // that second wait saw no growth at all, so now it is a stall
  const uint32_t after_second = g_mock_millis;
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_EQ(g_mock_millis, after_second);
}

// The latch spares the wait, not the frames that fit: whatever the host left
// room for still goes out, and without a wait.
TEST(ArduinoSerialInterface, LatchedInterfaceStillSendsAFrameThatFits) {
  Rig rig(true);
  rig.probeBuffer();

  uint8_t big[20] = {0};
  g_mock_millis = 1000;
  rig.stream.afw = 10;                     // room for 7 bytes of payload, not for 20
  EXPECT_EQ(rig.iface.writeFrame(big, sizeof(big)), 0u);   // the wait runs out: latched now
  const uint32_t after_stall = g_mock_millis;
  EXPECT_EQ(rig.iface.writeFrame(big, sizeof(big)), 0u);   // SETUP: dropped at once
  ASSERT_EQ(g_mock_millis, after_stall);

  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), LEN);
  EXPECT_EQ(rig.stream.wire, FRAME_ON_WIRE);
  EXPECT_EQ(g_mock_millis, after_stall);

  EXPECT_EQ(rig.iface.writeFrame(big, sizeof(big)), 0u);   // still latched
  EXPECT_EQ(g_mock_millis, after_stall);
}

// Frames that fit use up headroom while the latch holds, so a drain can end
// below the level the stall was seen at: it is still a drain.
TEST(ArduinoSerialInterface, DrainBelowTheLevelOfTheStallEndsTheLatchToo) {
  Rig rig(true);
  rig.probeBuffer();

  uint8_t big[20] = {0};
  g_mock_millis = 1000;
  rig.stream.afw = 10;
  EXPECT_EQ(rig.iface.writeFrame(big, sizeof(big)), 0u);   // latched at 10
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), LEN);      // fits, uses 7 bytes
  rig.stream.afw = 3;                      // what is left of the room
  EXPECT_EQ(rig.iface.writeFrame(big, sizeof(big)), 0u);   // SETUP: still latched
  const uint32_t after_latched = g_mock_millis;
  EXPECT_EQ(rig.iface.writeFrame(big, sizeof(big)), 0u);
  ASSERT_EQ(g_mock_millis, after_latched);

  rig.stream.afw = 5;                      // the host drained 2 bytes, still below 10
  EXPECT_EQ(rig.iface.writeFrame(big, sizeof(big)), 0u);
  EXPECT_GE(g_mock_millis - after_latched, (uint32_t)SERIAL_TX_WAIT_MS);
}

// The frame that fits takes headroom with it, and the level the latch compares
// against follows at once: a drain smaller than that frame, between two calls,
// still ends the latch.
TEST(ArduinoSerialInterface, DrainSmallerThanTheFrameJustSentEndsTheLatch) {
  ConsumeRig rig(true);
  rig.probeBuffer();

  uint8_t big[20] = {0};
  g_mock_millis = 1000;
  rig.stream.afw = 10;
  EXPECT_EQ(rig.iface.writeFrame(big, sizeof(big)), 0u);   // latched at 10
  const uint32_t after_latched = g_mock_millis;
  EXPECT_EQ(rig.iface.writeFrame(big, sizeof(big)), 0u);   // SETUP: dropped at once
  ASSERT_EQ(g_mock_millis, after_latched);

  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), LEN);      // fits, takes 7 bytes
  ASSERT_EQ(rig.stream.afw, 3);
  // no call in between: the next call only sees the stream after the drain
  rig.stream.afw = 5;                      // the host drained 2 bytes, fewer than the frame took
  EXPECT_EQ(rig.iface.writeFrame(big, sizeof(big)), 0u);
  EXPECT_GE(g_mock_millis - after_latched, (uint32_t)SERIAL_TX_WAIT_MS);
}

// The latch is evidence about one host, so it ends with the session, not only
// with a drain: a session that comes back onto a still full buffer waits again.
TEST(ArduinoSerialInterface, LatchEndsWhenTheSessionIsLost) {
  Rig rig(true);
  rig.probeBuffer();

  g_mock_millis = 1000;
  rig.stream.afw = (int)LEN + 2;
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);   // latched
  const uint32_t after_stall = g_mock_millis;
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);   // SETUP: dropped at once
  ASSERT_EQ(g_mock_millis, after_stall);

  g_session = false;
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);   // no session: dropped
  EXPECT_EQ(g_mock_millis, after_stall);
  g_session = true;                        // a session again, the buffer still full
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_GE(g_mock_millis - after_stall, (uint32_t)SERIAL_TX_WAIT_MS);
  EXPECT_TRUE(rig.stream.wire.empty());
}

TEST(ArduinoSerialInterface, LatchEndsWithResetActivity) {
  Rig rig(true);
  rig.probeBuffer();

  g_mock_millis = 1000;
  rig.stream.afw = (int)LEN + 2;
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);   // latched
  const uint32_t after_stall = g_mock_millis;
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);   // SETUP: dropped at once
  ASSERT_EQ(g_mock_millis, after_stall);

  rig.iface.resetActivity();               // the host that stalled is gone
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_GE(g_mock_millis - after_stall, (uint32_t)SERIAL_TX_WAIT_MS);
  EXPECT_TRUE(rig.stream.wire.empty());
}

// Commands that were already buffered when the latch armed cost nothing more:
// a received frame does not end the latch, so of the replies to a pipelined
// burst only the first waits, and the rest drop at once. A host that sends a
// burst and then stops reading must not cost one wait per command.
TEST(ArduinoSerialInterface, BufferedCommandsCostOneWait) {
  Rig rig(true);
  rig.probeBuffer();                       // the buffer has proven large

  rig.stream.afw = (int)LEN + 2;           // headroom below the frame, never drains
  for (int i = 0; i < 4; i++) rig.stream.feedFrame(CMD);   // already in the RX stream

  g_mock_millis = 1000;
  uint8_t dest[MAX_FRAME_SIZE];
  for (int i = 0; i < 4; i++) {
    ASSERT_EQ(rig.iface.checkRecvFrame(dest), CMD.size());
    EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);     // its reply does not fit
  }
  EXPECT_GE(g_mock_millis - 1000u, (uint32_t)SERIAL_TX_WAIT_MS);   // one wait ...
  EXPECT_LT(g_mock_millis - 1000u, 2u * (uint32_t)SERIAL_TX_WAIT_MS);   // ... then dropped at once
  EXPECT_TRUE(rig.stream.wire.empty());
}

TEST(ArduinoSerialInterface, NoWaitWhenTheFrameFits) {
  Rig rig(true);
  rig.probeBuffer();

  g_mock_millis = 1000;
  rig.stream.afw = (int)LEN + 3;           // exactly header + payload
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), LEN);
  EXPECT_EQ(rig.stream.wire, FRAME_ON_WIRE);
  EXPECT_EQ(g_mock_millis, 1000u);
}

TEST(ArduinoSerialInterface, NoWaitWithoutASession) {
  DrainRig rig(true);
  rig.probeBuffer();

  g_session = false;
  g_mock_millis = 1000;
  rig.stream.afw = (int)LEN + 2;
  rig.stream.drainAfter(5, (int)LEN + 3);  // a wait would have been rewarded
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_TRUE(rig.stream.wire.empty());
  EXPECT_EQ(g_mock_millis, 1000u);
}

TEST(ArduinoSerialInterface, NoWaitOnASmallBufferTransport) {
  Rig rig(true);
  rig.stream.afw = 64;                     // never reaches MAX_FRAME_SIZE + 3

  uint8_t payload[100] = {0};
  g_mock_millis = 1000;
  EXPECT_EQ(rig.iface.writeFrame(payload, sizeof(payload)), sizeof(payload));
  EXPECT_EQ(rig.stream.wire.size(), 103u);
  EXPECT_EQ(g_mock_millis, 1000u);
}

TEST(ArduinoSerialInterface, NoWaitForAnEmptyOrOversizedFrame) {
  Rig rig(true);
  rig.probeBuffer();
  rig.stream.afw = 0;

  uint8_t big[MAX_FRAME_SIZE + 1] = {0};
  g_mock_millis = 1000;
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, 0), 0u);
  EXPECT_EQ(rig.iface.writeFrame(big, sizeof(big)), 0u);
  EXPECT_TRUE(rig.stream.wire.empty());
  EXPECT_EQ(g_mock_millis, 1000u);
}

// The interface learns the buffer's size from the headroom it sees. Here the
// first and only sight of the large buffer is a writeFrame(): isWriteBusy() is
// never called, so the whole-frame drop depends on writeFrame() recording the
// peak itself. (One call cannot both establish the peak and fall short of it:
// the headroom it reads is the peak.)
TEST(ArduinoSerialInterface, WriteFrameAloneLearnsTheBufferSizeForTheWholeFrameDrop) {
  Rig rig(true);

  rig.stream.afw = HOLDS_MAX_FRAME;        // first sight of the large buffer
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), LEN);
  EXPECT_EQ(rig.stream.wire, FRAME_ON_WIRE);
  rig.stream.wire.clear();

  rig.stream.afw = (int)LEN + 2;           // now too little headroom
  EXPECT_EQ(rig.iface.writeFrame(PAYLOAD, LEN), 0u);
  EXPECT_TRUE(rig.stream.wire.empty());
}

TEST(ArduinoSerialInterface, BusyUntilAMaxSizeFrameFits) {
  Rig rig(true);
  rig.probeBuffer();

  rig.stream.afw = HOLDS_MAX_FRAME;
  EXPECT_FALSE(rig.iface.isWriteBusy());
  rig.stream.afw = MAX_FRAME_SIZE + 2;
  EXPECT_TRUE(rig.iface.isWriteBusy());
  rig.stream.afw = MAX_FRAME_SIZE + 3;
  EXPECT_FALSE(rig.iface.isWriteBusy());
}

// The requester's ten-minute activity window can expire mid-sync (isConnected()
// false) while its session lives on: busy and the whole-frame drop use the same
// predicate, so the stream keeps pacing instead of dropping frames unannounced.
TEST(ArduinoSerialInterface, BusyFollowsTheSessionNotTheIdleWindow) {
  Rig rig(true);
  rig.probeBuffer();

  g_connected = false;                     // activity window expired
  g_session = true;
  rig.stream.afw = 10;
  EXPECT_TRUE(rig.iface.isWriteBusy());
}

TEST(ArduinoSerialInterface, SmallBufferStreamWritesThroughUnderFlowControl) {
  Rig rig(true);
  rig.stream.afw = 64;                     // an ESP32 TinyUSB CDC FIFO: never holds a max-size frame

  uint8_t payload[100];
  for (size_t i = 0; i < sizeof(payload); i++) payload[i] = (uint8_t)i;

  EXPECT_FALSE(rig.iface.isWriteBusy());
  EXPECT_EQ(rig.iface.writeFrame(payload, sizeof(payload)), sizeof(payload));
  ASSERT_EQ(rig.stream.wire.size(), 103u);
  EXPECT_EQ(rig.stream.wire[0], '>');
  EXPECT_EQ(rig.stream.wire[1], 100);
  EXPECT_EQ(rig.stream.wire[2], 0);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
