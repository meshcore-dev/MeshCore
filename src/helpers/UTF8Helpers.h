#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mesh {

inline bool isUtf8Continuation(uint8_t byte) {
  return (byte & 0xC0) == 0x80;
}

// Returns how many bytes of `text` (length `len`) to keep so the result fits in `max_bytes` without
// splitting UTF-8 code point. Text that already fits is returned unchanged, so malformed input isn't
// altered
inline size_t utf8TruncatedLength(const char* text, size_t len, size_t max_bytes) {
  if (text == nullptr) return 0;
  if (len <= max_bytes) return len;
  size_t n = max_bytes;

  // text[n] is the first excluded byte; if it's a continuation byte, the cut is
  // mid-character, so back up to the character's lead byte (max 3 steps).

  for(int k = 0; k < 3 && n > 0 && isUtf8Continuation((uint8_t)text[n]); k++){
    n--;
  };
  return n;
}

inline size_t validUtf8PrefixLength(const char* text, size_t max_bytes) {
  if (text == nullptr) return 0;

  size_t offset = 0;
  while (text[offset] != '\0') {
    const uint8_t first = static_cast<uint8_t>(text[offset]);
    size_t sequence_length = 0;

    if (first <= 0x7F) {
      sequence_length = 1;
    } else if (first >= 0xC2 && first <= 0xDF) {
      sequence_length = 2;
    } else if (first >= 0xE0 && first <= 0xEF) {
      sequence_length = 3;
    } else if (first >= 0xF0 && first <= 0xF4) {
      sequence_length = 4;
    } else {
      break;
    }

    if (offset + sequence_length > max_bytes) break;

    bool complete = true;
    for (size_t i = 1; i < sequence_length; i++) {
      if (text[offset + i] == '\0' || !isUtf8Continuation(static_cast<uint8_t>(text[offset + i]))) {
        complete = false;
        break;
      }
    }
    if (!complete) break;

    if (sequence_length == 3) {
      const uint8_t second = static_cast<uint8_t>(text[offset + 1]);
      if ((first == 0xE0 && second < 0xA0) || (first == 0xED && second > 0x9F)) break;
    } else if (sequence_length == 4) {
      const uint8_t second = static_cast<uint8_t>(text[offset + 1]);
      if ((first == 0xF0 && second < 0x90) || (first == 0xF4 && second > 0x8F)) break;
    }

    offset += sequence_length;
  }
  return offset;
}

inline bool isValidUtf8TextAndPadding(const uint8_t* data, size_t len) {
  size_t offset = 0;
  bool seen_null = false;
  size_t null_pos = 0;
  while (offset < len) {
    const uint8_t first = static_cast<uint8_t>(data[offset]);
    if (seen_null) {
      if (first == 0) {   // OK, is zero padding
        offset++;
      } else if (offset == null_pos + 1 && first >= 4 && first != 0xFF) {   // OK, extended attempt byte (see composeMsgPacket)
        offset++;
      } else {
        return false;   // Error, non-zero padding encountered
      }
    } else {
      if (first == 0) {
        seen_null = true;
        null_pos = offset;
        offset++;
      } else {
        size_t sequence_length = 0;

        if (first < 0x20 && first != '\t' && first != '\n' && first != '\r') {
          return false; // control character
        } else if (first <= 0x7F) {
          sequence_length = 1;
        } else if (first >= 0xC2 && first <= 0xDF) {
          sequence_length = 2;
        } else if (first >= 0xE0 && first <= 0xEF) {
          sequence_length = 3;
        } else if (first >= 0xF0 && first <= 0xF4) {
          sequence_length = 4;
        } else {
          return false; // unsupported UTF-8 encoding 
        }
        if (offset + sequence_length > len) return false;   // invalid UTF-8 encoding
        for (size_t i = 1; i < sequence_length; i++) {
          if (!isUtf8Continuation(data[offset + i])) return false;   // invalid UTF-8 encoding
        }
        offset += sequence_length;
      }
    }
  }
  return true;  // is OK
}

}  // namespace mesh
