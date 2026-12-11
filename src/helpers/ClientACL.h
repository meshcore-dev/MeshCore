#pragma once

#include <Arduino.h>   // needed for PlatformIO
#include <Mesh.h>
#include <helpers/IdentityStore.h>
#include <helpers/SessionKeyPool.h>

#define PERM_ACL_ROLE_MASK     3   // lower 2 bits
#define PERM_ACL_GUEST         0
#define PERM_ACL_READ_ONLY     1
#define PERM_ACL_READ_WRITE    2
#define PERM_ACL_ADMIN         3

#define OUT_PATH_UNKNOWN  0xFF

struct ClientInfo {
  mesh::Identity id;
  uint8_t permissions;
  uint8_t flags;                    // transient — includes CONTACT_FLAG_AEAD
  mutable uint16_t aead_nonce;      // last used per-peer AEAD nonce (persisted in /s_nonces). 0xFFFF = exhausted
  uint8_t out_path_len;
  uint8_t out_path[MAX_PATH_SIZE];
  uint8_t shared_secret[PUB_KEY_SIZE];
  uint32_t last_timestamp;   // by THEIR clock  (transient)
  uint32_t last_req_timestamp;
  uint32_t last_activity;    // by OUR clock    (transient)
  bool shared_login;         // logged in with a guest or read-only password, never saved (transient)
  union  {
    struct {
      uint32_t sync_since;  // sync messages SINCE this timestamp (by OUR clock)
      uint32_t pending_ack;
      uint32_t push_post_timestamp;
      unsigned long ack_timeout;
      uint8_t  push_failures;
    } room;
    struct {
      uint32_t expiry_timestamp;  // epoch seconds
      uint32_t push_tag;
      uint16_t scope_region_id;  // scope to use when sending telemetry to this client/subscriber
      uint8_t  min_deltas_len;
      uint8_t  min_deltas[14];  // LPP encoded
      uint8_t  prev_telem[14];  // LPP encoded
    } sensor;
  } extra;

  bool isAdmin() const { return (permissions & PERM_ACL_ROLE_MASK) == PERM_ACL_ADMIN; }
};

#ifndef MAX_CLIENTS
  #define MAX_CLIENTS           32
#endif

class ClientACL {
  FILESYSTEM* _fs;
  ClientInfo clients[MAX_CLIENTS];
  int num_clients;

  // Nonce persistence state (parallel to clients[]): highest nonce covered by what's in flash
  uint16_t nonce_ceiling[MAX_CLIENTS];
  bool _session_keys_dirty;
  mesh::RNG* _rng;
  const uint8_t* _self_pub;   // our own public key (set by load())

  // Session key pool (Phase 2)
  SessionKeyPool session_keys;

public:
  ClientACL() {
    memset(clients, 0, sizeof(clients));
    memset(nonce_ceiling, 0, sizeof(nonce_ceiling));
    num_clients = 0;
    _session_keys_dirty = false;
    _rng = NULL;
    _self_pub = NULL;
  }
  void load(FILESYSTEM* _fs, const mesh::LocalIdentity& self_id);
  void save(FILESYSTEM* _fs, bool (*filter)(ClientInfo*)=NULL);
  bool clear();

  ClientInfo* getClient(const uint8_t* pubkey, int key_len);
  ClientInfo* putClient(const mesh::Identity& id, uint8_t init_perms, bool shared_login=false);  // returns NULL if table is full and all entries are admins (or saved, if shared_login)
  bool applyPermissions(const mesh::LocalIdentity& self_id, const uint8_t* pubkey, int key_len, uint8_t perms);

  int getNumClients() const { return num_clients; }
  ClientInfo* getClientByIdx(int idx) { return &clients[idx]; }
  int getSessionKeyCount() const { return session_keys.getCount(); }

  // AEAD nonce persistence
  void setRNG(mesh::RNG* rng) { _rng = rng; }
  uint16_t nextAeadNonceFor(const ClientInfo& client);
  void loadNonces();   // call after load() and setRNG()
  bool saveNonces();

  // Session key support (Phase 2)
  int handleSessionKeyInit(const ClientInfo* client, uint32_t sender_timestamp, const uint8_t* ephemeral_pub_A, uint8_t* reply_buf, mesh::RNG* rng);
  const uint8_t* getSessionKey(const uint8_t* pub_key);
  const uint8_t* getPrevSessionKey(const uint8_t* pub_key);
  const uint8_t* getEncryptionKey(const ClientInfo& client);
  uint16_t getEncryptionNonce(const ClientInfo& client);
  void onSessionConfirmed(const uint8_t* pub_key);
  bool isSessionKeysDirty() const { return _session_keys_dirty; }
  void loadSessionKeys();
  bool saveSessionKeys();

private:
  // Flash-backed session key wrappers
  SessionKeyEntry* findSessionKey(const uint8_t* pub_key);
  SessionKeyEntry* usableSessionKey(const ClientInfo& client, bool reserve);
  SessionKeyEntry* allocateSessionKey(const uint8_t* pub_key);
  void removeSessionKey(const uint8_t* pub_key);
  bool loadNonceFromFlash(const uint8_t* pub_key_prefix, uint16_t* nonce);
  bool loadSessionKeyRecordFromFlash(const uint8_t* pub_key_prefix, uint8_t* rec);  // rec: SESSION_KEY_RECORD_SIZE

public:

  // Peer-index forwarding helpers for server-side Mesh overrides.
  // These resolve peer_idx → ClientInfo via matching_indexes[], then delegate
  // to the corresponding method above.  Eliminates repeated boilerplate in
  // repeater/room/sensor examples.
  ClientInfo* resolveClient(int peer_idx, const int* matching_indexes);
  uint16_t peerNextAeadNonce(int peer_idx, const int* matching_indexes);
  const uint8_t* peerSessionKey(int peer_idx, const int* matching_indexes);
  const uint8_t* peerPrevSessionKey(int peer_idx, const int* matching_indexes);
  void peerSessionKeyDecryptSuccess(int peer_idx, const int* matching_indexes);
  const uint8_t* peerEncryptionKey(int peer_idx, const int* matching_indexes, const uint8_t* fallback);
  uint16_t peerEncryptionNonce(int peer_idx, const int* matching_indexes);
};
