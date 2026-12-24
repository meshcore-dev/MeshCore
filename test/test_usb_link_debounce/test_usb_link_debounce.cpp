#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "helpers/UsbLinkDebounce.h"

namespace {

const uint32_t CONFIRM_MS = 500;

}  // namespace

TEST(UsbLinkDebounce, FirstEverSampleDownIsNotALoss) {
  UsbLinkDebounce link(CONFIRM_MS);
  // nobody has looked before: this sample is the first observation, whatever
  // the clock or the frame counter say
  EXPECT_TRUE(link.sample(false, 5000, 0));

  UsbLinkDebounce late(CONFIRM_MS);
  EXPECT_TRUE(late.sample(false, 3000000000u, 42));
}

TEST(UsbLinkDebounce, IsolatedDropOutStaysUp) {
  UsbLinkDebounce link(CONFIRM_MS);
  EXPECT_TRUE(link.sample(true, 0, 0));
  EXPECT_TRUE(link.sample(false, 10, 0));
  EXPECT_TRUE(link.sample(true, 20, 0));

  // the same over and over, a sample every 10 ms for a long while
  uint32_t now = 20;
  for (int i = 0; i < 1000; i++) {
    now += 10;
    bool raw_up = (i % 7) != 0;   // every seventh sample drops out
    EXPECT_TRUE(link.sample(raw_up, now, 0)) << "sample " << i;
  }
}

TEST(UsbLinkDebounce, UpSampleCancelsTheSuspicion) {
  UsbLinkDebounce link(CONFIRM_MS);
  EXPECT_TRUE(link.sample(false, 0, 0));     // first down sample
  EXPECT_TRUE(link.sample(false, 400, 0));
  EXPECT_TRUE(link.sample(true, 450, 0));    // up again: suspicion cancelled
  EXPECT_TRUE(link.sample(false, 500, 0));   // a fresh window starts here
  EXPECT_TRUE(link.sample(false, 1000, 0));  // exactly the window after it
  EXPECT_FALSE(link.sample(false, 1001, 0)); // one past it: confirmed
}

TEST(UsbLinkDebounce, SustainedLossConfirmsAfterWindow) {
  UsbLinkDebounce link(CONFIRM_MS);
  EXPECT_TRUE(link.sample(true, 0, 0));
  EXPECT_TRUE(link.sample(false, 100, 0));   // first down sample starts the window
  EXPECT_TRUE(link.sample(false, 300, 0));
  EXPECT_TRUE(link.sample(false, 500, 0));
  EXPECT_TRUE(link.sample(false, 600, 0));   // exactly confirm_ms after the first
  EXPECT_FALSE(link.sample(false, 601, 0));  // more than confirm_ms: confirmed
  EXPECT_FALSE(link.sample(false, 800, 0));  // and it stays confirmed
}

TEST(UsbLinkDebounce, SamplingGapRestartsConfirmation) {
  UsbLinkDebounce link(CONFIRM_MS);
  EXPECT_TRUE(link.sample(false, 0, 0));     // first down sample
  EXPECT_TRUE(link.sample(false, 400, 0));   // suspicion pending
  // nobody looked for longer than the window (a blocking flash save): this
  // sample is a first observation again, not the confirmation of the old doubt
  EXPECT_TRUE(link.sample(false, 901, 0));
  EXPECT_TRUE(link.sample(false, 1100, 0));  // 199 ms into the new window
  EXPECT_TRUE(link.sample(false, 1401, 0));  // exactly confirm_ms into it
  EXPECT_FALSE(link.sample(false, 1402, 0));
}

TEST(UsbLinkDebounce, GapOfExactlyTheWindowDoesNotRestart) {
  UsbLinkDebounce link(CONFIRM_MS);
  EXPECT_TRUE(link.sample(false, 0, 0));
  EXPECT_TRUE(link.sample(false, 500, 0));   // gap == confirm_ms: same suspicion
  EXPECT_FALSE(link.sample(false, 501, 0));  // 501 ms after the first sample
}

TEST(UsbLinkDebounce, FrameDuringDoubtCancelsLoss) {
  UsbLinkDebounce link(CONFIRM_MS);
  EXPECT_TRUE(link.sample(false, 0, 0));     // suspicion starts at frame count 0
  EXPECT_TRUE(link.sample(false, 100, 0));
  // a frame completed meanwhile: the link is alive whatever the flag says
  EXPECT_TRUE(link.sample(false, 300, 1));
  // 550 ms after the first sample, but the suspicion was cleared at 300, so
  // this is the first down sample of a fresh one
  EXPECT_TRUE(link.sample(false, 550, 1));
  EXPECT_TRUE(link.sample(false, 1000, 1));  // 450 ms into the fresh window
  EXPECT_FALSE(link.sample(false, 1051, 1)); // 501 ms into it: confirmed
}

TEST(UsbLinkDebounce, FrameAfterConfirmedLossRevives) {
  UsbLinkDebounce link(CONFIRM_MS);
  EXPECT_TRUE(link.sample(false, 0, 0));
  EXPECT_TRUE(link.sample(false, 300, 0));
  ASSERT_FALSE(link.sample(false, 501, 0));  // SETUP: loss confirmed
  // a frame completes after the confirmation: the link counts as up again
  // (the caller retired the activity mark when it saw the loss; a new frame
  // is exactly what a returning client sends)
  EXPECT_TRUE(link.sample(false, 700, 1));
  EXPECT_TRUE(link.sample(false, 800, 1));   // fresh window from here
  EXPECT_TRUE(link.sample(false, 1200, 1));
  EXPECT_FALSE(link.sample(false, 1301, 1));
}

namespace {

// The same relative sequence from a given start time: a suspicion that begins
// at `start`, is checked 50 and 150 ms later, exactly at the window and one
// millisecond past it.
std::vector<bool> runSuspicion(uint32_t start) {
  UsbLinkDebounce link(CONFIRM_MS);
  std::vector<bool> results;
  results.push_back(link.sample(false, start, 0));
  results.push_back(link.sample(false, start + 50, 0));
  results.push_back(link.sample(false, start + 150, 0));
  results.push_back(link.sample(false, start + 500, 0));
  results.push_back(link.sample(false, start + 501, 0));
  return results;
}

}  // namespace

TEST(UsbLinkDebounce, WindowIsWrapSafe) {
  const std::vector<bool> expected = { true, true, true, true, false };
  EXPECT_EQ(runSuspicion(1000), expected);   // SETUP: the sequence without a wrap

  // the suspicion starts 100 ms before the 32-bit millis() wrap: start + 50 is
  // still below it, start + 150 and later are past it
  EXPECT_EQ(runSuspicion(0xFFFFFFFFu - 99u), expected);
  // and the wrap falls exactly on the sample
  EXPECT_EQ(runSuspicion(0xFFFFFFFFu - 49u), expected);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
