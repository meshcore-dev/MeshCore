#pragma once

#include <stddef.h>
#include <stdint.h>

/**
 * One CLI command line, and the buffer for its reply.
 *
 * A variable is handled by a single call, for both "get {name}" and "set {name} {value}":
 *
 *   CliCommand cmd(command, reply, 160);
 *   float f = getRxDelay();
 *   if (cmd.var("rxdelay", f, 0, 20)) {       // true if the command is about this variable
 *     if (cmd.isChanged()) setRxDelay(f);     // a valid 'set'
 *     return true;
 *   }
 *
 * The reply is then complete: the value, "OK", or an error if the value is invalid (see ArgParser). It can be
 * replaced by calling replyf() after var(). For anything else, use isGet(), isSet() and arg().
 *
 * Names must match exactly. White space around names and values is ignored.
 */
class CliCommand {
  const char* _get;   // what follows "get" or "set", otherwise NULL
  const char* _set;
  const char* _arg;
  char* _reply;
  size_t _reply_size;
  bool _changed;

  void setResult(bool valid, int min, int max, const char* error);

public:
  CliCommand(const char* command, char* reply, size_t reply_size);

  bool isGet(const char* name) const;
  bool isSet(const char* name);             // also true when the value is missing: arg() is then empty
  const char* arg() const { return _arg; }  // the value, after isSet() returned true

  bool isChanged() const { return _changed; }

  // The error text defaults to one made from the range, which is shown in whole numbers
  bool var(const char* name, uint8_t& value, uint8_t min, uint8_t max, const char* error = NULL);
  bool var(const char* name, int8_t& value, int8_t min, int8_t max, const char* error = NULL);
  bool var(const char* name, float& value, float min, float max, const char* error = NULL);
  bool var(const char* name, bool& value);  // on|off

  void replyf(const char* format, ...);     // truncates if needed
};
