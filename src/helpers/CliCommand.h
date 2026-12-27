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
 * Names must match exactly. White space around names and values is ignored, except in text().
 */
class CliCommand {
  const char* _command;
  const char* _get;   // what follows "get" or "set", otherwise NULL
  const char* _set;
  const char* _arg;
  const char* _text;
  char* _reply;
  size_t _reply_size;
  bool _changed;

  bool match(const char* from, const char* name);
  void setResult(bool valid, int min, int max, const char* error);

public:
  CliCommand(const char* command, char* reply, size_t reply_size);

  bool is(const char* name) const;          // a command without arguments
  bool isCommand(const char* name);         // a command which can have arguments

  bool isGet() const { return _get != NULL; }
  bool isGet(const char* name) const;
  bool isSet() const { return _set != NULL; }
  bool isSet(const char* name);             // also true when the value is missing

  // What follows the name, after isCommand() or isSet() returned true
  const char* arg() const { return _arg; }    // empty if missing
  const char* text() const { return _text; }  // as typed, with any extra spaces. NULL if nothing follows the name

  bool isChanged() const { return _changed; }

  // The error text defaults to one made from the range, which is shown in whole numbers
  bool var(const char* name, uint8_t& value, uint8_t min, uint8_t max, const char* error = NULL);
  bool var(const char* name, uint16_t& value, uint16_t min, uint16_t max, const char* error = NULL);
  bool var(const char* name, uint32_t& value, uint32_t min, uint32_t max, const char* error = NULL);
  bool var(const char* name, int8_t& value, int8_t min, int8_t max, const char* error = NULL);
  bool var(const char* name, float& value, float min, float max, const char* error = NULL);
  bool var(const char* name, double& value, double min, double max, const char* error = NULL);
  bool var(const char* name, bool& value);  // on|off

  // A variable with named values: 'names' is like "off|on", and the value is the index of the name
  bool option(const char* name, uint8_t& value, const char* names, const char* error);
  void showOption(uint8_t value, const char* names, const char* error);
  void parseOption(uint8_t& value, const char* names, const char* error);  // from arg()

  void ok(const char* format = "OK", ...);  // reply, and set isChanged()
  void fail(const char* error);             // reply, and clear isChanged()
  void replyf(const char* format, ...);     // truncates if needed
};
