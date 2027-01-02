#include <gtest/gtest.h>
#include <helpers/ui/Marquee.h>

using namespace ui;

// A 21-char status line at 6 px/char (126 px) on a 64 px display: the case the
// M5Stack Unit C6L hits in practice.
static constexpr int WIDE = 126;
static constexpr int NARROW = 64;
static constexpr int MAX_OFF = WIDE - NARROW + MARQUEE_GAP_PX;

TEST(Marquee, TextThatFitsNeverMoves) {
    EXPECT_FALSE(marqueeNeeded(50, NARROW));
    EXPECT_EQ(marqueeOffset(50, NARROW, 0), 0);
    EXPECT_EQ(marqueeOffset(50, NARROW, 5000), 0);
    EXPECT_EQ(marqueeCycleMillis(50, NARROW), 0u);
}

TEST(Marquee, ExactlyFillingTextNeverMoves) {
    EXPECT_FALSE(marqueeNeeded(NARROW, NARROW));
    EXPECT_EQ(marqueeOffset(NARROW, NARROW, MARQUEE_HOLD_MILLIS), 0);
}

TEST(Marquee, ZeroWidthAreaIsIgnored) {
    EXPECT_FALSE(marqueeNeeded(WIDE, 0));
    EXPECT_EQ(marqueeOffset(WIDE, 0, 12345), 0);
}

TEST(Marquee, HoldsAtTheStartOfTheCycle) {
    for (unsigned long t = 0; t < MARQUEE_HOLD_MILLIS; t += 100) {
        EXPECT_EQ(marqueeOffset(WIDE, NARROW, t), 0);
    }
}

TEST(Marquee, ScrollsOnePixelPerStep) {
    for (int px = 0; px <= MAX_OFF; px++) {
        unsigned long t = MARQUEE_HOLD_MILLIS + (unsigned long)px * MARQUEE_STEP_MILLIS;
        EXPECT_EQ(marqueeOffset(WIDE, NARROW, t), px);
    }
}

TEST(Marquee, HoldsAtTheEndOfTheCycle) {
    // After the last pixel is reached the line stays put until the cycle ends.
    EXPECT_EQ(marqueeOffset(WIDE, NARROW, MARQUEE_HOLD_MILLIS + MAX_OFF * MARQUEE_STEP_MILLIS), MAX_OFF);
    EXPECT_EQ(marqueeOffset(WIDE, NARROW, marqueeCycleMillis(WIDE, NARROW) - 1), MAX_OFF);
}

TEST(Marquee, CycleLengthMatchesTheScrollDistance) {
    EXPECT_EQ(marqueeCycleMillis(WIDE, NARROW),
              2UL * MARQUEE_HOLD_MILLIS + (unsigned long)MAX_OFF * MARQUEE_STEP_MILLIS);
}

TEST(Marquee, RestartsAtTheEndOfEveryCycle) {
    const unsigned long cycle = marqueeCycleMillis(WIDE, NARROW);
    EXPECT_EQ(marqueeOffset(WIDE, NARROW, cycle), 0);
    EXPECT_EQ(marqueeOffset(WIDE, NARROW, 7 * cycle), 0);
}

TEST(Marquee, OffsetIsMonotonicAndBoundedWithinACycle) {
    const unsigned long cycle = marqueeCycleMillis(WIDE, NARROW);
    int prev = 0;
    // Strictly inside one cycle: at `cycle` the line wraps back to 0 by design.
    for (unsigned long t = 0; t < cycle; t += 10) {
        const int off = marqueeOffset(WIDE, NARROW, t);
        EXPECT_GE(off, prev);
        EXPECT_LE(off, MAX_OFF);
        prev = off;
    }
}

TEST(Marquee, LongerTextScrollsFurther) {
    const int long_text = 200;
    EXPECT_EQ(marqueeOffset(long_text, NARROW, MARQUEE_HOLD_MILLIS + 100 * MARQUEE_STEP_MILLIS), 100);
    EXPECT_GT(marqueeCycleMillis(long_text, NARROW), marqueeCycleMillis(WIDE, NARROW));
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
