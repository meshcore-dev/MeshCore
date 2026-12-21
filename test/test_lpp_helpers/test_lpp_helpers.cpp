#include <gtest/gtest.h>
#include <math.h>

#include <helpers/sensors/LPPDataHelpers.h>

// encoded as by CayenneLPP: temperature 21.5 (ch 2), humidity 55.5% (ch 2), voltage 3.70 (ch 1)
static const uint8_t telem[] = { 2, LPP_TEMPERATURE, 0x00, 0xD7, 2, LPP_RELATIVE_HUMIDITY, 111, 1, LPP_VOLTAGE, 0x01, 0x72 };

TEST(LPPDataHelpers, HumidityIsOneByteInHalfPercents) {
  EXPECT_EQ(1, LPPData::getDataSize(LPP_RELATIVE_HUMIDITY));
  EXPECT_EQ(2u, LPPData::getMultiplier(LPP_RELATIVE_HUMIDITY));
  EXPECT_FLOAT_EQ(55.5f, LPPData::getFloat(&telem[6], 1, 2, false));
}

TEST(LPPDataHelpers, WalksPastHumidityToNextValue) {
  uint8_t i = 0;
  while (i + 2 < sizeof(telem) && telem[i + 1] != LPP_VOLTAGE) {
    i += 2 + LPPData::getDataSize(telem[i + 1]);
  }
  ASSERT_LT(i + 2u, sizeof(telem));
  EXPECT_EQ(1, telem[i]);
  EXPECT_FLOAT_EQ(3.70f, LPPData::getFloat(&telem[i + 2], 2, LPPData::getMultiplier(LPP_VOLTAGE), false));
}

TEST(LPPDataHelpers, WriterEncodesHumidityLikeCayenneLPP) {
  uint8_t buf[8];
  LPPWriter w(buf, sizeof(buf));
  ASSERT_TRUE(w.writeData(2, LPP_RELATIVE_HUMIDITY, 55.5f));
  EXPECT_EQ(3, w.length());
  EXPECT_EQ(111, buf[2]);
}

TEST(LPPDataHelpers, RoundsToNearestStep) {
  uint8_t buf[4];
  LPPData::putFloat(buf, nextafterf(12.31f, 0), 4, 1000, false);   // * 1000 is 12309.99..
  EXPECT_FLOAT_EQ(12.31f, LPPData::getFloat(buf, 4, 1000, false));
  LPPData::putFloat(buf, nextafterf(-0.29f, 0), 2, 100, true);
  EXPECT_FLOAT_EQ(-0.29f, LPPData::getFloat(buf, 2, 100, true));
}

TEST(LPPDataHelpers, VoltageAndCurrentAreSignedLikeCayenneLPP) {
  uint8_t buf[2];
  EXPECT_TRUE(LPPData::isSigned(LPP_CURRENT));
  EXPECT_TRUE(LPPData::isSigned(LPP_VOLTAGE));
  LPPData::putFloat(buf, -1.5f, 2, LPPData::getMultiplier(LPP_CURRENT), LPPData::isSigned(LPP_CURRENT));
  EXPECT_FLOAT_EQ(-1.5f, LPPData::getFloat(buf, 2, LPPData::getMultiplier(LPP_CURRENT), LPPData::isSigned(LPP_CURRENT)));
}

int main(int argc, char **argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
