#include <gtest/gtest.h>
#include <cstdio>
#include <cstring>
#include <string>

#include "helpers/AdvertDataHelpers.h"
#include "helpers/ConfigSerializer.h"

class MockInputStream : public Stream {
  const char* _text;
  int pos, len;
public:
  explicit MockInputStream(const char* text) : _text(text) { pos = 0; len = (int)strlen(text); }
  int available() override { return len - pos; }
  int read() override { if (pos < len) { return (unsigned char)_text[pos++]; } return -1; }
  int peek() override { if (pos < len) { return (unsigned char)_text[pos]; } return -1; }
};

class MockPrintStream : public Stream {
  int len = 0;
  uint8_t _buf[1024];

  size_t printSigned(long long value) {
    char text[24];
    snprintf(text, sizeof(text), "%lld", value);
    return Print::print(text);
  }

  size_t printUnsigned(unsigned long long value) {
    char text[24];
    snprintf(text, sizeof(text), "%llu", value);
    return Print::print(text);
  }

public:
  size_t write(uint8_t b) override {
    if (len < (int)sizeof(_buf)) {
      _buf[len++] = b;
      return 1;
    }
    return 0;
  }

  size_t print(unsigned char v, int r) override { return printUnsigned(v); }
  size_t print(int v, int r) override { return printSigned(v); }
  size_t print(unsigned int v, int r) override { return printUnsigned(v); }
  size_t print(long v, int r) override { return printSigned(v); }
  size_t print(unsigned long v, int r) override { return printUnsigned(v); }
  size_t print(long long v, int r) override { return printSigned(v); }
  size_t print(unsigned long long v, int r) override { return printUnsigned(v); }
  size_t print(double v, int p = 2) override {
    char text[32];
    snprintf(text, sizeof(text), "%.*f", p, v);
    return Print::print(text);
  }

  int getLength() const { return len; }
  const uint8_t* getBytes() const { return _buf; }
  std::string str() const { return std::string((const char*)_buf, (size_t)len); }
};

class NamePrefs : public ConfigSerializer {
protected:
  void structure() override {
    def("name", name, sizeof(name));
  }
public:
  char name[32];
};

static void roundTripName(const char* original) {
  NamePrefs saved;
  strncpy(saved.name, original, sizeof(saved.name) - 1);
  saved.name[sizeof(saved.name) - 1] = 0;

  MockPrintStream out;
  ASSERT_TRUE(saved.saveSerial(out)) << original;
  std::string json = out.str();

  MockInputStream in(json.c_str());
  NamePrefs loaded;
  loaded.name[0] = 0;
  ASSERT_TRUE(loaded.loadSerial(in)) << "load failed for " << original << " json=" << json;
  EXPECT_STREQ(original, loaded.name) << "json=" << json;
}

// ── isValidName: names that must stay allowed ───────────────────────────────

TEST(ValidNodeName, AllowsGooglarzExamples) {
  EXPECT_TRUE(AdvertDataParser::isValidName("Dave's Repeater"));
  EXPECT_TRUE(AdvertDataParser::isValidName("Röhn/Nord"));
  EXPECT_TRUE(AdvertDataParser::isValidName("Tom & Jerry"));
  EXPECT_TRUE(AdvertDataParser::isValidName("Dave’s Repeater"));  // U+2019
  EXPECT_TRUE(AdvertDataParser::isValidName("☀"));
  EXPECT_TRUE(AdvertDataParser::isValidName("⚡"));
  EXPECT_TRUE(AdvertDataParser::isValidName("⭐"));
  EXPECT_TRUE(AdvertDataParser::isValidName("✅"));
}

TEST(ValidNodeName, AllowsTrademarkAndPlainNames) {
  EXPECT_TRUE(AdvertDataParser::isValidName("Soon™"));
  EXPECT_TRUE(AdvertDataParser::isValidName("TestNode"));
  EXPECT_TRUE(AdvertDataParser::isValidName(""));
  EXPECT_TRUE(AdvertDataParser::isValidName("a"));
}

TEST(ValidNodeName, AllowsExtraPunctuation) {
  EXPECT_TRUE(AdvertDataParser::isValidName("pipe|name"));
  EXPECT_TRUE(AdvertDataParser::isValidName("a<b>c"));
  EXPECT_TRUE(AdvertDataParser::isValidName("say \"hi\""));
  EXPECT_TRUE(AdvertDataParser::isValidName("{braces}"));
  EXPECT_TRUE(AdvertDataParser::isValidName("path/name"));
}

TEST(ValidNodeName, RejectsStockPunctuation) {
  EXPECT_FALSE(AdvertDataParser::isValidName("A[B]"));
  EXPECT_FALSE(AdvertDataParser::isValidName("back\\slash"));
  EXPECT_FALSE(AdvertDataParser::isValidName("foo:bar"));
  EXPECT_FALSE(AdvertDataParser::isValidName("foo,bar"));
  EXPECT_FALSE(AdvertDataParser::isValidName("what?"));
  EXPECT_FALSE(AdvertDataParser::isValidName("star*"));
  EXPECT_FALSE(AdvertDataParser::isValidName("["));
  EXPECT_FALSE(AdvertDataParser::isValidName("]"));
  EXPECT_FALSE(AdvertDataParser::isValidName("\\"));
  EXPECT_FALSE(AdvertDataParser::isValidName(":"));
  EXPECT_FALSE(AdvertDataParser::isValidName(","));
  EXPECT_FALSE(AdvertDataParser::isValidName("?"));
  EXPECT_FALSE(AdvertDataParser::isValidName("*"));
}

TEST(ValidNodeName, RejectsNullOverlengthInvalidUtf8AndControls) {
  EXPECT_FALSE(AdvertDataParser::isValidName(nullptr));
  EXPECT_FALSE(AdvertDataParser::isValidName("01234567890123456789012345678901"));  // 32 bytes
  EXPECT_TRUE(AdvertDataParser::isValidName("0123456789012345678901234567890"));   // 31 bytes

  const char truncated[] = {'A', static_cast<char>(0xE2), static_cast<char>(0x84), 0};  // cut ™
  EXPECT_FALSE(AdvertDataParser::isValidName(truncated));

  const char overlong[] = {static_cast<char>(0xC0), static_cast<char>(0xAF), 0};
  EXPECT_FALSE(AdvertDataParser::isValidName(overlong));

  EXPECT_FALSE(AdvertDataParser::isValidName("foo\nbar"));
  EXPECT_FALSE(AdvertDataParser::isValidName("foo\rbar"));
  EXPECT_FALSE(AdvertDataParser::isValidName("foo\tbar"));
  char del_name[] = {'A', 0x7F, 'B', 0};
  EXPECT_FALSE(AdvertDataParser::isValidName(del_name));
}

// ── ConfigSerializer: these names save and load unchanged ───────────────────

TEST(ValidNodeName, PrefsRoundTripGooglarzExamples) {
  roundTripName("Dave's Repeater");
  roundTripName("Röhn/Nord");
  roundTripName("Tom & Jerry");
  roundTripName("Dave’s Repeater");
  roundTripName("☀");
  roundTripName("⚡");
  roundTripName("⭐");
  roundTripName("✅");
  roundTripName("Soon™");
  roundTripName("TestNode");
}

TEST(ValidNodeName, PrefsRoundTripAllowedPunctuation) {
  roundTripName("Dave's Repeater");
  roundTripName("Tom & Jerry");
  roundTripName("Röhn/Nord");
  roundTripName("pipe|name");
  roundTripName("a<b>c");
  roundTripName("say \"hi\"");
  roundTripName("Soon™");
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
