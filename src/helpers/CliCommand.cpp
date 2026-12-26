#include "CliCommand.h"
#include "ArgParser.h"
#include "TxtDataHelpers.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

CliCommand::CliCommand(const char* command, char* reply, size_t reply_size)
    : _command(command), _get(ArgParser::commandArg(command, "get")), _set(ArgParser::commandArg(command, "set")),
      _arg(""), _text(NULL), _reply(reply), _reply_size(reply_size), _changed(false) { }

bool CliCommand::match(const char* from, const char* name) {
  const char* arg = from != NULL ? ArgParser::commandArg(from, name) : NULL;
  if (arg == NULL) return false;
  const char* end = from + strlen(name);
  _arg = arg;
  _text = *end != 0 ? end + 1 : NULL;
  return true;
}

bool CliCommand::is(const char* name) const {
  return ArgParser::isWord(_command, name);
}

bool CliCommand::isCommand(const char* name) {
  return match(_command, name);
}

bool CliCommand::isGet(const char* name) const {
  return _get != NULL && ArgParser::isWord(_get, name);
}

bool CliCommand::isSet(const char* name) {
  return match(_set, name);
}

void CliCommand::ok(const char* format, ...) {
  va_list args;
  va_start(args, format);
  vsnprintf(_reply, _reply_size, format, args);
  va_end(args);
  _changed = true;
}

void CliCommand::fail(const char* error) {
  replyf("%s", error);
  _changed = false;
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

bool CliCommand::var(const char* name, uint32_t& value, uint32_t min, uint32_t max, const char* error) {
  if (isGet(name)) {
    replyf("> %lu", (unsigned long)value);
    return true;
  }
  if (!isSet(name)) return false;
  setResult(ArgParser::parseUInt32(_arg, min, max, value), min, max, error);
  return true;
}

bool CliCommand::var(const char* name, uint16_t& value, uint16_t min, uint16_t max, const char* error) {
  uint32_t v = value;
  if (!var(name, v, (uint32_t)min, (uint32_t)max, error)) return false;
  value = (uint16_t)v;
  return true;
}

bool CliCommand::var(const char* name, uint8_t& value, uint8_t min, uint8_t max, const char* error) {
  uint32_t v = value;
  if (!var(name, v, (uint32_t)min, (uint32_t)max, error)) return false;
  value = (uint8_t)v;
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

bool CliCommand::var(const char* name, double& value, double min, double max, const char* error) {
  if (isGet(name)) {
    replyf("> %s", StrHelper::ftoa(value));
    return true;
  }
  if (!isSet(name)) return false;
  setResult(ArgParser::parseDouble(_arg, min, max, value), (int)min, (int)max, error);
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

void CliCommand::showOption(uint8_t value, const char* names, const char* error) {
  while (value > 0 && names != NULL) {
    names = strchr(names, '|');
    if (names != NULL) names++;
    value--;
  }
  if (names != NULL) {
    replyf("> %.*s", (int)strcspn(names, "|"), names);
  } else {
    fail(error);
  }
}

void CliCommand::parseOption(uint8_t& value, const char* names, const char* error) {
  size_t arg_len = strcspn(_arg, " ");
  bool single = ArgParser::isBlank(_arg + arg_len);
  for (uint8_t i = 0; single; i++) {
    size_t len = strcspn(names, "|");
    if (len == arg_len && strncmp(_arg, names, len) == 0) {
      value = i;
      ok();
      return;
    }
    if (names[len] == 0) break;
    names += len + 1;
  }
  fail(error);
}

bool CliCommand::option(const char* name, uint8_t& value, const char* names, const char* error) {
  if (isGet(name)) {
    showOption(value, names, error);
    return true;
  }
  if (!isSet(name)) return false;
  parseOption(value, names, error);
  return true;
}
