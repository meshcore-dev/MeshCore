#pragma once

#include <stddef.h>

// A truncated save is not a whole number of records. Size 0 is not a usable
// copy either: a failed in-place write can leave an empty live file that must
// not hide a complete .bak.
inline bool isWholeRecordFile(size_t size, size_t record_size) {
  if (record_size == 0) return false;
  return size > 0 && (size % record_size) == 0;
}

// Drop a leftover backup only when the live file is already in place. An
// interrupted swap leaves the live name missing, and that backup must stay.
template <typename FS>
void removeCompletedBackup(FS* fs, const char* finalName, const char* bakName) {
  if (fs->exists(bakName) && fs->exists(finalName)) {
    fs->remove(bakName);
  }
}

template <typename FS>
void removeIfExists(FS* fs, const char* name) {
  if (fs->exists(name)) {
    fs->remove(name);
  }
}

// Write tmp first, then swap it into place. On success the previous file is
// deleted immediately so only the live copy remains. If power is lost after
// live is renamed to bak and before tmp is renamed to live, bak is kept for
// the next load. Leftover bak from a finished swap is removed only while the
// live file is present, so a rename of live -> bak cannot collide.
template <typename FS>
bool commitReplacingFile(FS* fs, const char* finalName, const char* tmpName, const char* bakName) {
  removeCompletedBackup(fs, finalName, bakName);

  if (fs->exists(finalName)) {
    if (!fs->rename(finalName, bakName)) {
      fs->remove(tmpName);
      return false;
    }
  }
  if (!fs->rename(tmpName, finalName)) {
    if (fs->exists(bakName)) {
      fs->rename(bakName, finalName);
    }
    return false;
  }
  if (fs->exists(bakName)) {
    fs->remove(bakName);
  }
  return true;
}

// Try an atomic tmp+swap. If that fails (typically not enough free space for
// a second copy), write the live file in place and drop any leftover tmp.
// A successful in-place write then drops bak; a failed one keeps bak so the
// previous complete copy can still be loaded.
template <typename FS, typename OpenWriteFn, typename WriteAllFn>
bool saveReplacingOrInPlace(FS* fs, const char* finalName, const char* tmpName, const char* bakName,
                            OpenWriteFn openWrite, WriteAllFn writeAll) {
  removeCompletedBackup(fs, finalName, bakName);

  {
    auto tmp = openWrite(fs, tmpName);
    if (tmp) {
      bool tmp_ok = writeAll(tmp);
      tmp.close();
      if (tmp_ok && commitReplacingFile(fs, finalName, tmpName, bakName)) {
        return true;
      }
    }
  }
  removeIfExists(fs, tmpName);

  auto live = openWrite(fs, finalName);
  if (!live) return false;
  bool ok = writeAll(live);
  live.close();
  if (ok) {
    removeIfExists(fs, bakName);
  }
  return ok;
}
