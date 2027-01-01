#include <gtest/gtest.h>

#include "TimeSeriesData.h"

class FakeClock : public mesh::RTCClock {
public:
  uint32_t now = 1700000000;
  uint32_t getCurrentTime() override { return now; }
  void setCurrentTime(uint32_t time) override { now = time; }
};

TEST(TimeSeriesData, IgnoresSlotsNeverRecorded) {
  FakeClock clock;
  TimeSeriesData series(10, 60);
  series.recordData(&clock, 5.0f);
  clock.now += 60;
  series.recordData(&clock, 7.0f);

  MinMaxAvg r;
  series.calcMinMaxAvg(&clock, 3600, 0, &r, 16, 103);
  EXPECT_FLOAT_EQ(5.0f, r._min);
  EXPECT_FLOAT_EQ(7.0f, r._max);
  EXPECT_FLOAT_EQ(6.0f, r._avg);
}

TEST(TimeSeriesData, SkipsNoDataSlots) {
  FakeClock clock;
  TimeSeriesData series(10, 60);
  series.recordData(&clock, 4.0f);
  clock.now += 60;
  series.recordData(&clock, NAN);   // eg. value went stale
  clock.now += 60;
  series.recordData(&clock, 8.0f);

  MinMaxAvg r;
  series.calcMinMaxAvg(&clock, 3600, 0, &r, 16, 103);
  EXPECT_FLOAT_EQ(4.0f, r._min);
  EXPECT_FLOAT_EQ(6.0f, r._avg);
}

TEST(TimeSeriesData, NoDataGivesNan) {
  FakeClock clock;
  TimeSeriesData series(10, 60);

  MinMaxAvg r;
  series.calcMinMaxAvg(&clock, 3600, 0, &r, 16, 103);
  EXPECT_TRUE(std::isnan(r._avg));
}

int main(int argc, char **argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
