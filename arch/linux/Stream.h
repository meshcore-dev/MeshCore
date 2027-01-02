#pragma once

#include "Print.h"

class Stream : public Print {
public:
  virtual int available() = 0;
  virtual int read() = 0;
  virtual int peek() = 0;

  void setTimeout(unsigned long ms) { (void)ms; }
  // reads what is available now, up to len bytes
  virtual size_t readBytes(uint8_t* buf, size_t len);
  size_t readBytes(char* buf, size_t len) { return readBytes((uint8_t*)buf, len); }
};
