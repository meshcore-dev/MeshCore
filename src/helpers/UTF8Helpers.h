#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mesh {

inline bool isUtf8Continuation(uint8_t byte) {
  return (byte & 0xC0) == 0x80;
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

// For fonts that only cover printable ASCII (the e-ink GFX fonts): Latin letters
// lose their accents, common typographic signs become ASCII, anything else is '?'.
inline void utf8ToAscii(char* dest, const char* src, size_t dest_size) {
  static const char latin1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";  // U+00C0..U+00FF
  size_t j = 0;
  size_t i = 0;
  while (src[i] != '\0' && j + 1 < dest_size) {
    const uint8_t c = static_cast<uint8_t>(src[i]);
    uint32_t cp;
    size_t n;
    if (c < 0x80) { cp = c; n = 1; }
    else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 4; }
    else { cp = '?'; n = 1; }  // stray continuation or invalid byte
    for (size_t k = 1; k < n; k++) {
      const uint8_t next = static_cast<uint8_t>(src[i + k]);
      if (!isUtf8Continuation(next)) { cp = '?'; n = k; break; }  // truncated sequence
      cp = (cp << 6) | (next & 0x3F);
    }
    i += n;

    char one[2] = { '?', '\0' };
    const char* out = one;
    if (cp < 0x20 || cp == 0x7F || cp == 0x200D || cp == 0xFE0F) {
      continue;  // control chars, emoji joiner and variation selector
    } else if (cp < 0x7F) {
      one[0] = static_cast<char>(cp);
    } else if (cp >= 0xC0 && cp <= 0xFF) {
      if (cp == 0xC6) out = "AE";
      else if (cp == 0xE6) out = "ae";
      else if (cp == 0xDF) out = "ss";
      else one[0] = latin1[cp - 0xC0];
    } else {
      switch (cp) {
        case 0xA0: case 0x202F: out = " "; break;                          // no-break spaces
        case 0xAB: case 0xBB: case 0x201C: case 0x201D: out = "\""; break;  // guillemets, curly quotes
        case 0x2018: case 0x2019: out = "'"; break;
        case 0x2013: case 0x2014: out = "-"; break;
        case 0x2026: out = "..."; break;
        case 0x152: out = "OE"; break;
        case 0x153: out = "oe"; break;
        default: break;  // '?'
      }
    }
    while (*out != '\0' && j + 1 < dest_size) dest[j++] = *out++;
  }
  if (dest_size > 0) dest[j] = '\0';
}

}  // namespace mesh
