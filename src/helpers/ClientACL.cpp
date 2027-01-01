#include "ClientACL.h"
#include <MeshCore.h>
#include <SHA256.h>
#include <ed_25519.h>

static File openWrite(FILESYSTEM* _fs, const char* filename) {
  #if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
    _fs->remove(filename);
    return _fs->open(filename, FILE_O_WRITE);
  #elif defined(RP2040_PLATFORM)
    return _fs->open(filename, "w");
  #else
    return _fs->open(filename, "w", true);
  #endif
}

static File openRead(FILESYSTEM* fs, const char* filename) {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  return fs->open(filename, FILE_O_READ);
#elif defined(RP2040_PLATFORM)
  return fs->open(filename, "r");
#else
  return fs->open(filename, "r", false);
#endif
}

// The nonce and session key files are replaced by writing a '.tmp' file and renaming it, so a power cut
// during a save can't lose the previous contents. If the rename didn't happen, the '.tmp' file is used.
static bool replaceFile(FILESYSTEM* fs, const char* tmp_name, const char* filename) {
  fs->remove(filename);   // SPIFFS won't rename over an existing file
  return fs->rename(tmp_name, filename);
}

// finish an interrupted replaceFile(), must be called before the '.tmp' file is overwritten
static void recoverFile(FILESYSTEM* fs, const char* tmp_name, const char* filename) {
  if (!fs->exists(filename) && fs->exists(tmp_name)) fs->rename(tmp_name, filename);
}

static File openReadOrTmp(FILESYSTEM* fs, const char* filename, const char* tmp_name) {
  File file = openRead(fs, filename);
  if (!file) file = openRead(fs, tmp_name);
  return file;
}

void ClientACL::load(FILESYSTEM* fs, const mesh::LocalIdentity& self_id) {
  _fs = fs;
  _self_pub = self_id.pub_key;
  num_clients = 0;
  if (_fs->exists("/s_contacts")) {
  #if defined(RP2040_PLATFORM)
    File file = _fs->open("/s_contacts", "r");
  #else
    File file = _fs->open("/s_contacts");
  #endif
    if (file) {
      bool full = false;
      while (!full) {
        ClientInfo c;
        uint8_t pub_key[32];
        uint8_t unused[2];

        memset(&c, 0, sizeof(c));

        bool success = (file.read(pub_key, 32) == 32);
        success = success && (file.read((uint8_t *) &c.permissions, 1) == 1);
        success = success && (file.read((uint8_t *) &c.extra.room.sync_since, 4) == 4);
        success = success && (file.read(unused, 2) == 2);
        success = success && (file.read((uint8_t *)&c.out_path_len, 1) == 1);
        success = success && (file.read(c.out_path, 64) == 64);
        success = success && (file.read(c.shared_secret, PUB_KEY_SIZE) == PUB_KEY_SIZE); // will be recalculated below

        if (!success) break; // EOF

        c.id = mesh::Identity(pub_key);
        self_id.calcSharedSecret(c.shared_secret, pub_key);  // recalculate shared secrets in case our private key changed
        if (num_clients < MAX_CLIENTS) {
          clients[num_clients++] = c;
        } else {
          full = true;
        }
      }
      file.close();
    }
  }
}

void ClientACL::save(FILESYSTEM* fs, bool (*filter)(ClientInfo*)) {
  _fs = fs;
  File file = openWrite(_fs, "/s_contacts");
  if (file) {
    uint8_t unused[2];
    memset(unused, 0, sizeof(unused));

    for (int i = 0; i < num_clients; i++) {
      auto c = &clients[i];
      if (c->permissions == 0 || c->shared_login || (filter && !filter(c))) continue;    // skip deleted/transient entries, or by filter function

      bool success = (file.write(c->id.pub_key, 32) == 32);
      success = success && (file.write((uint8_t *) &c->permissions, 1) == 1);
      success = success && (file.write((uint8_t *) &c->extra.room.sync_since, 4) == 4);
      success = success && (file.write(unused, 2) == 2);
      success = success && (file.write((uint8_t *)&c->out_path_len, 1) == 1);
      success = success && (file.write(c->out_path, 64) == 64);
      success = success && (file.write(c->shared_secret, PUB_KEY_SIZE) == PUB_KEY_SIZE);

      if (!success) break; // write failed
    }
    file.close();
  }
}

bool ClientACL::clear() {
  if (!_fs) return false; // no filesystem, nothing to clear
  if (_fs->exists("/s_contacts")) {
    _fs->remove("/s_contacts");
  }
  memset(clients, 0, sizeof(clients));
  num_clients = 0;
  return true;
}

ClientInfo* ClientACL::getClient(const uint8_t* pubkey, int key_len) {
  for (int i = 0; i < num_clients; i++) {
    if (memcmp(pubkey, clients[i].id.pub_key, key_len) == 0) return &clients[i];  // already known
  }
  return NULL;  // not found
}

ClientInfo* ClientACL::putClient(const mesh::Identity& id, uint8_t init_perms, bool shared_login) {
  uint32_t min_time = 0xFFFFFFFF, min_unsaved_time = 0xFFFFFFFF;
  ClientInfo* oldest = NULL;
  ClientInfo* oldest_unsaved = NULL;
  for (int i = 0; i < num_clients; i++) {
    if (id.matches(clients[i].id)) return &clients[i];  // already known
    if (clients[i].isAdmin()) continue;
    if ((clients[i].permissions == 0 || clients[i].shared_login) && clients[i].last_activity < min_unsaved_time) {
      oldest_unsaved = &clients[i];
      min_unsaved_time = oldest_unsaved->last_activity;
    }
    if (clients[i].last_activity < min_time) {
      oldest = &clients[i];
      min_time = oldest->last_activity;
    }
  }

  ClientInfo* c;
  if (num_clients < MAX_CLIENTS) {
    c = &clients[num_clients++];
  } else {
    c = oldest_unsaved ? oldest_unsaved : (shared_login ? NULL : oldest);  // evict unsaved entries first, shared logins never evict saved ones
    if (c == NULL) return NULL; // every entry is an admin (or saved), so don't evict
  }
  int idx = c - clients;
  memset(c, 0, sizeof(*c));
  c->permissions = init_perms;
  c->shared_login = shared_login;
  c->id = id;
  c->out_path_len = OUT_PATH_UNKNOWN;
  // The shared secret with a client never changes, so if it was here before (evicted, or a guest from before
  // a reboot) its nonces must continue from where they were. Only an unknown client gets a random start.
  if (!loadNonceFromFlash(id.pub_key, &c->aead_nonce) && _rng) {
    c->aead_nonce = (uint16_t)_rng->nextInt(NONCE_INITIAL_MIN, NONCE_INITIAL_MAX + 1);
  }
  nonce_ceiling[idx] = c->aead_nonce;
  return c;
}

uint16_t ClientACL::nextAeadNonceFor(const ClientInfo& client) {
  int idx = &client - clients;
  if (idx < 0 || idx >= num_clients) return 0;
  if (!(client.flags & CONTACT_FLAG_AEAD)) return 0;   // use ECB

  uint8_t step = aeadNonceStep(client.aead_nonce, _self_pub, client.id.pub_key);
  if (client.aead_nonce > 0xFFFF - step) {   // exhausted (use ECB)
    client.aead_nonce = 0xFFFF;
    return 0;
  }
  if ((uint32_t)client.aead_nonce + step > nonce_ceiling[idx]) {   // next nonce is not covered by flash yet, reserve some more
    uint16_t prev = nonce_ceiling[idx];
    nonce_ceiling[idx] = (client.aead_nonce > 0xFFFF - NONCE_RESERVE) ? 0xFFFF : client.aead_nonce + NONCE_RESERVE;
    if (!saveNonces()) {
      nonce_ceiling[idx] = prev;
      return 0;
    }
  }
  client.aead_nonce += step;
  return client.aead_nonce;
}

bool ClientACL::loadNonceFromFlash(const uint8_t* prefix, uint16_t* nonce) {
  if (!_fs) return false;
  File file = openReadOrTmp(_fs, "/s_nonces2", "/s_nonces2.tmp");
  if (!file) return false;
  bool found = false;
  uint8_t rec[NONCE_RECORD_SIZE];
  while (!found && file.read(rec, NONCE_RECORD_SIZE) == NONCE_RECORD_SIZE) {
    found = (memcmp(rec, prefix, PEER_KEY_PREFIX_SIZE) == 0);
  }
  file.close();
  if (found) memcpy(nonce, &rec[PEER_KEY_PREFIX_SIZE], 2);
  return found;
}

void ClientACL::loadNonces() {
  if (!_fs) return;
  if (_fs->exists("/s_nonces")) _fs->remove("/s_nonces");         // files from test builds, with 4 byte key prefixes
  if (_fs->exists("/s_sess_keys")) _fs->remove("/s_sess_keys");

  File file = openReadOrTmp(_fs, "/s_nonces2", "/s_nonces2.tmp");
  if (file) {
    uint8_t rec[NONCE_RECORD_SIZE];
    while (file.read(rec, NONCE_RECORD_SIZE) == NONCE_RECORD_SIZE) {
      uint16_t nonce;
      memcpy(&nonce, &rec[PEER_KEY_PREFIX_SIZE], 2);
      for (int i = 0; i < num_clients; i++) {
        if (memcmp(clients[i].id.pub_key, rec, PEER_KEY_PREFIX_SIZE) == 0) {
          clients[i].aead_nonce = nonce;   // continue from the ceiling, lower values may have been used
          break;
        }
      }
    }
    file.close();
  }
  for (int i = 0; i < num_clients; i++) {
    if (clients[i].aead_nonce == 0 && _rng) {   // nothing in flash for this client
      clients[i].aead_nonce = (uint16_t)_rng->nextInt(NONCE_INITIAL_MIN, NONCE_INITIAL_MAX + 1);
    }
    nonce_ceiling[i] = clients[i].aead_nonce;
  }
}

bool ClientACL::saveNonces() {
  if (!_fs) return false;
  recoverFile(_fs, "/s_nonces2.tmp", "/s_nonces2");
  File file = openWrite(_fs, "/s_nonces2.tmp");
  if (!file) return false;

  bool success = true;
  for (int i = 0; success && i < num_clients; i++) {
    uint8_t rec[NONCE_RECORD_SIZE];
    memcpy(rec, clients[i].id.pub_key, PEER_KEY_PREFIX_SIZE);
    memcpy(&rec[PEER_KEY_PREFIX_SIZE], &nonce_ceiling[i], 2);
    success = (file.write(rec, NONCE_RECORD_SIZE) == NONCE_RECORD_SIZE);
  }
  // keep the records of clients that are no longer in the table (most recently forgotten come first)
  File old = openRead(_fs, "/s_nonces2");
  if (old) {
    uint8_t rec[NONCE_RECORD_SIZE];
    int num_kept = 0;
    while (success && num_kept < NONCE_MAX_ORPHANS && old.read(rec, NONCE_RECORD_SIZE) == NONCE_RECORD_SIZE) {
      if (getClient(rec, PEER_KEY_PREFIX_SIZE)) continue;
      success = (file.write(rec, NONCE_RECORD_SIZE) == NONCE_RECORD_SIZE);
      num_kept++;
    }
    old.close();
  }
  file.close();
  return success && replaceFile(_fs, "/s_nonces2.tmp", "/s_nonces2");
}

bool ClientACL::applyPermissions(const mesh::LocalIdentity& self_id, const uint8_t* pubkey, int key_len, uint8_t perms) {
  ClientInfo* c;
  if ((perms & PERM_ACL_ROLE_MASK) == PERM_ACL_GUEST) {  // guest role is not persisted in contacts
    if (key_len < 1) return false;   // an empty prefix would match (and delete) the first entry
    c = getClient(pubkey, key_len);
    if (c == NULL) return false;   // partial pubkey not found

    removeSessionKey(c->id.pub_key);  // also remove session key if any

    num_clients--;   // delete from contacts[]
    int i = c - clients;
    while (i < num_clients) {
      clients[i] = clients[i + 1];
      nonce_ceiling[i] = nonce_ceiling[i + 1];
      i++;
    }
    memset(&clients[num_clients], 0, sizeof(ClientInfo));
  } else {
    if (key_len < PUB_KEY_SIZE) return false;   // need complete pubkey when adding/modifying

    mesh::Identity id(pubkey);
    c = putClient(id, 0);
    if (c == NULL) return false; // couldn't put client

    c->permissions = perms;  // update their permissions
    c->shared_login = false;
    self_id.calcSharedSecret(c->shared_secret, pubkey);
  }
  return true;
}

// --- Session key support (Phase 2) ---

int ClientACL::handleSessionKeyInit(const ClientInfo* client, uint32_t sender_timestamp, const uint8_t* ephemeral_pub_A, uint8_t* reply_buf, mesh::RNG* rng) {
  auto existing = findSessionKey(client->id.pub_key);
  // a replayed INIT would make us switch to a key the client doesn't have
  // (the caller's own timestamp check doesn't survive a reboot, and not every caller rejects an equal timestamp)
  if (existing && sender_timestamp <= existing->last_init_timestamp) return 0;

  // 1. Generate ephemeral keypair B
  uint8_t seed[SEED_SIZE];
  rng->random(seed, SEED_SIZE);
  uint8_t ephemeral_pub_B[PUB_KEY_SIZE];
  uint8_t ephemeral_prv_B[PRV_KEY_SIZE];
  ed25519_create_keypair(ephemeral_pub_B, ephemeral_prv_B, seed);
  memset(seed, 0, SEED_SIZE);

  // 2. Compute ephemeral_secret via X25519
  uint8_t ephemeral_secret[PUB_KEY_SIZE];
  ed25519_key_exchange(ephemeral_secret, ephemeral_pub_A, ephemeral_prv_B);
  memset(ephemeral_prv_B, 0, PRV_KEY_SIZE);

  // 3. Derive session_key = HMAC-SHA256(static_shared_secret, ephemeral_secret)
  uint8_t new_session_key[SESSION_KEY_SIZE];
  {
    SHA256 sha;
    sha.resetHMAC(client->shared_secret, PUB_KEY_SIZE);
    sha.update(ephemeral_secret, PUB_KEY_SIZE);
    sha.finalizeHMAC(client->shared_secret, PUB_KEY_SIZE, new_session_key, SESSION_KEY_SIZE);
  }
  memset(ephemeral_secret, 0, PUB_KEY_SIZE);

  // 4. Store in pool (new key active; a confirmed old key, if any, stays valid for decode)
  auto entry = allocateSessionKey(client->id.pub_key);
  if (!entry) {
    memset(new_session_key, 0, SESSION_KEY_SIZE);
    return 0;
  }

  entry->installNewKey(new_session_key);
  entry->last_init_timestamp = sender_timestamp;
  memset(new_session_key, 0, SESSION_KEY_SIZE);

  // 5. Persist immediately
  saveSessionKeys();

  // 6. Write ephemeral_pub_B to reply
  memcpy(reply_buf, ephemeral_pub_B, PUB_KEY_SIZE);
  return PUB_KEY_SIZE;
}

const uint8_t* ClientACL::getSessionKey(const uint8_t* pub_key) {
  auto entry = findSessionKey(pub_key);
  if (entry && (entry->state == SESSION_STATE_ACTIVE || entry->state == SESSION_STATE_DUAL_DECODE)) {
    return entry->session_key;
  }
  return nullptr;
}

const uint8_t* ClientACL::getPrevSessionKey(const uint8_t* pub_key) {
  auto entry = findSessionKey(pub_key);
  if (entry && entry->state == SESSION_STATE_DUAL_DECODE) {
    return entry->prev_session_key;
  }
  return nullptr;
}

// Returns the session key entry to encrypt with, or NULL if the static secret should be used.
// With 'reserve', makes sure the next nonce is covered by flash first.
SessionKeyEntry* ClientACL::usableSessionKey(const ClientInfo& client, bool reserve) {
  auto entry = findSessionKey(client.id.pub_key);
  if (!entry) return nullptr;
  uint8_t step = aeadNonceStep(entry->nonce, _self_pub, client.id.pub_key);
  if (entry->nonce > 0xFFFF - step) entry->nonce = 0xFFFF;   // exhausted
  if ((entry->state != SESSION_STATE_ACTIVE && entry->state != SESSION_STATE_DUAL_DECODE)
      || entry->sends_since_last_recv >= SESSION_KEY_STALE_THRESHOLD
      || entry->nonce >= 65535) {
    return nullptr;
  }
  if (reserve) {
    uint16_t prev = entry->nonce_ceiling;
    if (entry->needsReserve(step) && !saveSessionKeys()) entry->nonce_ceiling = prev;
  }
  return entry->hasReserved(step) ? entry : nullptr;
}

// NOTE: always call this BEFORE getEncryptionNonce(). This reserves the nonce, that one consumes it.
const uint8_t* ClientACL::getEncryptionKey(const ClientInfo& client) {
  auto entry = usableSessionKey(client, true);
  return entry ? entry->session_key : client.shared_secret;
}

uint16_t ClientACL::getEncryptionNonce(const ClientInfo& client) {
  auto entry = usableSessionKey(client, false);
  if (entry) {
    entry->nonce += aeadNonceStep(entry->nonce, _self_pub, client.id.pub_key);
    if (entry->sends_since_last_recv < 255) entry->sends_since_last_recv++;
    return entry->nonce;
  }
  entry = findSessionKey(client.id.pub_key);
  // Progressive fallback: keep incrementing counter even when not using session key
  // (not for a key that has simply run out of nonces: that says nothing about whether the client is still there)
  if (entry && entry->nonce < 0xFFFF && entry->sends_since_last_recv < 255) {
    entry->sends_since_last_recv++;
    if (entry->sends_since_last_recv >= SESSION_KEY_ABANDON_THRESHOLD) {
      int idx = &client - clients;
      if (idx >= 0 && idx < num_clients)
        clients[idx].flags &= ~CONTACT_FLAG_AEAD;
      removeSessionKey(client.id.pub_key);
      saveSessionKeys();
      return 0;  // ECB
    }
    if (entry->sends_since_last_recv >= SESSION_KEY_ECB_THRESHOLD) {
      return 0;  // ECB
    }
  }
  return nextAeadNonceFor(client);
}

void ClientACL::onSessionConfirmed(const uint8_t* pub_key) {
  auto entry = findSessionKey(pub_key);
  if (entry) {
    if (entry->state == SESSION_STATE_DUAL_DECODE) {
      memset(entry->prev_session_key, 0, SESSION_KEY_SIZE);
      entry->state = SESSION_STATE_ACTIVE;
      saveSessionKeys();
    }
    entry->sends_since_last_recv = 0;
  }
}

// --- Peer-index forwarding helpers ---

ClientInfo* ClientACL::resolveClient(int peer_idx, const int* matching_indexes) {
  int i = matching_indexes[peer_idx];
  if (i >= 0 && i < num_clients) return &clients[i];
  return nullptr;
}

uint16_t ClientACL::peerNextAeadNonce(int peer_idx, const int* matching_indexes) {
  auto* c = resolveClient(peer_idx, matching_indexes);
  return c ? nextAeadNonceFor(*c) : 0;
}

const uint8_t* ClientACL::peerSessionKey(int peer_idx, const int* matching_indexes) {
  auto* c = resolveClient(peer_idx, matching_indexes);
  return c ? getSessionKey(c->id.pub_key) : nullptr;
}

const uint8_t* ClientACL::peerPrevSessionKey(int peer_idx, const int* matching_indexes) {
  auto* c = resolveClient(peer_idx, matching_indexes);
  return c ? getPrevSessionKey(c->id.pub_key) : nullptr;
}

void ClientACL::peerSessionKeyDecryptSuccess(int peer_idx, const int* matching_indexes) {
  auto* c = resolveClient(peer_idx, matching_indexes);
  if (c) onSessionConfirmed(c->id.pub_key);
}

const uint8_t* ClientACL::peerEncryptionKey(int peer_idx, const int* matching_indexes, const uint8_t* fallback) {
  auto* c = resolveClient(peer_idx, matching_indexes);
  return c ? getEncryptionKey(*c) : fallback;
}

uint16_t ClientACL::peerEncryptionNonce(int peer_idx, const int* matching_indexes) {
  auto* c = resolveClient(peer_idx, matching_indexes);
  return c ? getEncryptionNonce(*c) : 0;
}

// --- Flash-backed session key wrappers ---

bool ClientACL::loadSessionKeyRecordFromFlash(const uint8_t* prefix, uint8_t* rec) {
  if (!_fs) return false;
  File f = openReadOrTmp(_fs, "/s_sess_keys2", "/s_sess_keys2.tmp");
  if (!f) return false;
  bool found = false;
  while (!found && readSessionKeyRecord(f, rec) > 0) {
    found = (memcmp(rec, prefix, PEER_KEY_PREFIX_SIZE) == 0);
  }
  f.close();
  return found;
}

SessionKeyEntry* ClientACL::findSessionKey(const uint8_t* pub_key) {
  auto entry = session_keys.findByPrefix(pub_key);
  if (entry) return entry;

  // Cache miss — try flash, but only if there can be more in flash than in RAM. Most peers have no session
  // key at all, and this is called for every packet sent to, and every candidate sender of, such a peer.
  if (!session_keys.mayBeInFlash()) return nullptr;
  uint8_t rec[SESSION_KEY_RECORD_SIZE];
  if (!loadSessionKeyRecordFromFlash(pub_key, rec)) return nullptr;

  // Save dirty evictee before overwriting
  if (session_keys.isFull() && _session_keys_dirty) {
    saveSessionKeys();
  }
  session_keys.applyRecord(rec);
  return session_keys.findByPrefix(pub_key);
}

SessionKeyEntry* ClientACL::allocateSessionKey(const uint8_t* pub_key) {
  auto entry = findSessionKey(pub_key);
  if (entry) return entry;

  // Not found anywhere — save dirty evictee before allocating
  if (session_keys.isFull() && _session_keys_dirty) {
    saveSessionKeys();
  }
  return session_keys.allocate(pub_key);
}

void ClientACL::removeSessionKey(const uint8_t* pub_key) {
  session_keys.remove(pub_key);
  _session_keys_dirty = true;
}

void ClientACL::loadSessionKeys() {
  if (!_fs) return;
  File file = openReadOrTmp(_fs, "/s_sess_keys2", "/s_sess_keys2.tmp");
  if (!file) return;
  uint8_t rec[SESSION_KEY_RECORD_SIZE];
  while (readSessionKeyRecord(file, rec) > 0) {
    session_keys.applyRecord(rec);
  }
  file.close();
}

// Merges the records in flash (for peers not in the RAM pool) with the RAM pool, one record at a time.
bool ClientACL::saveSessionKeys() {
  if (!_fs) return false;
  uint8_t rec[SESSION_KEY_RECORD_SIZE];
  int len;
  recoverFile(_fs, "/s_sess_keys2.tmp", "/s_sess_keys2");

  // 1. count what will be written, so the oldest flash-only records can be dropped at the cap
  int total = 0;
  for (int i = 0; i < session_keys.getCount(); i++) {
    if (session_keys.encodeRecord(i, rec) > 0) total++;
  }
  File rf = openRead(_fs, "/s_sess_keys2");
  if (rf) {
    while (readSessionKeyRecord(rf, rec) > 0) {
      if (!session_keys.hasPrefix(rec) && !session_keys.isRemoved(rec)) total++;
    }
    rf.close();
  }
  int num_to_drop = total - MAX_SESSION_KEYS_FLASH;

  // 2. write merged file: kept flash-only records first, then the RAM pool
  File wf = openWrite(_fs, "/s_sess_keys2.tmp");
  if (!wf) return false;
  bool success = true;
  rf = openRead(_fs, "/s_sess_keys2");
  if (rf) {
    while (success && (len = readSessionKeyRecord(rf, rec)) > 0) {
      if (session_keys.hasPrefix(rec) || session_keys.isRemoved(rec)) continue;
      if (num_to_drop-- > 0) continue;
      success = (wf.write(rec, len) == len);
    }
    rf.close();
  }
  for (int i = 0; success && i < session_keys.getCount(); i++) {
    len = session_keys.encodeRecord(i, rec);
    if (len > 0) success = (wf.write(rec, len) == len);
  }
  wf.close();
  memset(rec, 0, sizeof(rec));
  if (!success || !replaceFile(_fs, "/s_sess_keys2.tmp", "/s_sess_keys2")) return false;

  _session_keys_dirty = false;
  session_keys.clearRemoved();
  return true;
}
