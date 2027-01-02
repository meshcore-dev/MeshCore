#pragma once

#include <stdlib.h>
#include <string>

// The Arduino String class, for the libraries that take one.
class String {
  std::string _s;
public:
  String() { }
  String(const char* str) : _s(str ? str : "") { }
  String(const std::string& str) : _s(str) { }
  explicit String(char c) : _s(1, c) { }
  explicit String(int n) : _s(std::to_string(n)) { }
  explicit String(unsigned int n) : _s(std::to_string(n)) { }
  explicit String(long n) : _s(std::to_string(n)) { }
  explicit String(unsigned long n) : _s(std::to_string(n)) { }

  const char* c_str() const { return _s.c_str(); }
  unsigned int length() const { return (unsigned int)_s.length(); }
  bool isEmpty() const { return _s.empty(); }
  bool reserve(unsigned int size) { _s.reserve(size); return true; }

  bool concat(const char* str) { if (str) _s += str; return true; }
  bool concat(const char* str, unsigned int len) { if (str) _s.append(str, len); return true; }
  bool concat(char c) { _s += c; return true; }
  bool concat(const String& str) { _s += str._s; return true; }
  String& operator+=(const String& rhs) { _s += rhs._s; return *this; }
  String& operator+=(const char* rhs) { concat(rhs); return *this; }
  String& operator+=(char rhs) { _s += rhs; return *this; }
  friend String operator+(const String& a, const String& b) { return String(a._s + b._s); }
  friend String operator+(const String& a, const char* b) { return String(a._s + (b ? b : "")); }
  friend String operator+(const String& a, char b) { return String(a._s + b); }
  friend String operator+(const String& a, unsigned char b) { return String(a._s + std::to_string(b)); }
  friend String operator+(const String& a, int b) { return String(a._s + std::to_string(b)); }
  friend String operator+(const String& a, unsigned int b) { return String(a._s + std::to_string(b)); }
  friend String operator+(const String& a, long b) { return String(a._s + std::to_string(b)); }
  friend String operator+(const String& a, unsigned long b) { return String(a._s + std::to_string(b)); }

  char charAt(unsigned int i) const { return i < _s.length() ? _s[i] : 0; }
  char operator[](unsigned int i) const { return charAt(i); }
  char& operator[](unsigned int i) { return _s[i]; }

  bool equals(const String& other) const { return _s == other._s; }
  bool operator==(const String& rhs) const { return _s == rhs._s; }
  bool operator!=(const String& rhs) const { return _s != rhs._s; }
  bool operator==(const char* rhs) const { return _s == (rhs ? rhs : ""); }
  bool operator!=(const char* rhs) const { return !(*this == rhs); }

  int indexOf(char c, unsigned int from = 0) const {
    size_t pos = _s.find(c, from);
    return pos == std::string::npos ? -1 : (int)pos;
  }
  String substring(unsigned int from, unsigned int to = 0xFFFFFFFF) const {
    if (from >= _s.length()) return String();
    return String(_s.substr(from, to > from ? to - from : 0));
  }
  long toInt() const { return atol(_s.c_str()); }
  float toFloat() const { return (float)atof(_s.c_str()); }
};
