#pragma once

#include <MeshCore.h>
#include <stdint.h>
#include <string.h>

struct RecentAdvert {
  uint8_t pub_key[PUB_KEY_SIZE];
  char name[32];
  uint32_t recv_timestamp;
};

template <int MAX_ITEMS>
class RecentAdvertList {
  RecentAdvert _items[MAX_ITEMS > 0 ? MAX_ITEMS : 1];
  int _count;

public:
  RecentAdvertList() { clear(); }

  void clear() {
    memset(_items, 0, sizeof(_items));
    _count = 0;
  }

  int count() const { return _count; }

  const RecentAdvert& operator[](int idx) const { return _items[idx]; }

  void add(const uint8_t* pub_key, const char* name, uint32_t recv_timestamp) {
    if (MAX_ITEMS <= 0 || pub_key == nullptr) return;

    // Copy inputs before shifting entries in case pointers alias _items.
    RecentAdvert entry = {};
    memcpy(entry.pub_key, pub_key, PUB_KEY_SIZE);
    size_t n = 0;
    const char* s = name ? name : "";
    while (n + 1 < sizeof(entry.name) && s[n]) {
      entry.name[n] = s[n];
      n++;
    }
    entry.name[n] = 0;
    entry.recv_timestamp = recv_timestamp;

    int pos = -1;
    for (int i = 0; i < _count; i++) {
      if (memcmp(_items[i].pub_key, entry.pub_key, PUB_KEY_SIZE) == 0) {
        pos = i;
        break;
      }
    }

    if (pos >= 0) {
      for (int i = pos; i < _count - 1; i++) {
        _items[i] = _items[i + 1];
      }
      pos = _count - 1;
    } else if (_count < MAX_ITEMS) {
      pos = _count++;
    } else {
      for (int i = 0; i < MAX_ITEMS - 1; i++) {
        _items[i] = _items[i + 1];
      }
      pos = MAX_ITEMS - 1;
    }

    _items[pos] = entry;
  }
};
