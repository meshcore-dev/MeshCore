#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "helpers/MultiSerialInterface.h"

namespace {

// A transport that either takes every frame whole or refuses them all, the way
// a BLE/WiFi interface behaves with no client attached or a full send queue.
class FakeInterface : public BaseSerialInterface {
public:
  explicit FakeInterface(bool accepts) : accepts(accepts) {}

  void enable() override { _enabled = true; }
  void disable() override { _enabled = false; }
  bool isEnabled() const override { return _enabled; }
  bool isConnected() const override { return accepts; }
  bool isSessionEstablished() const override { return session; }
  bool isWriteBusy() const override { return busy; }
  size_t writeFrame(const uint8_t src[], size_t len) override {
    writes++;
    if (!accepts) return 0;
    last.assign(src, src + len);
    return len;
  }
  // hands out one pending command frame, then nothing, like a real port
  size_t checkRecvFrame(uint8_t dest[]) override {
    if (pending == 0) return 0;
    dest[0] = 0x42;
    size_t n = pending; pending = 0;
    return n;
  }

  int writes = 0;
  bool accepts;
  bool session = false;
  bool busy = false;
  size_t pending = 0;
  std::vector<uint8_t> last;

private:
  bool _enabled = false;
};

const uint8_t FRAME[] = { 0x10, 0x20, 0x30 };
const std::vector<uint8_t> FRAME_BYTES(FRAME, FRAME + sizeof(FRAME));

}  // namespace

TEST(MultiSerialInterface, NotDeliveredWhenNoInterfaceAcceptsIt) {
  FakeInterface ble(false);
  FakeInterface usb(false);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.addInterface(InterfaceType::USB, &usb);
  multi.enable();

  EXPECT_EQ(multi.writeFrame(FRAME, sizeof(FRAME)), 0u);
  EXPECT_EQ(ble.writes, 1);
  EXPECT_EQ(usb.writes, 1);
}

TEST(MultiSerialInterface, DisabledInterfaceIsNeitherWrittenNorCounted) {
  FakeInterface ble(true);
  FakeInterface usb(false);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.addInterface(InterfaceType::USB, &usb);
  multi.enable();
  ble.disable();

  EXPECT_EQ(multi.writeFrame(FRAME, sizeof(FRAME)), 0u);
  EXPECT_EQ(ble.writes, 0);
  EXPECT_EQ(usb.writes, 1);
}

TEST(MultiSerialInterface, NothingIsWrittenWhileDisabledOrEmpty) {
  FakeInterface usb(true);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::USB, &usb);

  EXPECT_EQ(multi.writeFrame(FRAME, sizeof(FRAME)), 0u);   // manager not enabled
  EXPECT_EQ(multi.writeStreamFrame(FRAME, sizeof(FRAME)), 0u);
  multi.enable();
  EXPECT_EQ(multi.writeFrame(FRAME, 0), 0u);               // empty frame
  EXPECT_EQ(multi.writeStreamFrame(FRAME, 0), 0u);
  EXPECT_EQ(usb.writes, 0);
}

// Backpressure of a paced bulk stream (contact sync) follows the interface that
// asked for it, for as long as the stream runs. A sink nobody drains (a HWCDC
// port whose host closed the tty but left the cable in, which keeps its
// session until the cable is pulled, with a full TX ring) must not stall that
// requester -- and an unrelated command arriving on another interface
// mid-stream must not steal the pacing from it either.
TEST(MultiSerialInterface, PacedStreamIsPacedByTheInterfaceThatRequestedIt) {
  FakeInterface ble(true);
  FakeInterface usb(true);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.addInterface(InterfaceType::USB, &usb);
  multi.enable();
  uint8_t buf[8];

  usb.busy = true;
  ASSERT_TRUE(multi.isWriteBusy());          // SETUP: outside a paced stream any busy sink counts

  ble.pending = 1;
  ASSERT_EQ(multi.checkRecvFrame(buf), 1u);  // SETUP: CMD_GET_CONTACTS arrives over BLE
  ASSERT_TRUE(multi.isWriteBusy());          // SETUP: still the any-sink rule until the stream starts
  multi.beginPacedStream();
  EXPECT_FALSE(multi.isWriteBusy());         // the stalled USB sink no longer paces BLE's stream

  usb.pending = 1;
  ASSERT_EQ(multi.checkRecvFrame(buf), 1u);  // an unrelated command over USB mid-stream...
  EXPECT_FALSE(multi.isWriteBusy());         // ...does not hand the pacing to USB

  ble.busy = true;
  EXPECT_TRUE(multi.isWriteBusy());          // BLE's own backpressure still applies

  ble.busy = false;
  multi.endPacedStream();
  EXPECT_TRUE(multi.isWriteBusy());          // stream over: back to the any-sink rule
}

TEST(MultiSerialInterface, PacedStreamIsUnpacedWhenTheRequesterIsGone) {
  FakeInterface ble(true);
  FakeInterface usb(true);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.addInterface(InterfaceType::USB, &usb);
  multi.enable();
  uint8_t buf[8];

  ble.pending = 1;
  ASSERT_EQ(multi.checkRecvFrame(buf), 1u);  // SETUP: requester is BLE
  multi.beginPacedStream();
  usb.busy = true;
  ASSERT_FALSE(multi.isWriteBusy());         // SETUP: pinned to BLE

  ble.busy = true;
  ble.disable();                              // requester switched off (UI toggle)
  EXPECT_FALSE(multi.isWriteBusy());         // pinned requester disabled: unpaced, its stale busy flag ignored

  ble.busy = false;
  ble.enable();
  multi.removeInterface(&ble);               // requester removed entirely: the pin is cleared
  EXPECT_TRUE(multi.isWriteBusy());          // back to the any-sink rule, usb is busy

  multi.beginPacedStream();                  // no receive since the removal: nothing to pin
  EXPECT_TRUE(multi.isWriteBusy());
}

TEST(MultiSerialInterface, PacedStreamWithoutAnyCommandUsesTheAnySinkRule) {
  FakeInterface ble(true);
  FakeInterface usb(true);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.addInterface(InterfaceType::USB, &usb);
  multi.enable();

  multi.beginPacedStream();                  // nothing was ever received: nothing to pin
  usb.busy = true;
  EXPECT_TRUE(multi.isWriteBusy());
}

TEST(MultiSerialInterface, SessionEstablishedCountsOnlyEnabledInterfaces) {
  FakeInterface ble(false);
  FakeInterface usb(false);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.addInterface(InterfaceType::USB, &usb);
  multi.enable();

  EXPECT_FALSE(multi.isSessionEstablished());   // nobody has a session
  usb.session = true;
  EXPECT_TRUE(multi.isSessionEstablished());
  usb.disable();                                // a disabled interface does not count
  EXPECT_FALSE(multi.isSessionEstablished());

  multi.disable();                              // the multiplexer itself is off
  usb.enable();
  EXPECT_FALSE(multi.isSessionEstablished());
}

TEST(MultiSerialInterface, RequesterIsOnlyTheInterfaceOfTheCurrentFrame) {
  FakeInterface ble(true);
  FakeInterface usb(true);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.addInterface(InterfaceType::USB, &usb);
  multi.enable();
  uint8_t buf[8];

  ble.pending = 1;
  ASSERT_EQ(multi.checkRecvFrame(buf), 1u);     // BLE's command...
  ASSERT_EQ(multi.checkRecvFrame(buf), 0u);     // ...and the next pass has no frame: no requester left
  multi.beginPacedStream();
  usb.busy = true;
  EXPECT_TRUE(multi.isWriteBusy());             // nothing pinned: the any-sink rule
}

TEST(MultiSerialInterface, DisableClearsThePin) {
  FakeInterface ble(true);
  FakeInterface usb(true);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.addInterface(InterfaceType::USB, &usb);
  multi.enable();
  uint8_t buf[8];

  ble.pending = 1;
  ASSERT_EQ(multi.checkRecvFrame(buf), 1u);
  multi.beginPacedStream();
  usb.busy = true;
  ASSERT_FALSE(multi.isWriteBusy());            // SETUP: pinned to BLE

  multi.disable();
  multi.enable();
  EXPECT_TRUE(multi.isWriteBusy());             // the pin did not survive the disable

  multi.beginPacedStream();                     // no receive since: nothing to pin
  EXPECT_TRUE(multi.isWriteBusy());
}

TEST(MultiSerialInterface, ReplyGoesOnlyToTheRequesterAndReportsItsResult) {
  FakeInterface ble(true);
  FakeInterface usb(true);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.addInterface(InterfaceType::USB, &usb);
  multi.enable();
  uint8_t buf[8];

  ble.pending = 1;
  ASSERT_EQ(multi.checkRecvFrame(buf), 1u);     // the requester is BLE

  ble.accepts = false;
  usb.accepts = true;                           // another interface would take it, the requester does not
  EXPECT_EQ(multi.writeReplyFrame(FRAME, sizeof(FRAME)), 0u);
  EXPECT_EQ(usb.writes, 0);

  ble.accepts = true;
  usb.accepts = false;
  EXPECT_EQ(multi.writeReplyFrame(FRAME, sizeof(FRAME)), sizeof(FRAME));
  EXPECT_EQ(ble.last, FRAME_BYTES);
  EXPECT_EQ(usb.writes, 0);
}

TEST(MultiSerialInterface, WriteFrameStillRequiresEveryEnabledInterface) {
  FakeInterface ble(true);
  FakeInterface usb(true);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.addInterface(InterfaceType::USB, &usb);
  multi.enable();

  ble.accepts = true;
  usb.accepts = false;
  EXPECT_EQ(multi.writeFrame(FRAME, sizeof(FRAME)), 0u);   // a broadcast, not a retry signal: one refusal fails it
  EXPECT_EQ(ble.last, FRAME_BYTES);                        // the interface that took it did get it

  usb.accepts = true;
  EXPECT_EQ(multi.writeFrame(FRAME, sizeof(FRAME)), sizeof(FRAME));
}

// The frames of a paced stream (the contact sync) go only to the interface
// that asked for it; everything else a command or a push writes still goes to
// every interface.
TEST(MultiSerialInterface, StreamFrameGoesOnlyToThePinnedRequester) {
  FakeInterface ble(true);
  FakeInterface usb(true);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.addInterface(InterfaceType::USB, &usb);
  multi.enable();
  uint8_t buf[8];

  ble.pending = 1;
  ASSERT_EQ(multi.checkRecvFrame(buf), 1u);     // SETUP: CMD_GET_CONTACTS arrives over BLE
  multi.beginPacedStream();

  EXPECT_EQ(multi.writeStreamFrame(FRAME, sizeof(FRAME)), sizeof(FRAME));
  EXPECT_EQ(ble.last, FRAME_BYTES);
  EXPECT_EQ(ble.writes, 1);
  EXPECT_EQ(usb.writes, 0);

  ble.accepts = false;
  usb.accepts = true;                           // another interface would take it, the requester does not
  EXPECT_EQ(multi.writeStreamFrame(FRAME, sizeof(FRAME)), 0u);   // the requester's own result
  EXPECT_EQ(usb.writes, 0);

  ble.accepts = true;
  usb.accepts = false;                          // a refusal elsewhere does not matter to the stream
  EXPECT_EQ(multi.writeStreamFrame(FRAME, sizeof(FRAME)), sizeof(FRAME));
  EXPECT_EQ(usb.writes, 0);
}

TEST(MultiSerialInterface, StreamFrameIsDroppedWhenThePinnedRequesterIsDisabled) {
  FakeInterface ble(true);
  FakeInterface usb(true);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.addInterface(InterfaceType::USB, &usb);
  multi.enable();
  uint8_t buf[8];

  ble.pending = 1;
  ASSERT_EQ(multi.checkRecvFrame(buf), 1u);     // SETUP: the requester is BLE
  multi.beginPacedStream();
  ble.disable();                                // switched off mid-stream (UI toggle)

  EXPECT_EQ(multi.writeStreamFrame(FRAME, sizeof(FRAME)), 0u);   // nobody else asked for it
  EXPECT_EQ(ble.writes, 0);
  EXPECT_EQ(usb.writes, 0);
}

TEST(MultiSerialInterface, StreamFrameIsBroadcastWhenNothingIsPinned) {
  FakeInterface ble(true);
  FakeInterface usb(true);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.addInterface(InterfaceType::USB, &usb);
  multi.enable();

  // no paced stream: like any frame
  EXPECT_EQ(multi.writeStreamFrame(FRAME, sizeof(FRAME)), sizeof(FRAME));
  EXPECT_EQ(ble.last, FRAME_BYTES);
  EXPECT_EQ(usb.last, FRAME_BYTES);

  usb.accepts = false;
  EXPECT_EQ(multi.writeStreamFrame(FRAME, sizeof(FRAME)), 0u);   // a broadcast: one refusal fails it
  EXPECT_EQ(ble.writes, 2);
  EXPECT_EQ(usb.writes, 2);
}

// The pin is the interface that asked, not whoever sent the latest command: an
// unrelated command on another interface mid-stream does not take the stream.
TEST(MultiSerialInterface, StreamFrameFollowsThePinNotALaterCommand) {
  FakeInterface ble(true);
  FakeInterface usb(true);
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.addInterface(InterfaceType::USB, &usb);
  multi.enable();
  uint8_t buf[8];

  ble.pending = 1;
  ASSERT_EQ(multi.checkRecvFrame(buf), 1u);     // SETUP: the requester is BLE
  multi.beginPacedStream();
  usb.pending = 1;
  ASSERT_EQ(multi.checkRecvFrame(buf), 1u);     // SETUP: a command from USB mid-stream

  EXPECT_EQ(multi.writeStreamFrame(FRAME, sizeof(FRAME)), sizeof(FRAME));
  EXPECT_EQ(ble.last, FRAME_BYTES);
  EXPECT_EQ(ble.writes, 1);
  EXPECT_EQ(usb.writes, 0);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
