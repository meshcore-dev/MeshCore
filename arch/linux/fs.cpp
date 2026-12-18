// The Arduino file API on a directory of the host.

#include <FS.h>

#include <dirent.h>
#include <errno.h>
#include <ftw.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <string>

// Marks a directory as the data directory of a node. format() deletes everything below the
// root, so begin() accepts only a directory that has this file, or that is empty.
#define MARKER_FILE ".meshcore-data"

fs::FS LinuxFS;

namespace fs {

struct File::Impl {
  FILE* f = NULL;
  DIR* d = NULL;
  bool writable = false;
  std::string name;        // the path that the firmware uses
  std::string host_path;
  ~Impl() { close(); }
  void close() {
    if (f) {
      if (writable) { fflush(f); fsync(fileno(f)); }   // the firmware expects a closed file to be stored
      fclose(f);
      f = NULL;
    }
    if (d) { closedir(d); d = NULL; }
  }
};

File::operator bool() const { return _p && (_p->f || _p->d); }

size_t File::write(uint8_t c) { return write(&c, 1); }
size_t File::write(const uint8_t* buf, size_t len) { return (_p && _p->f) ? fwrite(buf, 1, len, _p->f) : 0; }
void File::flush() { if (_p && _p->f) fflush(_p->f); }

size_t File::read(uint8_t* buf, size_t len) { return (_p && _p->f) ? fread(buf, 1, len, _p->f) : 0; }

int File::read() {
  uint8_t c;
  return read(&c, 1) == 1 ? c : -1;
}

int File::peek() {
  if (!_p || !_p->f) return -1;
  int c = fgetc(_p->f);
  if (c != EOF) ungetc(c, _p->f);
  return c == EOF ? -1 : c;
}

int File::available() {
  size_t sz = size(), pos = position();
  return sz > pos ? (int)(sz - pos) : 0;
}

bool File::seek(uint32_t pos, SeekMode mode) {
  if (!_p || !_p->f) return false;
  return fseek(_p->f, pos, mode == SeekEnd ? SEEK_END : (mode == SeekCur ? SEEK_CUR : SEEK_SET)) == 0;
}

size_t File::position() const {
  if (!_p || !_p->f) return 0;
  long pos = ftell(_p->f);
  return pos < 0 ? 0 : (size_t)pos;
}

size_t File::size() const {
  if (!_p || !_p->f) return 0;
  fflush(_p->f);
  struct stat st;
  return fstat(fileno(_p->f), &st) == 0 ? (size_t)st.st_size : 0;
}

void File::close() { if (_p) _p->close(); }
const char* File::name() const { return _p ? _p->name.c_str() : ""; }
bool File::isDirectory() const { return _p && _p->d; }

File File::openNextFile(const char* mode) {
  File next;
  if (!_p || !_p->d) return next;
  struct dirent* entry;
  while ((entry = readdir(_p->d)) != NULL) {
    if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..") || !strcmp(entry->d_name, MARKER_FILE)) continue;
    std::string name = _p->name;
    if (name.empty() || name.back() != '/') name += '/';
    name += entry->d_name;
    std::string host_path = _p->host_path + "/" + entry->d_name;

    auto impl = std::make_shared<Impl>();
    impl->name = name;
    impl->host_path = host_path;
    struct stat st;
    if (stat(host_path.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
      impl->d = opendir(host_path.c_str());
    } else {
      impl->writable = mode[0] != 'r' || strchr(mode, '+');
      impl->f = fopen(host_path.c_str(), impl->writable ? "r+b" : "rb");
    }
    next._p = impl;
    break;
  }
  return next;
}

FS::FS() { _root[0] = 0; }

// maps a path of the firmware ("/contacts3") to a path of the host, inside the root
void FS::hostPath(const char* path, char* dest, size_t max) const {
  while (*path == '/') path++;
  if (strstr(path, "..")) path = ".invalid";   // never leave the root
  snprintf(dest, max, "%s/%s", _root, path);
}

static bool makeDirs(const char* path) {
  char tmp[512];
  snprintf(tmp, sizeof(tmp), "%s", path);
  for (char* p = tmp + 1; *p; p++) {
    if (*p == '/') {
      *p = 0;
      if (::mkdir(tmp, 0700) < 0 && errno != EEXIST) return false;
      *p = '/';
    }
  }
  return ::mkdir(tmp, 0700) == 0 || errno == EEXIST;
}

bool FS::begin(const char* root) {
  snprintf(_root, sizeof(_root), "%s", root);
  size_t len = strlen(_root);
  while (len > 1 && _root[len - 1] == '/') _root[--len] = 0;

  char marker[sizeof(_root) + 32];
  snprintf(marker, sizeof(marker), "%s/%s", _root, MARKER_FILE);
  if (access(marker, F_OK) == 0) return true;

  if (!makeDirs(_root)) {
    fprintf(stderr, "data directory %s: %s\n", _root, strerror(errno));
    exit(1);
  }
  bool empty = true;
  DIR* d = opendir(_root);
  if (d) {
    struct dirent* entry;
    while ((entry = readdir(d)) != NULL) {
      if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) { empty = false; break; }
    }
    closedir(d);
  }
  if (!empty) {
    fprintf(stderr, "data directory %s: not empty and not the data of a node. Give an empty or a new directory.\n", _root);
    exit(1);
  }
  FILE* f = fopen(marker, "w");
  if (!f) {
    fprintf(stderr, "data directory %s: %s\n", _root, strerror(errno));
    exit(1);
  }
  fclose(f);
  return true;
}

File FS::open(const char* path, const char* mode, bool create) {
  File file;
  if (!_root[0]) return file;
  char host_path[512];
  hostPath(path, host_path, sizeof(host_path));

  auto impl = std::make_shared<File::Impl>();
  impl->name = path;
  impl->host_path = host_path;

  struct stat st;
  if (stat(host_path, &st) == 0 && S_ISDIR(st.st_mode)) {
    impl->d = opendir(host_path);
  } else {
    impl->writable = mode[0] != 'r' || strchr(mode, '+');
    if (create && impl->writable) {
      std::string parent(host_path);
      parent = parent.substr(0, parent.rfind('/'));
      makeDirs(parent.c_str());
    }
    const char* host_mode = "rb";
    if (mode[0] == 'w') host_mode = "w+b";
    else if (mode[0] == 'a') host_mode = "a+b";
    else if (strchr(mode, '+')) host_mode = "r+b";
    impl->f = fopen(host_path, host_mode);
  }
  file._p = impl;
  return file;
}

bool FS::exists(const char* path) {
  char host_path[512];
  hostPath(path, host_path, sizeof(host_path));
  return _root[0] && access(host_path, F_OK) == 0;
}

bool FS::remove(const char* path) {
  char host_path[512];
  hostPath(path, host_path, sizeof(host_path));
  return _root[0] && unlink(host_path) == 0;
}

bool FS::rename(const char* from, const char* to) {
  char host_from[512], host_to[512];
  hostPath(from, host_from, sizeof(host_from));
  hostPath(to, host_to, sizeof(host_to));
  return _root[0] && ::rename(host_from, host_to) == 0;
}

bool FS::mkdir(const char* path) {
  char host_path[512];
  hostPath(path, host_path, sizeof(host_path));
  return _root[0] && makeDirs(host_path);
}

bool FS::rmdir(const char* path) {
  char host_path[512];
  hostPath(path, host_path, sizeof(host_path));
  return _root[0] && ::rmdir(host_path) == 0;
}

static int removeEntry(const char* path, const struct stat*, int, struct FTW* ftw) {
  if (ftw->level == 0) return 0;   // keep the root
  if (ftw->level == 1 && !strcmp(path + ftw->base, MARKER_FILE)) return 0;
  ::remove(path);
  return 0;
}

bool FS::format() {
  if (!_root[0]) return false;
  return nftw(_root, removeEntry, 16, FTW_DEPTH | FTW_PHYS | FTW_MOUNT) == 0;
}

size_t FS::totalBytes() {
  struct statvfs vfs;
  if (!_root[0] || statvfs(_root, &vfs) < 0) return 0;
  return (size_t)vfs.f_blocks * vfs.f_frsize;
}

size_t FS::usedBytes() {
  struct statvfs vfs;
  if (!_root[0] || statvfs(_root, &vfs) < 0) return 0;
  return (size_t)(vfs.f_blocks - vfs.f_bfree) * vfs.f_frsize;
}

}  // namespace fs
