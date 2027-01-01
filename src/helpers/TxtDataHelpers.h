#pragma once

#include <stddef.h>
#include <stdint.h>

#define TXT_TYPE_PLAIN          0      // a plain text message
#define TXT_TYPE_CLI_DATA       1      // a CLI command -or- reply
#define TXT_TYPE_SIGNED_PLAIN   2      // plain text, signed by sender
#define TXT_TYPE_CLI_COMMAND    3      // a CLI command (explictly)
// NOTE: 4..15 are skipped, because certain applications treat these as legacy (shifted) text types, and would show binary data as text
#define TXT_TYPE_BINARY         16     // binary datagram: data_type(uint16), data_len, blob  (same layout as PAYLOAD_TYPE_GRP_DATA)

#define BINARY_MSG_HEADER_SIZE  3      // data_type(uint16) + data_len

#define DATA_TYPE_RESERVED      0x0000 // reserved for future use
#define DATA_TYPE_DEV           0xFFFF // developer namespace for experimenting with group/channel datagrams and building apps

class StrHelper {
public:
  static void strncpy(char* dest, const char* src, size_t buf_sz);
  static void strzcpy(char* dest, const char* src, size_t buf_sz);   // pads with trailing nulls
  static const char* ftoa(float f);
  static const char* ftoa3(float f); //Converts float to string with 3 decimal places
  static bool isBlank(const char* str);
  static uint32_t fromHex(const char* src);
};
