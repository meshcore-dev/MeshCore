#include <gtest/gtest.h>
#include "Dispatcher.h"

using mesh::isAGCResetDue;
static const uint32_t IV = 4000, FORCED = AGC_FORCED_RESET_MILLIS;

TEST(AgcReset, SkippedOnlyWhileReceiving) {
  EXPECT_FALSE(isAGCResetDue(100000, IV, 100000 - IV + 1, 90000));
  EXPECT_TRUE(isAGCResetDue(100000, IV, 100000 - IV, 90000));
}

TEST(AgcReset, ForcedOnBusyChannel) {
  EXPECT_FALSE(isAGCResetDue(FORCED + 999, IV, FORCED, 1000));
  EXPECT_TRUE(isAGCResetDue(FORCED + 1000, IV, FORCED, 1000));
}

TEST(AgcReset, MillisWrap) {
  EXPECT_FALSE(isAGCResetDue(1000, IV, 0xFFFFFFFFu - 1000, 0xFFFFFFFFu - 9000));
  EXPECT_TRUE(isAGCResetDue(5000, IV, 0xFFFFFFFFu - 1000, 0xFFFFFFFFu - 9000));
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
