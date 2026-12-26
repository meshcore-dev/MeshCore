#include "CliCommand.h"
#include "ArgParser.h"
#include "TxtDataHelpers.h"

#include <stdarg.h>
#include <stdio.h>

CliCommand::CliCommand(const char* command, char* reply, size_t reply_size)
    : _get(ArgParser::commandArg(command, "get")), _set(ArgParser::commandArg(command, "set")), _arg(""),
      _reply(reply), _reply_size(reply_size), _changed(false) { }

bool CliCommand::isGet(const char* name) const {
  return _get != NULL && ArgParser::isWord(_get, name);
}

bool CliCommand::isSet(const char* name) {
  const char* arg = _set != NULL ? ArgParser::commandArg(_set, name) : NULL;
  if (arg == NULL) return false;
  _arg = arg;
  return true;
}

void CliCommand::replyf(const char* format, ...) {
  va_list args;
  va_start(args, format);
  vsnprintf(_reply, _reply_size, format, args);
  va_end(args);
}

void CliCommand::setResult(bool valid, int min, int max, const char* error) {
  _changed = valid;
  if (valid) {
    replyf("OK");
  } else if (error != NULL) {
    replyf("%s", error);
  } else {
    replyf(min < 0 ? "Error, must be from %d to %d" : "Error, must be %d-%d", min, max);
  }
}

bool CliCommand::var(const char* name, uint8_t& value, uint8_t min, uint8_t max, const char* error) {
  if (isGet(name)) {
    replyf("> %d", (int)value);
    return true;
  }
  if (!isSet(name)) return false;
  setResult(ArgParser::parseUInt(_arg, min, max, value), min, max, error);
  return true;
}

bool CliCommand::var(const char* name, int8_t& value, int8_t min, int8_t max, const char* error) {
  if (isGet(name)) {
    replyf("> %d", (int)value);
    return true;
  }
  if (!isSet(name)) return false;
  setResult(ArgParser::parseInt(_arg, min, max, value), min, max, error);
  return true;
}

bool CliCommand::var(const char* name, float& value, float min, float max, const char* error) {
  if (isGet(name)) {
    replyf("> %s", StrHelper::ftoa(value));
    return true;
  }
  if (!isSet(name)) return false;
  setResult(ArgParser::parseFloat(_arg, min, max, value), (int)min, (int)max, error);
  return true;
}

bool CliCommand::var(const char* name, bool& value) {
  if (isGet(name)) {
    replyf("> %s", value ? "on" : "off");
    return true;
  }
  if (!isSet(name)) return false;
  setResult(ArgParser::parseOnOff(_arg, value), 0, 0, "Error: state must be on or off");
  return true;
}
