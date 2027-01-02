#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "WString.h"

#define DEC 10
#define HEX 16
#define OCT 8
#define BIN 2

class Print;

class Printable {
public:
  virtual size_t printTo(Print& p) const = 0;
};

class Print {
  size_t printNumber(unsigned long long n, int base);
public:
  virtual ~Print() { }
  virtual size_t write(uint8_t c) = 0;
  virtual size_t write(const uint8_t* buf, size_t len);
  size_t write(const char* str) { return str ? write((const uint8_t*)str, strlen(str)) : 0; }
  size_t write(const char* buf, size_t len) { return write((const uint8_t*)buf, len); }
  virtual void flush() { }

  size_t print(const char* str) { return write(str); }
  size_t print(const String& str) { return write(str.c_str(), str.length()); }
  size_t print(const Printable& p) { return p.printTo(*this); }
  size_t print(char c) { return write((uint8_t)c); }
  size_t print(unsigned char n, int base = DEC) { return print((unsigned long)n, base); }
  size_t print(int n, int base = DEC) { return print((long)n, base); }
  size_t print(unsigned int n, int base = DEC) { return print((unsigned long)n, base); }
  size_t print(long n, int base = DEC);
  size_t print(unsigned long n, int base = DEC) { return printNumber(n, base); }
  size_t print(long long n, int base = DEC);
  size_t print(unsigned long long n, int base = DEC) { return printNumber(n, base); }
  size_t print(double n, int digits = 2);

  size_t println() { return write("\r\n"); }
  template <typename T> size_t println(T v) { size_t n = print(v); return n + println(); }
  template <typename T> size_t println(T v, int arg) { size_t n = print(v, arg); return n + println(); }

  size_t printf(const char* format, ...) __attribute__((format(printf, 2, 3)));
};
