#pragma once

// In-memory stand-in for the nRF52 LittleFS, enough for ClientACL: whole-file
// write, read, exists, remove. Tests reach into `files` to tear or drop a write.

#include <cstdint>
#include <cstring>
#include <map>
#include <string>

#define FILE_O_READ  0
#define FILE_O_WRITE 1

namespace Adafruit_LittleFS_Namespace {

class File {
  std::map<std::string, std::string>* _files = nullptr;
  std::string _name;
  size_t _pos = 0;
  bool _write = false;
  size_t _short_write = 0;

public:
  File() = default;
  File(std::map<std::string, std::string>* files, const std::string& name, bool write, size_t short_write = 0)
      : _files(files), _name(name), _write(write), _short_write(short_write) {
    if (write) (*_files)[name] = "";
  }
  explicit operator bool() const { return _files != nullptr; }
  int read(uint8_t* buf, size_t len) {
    const std::string& d = (*_files)[_name];
    size_t n = std::min(len, d.size() - std::min(_pos, d.size()));
    std::memcpy(buf, d.data() + _pos, n);
    _pos += n;
    return (int)n;
  }
  size_t write(const uint8_t* buf, size_t len) {
    size_t n = (_short_write > 0 && _short_write < len) ? _short_write : len;
    (*_files)[_name].append((const char*)buf, n);
    return n;
  }
  void close() {}
};

}  // namespace Adafruit_LittleFS_Namespace

class Adafruit_LittleFS {
public:
  std::map<std::string, std::string> files;
  int writes = 0;
  bool fail_next_write_open = false;
  size_t short_next_write = 0;

  bool exists(const char* name) { return files.count(name) > 0; }
  bool remove(const char* name) { return files.erase(name) > 0; }
  bool mkdir(const char*) { return true; }
  Adafruit_LittleFS_Namespace::File open(const char* name, uint8_t mode = FILE_O_READ) {
    if (mode == FILE_O_WRITE) {
      if (fail_next_write_open) {
        fail_next_write_open = false;
        return Adafruit_LittleFS_Namespace::File();
      }
      writes++;
      size_t sw = short_next_write;
      short_next_write = 0;
      return Adafruit_LittleFS_Namespace::File(&files, name, true, sw);
    }
    if (!exists(name)) return Adafruit_LittleFS_Namespace::File();
    return Adafruit_LittleFS_Namespace::File(&files, name, false);
  }
};
