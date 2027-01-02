#include <gtest/gtest.h>

#include <cstring>

#include "../../src/helpers/AdvertDataHelpers.cpp"

TEST(AdvertDataParser, EmptyPayloadIsInvalid) {
  AdvertDataParser parser(nullptr, 0);

  EXPECT_FALSE(parser.isValid());
  EXPECT_FALSE(parser.hasName());
  EXPECT_FALSE(parser.hasLatLon());
}

TEST(AdvertDataParser, TruncatedLatLonIsInvalid) {
  uint8_t data[5] = {ADV_LATLON_MASK, 0, 0, 0, 0};

  AdvertDataParser parser(data, sizeof(data));

  EXPECT_FALSE(parser.isValid());
}

TEST(AdvertDataParser, FullLatLonIsValid) {
  uint8_t data[9] = {};
  data[0] = ADV_LATLON_MASK;
  int32_t lat = 40123456;
  int32_t lon = -75123456;
  memcpy(&data[1], &lat, 4);
  memcpy(&data[5], &lon, 4);

  AdvertDataParser parser(data, sizeof(data));

  ASSERT_TRUE(parser.isValid());
  EXPECT_TRUE(parser.hasLatLon());
  EXPECT_EQ(lat, parser.getIntLat());
  EXPECT_EQ(lon, parser.getIntLon());
}

TEST(AdvertDataParser, TruncatedFeat1IsInvalid) {
  uint8_t data[2] = {ADV_FEAT1_MASK, 0};

  AdvertDataParser parser(data, sizeof(data));

  EXPECT_FALSE(parser.isValid());
}

TEST(AdvertDataParser, TruncatedFeat2IsInvalid) {
  uint8_t data[2] = {ADV_FEAT2_MASK, 0};

  AdvertDataParser parser(data, sizeof(data));

  EXPECT_FALSE(parser.isValid());
}

TEST(AdvertDataParser, CapsNameToBufferAndStaysValid) {
  uint8_t data[40];
  memset(data, 'A', sizeof(data));
  data[0] = ADV_NAME_MASK;

  AdvertDataParser parser(data, sizeof(data));

  ASSERT_TRUE(parser.isValid());
  EXPECT_TRUE(parser.hasName());
  EXPECT_EQ(31u, strlen(parser.getName()));
  EXPECT_EQ('\0', parser.getName()[31]);
}

TEST(AdvertDataParser, ParsesNameAndFlagsFromBuilder) {
  uint8_t app_data[MAX_ADVERT_DATA_SIZE];
  AdvertDataBuilder builder(ADV_TYPE_REPEATER, "TestRPT", 40.1, -75.2);
  uint8_t len = builder.encodeTo(app_data);

  AdvertDataParser parser(app_data, len);

  ASSERT_TRUE(parser.isValid());
  EXPECT_EQ(ADV_TYPE_REPEATER, parser.getType());
  EXPECT_STREQ("TestRPT", parser.getName());
  EXPECT_TRUE(parser.hasLatLon());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
