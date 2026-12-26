#include "../../examples/companion_radio/DataStoreValidation.h"

#include <cstring>
#include <gtest/gtest.h>

namespace mesh {

Identity::Identity() {
  std::memset(pub_key, 0, sizeof(pub_key));
}

} // namespace mesh

namespace {

ChannelDetails makeValidChannel(const char *name, uint8_t secret_fill = 0x42, bool key_256 = false) {
  ChannelDetails ch;
  std::memset(&ch, 0, sizeof(ch));
  std::strncpy(ch.name, name, sizeof(ch.name) - 1);
  std::memset(ch.channel.secret, secret_fill, key_256 ? 32 : 16);
  return ch;
}

ContactInfo makeValidContact(const char *name) {
  ContactInfo c{};
  std::memset(c.id.pub_key, 0x33, PUB_KEY_SIZE);
  std::strncpy(c.name, name, sizeof(c.name) - 1);
  c.type = ADV_TYPE_CHAT;
  c.flags = 0;
  c.out_path_len = OUT_PATH_UNKNOWN;
  c.lastmod = 1765584000;
  c.last_advert_timestamp = 1765583900;
  c.sync_since = 0;
  c.gps_lat = 37774900;
  c.gps_lon = -122419400;
  return c;
}

} // namespace

TEST(DataStoreValidation, AcceptsValidChannelRecords) {
  auto pub = makeValidChannel("Public");
  EXPECT_TRUE(DataStoreValidation::validateChannelRecord(pub));

  auto hashtag = makeValidChannel("#cs");
  EXPECT_TRUE(DataStoreValidation::validateChannelRecord(hashtag));

  auto key256 = makeValidChannel("Family 🏠", 0x5A, true);
  EXPECT_TRUE(DataStoreValidation::validateChannelRecord(key256));

  // Empty channel slot (empty name and all-zero secret)
  ChannelDetails empty;
  std::memset(&empty, 0, sizeof(empty));
  EXPECT_TRUE(DataStoreValidation::validateChannelRecord(empty));

  // Max-length 31-byte name with NUL terminator at index 31
  auto max_name = makeValidChannel("1234567890123456789012345678901");
  EXPECT_EQ('\0', max_name.name[31]);
  EXPECT_TRUE(DataStoreValidation::validateChannelRecord(max_name));
}

TEST(DataStoreValidation, IgnoresStaleBytesAfterNameNul) {
  auto ch = makeValidChannel("#cs");
  std::memset(ch.name + 4, 0xFF, sizeof(ch.name) - 4);
  EXPECT_TRUE(DataStoreValidation::validateChannelRecord(ch));

  auto c = makeValidContact("Alice");
  std::memset(c.name + 6, 0xFE, sizeof(c.name) - 6);
  EXPECT_TRUE(DataStoreValidation::validateContactRecord(c, 0));
}

TEST(DataStoreValidation, TrimsTrailingTruncatedUtf8WithoutDroppingRecord) {
  // 4-byte emoji truncated after 3 bytes (pre-79dc1de6 advert or byte-wise strncpy)
  auto c = makeValidContact("Example RPT 🔋");
  const size_t prefix_len = std::strlen(c.name);
  ASSERT_EQ(16u, prefix_len);
  c.name[prefix_len] = static_cast<char>(0xF0);
  c.name[prefix_len + 1] = static_cast<char>(0x9F);
  c.name[prefix_len + 2] = static_cast<char>(0x87);
  c.name[prefix_len + 3] = '\0';
  EXPECT_TRUE(DataStoreValidation::validateContactRecord(c, 0));
  EXPECT_STREQ("Example RPT 🔋", c.name);

  // 2-byte sequence truncated after 1 byte in a channel name
  auto ch = makeValidChannel("Cafe");
  ch.name[4] = static_cast<char>(0xC3);
  ch.name[5] = '\0';
  EXPECT_TRUE(DataStoreValidation::validateChannelRecord(ch));
  EXPECT_STREQ("Cafe", ch.name);

  // 3-byte sequence truncated after 2 bytes
  auto ch3 = makeValidChannel("Node");
  ch3.name[4] = static_cast<char>(0xE2);
  ch3.name[5] = static_cast<char>(0x80);
  ch3.name[6] = '\0';
  EXPECT_TRUE(DataStoreValidation::validateChannelRecord(ch3));
  EXPECT_STREQ("Node", ch3.name);

  // Rejected record is not mutated even when its name has a trimmable tail
  auto bad_ch = makeValidChannel("Cafe");
  bad_ch.name[4] = static_cast<char>(0xC3);
  bad_ch.name[5] = '\0';
  std::memset(bad_ch.channel.secret, 0, sizeof(bad_ch.channel.secret));
  EXPECT_FALSE(DataStoreValidation::validateChannelRecord(bad_ch));
  EXPECT_EQ(static_cast<char>(0xC3), bad_ch.name[4]);
}

TEST(DataStoreValidation, RejectsMalformedAndEmptyPrefixUtf8Names) {
  // Trailing truncated sequence with no valid prefix before it
  auto no_prefix = makeValidChannel("");
  no_prefix.name[0] = static_cast<char>(0xF0);
  no_prefix.name[1] = static_cast<char>(0x9F);
  no_prefix.name[2] = '\0';
  EXPECT_FALSE(DataStoreValidation::validateChannelRecord(no_prefix));

  // Invalid mid-string sequence (ASCII byte following incomplete multi-byte start)
  auto mid_bad = makeValidChannel("A");
  mid_bad.name[1] = static_cast<char>(0xF0);
  mid_bad.name[2] = static_cast<char>(0x9F);
  mid_bad.name[3] = 'B';
  mid_bad.name[4] = '\0';
  EXPECT_FALSE(DataStoreValidation::validateChannelRecord(mid_bad));

  // Overlong 3-byte and surrogate/out-of-range truncated prefixes
  auto overlong3 = makeValidContact("A");
  overlong3.name[1] = static_cast<char>(0xE0);
  overlong3.name[2] = static_cast<char>(0x80);
  overlong3.name[3] = '\0';
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(overlong3, 0));

  auto surrogate = makeValidContact("A");
  surrogate.name[1] = static_cast<char>(0xED);
  surrogate.name[2] = static_cast<char>(0xA0);
  surrogate.name[3] = '\0';
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(surrogate, 0));

  auto out_of_range = makeValidContact("A");
  out_of_range.name[1] = static_cast<char>(0xF4);
  out_of_range.name[2] = static_cast<char>(0x90);
  out_of_range.name[3] = '\0';
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(out_of_range, 0));
}

TEST(DataStoreValidation, RejectsErasedAndCorruptedChannelRecords) {
  // Entire record erased to 0xFF (issue #4082 records 0-6)
  ChannelDetails erased;
  std::memset(&erased, 0xFF, sizeof(erased));
  EXPECT_FALSE(DataStoreValidation::validateChannelRecord(erased));

  // Erased name with intact 16-byte secret (issue #4082 record 7)
  auto erased_name = makeValidChannel("#cs");
  std::memset(erased_name.name, 0xFF, sizeof(erased_name.name));
  EXPECT_FALSE(DataStoreValidation::validateChannelRecord(erased_name));

  // Unterminated 32-byte ASCII name (no NUL anywhere)
  auto unterminated = makeValidChannel("ignored");
  std::memset(unterminated.name, 'A', sizeof(unterminated.name));
  EXPECT_FALSE(DataStoreValidation::validateChannelRecord(unterminated));

  // Non-UTF-8 byte before NUL
  auto bad_utf8 = makeValidChannel("ok");
  bad_utf8.name[1] = static_cast<char>(0xFF);
  EXPECT_FALSE(DataStoreValidation::validateChannelRecord(bad_utf8));

  // Named channel with all-zero secret (null-key sink / all-zero AES-128 key)
  auto zero_secret = makeValidChannel("NullKey");
  std::memset(zero_secret.channel.secret, 0, sizeof(zero_secret.channel.secret));
  EXPECT_FALSE(DataStoreValidation::validateChannelRecord(zero_secret));

  // Named channel with all-zero first 16 bytes (CIPHER_KEY_SIZE)
  auto zero_aes_key = makeValidChannel("NullAesKey");
  std::memset(zero_aes_key.channel.secret, 0, CIPHER_KEY_SIZE);
  std::memset(zero_aes_key.channel.secret + CIPHER_KEY_SIZE, 0x55, 16);
  EXPECT_FALSE(DataStoreValidation::validateChannelRecord(zero_aes_key));

  // Empty name with non-zero secret
  ChannelDetails unnamed_with_secret;
  std::memset(&unnamed_with_secret, 0, sizeof(unnamed_with_secret));
  unnamed_with_secret.channel.secret[0] = 0x11;
  EXPECT_FALSE(DataStoreValidation::validateChannelRecord(unnamed_with_secret));

  // Intact name with all-0xFF secret
  auto erased_secret = makeValidChannel("Private");
  std::memset(erased_secret.channel.secret, 0xFF, sizeof(erased_secret.channel.secret));
  EXPECT_FALSE(DataStoreValidation::validateChannelRecord(erased_secret));

  // 64-/128-/256-byte flash page boundary erasures wiping trailing 4, 8, or 12 bytes of secret
  auto tail4_ff = makeValidChannel("Private");
  std::memset(tail4_ff.channel.secret + 28, 0xFF, 4);
  EXPECT_FALSE(DataStoreValidation::validateChannelRecord(tail4_ff));

  auto tail12_ff = makeValidChannel("Private");
  std::memset(tail12_ff.channel.secret + 20, 0xFF, 12);
  EXPECT_FALSE(DataStoreValidation::validateChannelRecord(tail12_ff));

  auto tail8_ff = makeValidChannel("Private");
  std::memset(tail8_ff.channel.secret + 24, 0xFF, 8);
  EXPECT_FALSE(DataStoreValidation::validateChannelRecord(tail8_ff));
}

TEST(DataStoreValidation, AcceptsValidContactRecords) {
  auto alice = makeValidContact("Alice");
  alice.flags = 0x3F; // defined bits plus a future upper flag bit (only 0xFF is rejected)
  EXPECT_TRUE(DataStoreValidation::validateContactRecord(alice, 0));

  auto emoji = makeValidContact("Example RPT 🔋🇵🇱");
  emoji.gps_lat = -90000000;
  emoji.gps_lon = 180000000;
  EXPECT_TRUE(DataStoreValidation::validateContactRecord(emoji, 0));
  EXPECT_EQ(-90000000, emoji.gps_lat);
  EXPECT_EQ(180000000, emoji.gps_lon);

  // Out-of-range GPS coordinates reset both lat and lon to the (0, 0) no-GPS sentinel
  auto bad_gps = makeValidContact("NoGps");
  bad_gps.gps_lat = 90000001;
  bad_gps.gps_lon = -180000001;
  EXPECT_TRUE(DataStoreValidation::validateContactRecord(bad_gps, 0));
  EXPECT_EQ(0, bad_gps.gps_lat);
  EXPECT_EQ(0, bad_gps.gps_lon);

  auto bad_lat_only = makeValidContact("BadLat");
  bad_lat_only.gps_lat = -90000001;
  bad_lat_only.gps_lon = -122419400;
  EXPECT_TRUE(DataStoreValidation::validateContactRecord(bad_lat_only, 0));
  EXPECT_EQ(0, bad_lat_only.gps_lat);
  EXPECT_EQ(0, bad_lat_only.gps_lon);

  auto bad_lon_only = makeValidContact("BadLon");
  bad_lon_only.gps_lat = 37774900;
  bad_lon_only.gps_lon = 180000001;
  EXPECT_TRUE(DataStoreValidation::validateContactRecord(bad_lon_only, 0));
  EXPECT_EQ(0, bad_lon_only.gps_lat);
  EXPECT_EQ(0, bad_lon_only.gps_lon);

  // Unnamed contact (valid advert without ADV_NAME_MASK)
  auto unnamed = makeValidContact("");
  unnamed.type = ADV_TYPE_SENSOR;
  unnamed.out_path_len = 2; // 2 hops, 1-byte hashes
  unnamed.lastmod = 0;
  unnamed.last_advert_timestamp = 0;
  EXPECT_TRUE(DataStoreValidation::validateContactRecord(unnamed, 0));

  // Multi-byte path hash encoding (2-byte hashes, 3 hops)
  auto multi_hash = makeValidContact("Relay");
  multi_hash.type = ADV_TYPE_REPEATER;
  multi_hash.out_path_len = (1 << 6) | 3;
  EXPECT_TRUE(DataStoreValidation::validateContactRecord(multi_hash, 0));
}

TEST(DataStoreValidation, RejectsErasedAndCorruptedContactRecords) {
  // Entire record erased to 0xFF
  ContactInfo erased{};
  std::memset(erased.id.pub_key, 0xFF, PUB_KEY_SIZE);
  std::memset(erased.name, 0xFF, sizeof(erased.name));
  erased.type = 0xFF;
  erased.flags = 0xFF;
  erased.out_path_len = 0xFF;
  erased.sync_since = 0xFFFFFFFFu;
  erased.last_advert_timestamp = 0xFFFFFFFFu;
  erased.lastmod = 0xFFFFFFFFu;
  std::memset(erased.out_path, 0xFF, sizeof(erased.out_path));
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(erased, 0xFF));

  // All-zero and all-0xFF public key, plus 4-, 8-, and 16-byte leading erasures
  auto zero_key = makeValidContact("Alice");
  std::memset(zero_key.id.pub_key, 0, PUB_KEY_SIZE);
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(zero_key, 0));

  auto lead4_ff = makeValidContact("Alice");
  std::memset(lead4_ff.id.pub_key, 0xFF, 4);
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(lead4_ff, 0));

  auto lead8_ff = makeValidContact("Alice");
  std::memset(lead8_ff.id.pub_key, 0xFF, 8);
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(lead8_ff, 0));

  auto lead16_ff = makeValidContact("Alice");
  std::memset(lead16_ff.id.pub_key, 0xFF, 16);
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(lead16_ff, 0));

  // Tail-erased contact starting at offset 65 (flags=0xFF, unused=0xFF, out_path_len=OUT_PATH_UNKNOWN)
  auto flags_erased = makeValidContact("Alice");
  flags_erased.flags = 0xFF;
  flags_erased.out_path_len = OUT_PATH_UNKNOWN;
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(flags_erased, 0));

  // Non-zero unused byte at offset 66
  auto bad_unused = makeValidContact("Alice");
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(bad_unused, 0xFF));
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(bad_unused, 0x01));

  // Invalid contact types (ADV_TYPE_NONE, > 4-bit range, 0xFF)
  auto none_type = makeValidContact("Alice");
  none_type.type = ADV_TYPE_NONE;
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(none_type, 0));

  auto high_type = makeValidContact("Alice");
  high_type.type = 0x10;
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(high_type, 0));

  // Invalid out_path_len (reserved 4-byte hash size, or byte length > MAX_PATH_SIZE)
  auto reserved_path = makeValidContact("Alice");
  reserved_path.out_path_len = 0xC0;
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(reserved_path, 0));

  auto overflow_path = makeValidContact("Alice");
  overflow_path.out_path_len = (1 << 6) | 33; // 33 * 2 = 66 > MAX_PATH_SIZE (64)
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(overflow_path, 0));

  // Erased or far-future partial-erased timestamps (RTC wrap / lockout / replay-protection DoS)
  auto erased_lastmod = makeValidContact("Alice");
  erased_lastmod.lastmod = 0xFFFFFFFFu;
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(erased_lastmod, 0));

  auto partial_lastmod = makeValidContact("Alice");
  partial_lastmod.lastmod = 0xFF123456u;
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(partial_lastmod, 0));

  auto erased_advert_ts = makeValidContact("Alice");
  erased_advert_ts.last_advert_timestamp = 0xFFFFFFFFu;
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(erased_advert_ts, 0));

  auto erased_sync_since = makeValidContact("Alice");
  erased_sync_since.sync_since = 0xFFFFFFFFu;
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(erased_sync_since, 0));

  // Rejected contact with out-of-range GPS is not mutated
  auto rejected_gps = makeValidContact("Alice");
  rejected_gps.flags = 0xFF;
  rejected_gps.gps_lat = 90000001;
  rejected_gps.gps_lon = -180000001;
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(rejected_gps, 0));
  EXPECT_EQ(90000001, rejected_gps.gps_lat);
  EXPECT_EQ(-180000001, rejected_gps.gps_lon);

  // Unterminated name or invalid UTF-8 name
  auto unterminated = makeValidContact("Alice");
  std::memset(unterminated.name, 'B', sizeof(unterminated.name));
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(unterminated, 0));

  auto bad_utf8 = makeValidContact("Alice");
  bad_utf8.name[2] = static_cast<char>(0xC0);
  bad_utf8.name[3] = static_cast<char>(0xAF);
  EXPECT_FALSE(DataStoreValidation::validateContactRecord(bad_utf8, 0));
}

TEST(DataStoreValidation, InternalHelpersHandleNullAndShortBuffers) {
  const uint8_t ff[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
  EXPECT_FALSE(DataStoreValidation::detail::isAllFF(nullptr, 8));
  EXPECT_FALSE(DataStoreValidation::detail::isAllFF(ff, 0));
  EXPECT_TRUE(DataStoreValidation::detail::isAllFF(ff, 8));

  EXPECT_FALSE(DataStoreValidation::detail::hasErasedKeyBytes(nullptr, 32));
  EXPECT_FALSE(DataStoreValidation::detail::hasErasedKeyBytes(ff, 7));
  EXPECT_TRUE(DataStoreValidation::detail::hasErasedKeyBytes(ff, 8));
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
