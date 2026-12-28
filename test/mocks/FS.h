#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "Stream.h"

class File : public Stream {
public:
  bool opened = false;
  size_t write_n = SIZE_MAX;

  File() = default;
  explicit File(bool opened_, size_t write_n_ = SIZE_MAX) : opened(opened_), write_n(write_n_) {}

  operator bool() const { return opened; }
  void close() { opened = false; }

  size_t write(uint8_t) override {
    if (!opened) return 0;
    return 1;
  }

  size_t write(const uint8_t* buffer, size_t size) override {
    (void)buffer;
    if (!opened) return 0;
    if (write_n == SIZE_MAX) return size;
    return write_n;
  }

  size_t read(uint8_t* buffer, size_t size) {
    return readBytes(buffer, size);
  }
};

namespace fs {

class FS {
public:
  bool open_ok = true;
  size_t write_n = SIZE_MAX;

  bool exists(const char*) { return false; }
  bool mkdir(const char*) { return true; }
  bool remove(const char*) { return true; }

  File open(const char* path, const char* mode = "r", bool create = false) {
    (void)path;
    (void)mode;
    (void)create;
    if (!open_ok) return File(false);
    return File(true, write_n);
  }
};

}  // namespace fs
