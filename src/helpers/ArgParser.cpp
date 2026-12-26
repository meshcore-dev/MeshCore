#include "ArgParser.h"

#include <stdlib.h>
#include <string.h>

namespace ArgParser {

static bool isSpace(char c) {
  return c == ' ' || (c >= '\t' && c <= '\r');
}

static bool isDigit(char c) {
  return c >= '0' && c <= '9';
}

static const char* skipSpace(const char* s) {
  while (isSpace(*s)) s++;
  return s;
}

static int hexDigit(char c) {
  if (isDigit(c)) return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Reads at least one decimal digit, and moves 's' past the last one. False if the number is over 'max'.
// By hand, as strtoul() accepts (and negates) a '-', and atoi() has no error reporting at all.
static bool readDigits(const char*& s, uint32_t max, uint32_t& value) {
  if (!isDigit(*s)) return false;
  uint32_t n = 0;
  for (; isDigit(*s); s++) {
    uint32_t digit = *s - '0';
    if (digit > max || n > (max - digit) / 10) return false;
    n = n * 10 + digit;
  }
  value = n;
  return true;
}

bool isBlank(const char* arg) {
  return *skipSpace(arg) == 0;
}

bool isWord(const char* arg, const char* word) {
  arg = skipSpace(arg);
  size_t len = strlen(word);
  return strncmp(arg, word, len) == 0 && isBlank(arg + len);
}

const char* commandArg(const char* command, const char* name) {
  size_t len = strlen(name);
  if (strncmp(command, name, len) != 0) return NULL;
  if (command[len] != 0 && !isSpace(command[len])) return NULL;
  return skipSpace(command + len);
}

bool parseUInt32(const char* arg, uint32_t min, uint32_t max, uint32_t& value) {
  arg = skipSpace(arg);
  if (*arg == '+') arg++;
  uint32_t v;
  if (!readDigits(arg, max, v) || v < min || !isBlank(arg)) return false;
  value = v;
  return true;
}

bool parseInt32(const char* arg, int32_t min, int32_t max, int32_t& value) {
  arg = skipSpace(arg);
  bool negative = *arg == '-';
  if (*arg == '-' || *arg == '+') arg++;
  uint32_t magnitude;
  if (!readDigits(arg, negative ? 0x80000000UL : 0x7FFFFFFFUL, magnitude) || !isBlank(arg)) return false;
  int32_t v = negative ? (int32_t)(-(int64_t)magnitude) : (int32_t)magnitude;
  if (v < min || v > max) return false;
  value = v;
  return true;
}

bool parseUInt(const char* arg, uint32_t min, uint32_t max, uint8_t& value) {
  uint32_t v;
  if (!parseUInt32(arg, min, max < UINT8_MAX ? max : UINT8_MAX, v)) return false;
  value = (uint8_t)v;
  return true;
}

bool parseUInt(const char* arg, uint32_t min, uint32_t max, uint16_t& value) {
  uint32_t v;
  if (!parseUInt32(arg, min, max < UINT16_MAX ? max : UINT16_MAX, v)) return false;
  value = (uint16_t)v;
  return true;
}

bool parseInt(const char* arg, int32_t min, int32_t max, int8_t& value) {
  int32_t v;
  if (!parseInt32(arg, min > INT8_MIN ? min : INT8_MIN, max < INT8_MAX ? max : INT8_MAX, v)) return false;
  value = (int8_t)v;
  return true;
}

bool parseHex32(const char* arg, uint32_t& value) {
  arg = skipSpace(arg);
  if (arg[0] == '0' && (arg[1] == 'x' || arg[1] == 'X')) arg += 2;
  uint32_t v = 0;
  int digits = 0;
  for (int d; (d = hexDigit(*arg)) >= 0; arg++) {
    if (++digits > 8) return false;
    v = (v << 4) | d;
  }
  if (digits == 0 || !isBlank(arg)) return false;
  value = v;
  return true;
}

bool parseDouble(const char* arg, double min, double max, double& value) {
  arg = skipSpace(arg);
  // strtod() also reads "nan" and "inf". A NaN cannot be refused by a range check: no ordered comparison
  // is true for it, and under -ffast-math, which nRF52 builds use, the compiler may assume it never occurs
  // and fold any test on the parsed value away. So the text is checked before it is parsed.
  for (const char* s = arg; *s && !isSpace(*s); s++) {
    if (!isDigit(*s) && strchr("+-.eE", *s) == NULL) return false;
  }
  char* end;
  double v = strtod(arg, &end);
  if (end == arg || !isBlank(end)) return false;
  if (v < min || v > max) return false;
  value = v;
  return true;
}

bool parseFloat(const char* arg, float min, float max, float& value) {
  double v;
  if (!parseDouble(arg, min, max, v)) return false;
  value = (float)v;
  return true;
}

bool parseOnOff(const char* arg, bool& value) {
  bool on = isWord(arg, "on");
  if (!on && !isWord(arg, "off")) return false;
  value = on;
  return true;
}

bool parse01(const char* arg, uint8_t& value) {
  return parseUInt(arg, 0, 1, value);
}

bool parseBool(const char* arg, bool& value) {
  uint8_t v;
  if (!parse01(arg, v)) return parseOnOff(arg, value);
  value = v != 0;
  return true;
}

bool parseDuration(const char* arg, uint32_t max_secs, uint32_t& seconds) {
  arg = skipSpace(arg);
  uint32_t v;
  if (!readDigits(arg, max_secs, v)) return false;
  uint32_t mult = 1;
  switch (*arg) {
    case 's': arg++; break;
    case 'm': arg++; mult = 60; break;
    case 'h': arg++; mult = 3600; break;
    case 'd': arg++; mult = 86400; break;
  }
  if (!isBlank(arg) || v > max_secs / mult) return false;
  seconds = v * mult;
  return true;
}

bool parseHexBytes(const char* arg, uint8_t* dest, size_t max_len, size_t& len) {
  arg = skipSpace(arg);
  size_t n = 0;
  while (*arg && !isSpace(*arg)) {
    int hi = hexDigit(arg[0]);
    int lo = hi < 0 ? -1 : hexDigit(arg[1]);
    if (lo < 0 || n >= max_len) return false;
    dest[n++] = (uint8_t)((hi << 4) | lo);
    arg += 2;
  }
  if (!isBlank(arg)) return false;
  len = n;
  return true;
}

List::List(const char* text, char separator) : _next(skipSpace(text)), _sep(separator) {
  if (*_next == 0) _next = NULL;
}

const char* List::readItem(char* item, size_t size) const {
  if (_next == NULL) return NULL;
  const char* s = _next;
  size_t len = 0;
  while (*s && *s != _sep && !(_sep == ' ' && isSpace(*s))) {
    if (len + 1 >= size) return NULL;
    item[len++] = *s++;
  }
  item[len] = 0;
  return s;
}

void List::advance(const char* end) {
  if (_sep == ' ') {
    end = skipSpace(end);
    _next = *end ? end : NULL;
  } else {
    _next = *end ? end + 1 : NULL;   // after a trailing separator there is one more (empty) item
  }
}

bool List::nextFloat(float min, float max, float& value) {
  char item[MAX_ITEM_LEN + 1];
  const char* next = readItem(item, sizeof(item));
  if (next == NULL || !parseFloat(item, min, max, value)) return false;
  advance(next);
  return true;
}

bool List::nextUInt(uint32_t min, uint32_t max, uint32_t& value) {
  char item[MAX_ITEM_LEN + 1];
  const char* next = readItem(item, sizeof(item));
  if (next == NULL || !parseUInt32(item, min, max, value)) return false;
  advance(next);
  return true;
}

bool List::nextUInt(uint32_t min, uint32_t max, uint8_t& value) {
  uint32_t v;
  if (!nextUInt(min, max < UINT8_MAX ? max : UINT8_MAX, v)) return false;
  value = (uint8_t)v;
  return true;
}

}  // namespace ArgParser
