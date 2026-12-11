#include <gtest/gtest.h>
#include "helpers/SessionKeyPool.h"

static void fill(uint8_t* dest, uint8_t val, int len = SESSION_KEY_SIZE) { memset(dest, val, len); }

static bool isZero(const uint8_t* buf, int len = SESSION_KEY_SIZE) {
  for (int i = 0; i < len; i++) if (buf[i]) return false;
  return true;
}

static void makePubKey(uint8_t* dest, uint8_t first, uint8_t rest) {
  memset(dest, rest, PUB_KEY_SIZE);
  dest[0] = first;
}

// ── responder: installNewKey ─────────────────────────────────────────────────

TEST(SessionKeyEntry, FirstKey_GoesActive_WithoutPrevKey) {
  SessionKeyPool pool;
  uint8_t peer[PUB_KEY_SIZE], k1[SESSION_KEY_SIZE];
  makePubKey(peer, 0x11, 0xA0);
  fill(k1, 0x01);

  auto e = pool.allocate(peer);
  ASSERT_FALSE(e->hasKey());
  e->installNewKey(k1);

  // must NOT be DUAL_DECODE: there is no old key, an all-zero prev key would be accepted for decode
  EXPECT_EQ(SESSION_STATE_ACTIVE, e->state);
  EXPECT_TRUE(e->hasKey());
  EXPECT_EQ(0, memcmp(e->session_key, k1, SESSION_KEY_SIZE));
  EXPECT_TRUE(isZero(e->prev_session_key));
}

TEST(SessionKeyEntry, Rekey_KeepsOldKeyForDecode) {
  SessionKeyPool pool;
  uint8_t peer[PUB_KEY_SIZE], k1[SESSION_KEY_SIZE], k2[SESSION_KEY_SIZE];
  makePubKey(peer, 0x11, 0xA0);
  fill(k1, 0x01);
  fill(k2, 0x02);

  auto e = pool.allocate(peer);
  e->installNewKey(k1);
  e->installNewKey(k2);

  EXPECT_EQ(SESSION_STATE_DUAL_DECODE, e->state);
  EXPECT_EQ(0, memcmp(e->session_key, k2, SESSION_KEY_SIZE));
  EXPECT_EQ(0, memcmp(e->prev_session_key, k1, SESSION_KEY_SIZE));
  EXPECT_EQ(1, e->nonce);
}

TEST(SessionKeyEntry, InitRetry_KeepsConfirmedOldKey) {
  SessionKeyPool pool;
  uint8_t peer[PUB_KEY_SIZE], k1[SESSION_KEY_SIZE], k2[SESSION_KEY_SIZE], k3[SESSION_KEY_SIZE];
  makePubKey(peer, 0x11, 0xA0);
  fill(k1, 0x01);
  fill(k2, 0x02);
  fill(k3, 0x03);

  auto e = pool.allocate(peer);
  e->installNewKey(k1);   // confirmed key (ACTIVE)
  e->installNewKey(k2);   // INIT, the ACCEPT gets lost
  e->installNewKey(k3);   // INIT retry: the peer is still on k1, k2 was never used

  EXPECT_EQ(SESSION_STATE_DUAL_DECODE, e->state);
  EXPECT_EQ(0, memcmp(e->session_key, k3, SESSION_KEY_SIZE));
  EXPECT_EQ(0, memcmp(e->prev_session_key, k1, SESSION_KEY_SIZE));
}

TEST(SessionKeyEntry, Glare_PendingRekeyKeepsOldKey_AndDropsEphemeral) {
  SessionKeyPool pool;
  uint8_t peer[PUB_KEY_SIZE], k1[SESSION_KEY_SIZE], k2[SESSION_KEY_SIZE];
  makePubKey(peer, 0x11, 0xA0);
  fill(k1, 0x01);
  fill(k2, 0x02);

  auto e = pool.allocate(peer);
  e->installNewKey(k1);
  e->state = SESSION_STATE_INIT_SENT;   // our own re-key is pending
  fill(e->ephemeral_prv, 0x55, PRV_KEY_SIZE);
  e->installNewKey(k2);                 // ...and we accept the peer's INIT instead

  EXPECT_EQ(SESSION_STATE_DUAL_DECODE, e->state);
  EXPECT_EQ(0, memcmp(e->prev_session_key, k1, SESSION_KEY_SIZE));
  EXPECT_TRUE(isZero(e->ephemeral_prv, PRV_KEY_SIZE));
}

// ── nonce reservation ────────────────────────────────────────────────────────

TEST(SessionKeyEntry, Reserve_OnlyWhenCeilingReached) {
  SessionKeyPool pool;
  uint8_t peer[PUB_KEY_SIZE], k1[SESSION_KEY_SIZE];
  makePubKey(peer, 0x11, 0xA0);
  fill(k1, 0x01);

  auto e = pool.allocate(peer);
  e->installNewKey(k1);
  EXPECT_EQ(1 + NONCE_RESERVE, e->nonce_ceiling);
  EXPECT_FALSE(e->needsReserve(1));

  e->nonce = e->nonce_ceiling;          // all reserved nonces used
  EXPECT_FALSE(e->hasReserved(1));
  EXPECT_TRUE(e->needsReserve(1));
  EXPECT_EQ(1 + 2*NONCE_RESERVE, e->nonce_ceiling);
  EXPECT_TRUE(e->hasReserved(1));
}

TEST(SessionKeyEntry, Reserve_StopsAtEndOfRange) {
  SessionKeyPool pool;
  uint8_t peer[PUB_KEY_SIZE], k1[SESSION_KEY_SIZE];
  makePubKey(peer, 0x11, 0xA0);
  fill(k1, 0x01);

  auto e = pool.allocate(peer);
  e->installNewKey(k1);
  e->nonce = e->nonce_ceiling = 0xFFFE;
  EXPECT_TRUE(e->needsReserve(1));
  EXPECT_EQ(0xFFFF, e->nonce_ceiling);
  EXPECT_TRUE(e->hasReserved(1));
  EXPECT_FALSE(e->hasReserved(2));
  EXPECT_FALSE(e->needsReserve(2));     // must not ask for a flash write on every send
}

// ── persistence ──────────────────────────────────────────────────────────────

TEST(SessionKeyPool, Record_StoresCeiling_NotNonce) {
  SessionKeyPool pool;
  uint8_t peer[PUB_KEY_SIZE], k1[SESSION_KEY_SIZE], rec[SESSION_KEY_RECORD_SIZE];
  makePubKey(peer, 0x11, 0xA0);
  fill(k1, 0x01);

  auto e = pool.allocate(peer);
  e->installNewKey(k1);
  e->nonce = 10;
  ASSERT_EQ(SESSION_KEY_RECORD_MIN_SIZE, pool.encodeRecord(0, rec));

  // after a reset (of any kind) nonces 2..10 must not be used again
  SessionKeyPool loaded;
  ASSERT_TRUE(loaded.applyRecord(rec));
  auto l = loaded.findByPrefix(peer);
  ASSERT_NE(nullptr, l);
  EXPECT_EQ(1 + NONCE_RESERVE, l->nonce);
  EXPECT_EQ(l->nonce, l->nonce_ceiling);
  EXPECT_FALSE(l->hasReserved(1));      // has to reserve (and persist) before the next send
  EXPECT_EQ(SESSION_STATE_ACTIVE, l->state);
  EXPECT_EQ(0, memcmp(l->session_key, k1, SESSION_KEY_SIZE));
}

TEST(SessionKeyPool, Record_RoundTripsPrevKey) {
  SessionKeyPool pool;
  uint8_t peer[PUB_KEY_SIZE], k1[SESSION_KEY_SIZE], k2[SESSION_KEY_SIZE], rec[SESSION_KEY_RECORD_SIZE];
  makePubKey(peer, 0x11, 0xA0);
  fill(k1, 0x01);
  fill(k2, 0x02);

  auto e = pool.allocate(peer);
  e->installNewKey(k1);
  e->installNewKey(k2);
  ASSERT_EQ(SESSION_KEY_RECORD_SIZE, pool.encodeRecord(0, rec));

  SessionKeyPool loaded;
  ASSERT_TRUE(loaded.applyRecord(rec));
  auto l = loaded.findByPrefix(peer);
  ASSERT_NE(nullptr, l);
  EXPECT_EQ(SESSION_STATE_DUAL_DECODE, l->state);
  EXPECT_EQ(0, memcmp(l->prev_session_key, k1, SESSION_KEY_SIZE));
}

TEST(SessionKeyPool, Record_ZeroPrevKeyIsNotDualDecode) {
  uint8_t peer[PUB_KEY_SIZE], rec[SESSION_KEY_RECORD_SIZE];
  makePubKey(peer, 0x11, 0xA0);
  memset(rec, 0, sizeof(rec));
  memcpy(rec, peer, PEER_KEY_PREFIX_SIZE);
  rec[REC_FLAGS] = SESSION_FLAG_PREV_VALID;
  rec[REC_NONCE] = 5;
  fill(&rec[REC_KEY], 0x01);            // prev key left all zeroes

  SessionKeyPool loaded;
  ASSERT_TRUE(loaded.applyRecord(rec));
  EXPECT_EQ(SESSION_STATE_ACTIVE, loaded.findByPrefix(peer)->state);
}

TEST(SessionKeyPool, Record_NothingToPersistWithoutKey) {
  SessionKeyPool pool;
  uint8_t peer[PUB_KEY_SIZE], k1[SESSION_KEY_SIZE], rec[SESSION_KEY_RECORD_SIZE];
  makePubKey(peer, 0x11, 0xA0);
  fill(k1, 0x01);

  auto e = pool.allocate(peer);
  e->state = SESSION_STATE_INIT_SENT;   // first negotiation pending
  EXPECT_EQ(0, pool.encodeRecord(0, rec));

  e->installNewKey(k1);
  e->state = SESSION_STATE_INIT_SENT;   // re-key pending: the key is still in use
  EXPECT_EQ(SESSION_KEY_RECORD_MIN_SIZE, pool.encodeRecord(0, rec));
}

// ── peer matching ────────────────────────────────────────────────────────────

TEST(SessionKeyPool, PeersSharing4BytePrefix_GetSeparateEntries) {
  SessionKeyPool pool;
  uint8_t a[PUB_KEY_SIZE], b[PUB_KEY_SIZE];
  makePubKey(a, 0x11, 0xA0);
  makePubKey(b, 0x11, 0xA0);
  b[4] ^= 0xFF;                         // same first 4 bytes

  auto ea = pool.allocate(a);
  auto eb = pool.allocate(b);
  EXPECT_NE(ea, eb);
  EXPECT_EQ(ea, pool.findByPrefix(a));
  EXPECT_EQ(eb, pool.findByPrefix(b));
}

TEST(SessionKeyPool, MayBeInFlash_OnlyAfterEviction) {
  SessionKeyPool pool;
  uint8_t peer[PUB_KEY_SIZE];
  for (int i = 0; i < MAX_SESSION_KEYS_RAM; i++) {
    makePubKey(peer, 0x20 + i, 0xA0);
    pool.allocate(peer);
  }
  EXPECT_FALSE(pool.mayBeInFlash());
  makePubKey(peer, 0x60, 0xA0);
  pool.allocate(peer);                  // evicts the least recently used
  EXPECT_TRUE(pool.mayBeInFlash());
  EXPECT_EQ(MAX_SESSION_KEYS_RAM, pool.getCount());
}

// ── nonce split for peers with equal 1-byte hashes ───────────────────────────

TEST(AeadNonceStep, DifferentHashes_UseEveryNonce) {
  uint8_t a[PUB_KEY_SIZE], b[PUB_KEY_SIZE];
  makePubKey(a, 0x11, 0xA0);
  makePubKey(b, 0x22, 0xA0);
  EXPECT_EQ(1, aeadNonceStep(1, a, b));
  EXPECT_EQ(1, aeadNonceStep(2, a, b));
}

TEST(AeadNonceStep, EqualHashes_TwoSidesNeverShareANonce) {
  uint8_t a[PUB_KEY_SIZE], b[PUB_KEY_SIZE];
  makePubKey(a, 0x11, 0xA0);
  makePubKey(b, 0x11, 0xB0);            // same 1-byte hash, b > a

  uint16_t na = 1, nb = 1;              // both start from 1, as with a new session key
  for (int i = 0; i < 50; i++) {
    na += aeadNonceStep(na, a, b);
    nb += aeadNonceStep(nb, b, a);
    EXPECT_EQ(0, na & 1);               // lower key: even
    EXPECT_EQ(1, nb & 1);               // higher key: odd
  }
  EXPECT_EQ(2*50, na);                  // one nonce in two is skipped, none are repeated
  EXPECT_EQ(1 + 2*50, nb);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
