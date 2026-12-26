#pragma once

#include <stddef.h>
#include <stdint.h>

/**
 * Argument parsing for CLI commands.
 *
 * Rules shared by all parse functions:
 *  - the return value says if the argument was valid. When it is false, the output is left untouched.
 *  - the WHOLE argument must be valid: empty, blank, out of range or with trailing junk ("1abc") is refused.
 *  - white space before and after the argument is ignored.
 *  - the input is never modified, and nothing is allocated.
 *
 * NOT for free text (names, passwords, ...), where spaces are significant.
 */
namespace ArgParser {

bool isBlank(const char* arg);

// Is the argument exactly this word? (case sensitive)
bool isWord(const char* arg, const char* word);

// If 'command' is 'name' alone, or followed by white space, returns what follows (maybe an empty string).
// Otherwise returns NULL, eg. for "set foobar 1" when name is "set foo".
const char* commandArg(const char* command, const char* name);

// Decimal integers
bool parseUInt32(const char* arg, uint32_t min, uint32_t max, uint32_t& value);
bool parseInt32(const char* arg, int32_t min, int32_t max, int32_t& value);

// For narrower types. The range is also limited to what the type can hold, so the value is never truncated.
bool parseUInt(const char* arg, uint32_t min, uint32_t max, uint8_t& value);
bool parseUInt(const char* arg, uint32_t min, uint32_t max, uint16_t& value);
bool parseInt(const char* arg, int32_t min, int32_t max, int8_t& value);

// Up to 8 hex digits, with optional "0x" prefix
bool parseHex32(const char* arg, uint32_t& value);

// Decimal numbers, exponent allowed. "nan", "inf" and hex floats are refused.
bool parseDouble(const char* arg, double min, double max, double& value);
bool parseFloat(const char* arg, float min, float max, float& value);

// "on" or "off"
bool parseOnOff(const char* arg, bool& value);

// "0" or "1"
bool parse01(const char* arg, uint8_t& value);

// "1", "0", "on" or "off", for settings where both forms are in use
bool parseBool(const char* arg, bool& value);

// "<n>[s|m|h|d]", seconds by default
bool parseDuration(const char* arg, uint32_t max_secs, uint32_t& seconds);

// Pairs of hex digits, at most 'max_len' bytes. A blank argument is valid, and gives len = 0.
// NOTE: 'dest' may be partly written on failure.
bool parseHexBytes(const char* arg, uint8_t* dest, size_t max_len, size_t& len);

/**
 * Reads the numbers of a list in turn, eg. "869.618,62.5,8,5":
 *
 *   List args(text);
 *   if (args.nextFloat(150, 2500, freq) && args.nextUInt(5, 12, sf) && args.atEnd()) ...
 *
 * With separator ' ', any run of white space separates two items.
 * A refused item is not skipped, so atEnd() is false after any failure.
 */
class List {
  const char* _next;   // NULL when there are no more items
  char _sep;

  const char* readItem(char* item, size_t size) const;   // returns the end of the item, NULL if none (or too long)
  void advance(const char* end);

public:
  static const size_t MAX_ITEM_LEN = 31;   // longer than any sensible number

  explicit List(const char* text, char separator = ',');

  bool atEnd() const { return _next == NULL; }

  bool nextFloat(float min, float max, float& value);
  bool nextUInt(uint32_t min, uint32_t max, uint8_t& value);
  bool nextUInt(uint32_t min, uint32_t max, uint32_t& value);
};

}  // namespace ArgParser
