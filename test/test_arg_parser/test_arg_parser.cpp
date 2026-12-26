#include <gtest/gtest.h>

#include <string.h>
#include <helpers/ArgParser.h>

using namespace ArgParser;

// Each helper parses into a variable holding a marker, to check that a refused argument leaves it alone.

static bool parseBits(int bits, const char* arg, uint32_t min, uint32_t max, uint32_t& value) {
  uint8_t v8 = 77;
  uint16_t v16 = 77;
  value = 77;
  bool ok;
  if (bits == 8) {
    ok = parseUInt(arg, min, max, v8);
    value = v8;
  } else if (bits == 16) {
    ok = parseUInt(arg, min, max, v16);
    value = v16;
  } else {
    ok = parseUInt32(arg, min, max, value);
  }
  return ok;
}

static void expectUInt(int bits, const char* arg, uint32_t min, uint32_t max, uint32_t expected) {
  uint32_t v;
  EXPECT_TRUE(parseBits(bits, arg, min, max, v)) << "'" << arg << "'";
  EXPECT_EQ(expected, v) << "'" << arg << "'";
}

static void refuseUInt(int bits, const char* arg, uint32_t min, uint32_t max) {
  uint32_t v;
  EXPECT_FALSE(parseBits(bits, arg, min, max, v)) << "'" << arg << "'";
  EXPECT_EQ(77u, v) << "'" << arg << "'";
}

static void expectInt8(const char* arg, int32_t min, int32_t max, int expected) {
  int8_t v = 77;
  EXPECT_TRUE(parseInt(arg, min, max, v)) << "'" << arg << "'";
  EXPECT_EQ(expected, v) << "'" << arg << "'";
}

static void refuseInt8(const char* arg, int32_t min, int32_t max) {
  int8_t v = 77;
  EXPECT_FALSE(parseInt(arg, min, max, v)) << "'" << arg << "'";
  EXPECT_EQ(77, v) << "'" << arg << "'";
}

static void expectFloat(const char* arg, float min, float max, float expected) {
  float v = 77;
  EXPECT_TRUE(parseFloat(arg, min, max, v)) << "'" << arg << "'";
  EXPECT_FLOAT_EQ(expected, v) << "'" << arg << "'";
}

static void refuseFloat(const char* arg, float min, float max) {
  float v = 77;
  EXPECT_FALSE(parseFloat(arg, min, max, v)) << "'" << arg << "'";
  EXPECT_EQ(77.0f, v) << "'" << arg << "'";
}

TEST(ArgParserUInt, AcceptsNumbersInRange) {
  expectUInt(8, "0", 0, 2, 0);
  expectUInt(8, "2", 0, 2, 2);
  expectUInt(8, "+1", 0, 2, 1);
  expectUInt(8, "007", 0, 64, 7);
  expectUInt(16, "10000", 0, 10000, 10000);
  expectUInt(32, "4294967295", 0, UINT32_MAX, UINT32_MAX);
}

TEST(ArgParserUInt, IgnoresSurroundingWhiteSpace) {
  expectUInt(8, "1 ", 0, 2, 1);
  expectUInt(8, "  1", 0, 2, 1);
  expectUInt(8, "\t1 \r\n", 0, 2, 1);
}

TEST(ArgParserUInt, RefusesOutOfRange) {
  refuseUInt(8, "3", 0, 2);
  refuseUInt(8, "4", 5, 12);
  refuseUInt(8, "13", 5, 12);
  refuseUInt(32, "9599", 9600, 115200);
  refuseUInt(32, "115201", 9600, 115200);
}

TEST(ArgParserUInt, RefusesTextAndJunk) {
  const char* bad[] = { "", " ", "\t", "abc", "1abc", "1 2", "1,2", "= Advert Path 2", "0x1", "1.0", "1e1", "+", "-", "+-1", "+ 1" };
  for (const char* arg : bad) refuseUInt(8, arg, 0, 255);
}

TEST(ArgParserUInt, RefusesNegativeAndOverflow) {
  refuseUInt(32, "-1", 0, UINT32_MAX);
  refuseUInt(32, "-0", 0, UINT32_MAX);
  refuseUInt(32, "-4294967295", 0, UINT32_MAX);   // strtoul() makes this 1, on 32 bit targets
  refuseUInt(32, "4294967296", 0, UINT32_MAX);
  refuseUInt(32, "4294967297", 0, UINT32_MAX);
  refuseUInt(32, "18446744073709551617", 0, UINT32_MAX);
  refuseUInt(32, "99999999999999999999999999", 0, UINT32_MAX);
}

TEST(ArgParserUInt, NeverTruncatesToNarrowType) {
  refuseUInt(8, "256", 0, 2);
  refuseUInt(8, "257", 0, 2);
  // even if the caller's range is wider than the type
  expectUInt(8, "255", 0, 1000, 255);
  refuseUInt(8, "256", 0, 1000);
  refuseUInt(16, "65536", 0, UINT32_MAX);
}

TEST(ArgParserInt, RangeAndSign) {
  expectInt8("-9", -9, 30, -9);
  expectInt8("30", -9, 30, 30);
  expectInt8("+22 ", -9, 30, 22);
  expectInt8("-0", -9, 30, 0);
  refuseInt8("-10", -9, 30);
  refuseInt8("31", -9, 30);
  expectInt8("-128", -1000, 1000, -128);
  expectInt8("127", -1000, 1000, 127);
  refuseInt8("-129", -1000, 1000);
  refuseInt8("128", -1000, 1000);
  refuseInt8("278", -9, 30);   // 22 when truncated to 8 bits
}

TEST(ArgParserInt, FullRange) {
  int32_t v = 77;
  EXPECT_TRUE(parseInt32("2147483647", INT32_MIN, INT32_MAX, v));
  EXPECT_EQ(INT32_MAX, v);
  EXPECT_TRUE(parseInt32("-2147483648", INT32_MIN, INT32_MAX, v));
  EXPECT_EQ(INT32_MIN, v);
  v = 77;
  EXPECT_FALSE(parseInt32("2147483648", INT32_MIN, INT32_MAX, v));
  EXPECT_FALSE(parseInt32("-2147483649", INT32_MIN, INT32_MAX, v));
  EXPECT_FALSE(parseInt32("4294967297", INT32_MIN, INT32_MAX, v));
  EXPECT_EQ(77, v);
}

TEST(ArgParserInt, RefusesTextAndJunk) {
  const char* bad[] = { "", " ", "abc", "22dBm", "22 dBm", "--1", "- 1", "1-", "1.5" };
  for (const char* arg : bad) refuseInt8(arg, -128, 127);
}

TEST(ArgParserFloat, AcceptsNumbersInRange) {
  expectFloat("869.618", 150, 2500, 869.618f);
  expectFloat(" 0.5 ", 0, 2, 0.5f);
  expectFloat(".5", 0, 2, 0.5f);
  expectFloat("2.", 0, 2, 2.0f);
  expectFloat("+1", 0, 2, 1.0f);
  expectFloat("-12", -12, 14, -12.0f);
  expectFloat("1e-1", 0, 2, 0.1f);
}

TEST(ArgParserFloat, RangeBoundaries) {
  expectFloat("0", 0, 9, 0.0f);
  expectFloat("9", 0, 9, 9.0f);
  refuseFloat("-0.001", 0, 9);
  refuseFloat("9.001", 0, 9);
  expectFloat("7", 7.0f, 500.0f, 7.0f);
  expectFloat("500", 7.0f, 500.0f, 500.0f);
  refuseFloat("6.99", 7.0f, 500.0f);
  refuseFloat("500.01", 7.0f, 500.0f);
}

TEST(ArgParserFloat, RefusesNanAndInf) {
  const char* bad[] = { "nan", "NAN", "-nan", "nan(1)", "inf", "+inf", "-inf", "infinity", "INF" };
  for (const char* arg : bad) refuseFloat(arg, -1000, 1000);
  refuseFloat("1e99", 0, 2500);
  refuseFloat("1e999", 0, 2500);
  refuseFloat("-1e999", -2500, 2500);
}

TEST(ArgParserFloat, RefusesTextAndJunk) {
  const char* bad[] = { "", " ", ".", "-", "+", "e", "e5", "abc", "1abc", "1.2.3", "1 2", "1,5", "0x10", "1e", "50%", "--1" };
  for (const char* arg : bad) refuseFloat(arg, -1000, 1000);
}

TEST(ArgParserDouble, KeepsPrecision) {
  double v = 0;
  EXPECT_TRUE(parseDouble("48.1485965", -90, 90, v));
  EXPECT_DOUBLE_EQ(48.1485965, v);
  EXPECT_FALSE(parseDouble("90.1", -90, 90, v));
  EXPECT_FALSE(parseDouble("48.1N", -90, 90, v));
  EXPECT_DOUBLE_EQ(48.1485965, v);
}

TEST(ArgParserHex, Values) {
  uint32_t v = 77;
  EXPECT_TRUE(parseHex32("1F", v));
  EXPECT_EQ(0x1Fu, v);
  EXPECT_TRUE(parseHex32(" 0xabCD ", v));
  EXPECT_EQ(0xABCDu, v);
  EXPECT_TRUE(parseHex32("FFFFFFFF", v));
  EXPECT_EQ(0xFFFFFFFFu, v);
  v = 77;
  const char* bad[] = { "", " ", "0x", "x1", "G", "1G", "1 2", "-1", "100000000", "0x0x1" };
  for (const char* arg : bad) EXPECT_FALSE(parseHex32(arg, v)) << "'" << arg << "'";
  EXPECT_EQ(77u, v);
}

TEST(ArgParserOnOff, Values) {
  bool v = false;
  EXPECT_TRUE(parseOnOff("on", v));
  EXPECT_TRUE(v);
  EXPECT_TRUE(parseOnOff(" off ", v));
  EXPECT_FALSE(v);
  EXPECT_TRUE(parseOnOff("on ", v));
  EXPECT_TRUE(v);
  const char* bad[] = { "", " ", "o", "of", "one", "onn", "offf", "on off", "1", "0", "true", "ON" };
  for (const char* arg : bad) {
    v = true;
    EXPECT_FALSE(parseOnOff(arg, v)) << "'" << arg << "'";
    EXPECT_TRUE(v);
    v = false;
    EXPECT_FALSE(parseOnOff(arg, v)) << "'" << arg << "'";
    EXPECT_FALSE(v);
  }
}

TEST(ArgParser01, Values) {
  uint8_t v = 77;
  EXPECT_FALSE(parse01("2", v));
  EXPECT_FALSE(parse01("on", v));
  EXPECT_FALSE(parse01("", v));
  EXPECT_FALSE(parse01("256", v));
  EXPECT_EQ(77, v);
  EXPECT_TRUE(parse01("1 ", v));
  EXPECT_EQ(1, v);
  EXPECT_TRUE(parse01(" 0", v));
  EXPECT_EQ(0, v);
}

TEST(ArgParserBool, Values) {
  bool v = false;
  EXPECT_TRUE(parseBool("1", v));
  EXPECT_TRUE(v);
  EXPECT_TRUE(parseBool("0 ", v));
  EXPECT_FALSE(v);
  EXPECT_TRUE(parseBool("on", v));
  EXPECT_TRUE(v);
  EXPECT_FALSE(parseBool("null", v));
  EXPECT_FALSE(parseBool("", v));
  EXPECT_FALSE(parseBool("2", v));
  EXPECT_TRUE(v);
  EXPECT_TRUE(parseBool("off", v));
  EXPECT_FALSE(v);
}

TEST(ArgParserDuration, Units) {
  struct { const char* arg; uint32_t secs; } good[] = {
    { "0", 0 }, { "45", 45 }, { "45s", 45 }, { "2m", 120 }, { "3h", 10800 }, { "1d", 86400 }, { " 24h ", 86400 }, { "86400", 86400 },
  };
  for (auto& t : good) {
    uint32_t v = 77;
    EXPECT_TRUE(parseDuration(t.arg, 86400, v)) << "'" << t.arg << "'";
    EXPECT_EQ(t.secs, v) << "'" << t.arg << "'";
  }
}

TEST(ArgParserDuration, Refused) {
  uint32_t v = 77;
  const char* bad[] = { "", " ", "s", "m", "-1", "abc", "1x", "1ms", "1 m", "1.5h", "86401", "25h", "2d", "1441m", "4294967297" };
  for (const char* arg : bad) EXPECT_FALSE(parseDuration(arg, 86400, v)) << "'" << arg << "'";
  EXPECT_FALSE(parseDuration("49711d", UINT32_MAX, v));   // over 32 bits, once multiplied
  EXPECT_EQ(77u, v);
  EXPECT_TRUE(parseDuration("49710d", UINT32_MAX, v));
  EXPECT_EQ(4294944000u, v);
}

TEST(ArgParserHexBytes, Values) {
  uint8_t buf[5] = { 0, 0, 0, 0, 0xEE };
  size_t len = 77;
  EXPECT_TRUE(parseHexBytes("01aBfF10", buf, 4, len));
  EXPECT_EQ(4u, len);
  const uint8_t expected[] = { 0x01, 0xAB, 0xFF, 0x10, 0xEE };
  EXPECT_EQ(0, memcmp(expected, buf, 5));
  EXPECT_TRUE(parseHexBytes(" 22 ", buf, 4, len));
  EXPECT_EQ(1u, len);
  EXPECT_TRUE(parseHexBytes("", buf, 4, len));
  EXPECT_EQ(0u, len);

  len = 77;
  const char* bad[] = { "1", "123", "0102030405", "zz", "1z", "01 02", "0x01" };
  for (const char* arg : bad) EXPECT_FALSE(parseHexBytes(arg, buf, 4, len)) << "'" << arg << "'";
  EXPECT_EQ(77u, len);
  EXPECT_EQ(0xEE, buf[4]);
}

TEST(ArgParserWords, IsWord) {
  EXPECT_TRUE(isWord("strict", "strict"));
  EXPECT_TRUE(isWord(" strict  ", "strict"));
  EXPECT_FALSE(isWord("stric", "strict"));
  EXPECT_FALSE(isWord("strictly", "strict"));
  EXPECT_FALSE(isWord("strict 1", "strict"));
  EXPECT_FALSE(isWord("", "strict"));
}

TEST(ArgParserWords, CommandArg) {
  EXPECT_STREQ("1", commandArg("set ui.nd_name 1", "set ui.nd_name"));
  EXPECT_STREQ("1 ", commandArg("set ui.nd_name   1 ", "set ui.nd_name"));
  EXPECT_STREQ("", commandArg("set ui.nd_name", "set ui.nd_name"));
  EXPECT_STREQ("", commandArg("set ui.nd_name ", "set ui.nd_name"));
  EXPECT_EQ(nullptr, commandArg("set ui.nd_name1", "set ui.nd_name"));
  EXPECT_EQ(nullptr, commandArg("set ui.nd", "set ui.nd_name"));
  EXPECT_EQ(nullptr, commandArg("", "set ui.nd_name"));
}

static bool parseRadio(const char* text, float& freq, float& bw, uint8_t& sf, uint8_t& cr) {
  List args(text);
  return args.nextFloat(150.0f, 2500.0f, freq) && args.nextFloat(7.0f, 500.0f, bw) &&
         args.nextUInt(5, 12, sf) && args.nextUInt(5, 8, cr) && args.atEnd();
}

TEST(ArgParserList, CommaSeparated) {
  float freq = 0, bw = 0;
  uint8_t sf = 0, cr = 0;
  EXPECT_TRUE(parseRadio("869.618,62.5,8,5", freq, bw, sf, cr));
  EXPECT_FLOAT_EQ(869.618f, freq);
  EXPECT_FLOAT_EQ(62.5f, bw);
  EXPECT_EQ(8, sf);
  EXPECT_EQ(5, cr);
  EXPECT_TRUE(parseRadio(" 869.618, 62.5 , 8, 5 ", freq, bw, sf, cr));

  const char* bad[] = {
    "", " ", "869.618", "869.618,62.5,8", "869.618,62.5,8,", "869.618,62.5,8,5,", "869.618,62.5,8,5,1",
    "869.618,62.5,,5", ",62.5,8,5", "869.618,62.5,264,5", "869.618,62.5,8,261", "869.618,62.5,8,5x",
    "nan,62.5,8,5", "869.618,nan,8,5", "869.618 62.5 8 5", "869.618,62.5,13,5", "869.618,62.5,8,9",
  };
  for (const char* arg : bad) EXPECT_FALSE(parseRadio(arg, freq, bw, sf, cr)) << "'" << arg << "'";
}

TEST(ArgParserList, SpaceSeparated) {
  List args("  9   10 11  ", ' ');
  uint8_t v = 0;
  EXPECT_TRUE(args.nextUInt(5, 12, v));
  EXPECT_EQ(9, v);
  EXPECT_FALSE(args.atEnd());
  EXPECT_TRUE(args.nextUInt(5, 12, v));
  EXPECT_EQ(10, v);
  EXPECT_TRUE(args.nextUInt(5, 12, v));
  EXPECT_EQ(11, v);
  EXPECT_TRUE(args.atEnd());
  EXPECT_FALSE(args.nextUInt(5, 12, v));
  EXPECT_EQ(11, v);
}

TEST(ArgParserList, NotAtEndAfterRefusedItem) {
  uint8_t v = 77;
  List args("9,abc");
  EXPECT_TRUE(args.nextUInt(5, 12, v));
  EXPECT_FALSE(args.nextUInt(5, 12, v));
  EXPECT_FALSE(args.atEnd());
  EXPECT_EQ(9, v);
  List trailing("9,");
  EXPECT_TRUE(trailing.nextUInt(5, 12, v));
  EXPECT_FALSE(trailing.nextUInt(5, 12, v));
  EXPECT_FALSE(trailing.atEnd());
}

TEST(ArgParserList, EmptyAndTooLong) {
  uint8_t v = 77;
  EXPECT_TRUE(List("").atEnd());
  EXPECT_TRUE(List("  ").atEnd());
  List longest("0000000000000000000000000000001,2");   // MAX_ITEM_LEN digits
  EXPECT_TRUE(longest.nextUInt(0, 9, v));
  EXPECT_EQ(1, v);
  List too_long("00000000000000000000000000000001,2");
  EXPECT_FALSE(too_long.nextUInt(0, 9, v));
  EXPECT_EQ(1, v);
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
