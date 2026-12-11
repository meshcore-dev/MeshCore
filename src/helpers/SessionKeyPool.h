#pragma once

#include <MeshCore.h>
#include <string.h>

#define SESSION_STATE_NONE        0
#define SESSION_STATE_INIT_SENT   1  // initiator: INIT sent, waiting for ACCEPT
#define SESSION_STATE_DUAL_DECODE 2  // responder: new key active, old key still valid
#define SESSION_STATE_ACTIVE      3  // session key confirmed and in use


#define NONCE_RECORD_SIZE  (PEER_KEY_PREFIX_SIZE + 2)   // nonce files: [pub_prefix:8][nonce_ceiling:2]

// Peers whose 1-byte hashes are equal derive the same message key and IV in both directions for a given nonce
// (see Utils::aeadEncrypt), which matters most for session keys: both sides count up from 1 under one key.
// For those pairs the nonce space is split: the side with the lower public key only uses even nonces, the
// other side odd ones. Returns how far to advance from the 'last' used nonce (1 or 2).
static inline uint8_t aeadNonceStep(uint16_t last, const uint8_t* self_pub, const uint8_t* peer_pub) {
  if (self_pub == NULL || self_pub[0] != peer_pub[0]) return 1;
  uint8_t want_odd = memcmp(self_pub, peer_pub, PUB_KEY_SIZE) > 0;
  return (((last + 1) & 1) == want_odd) ? 1 : 2;
}

// offsets in a persisted record, see SessionKeyPool::encodeRecord()
#define REC_FLAGS   PEER_KEY_PREFIX_SIZE
#define REC_NONCE   (PEER_KEY_PREFIX_SIZE + 1)
#define REC_KEY     (PEER_KEY_PREFIX_SIZE + 3)

struct SessionKeyEntry {
  uint8_t peer_pub_prefix[PEER_KEY_PREFIX_SIZE];  // start of peer's public key
  uint8_t session_key[SESSION_KEY_SIZE];
  uint8_t prev_session_key[SESSION_KEY_SIZE];
  uint16_t nonce;                    // last used session key nonce (starts at 1)
  uint16_t nonce_ceiling;            // highest nonce covered by the record in flash (see NONCE_RESERVE)
  uint8_t state;                     // SESSION_STATE_*
  uint8_t sends_since_last_recv;     // RAM-only counter, threshold SESSION_KEY_STALE_THRESHOLD
  uint8_t retries_left;              // remaining INIT retries this round
  unsigned long timeout_at;          // millis timestamp for INIT timeout
  uint32_t init_tag;                 // initiator-only: tag of the INIT we sent, the ACCEPT must echo it
  uint32_t last_init_timestamp;      // responder-only: sender timestamp of the last INIT accepted (RAM only)
  uint8_t ephemeral_prv[PRV_KEY_SIZE]; // initiator-only: ephemeral private key (zeroed after use)
  uint8_t ephemeral_pub[PUB_KEY_SIZE]; // initiator-only: ephemeral public key
  uint32_t last_used;                // LRU counter (higher = more recent)

  bool hasKey() const { return nonce > 0; }   // nonce is 0 only until a key has been established

  // new key: caller must persist the entry straight after
  void resetNonce() { nonce = 1; nonce_ceiling = 1 + NONCE_RESERVE; }

  // Makes sure the next nonce is covered by 'nonce_ceiling'. Returns true if the ceiling was raised, in which
  // case the caller must persist the entry BEFORE using the nonce (and restore 'nonce_ceiling' if that fails)
  // 'step' is from aeadNonceStep()
  bool hasReserved(uint8_t step) const { return (uint32_t)nonce + step <= nonce_ceiling; }
  bool needsReserve(uint8_t step) {
    if (hasReserved(step)) return false;
    uint16_t ceiling = (nonce > 0xFFFF - NONCE_RESERVE) ? 0xFFFF : nonce + NONCE_RESERVE;
    if (ceiling == nonce_ceiling) return false;   // nothing left to reserve
    nonce_ceiling = ceiling;
    return true;
  }

  // Responder: install a freshly negotiated key.
  // The old key stays valid for decode (DUAL_DECODE) only if there IS a confirmed old key, otherwise
  // prev_session_key would be all zeroes, ie. a key anyone can use.
  void installNewKey(const uint8_t* new_key) {
    if (state == SESSION_STATE_ACTIVE || (state == SESSION_STATE_INIT_SENT && hasKey())) {
      memcpy(prev_session_key, session_key, SESSION_KEY_SIZE);
      state = SESSION_STATE_DUAL_DECODE;
    } else if (state != SESSION_STATE_DUAL_DECODE) {
      memset(prev_session_key, 0, SESSION_KEY_SIZE);
      state = SESSION_STATE_ACTIVE;   // no old key, so nothing to dual-decode
    }
    // else: already DUAL_DECODE (INIT retry), keep prev_session_key. It's the key the peer is still using,
    //       the current session_key was never confirmed.
    memcpy(session_key, new_key, SESSION_KEY_SIZE);
    resetNonce();
    sends_since_last_recv = 0;
    retries_left = 0;
    timeout_at = 0;
    memset(ephemeral_prv, 0, sizeof(ephemeral_prv));
    memset(ephemeral_pub, 0, sizeof(ephemeral_pub));
  }
};

class SessionKeyPool {
  SessionKeyEntry entries[MAX_SESSION_KEYS_RAM];
  int count;
  uint32_t lru_counter;
  bool evicted;   // an entry was evicted since boot, so flash may hold records that are not in RAM

  // Track prefixes removed since last save, so merge-save doesn't resurrect them
  uint8_t removed_prefixes[MAX_SESSION_KEYS_RAM][PEER_KEY_PREFIX_SIZE];
  int removed_count;

  void touch(SessionKeyEntry* entry) {
    entry->last_used = ++lru_counter;
  }

public:
  SessionKeyPool() : count(0), lru_counter(0), evicted(false), removed_count(0) {
    memset(entries, 0, sizeof(entries));
    memset(removed_prefixes, 0, sizeof(removed_prefixes));
  }

  bool isFull() const { return count >= MAX_SESSION_KEYS_RAM; }

  // false while every record in flash is also in RAM (the usual case), ie. a miss in RAM is final
  bool mayBeInFlash() const { return evicted; }

  SessionKeyEntry* findByPrefix(const uint8_t* pub_key) {
    for (int i = 0; i < count; i++) {
      if (memcmp(entries[i].peer_pub_prefix, pub_key, PEER_KEY_PREFIX_SIZE) == 0) {
        touch(&entries[i]);
        return &entries[i];
      }
    }
    return nullptr;
  }

  // Lookup without updating LRU — use during save/merge to avoid perturbing eviction order
  bool hasPrefix(const uint8_t* pub_key) const {
    for (int i = 0; i < count; i++) {
      if (memcmp(entries[i].peer_pub_prefix, pub_key, PEER_KEY_PREFIX_SIZE) == 0) return true;
    }
    return false;
  }

  SessionKeyEntry* allocate(const uint8_t* pub_key) {
    // Check if already exists
    auto existing = findByPrefix(pub_key);
    if (existing) return existing;   // NOTE: returned as is, NOT cleared

    // Find free slot
    if (count < MAX_SESSION_KEYS_RAM) {
      auto e = &entries[count++];
      memset(e, 0, sizeof(*e));
      memcpy(e->peer_pub_prefix, pub_key, PEER_KEY_PREFIX_SIZE);
      touch(e);
      return e;
    }
    // Pool full — LRU eviction, skip INIT_SENT entries (ephemeral keys are RAM-only)
    int evict_idx = -1;
    uint32_t min_used = 0xFFFFFFFF;
    for (int i = 0; i < MAX_SESSION_KEYS_RAM; i++) {
      if (entries[i].state == SESSION_STATE_INIT_SENT) continue;
      if (entries[i].last_used < min_used) {
        min_used = entries[i].last_used;
        evict_idx = i;
      }
    }
    if (evict_idx < 0) evict_idx = 0;  // all INIT_SENT — shouldn't happen, fall back to [0]
    evicted = true;
    memset(&entries[evict_idx], 0, sizeof(entries[evict_idx]));
    memcpy(entries[evict_idx].peer_pub_prefix, pub_key, PEER_KEY_PREFIX_SIZE);
    touch(&entries[evict_idx]);
    return &entries[evict_idx];
  }

  void remove(const uint8_t* pub_key) {
    for (int i = 0; i < count; i++) {
      if (memcmp(entries[i].peer_pub_prefix, pub_key, PEER_KEY_PREFIX_SIZE) == 0) {
        // Track removed prefix for merge-save
        if (removed_count < MAX_SESSION_KEYS_RAM) {
          memcpy(removed_prefixes[removed_count++], entries[i].peer_pub_prefix, PEER_KEY_PREFIX_SIZE);
        }
        // Shift remaining entries down
        count--;
        for (int j = i; j < count; j++) {
          entries[j] = entries[j + 1];
        }
        memset(&entries[count], 0, sizeof(entries[count]));
        return;
      }
    }
  }

  bool isRemoved(const uint8_t* pub_key_prefix) const {
    for (int i = 0; i < removed_count; i++) {
      if (memcmp(removed_prefixes[i], pub_key_prefix, PEER_KEY_PREFIX_SIZE) == 0) return true;
    }
    return false;
  }

  void clearRemoved() { removed_count = 0; }

  int getCount() const { return count; }
  SessionKeyEntry* getByIdx(int idx) { return (idx >= 0 && idx < count) ? &entries[idx] : nullptr; }

  // Persistence — variable-length records:
  //   [pub_prefix:8][flags:1][nonce:2][session_key:32][prev_session_key:32 if flags & PREV_VALID]
  static int recordLen(const uint8_t* rec) {
    return (rec[REC_FLAGS] & SESSION_FLAG_PREV_VALID) ? SESSION_KEY_RECORD_SIZE : SESSION_KEY_RECORD_MIN_SIZE;
  }

  // Returns record length, or 0 if there is nothing to persist for this slot.
  // NOTE: an entry in INIT_SENT that holds a key (re-key in progress) IS persisted, that key is still in use
  int encodeRecord(int idx, uint8_t* rec) const {
    if (idx < 0 || idx >= count || !entries[idx].hasKey()) return 0;
    auto& e = entries[idx];
    memcpy(rec, e.peer_pub_prefix, PEER_KEY_PREFIX_SIZE);
    rec[REC_FLAGS] = (e.state == SESSION_STATE_DUAL_DECODE) ? SESSION_FLAG_PREV_VALID : 0;
    memcpy(&rec[REC_NONCE], &e.nonce_ceiling, 2);   // NOT the nonce: next boot starts from the ceiling
    memcpy(&rec[REC_KEY], e.session_key, SESSION_KEY_SIZE);
    if (rec[REC_FLAGS] & SESSION_FLAG_PREV_VALID) memcpy(&rec[REC_KEY + SESSION_KEY_SIZE], e.prev_session_key, SESSION_KEY_SIZE);
    return recordLen(rec);
  }

  bool applyRecord(const uint8_t* rec) {
    auto e = allocate(rec);
    if (!e) return false;
    memcpy(&e->nonce, &rec[REC_NONCE], 2);
    e->nonce_ceiling = e->nonce;
    memcpy(e->session_key, &rec[REC_KEY], SESSION_KEY_SIZE);
    memset(e->prev_session_key, 0, SESSION_KEY_SIZE);
    e->state = SESSION_STATE_ACTIVE;
    if (rec[REC_FLAGS] & SESSION_FLAG_PREV_VALID) {
      const uint8_t* prev = &rec[REC_KEY + SESSION_KEY_SIZE];
      for (int i = 0; i < SESSION_KEY_SIZE; i++) {   // never dual-decode with an all-zero prev key
        if (prev[i]) { e->state = SESSION_STATE_DUAL_DECODE; break; }
      }
      if (e->state == SESSION_STATE_DUAL_DECODE) memcpy(e->prev_session_key, prev, SESSION_KEY_SIZE);
    }
    e->sends_since_last_recv = 0;
    e->retries_left = 0;
    e->timeout_at = 0;
    memset(e->ephemeral_prv, 0, sizeof(e->ephemeral_prv));
    memset(e->ephemeral_pub, 0, sizeof(e->ephemeral_pub));
    return true;
  }
};

// Reads one variable-length record from an open file (rec must hold SESSION_KEY_RECORD_SIZE bytes).
// Returns its length, or 0 on EOF or a truncated record.
template <typename F> static int readSessionKeyRecord(F& f, uint8_t* rec) {
  if (f.read(rec, SESSION_KEY_RECORD_MIN_SIZE) != SESSION_KEY_RECORD_MIN_SIZE) return 0;
  if (rec[REC_FLAGS] & SESSION_FLAG_PREV_VALID) {
    if (f.read(&rec[SESSION_KEY_RECORD_MIN_SIZE], SESSION_KEY_SIZE) != SESSION_KEY_SIZE) return 0;
  }
  return SessionKeyPool::recordLen(rec);
}
