#include <gtest/gtest.h>
#include "helpers/sensors/LPPDataHelpers.h"

#define BUF_SIZE  14   // same as min_deltas[] and prev_telem[] in ClientInfo

TEST(LPPRecordsFit, AcceptsWholeRecords) {
    const uint8_t voltage[] = { 1, LPP_VOLTAGE, 0, 10 };
    EXPECT_TRUE(LPPData::recordsFit(voltage, sizeof(voltage), BUF_SIZE));

    const uint8_t full[BUF_SIZE] = { 1, LPP_VOLTAGE, 0, 10, 1, LPP_CURRENT, 0, 10, 1, LPP_DISTANCE, 0, 0, 0, 1 };
    EXPECT_TRUE(LPPData::recordsFit(full, sizeof(full), BUF_SIZE));
}

TEST(LPPRecordsFit, AcceptsGPSWithDistanceValue) {
    const uint8_t gps[] = { 1, LPP_GPS, 0, 0, 0x27, 0x10 };   // 4 byte distance, but takes up 9 in prev_telem[]
    EXPECT_TRUE(LPPData::recordsFit(gps, sizeof(gps), BUF_SIZE));
}

TEST(LPPRecordsFit, RejectsLastRecordPastEndOfBuffer) {
    const uint8_t gps[BUF_SIZE] = { 1, LPP_VOLTAGE, 0, 0, 1, LPP_VOLTAGE, 0, 0, 9, 0, 0, 1, LPP_GPS, 0 };
    EXPECT_FALSE(LPPData::recordsFit(gps, sizeof(gps), BUF_SIZE));

    const uint8_t voltage[BUF_SIZE] = { 1, LPP_VOLTAGE, 0, 0, 1, LPP_VOLTAGE, 0, 0, 9, 0, 0, 1, LPP_VOLTAGE, 0 };
    EXPECT_FALSE(LPPData::recordsFit(voltage, sizeof(voltage), BUF_SIZE));   // one byte too long
}

// for every length and pair of types, an accepted buffer must never make telemHasChanged() step past BUF_SIZE
TEST(LPPRecordsFit, AcceptedRecordsNeverEndPastBuffer) {
    for (int len = 3; len <= BUF_SIZE; len++) {
        for (int t1 = 0; t1 < 256; t1++) {
            for (int t2 = 0; t2 < 256; t2++) {
                uint8_t buf[BUF_SIZE];
                for (int i = 0; i < BUF_SIZE; i++) buf[i] = t2;
                buf[1] = t1;

                int end = 0;
                for (int i = 0; i + 2 < len; i = end) end = i + 2 + LPPData::getDataSize(buf[i + 1]);
                ASSERT_EQ(end <= BUF_SIZE, LPPData::recordsFit(buf, len, BUF_SIZE)) << len << " " << t1 << " " << t2;
            }
        }
    }
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
