#pragma once

#include <Arduino.h>
#include <memory>

// Files of the node, kept in a directory of the host (the same calls as the ESP32 Arduino FS).

#define FILE_READ   "r"
#define FILE_WRITE  "w"
#define FILE_APPEND "a"

namespace fs {

enum SeekMode { SeekSet = 0, SeekCur = 1, SeekEnd = 2 };

class File : public Stream {
  struct Impl;
  std::shared_ptr<Impl> _p;
  friend class FS;
public:
  File() { }
  operator bool() const;

  size_t write(uint8_t c) override;
  size_t write(const uint8_t* buf, size_t len) override;
  using Print::write;
  void flush() override;
  int available() override;
  int read() override;
  int peek() override;
  size_t read(uint8_t* buf, size_t len);
  size_t readBytes(uint8_t* buf, size_t len) override { return read(buf, len); }
  using Stream::readBytes;

  bool seek(uint32_t pos, SeekMode mode = SeekSet);
  size_t position() const;
  size_t size() const;
  void close();
  const char* name() const;
  bool isDirectory() const;
  File openNextFile(const char* mode = FILE_READ);
};

class FS {
  char _root[256];
  void hostPath(const char* path, char* dest, size_t max) const;
  friend class File;
public:
  FS();
  // root: the directory of the host that holds the files. Created when missing.
  bool begin(const char* root);
  File open(const char* path, const char* mode = FILE_READ, bool create = false);
  bool exists(const char* path);
  bool remove(const char* path);
  bool rename(const char* from, const char* to);
  bool mkdir(const char* path);
  bool rmdir(const char* path);
  // removes every file and directory below the root
  bool format();
  size_t totalBytes();
  size_t usedBytes();
};

}  // namespace fs

using fs::File;
using fs::SeekMode;
using fs::SeekSet;
using fs::SeekCur;
using fs::SeekEnd;

// the filesystem of the node, rooted at linuxDataDir()
extern fs::FS LinuxFS;
