#include <gtest/gtest.h>

#include <helpers/UTF8Helpers.h>

#include <string>

TEST(UTF8Helpers, KeepsCompleteNameWithinLimit) {
  const char* name = "Example RPT 🔋🇵🇱";

  EXPECT_EQ(24u, mesh::validUtf8PrefixLength(name, 24));
}

TEST(UTF8Helpers, StopsBeforeCodePointCrossingLimit) {
  const char* name = "Example RPT 🔋🇵🇱";

  EXPECT_EQ(20u, mesh::validUtf8PrefixLength(name, 23));
}

TEST(UTF8Helpers, RejectsMalformedAndTruncatedSequences) {
  const char overlong[] = {'A', static_cast<char>(0xC0), static_cast<char>(0xAF), 0};
  const char surrogate[] = {'A', static_cast<char>(0xED), static_cast<char>(0xA0), static_cast<char>(0x80), 0};
  const char out_of_range[] = {'A', static_cast<char>(0xF4), static_cast<char>(0x90), static_cast<char>(0x80), static_cast<char>(0x80), 0};
  const char truncated[] = {'A', static_cast<char>(0xF0), static_cast<char>(0x9F), 0};

  EXPECT_EQ(1u, mesh::validUtf8PrefixLength(overlong, sizeof(overlong)));
  EXPECT_EQ(1u, mesh::validUtf8PrefixLength(surrogate, sizeof(surrogate)));
  EXPECT_EQ(1u, mesh::validUtf8PrefixLength(out_of_range, sizeof(out_of_range)));
  EXPECT_EQ(1u, mesh::validUtf8PrefixLength(truncated, sizeof(truncated)));
}

TEST(UTF8Helpers, RejectsUnexpectedContinuationByte) {
  const char invalid[] = {'A', static_cast<char>(0x80), 'B', 0};

  EXPECT_EQ(1u, mesh::validUtf8PrefixLength(invalid, sizeof(invalid)));
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

static std::string toAscii(const char* src, size_t dest_size = 64) {
  char dest[64];
  mesh::utf8ToAscii(dest, src, dest_size);
  return dest;
}

TEST(UTF8Helpers, AsciiDropsAccentsFromLatinLetters) {
  EXPECT_EQ("Ca va? ete, noel, Ecole", toAscii("Ça va? été, noël, École"));
  EXPECT_EQ("coeur, AEther, strasse", toAscii("cœur, Æther, straße"));
}

TEST(UTF8Helpers, AsciiMapsTypographicSigns) {
  EXPECT_EQ("l'heure \"ok\" - fin...", toAscii("l\xE2\x80\x99heure \xC2\xAB" "ok\xC2\xBB \xE2\x80\x94 fin\xE2\x80\xA6"));
}

TEST(UTF8Helpers, AsciiShowsOtherCharactersAsQuestionMarks) {
  EXPECT_EQ("RPT ?", toAscii("RPT 🔋"));
  EXPECT_EQ("?", toAscii("❤️"));  // variation selector dropped
  const char invalid[] = {'A', static_cast<char>(0x80), 'B', static_cast<char>(0xC3), 0};
  EXPECT_EQ("A?B?", toAscii(invalid));
}

TEST(UTF8Helpers, AsciiStopsAtBufferSize) {
  EXPECT_EQ("Ca v", toAscii("Ça va", 5));
  EXPECT_EQ("ab..", toAscii("ab\xE2\x80\xA6", 5));
}
