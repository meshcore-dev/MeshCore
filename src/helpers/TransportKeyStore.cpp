#include "TransportKeyStore.h"
#include <SHA256.h>

uint16_t TransportKey::calcTransportCode(const mesh::Packet* packet, uint16_t* bloom) const {
  uint8_t digest[10];
  SHA256 sha;
  sha.resetHMAC(key, sizeof(key));
  uint8_t type = packet->getPayloadType();
  sha.update(&type, 1);
  sha.update(packet->payload, packet->payload_len);
  sha.finalizeHMAC(key, sizeof(key), digest, bloom ? sizeof(digest) : 2);
  if (bloom) {
    // Insert one set bit at a time into a growing bitmap (13, 14, 15, 16 slots).
    // Independent HMAC samples give distinct positions without retries or division.
    uint32_t bits = 0;
    for (unsigned i = 0; i < 4; i++) {
      uint32_t sample = digest[2 + 2*i] | (digest[3 + 2*i] << 8);
      unsigned pos = (sample * (13 + i)) >> 16;
      uint32_t low = (1u << pos) - 1;
      bits = (bits & low) | (1u << pos) | ((bits & ~low) << 1);
    }
    *bloom = bits;
  }
  uint16_t code = digest[0] | (digest[1] << 8);
  if (code == 0) {     // reserve codes 0000 and FFFF
    code++;
  } else if (code == 0xFFFF) {
    code--;
  }
  return code;
}

bool TransportKey::isNull() const {
  for (int i = 0; i < sizeof(key); i++) {
    if (key[i]) return false;
  }
  return true;  // key is all zeroes
}

void TransportKeyStore::putCache(uint16_t id, const TransportKey& key) {
  if (num_cache < MAX_TKS_ENTRIES) {
    cache_ids[num_cache] = id;
    cache_keys[num_cache] = key;
    num_cache++;
  } else {
    // TODO: evict oldest cache entry
  }
}

void TransportKeyStore::getAutoKeyFor(uint16_t id, const char* name, TransportKey& dest) {
  for (int i = 0; i < num_cache; i++) {  // first, check cache
    if (cache_ids[i] == id) {   // cache hit!
      dest = cache_keys[i];
      return;
    }
  }
  // calc key for publicly-known hashtag region name
  SHA256 sha;
  sha.update(name, strlen(name));
  sha.finalize(&dest.key, sizeof(dest.key));

  putCache(id, dest);
}

int TransportKeyStore::loadKeysFor(uint16_t id, TransportKey keys[], int max_num) {
  int n = 0;
  for (int i = 0; i < num_cache && n < max_num; i++) {  // first, check cache
    if (cache_ids[i] == id) {
      keys[n++] = cache_keys[i];
    }
  }
  if (n > 0) return n;   // cache hit!

  // TODO:  retrieve from difficult-to-copy keystore

  // store in cache (if room)
  for (int i = 0; i < n; i++) {
    putCache(id, keys[i]);
  }
  return n;
}

bool TransportKeyStore::saveKeysFor(uint16_t id, const TransportKey keys[], int num) {
  invalidateCache();

  // TODO: update hardware keystore

  return false;  // failed
}

bool TransportKeyStore::removeKeys(uint16_t id) {
  invalidateCache();

  // TODO: remove from hardware keystore

  return false;  // failed
}

bool TransportKeyStore::clear() {
  invalidateCache();

  // TODO: clear hardware keystore

  return false;  // failed
}
