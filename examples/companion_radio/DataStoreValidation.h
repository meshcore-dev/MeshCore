#pragma once

#include <Utils.h>
#include <helpers/AdvertDataHelpers.h>
#include <helpers/ChannelDetails.h>
#include <helpers/ContactInfo.h>
#include <helpers/UTF8Helpers.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace DataStoreValidation {

namespace detail {

inline bool isAllFF(const uint8_t *buf, size_t len) {
  if (!buf || len == 0) return false;
  for (size_t i = 0; i < len; i++) {
    if (buf[i] != 0xFF) return false;
  }
  return true;
}

// Detect full or flash-page-aligned partial erasures (4-byte leading/trailing
// LittleFS/SPIFFS boundary clips or 8-byte aligned runs of 0xFF).
inline bool hasErasedKeyBytes(const uint8_t *buf, size_t len) {
  if (!buf || len < 8) return false;
  if (isAllFF(buf, 4) || isAllFF(buf + len - 4, 4)) return true;
  for (size_t offset = 0; offset + 8 <= len; offset += 8) {
    if (isAllFF(buf + offset, 8)) return true;
  }
  return false;
}

inline bool isTruncatedUtf8Tail(const char *tail, size_t remaining) {
  if (!tail || remaining == 0 || remaining > 3) return false;
  const uint8_t first = static_cast<uint8_t>(tail[0]);
  size_t seq_len = 0;
  if (first >= 0xC2 && first <= 0xDF) {
    seq_len = 2;
  } else if (first >= 0xE0 && first <= 0xEF) {
    seq_len = 3;
  } else if (first >= 0xF0 && first <= 0xF4) {
    seq_len = 4;
  } else {
    return false;
  }
  if (remaining >= seq_len) return false;
  for (size_t i = 1; i < remaining; i++) {
    if (!mesh::isUtf8Continuation(static_cast<uint8_t>(tail[i]))) return false;
  }
  if (remaining >= 2) {
    const uint8_t second = static_cast<uint8_t>(tail[1]);
    if (seq_len == 3 && ((first == 0xE0 && second < 0xA0) || (first == 0xED && second > 0x9F))) {
      return false;
    }
    if (seq_len == 4 && ((first == 0xF0 && second < 0x90) || (first == 0xF4 && second > 0x8F))) {
      return false;
    }
  }
  return true;
}

// Validates that name has a NUL terminator within max_len bytes and valid UTF-8
// before the first NUL. Permits a single trailing incomplete UTF-8 sequence
// (from byte-wise truncation on older firmware or apps) when preceded by a
// non-empty valid prefix, returning the clean prefix length in out_len.
inline bool measureValidStoredName(const char *name, size_t max_len, size_t &out_len) {
  if (!name) return false;
  const void *nul = memchr(name, 0, max_len);
  if (!nul) return false;
  size_t len = static_cast<const char *>(nul) - name;
  size_t valid = mesh::validUtf8PrefixLength(name, len);
  if (valid == len) {
    out_len = len;
    return true;
  }
  if (valid > 0 && isTruncatedUtf8Tail(name + valid, len - valid)) {
    out_len = valid;
    return true;
  }
  return false;
}

inline bool isPlausibleTimestamp(uint32_t ts) {
  // Reject 0xFFFFFFFF (erased flash) and far-future partial little-endian erasures
  // with high byte 0xFF (>= year 2105) that would lock out CMD_SET_DEVICE_TIME.
  return (ts & 0xFF000000u) != 0xFF000000u;
}

} // namespace detail

inline bool validateChannelRecord(ChannelDetails &ch) {
  size_t name_len = 0;
  if (!detail::measureValidStoredName(ch.name, sizeof(ch.name), name_len)) return false;
  if (detail::hasErasedKeyBytes(ch.channel.secret, sizeof(ch.channel.secret))) return false;
  if (name_len == 0) {
    if (!mesh::Utils::isZeroes(ch.channel.secret, sizeof(ch.channel.secret))) return false;
  } else {
    if (mesh::Utils::isZeroes(ch.channel.secret, CIPHER_KEY_SIZE)) return false;
  }
  ch.name[name_len] = '\0';
  return true;
}

inline bool validateContactRecord(ContactInfo &c, uint8_t unused = 0) {
  if (unused != 0) return false;
  if (c.isEmptySlot() || detail::hasErasedKeyBytes(c.id.pub_key, PUB_KEY_SIZE)) return false;
  if (c.type == ADV_TYPE_NONE || c.type > 0x0F) return false;
  if (c.flags == 0xFF) return false;
  if (c.out_path_len != OUT_PATH_UNKNOWN && !mesh::Packet::isValidPathLen(c.out_path_len)) return false;
  if (!detail::isPlausibleTimestamp(c.sync_since) || !detail::isPlausibleTimestamp(c.last_advert_timestamp) ||
      !detail::isPlausibleTimestamp(c.lastmod)) {
    return false;
  }
  size_t name_len = 0;
  if (!detail::measureValidStoredName(c.name, sizeof(c.name), name_len)) return false;
  c.name[name_len] = '\0';
  if (c.gps_lat < -90000000 || c.gps_lat > 90000000 || c.gps_lon < -180000000 || c.gps_lon > 180000000) {
    c.gps_lat = 0;
    c.gps_lon = 0;
  }
  return true;
}

} // namespace DataStoreValidation
