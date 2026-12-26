#include "OtaManager.h"
#include "OtaProtocol.h"
#include "MerkleTree.h"
#include "Multihash.h"
#include "OtaByteIO.h"
#include "OtaDebug.h"
#include <string.h>
#include <stdlib.h>   // malloc/free for the (transient) leaf-diff buffer

namespace mesh {
namespace ota {

void OtaManager::begin(uint32_t my_target_id, OtaSend send, void* ctx) {
  _target = my_target_id; _send = send; _ctx = ctx;
  _fstate = IDLE; _have = 0; _fbc = 0;
  _n_serve = 0; _n_src_obj = 0; _view0.valid = false; _srcv.valid = false; _fetch_served = false;
  for (uint8_t i = 0; i < 8; i++) _recent_blk[i] = NO_BLOCK;      // empty slot (never a real block index)
  _frozen = false; _bad_valid = false; _stall_n = 0; _stall_wait = 0; _pause_ticks = 0;
  _ps.active = false; freePresent();
  _sv_tokens = OTA_SERVE_BURST_MS; _sv_last_ms = _now_ms;
}

// ---------------- seeding policy: serve budget ----------------
//
// Serving is the expensive side of OTA (a 1 KB block is ~7 full-size packets), and every reply is a
// flood. A token bucket caps the airtime a node spends on it: it refills at serve_pct_effective() percent
// of wall time and holds at most OTA_SERVE_BURST_MS. A request arriving with the bucket empty is simply
// not answered — the fetcher's retry (backoff) or another holder covers it — and the beacon carries
// SEED_BUSY so fetchers stop preferring us. Without an airtime estimator (host tests) it is unlimited.

void OtaManager::refillBudget() {
  uint32_t el = (uint32_t)(_now_ms - _sv_last_ms);
  _sv_last_ms = _now_ms;
  uint64_t add = (uint64_t)el * serve_pct_effective() / 100;
  int64_t t = (int64_t)_sv_tokens + (int64_t)add;
  _sv_tokens = (t > OTA_SERVE_BURST_MS) ? OTA_SERVE_BURST_MS : (int32_t)t;
}

bool OtaManager::serveBusy() {
  if (!_airtime) return false;
  refillBudget();
  return _sv_tokens <= 0;
}

bool OtaManager::serveAllowed() { return _seed_mode != SEED_OFF && !serveBusy(); }

// One reply may overdraw the bucket (it is checked once per request, charged per packet), which keeps a
// multi-fragment answer whole instead of cutting it off mid-block.
void OtaManager::emitServe(const uint8_t* b, uint16_t n, bool flood) {
  if (!n) return;
  if (_airtime) _sv_tokens -= (int32_t)_airtime(_airtime_ctx, n);
  emit(b, n, flood);
}

bool OtaManager::forMe(const uint8_t* seeder) const {
  if ((seeder[0] | seeder[1] | seeder[2] | seeder[3]) == 0) return true;   // unaddressed = anyone
  return memcmp(seeder, _seeder_id, 4) == 0;
}

// ---------------- serve (multi-mota registry) ----------------
//
// A node offers a SET of mOTAs: its own firmware (view0) plus any external "folder" sources (OtaSource).
// Every fetch message carries the manifest_id, so a request dispatches to the matching ServeView via
// resolve() — view0 is resident; an external mota is (re)loaded on demand into _srcv. The catalog (what
// we advertise / answer OTA_QUERY with) is the lightweight _serve[] registry.

bool OtaManager::serve(const uint8_t* mota, uint32_t len) {
  _view0.valid = false;
  if (!mota_parse(mota, len, _view0.m)) return false;
  if (_view0.m.block_size() > OTA_MAX_BLOCK) return false;             // fetchers can't reassemble it
  _view0.mfl = (uint16_t)(_view0.m.leaves - _view0.m.manifest_start);  // contiguous container
  _view0.read = nullptr; _view0.read_ctx = nullptr;                    // payload is contiguous _view0.m.payload
  _view0.scratch = _scratch; _view0.scratch_sz = sizeof(_scratch);     // <=1024 blocks (RAM .mota is small)
  _view0.valid = true;
  registerSelfEntry();
  return true;
}

bool OtaManager::serve_self(const uint8_t* manifest, uint16_t mfl, const uint8_t* leaves,
                            uint32_t block_count, uint8_t* proof_scratch, uint32_t proof_scratch_sz,
                            ServeReadFn read, void* ctx) {
  _view0.valid = false;
  if (proof_scratch_sz < (uint64_t)block_count * 4) return false;   // proof-gen needs count*4 working bytes
  if (!mota_parse_manifest(manifest, mfl, _view0.m)) return false;  // fixed fields: root, image_hash, sizes
  if (_view0.m.block_size() > OTA_MAX_BLOCK || _view0.m.block_count != block_count) return false;
  _view0.m.manifest_start = manifest;
  _view0.m.leaves   = leaves;        // pre-computed, caller-owned (heap)
  _view0.m.payload  = nullptr;       // read on demand via `read`
  _view0.m.block_count = block_count;
  _view0.mfl = mfl; _view0.read = read; _view0.read_ctx = ctx;
  _view0.scratch = proof_scratch; _view0.scratch_sz = proof_scratch_sz;   // sized for our (large) image
  _view0.valid = true;
  registerSelfEntry();
  return true;
}

// (Re)build registry slot 0 from view0 (our own fw / RAM mota). Keeps any source entries in [1..].
void OtaManager::registerSelfEntry() {
  if (!_view0.valid) return;
  ServeEntry& e = _serve[0];
  memcpy(e.mid, _view0.m.merkle_root, 4);
  e.target_id = _view0.m.target_id; e.fw_version = _view0.m.fw_version;
  e.codec_id = _view0.m.codec_id; e.flags = _view0.m.flags; e.have_count = _view0.m.block_count;
  e.is_self = true; e.is_fetch = false; e.src = nullptr; e.src_idx = 0;
  if (_n_serve == 0) _n_serve = 1;
}

void OtaManager::unserve_self() {
  if (!_view0.valid) return;
  _view0.valid = false;
  refresh_sources();          // rebuilds the registry without entry 0
}

bool OtaManager::add_source(MotaSource* src) {
  if (!src || _n_src_obj >= OTA_MAX_SOURCE_OBJ) return false;
  _src_list[_n_src_obj++] = src;
  refresh_sources();
  return true;
}

void OtaManager::dropPendingServe() {
  if (_ps.active && _ps.src) _ps.src->read_abort();
  _ps.active = false;
}

// An asynchronous source read finished (or failed): answer the request that was waiting on it.
void OtaManager::service() {
  if (!_ps.active || _frozen) return;
  int r = _ps.src->read_poll();
  if (r == 0) return;
  _ps.active = false;
  if (r > 0) emitBlockData(_ps.mid, _ps.idx, _ps_buf, _ps.blen, _ps.mask);
}

// ---------------- fetch: RAM block-presence bitmap ----------------

void OtaManager::freePresent() { if (_present) { free(_present); _present = nullptr; } }

// Allocate the bitmap for the current geometry (_fbc). from_store=true rebuilds it from the staged
// leaves[] (a resumed fetch), reading them in bulk rather than one store read per block.
bool OtaManager::allocPresent(bool from_store) {
  freePresent();
  if (_fbc == 0) return false;
  _present = (uint8_t*)calloc((_fbc + 7) / 8, 1);
  if (!_present) return false;
  if (!from_store) return true;
  uint8_t buf[64 * 4];
  for (uint32_t i = 0; i < _fbc; ) {
    uint32_t n = _fbc - i; if (n > 64) n = 64;
    if (!_fetch->read(_floff + i * 4, buf, n * 4)) { freePresent(); return false; }
    for (uint32_t k = 0; k < n; k++) {
      const uint8_t* l = buf + k * 4;
      if (!(l[0] == 0xFF && l[1] == 0xFF && l[2] == 0xFF && l[3] == 0xFF)) markPresent(i + k);
    }
    i += n;
  }
  return true;
}

void OtaManager::refresh_sources() {
  dropPendingServe();                        // its source index may no longer mean the same mota
  uint8_t base = _view0.valid ? 1 : 0;       // entry 0 stays our own fw
  if (_view0.valid) registerSelfEntry();
  _n_serve = base;
  for (uint8_t s = 0; s < _n_src_obj; s++) {
    MotaSource* src = _src_list[s];
    if (!src) continue;
    uint8_t cnt = src->count();
    for (uint8_t i = 0; i < cnt && _n_serve < OTA_MAX_SERVE; i++) {
      MotaDesc d;
      if (!src->describe(i, d)) continue;
      if (serveEntryIndex(d.mid) >= 0) continue;             // already offered (e.g. our own fw in the folder)
      ServeEntry& e = _serve[_n_serve++];
      memcpy(e.mid, d.mid, 4);
      e.target_id = d.target_id; e.fw_version = d.fw_version;
      e.codec_id = d.codec_id; e.flags = d.flags; e.have_count = d.block_count;   // a folder mota is fully held
      e.is_self = false; e.is_fetch = false; e.src = src; e.src_idx = i; e.desc = d;
    }
  }
  // re-seed a completed download (epidemic spread) as one more served mota, backed by the fetch store
  if (_fetch_served && _n_serve < OTA_MAX_SERVE && serveEntryIndex(_fetch_desc.mid) < 0) {
    ServeEntry& e = _serve[_n_serve++];
    memcpy(e.mid, _fetch_desc.mid, 4);
    e.target_id = _fetch_desc.target_id; e.fw_version = _fetch_desc.fw_version;
    e.codec_id = _fetch_desc.codec_id; e.flags = _fetch_desc.flags; e.have_count = _fetch_desc.block_count;
    e.is_self = false; e.is_fetch = true; e.src = nullptr; e.src_idx = 0; e.desc = _fetch_desc;
  }
  _srcv.valid = false;                        // a loaded source view may now be stale; reloads on demand
}

void OtaManager::clear_sources() {
  dropPendingServe();
  _n_src_obj = 0; _srcv.valid = false;
  _n_serve = _view0.valid ? 1 : 0;
  if (_view0.valid) registerSelfEntry();
}

int OtaManager::serveEntryIndex(const uint8_t* mid) const {
  for (uint8_t i = 0; i < _n_serve; i++)
    if (memcmp(_serve[i].mid, mid, 4) == 0) return i;
  return -1;
}

OtaManager::ServeView* OtaManager::resolve(const uint8_t* mid) {
  if (_view0.valid && memcmp(mid, _view0.m.merkle_root, 4) == 0) return &_view0;
  if (_srcv.valid  && memcmp(mid, _srcv_mid, 4) == 0)             return &_srcv;
  int i = serveEntryIndex(mid);
  if (i < 0) return nullptr;
  if (_serve[i].is_self) return _view0.valid ? &_view0 : nullptr;
  return loadSource(_serve[i]) ? &_srcv : nullptr;
}

// Load an external mota into the on-demand _srcv: read its manifest-minus-leaves + leaves[] from the
// source into RAM, parse, and wire a payload reader that streams blocks from the source on REQ. (The
// payload itself is NOT held in RAM — only the small head + the leaves, <=4 KB for <=1024 blocks.)
bool OtaManager::loadSource(const ServeEntry& e) {
  const MotaDesc& d = e.desc;
  dropPendingServe();         // the link is one-transaction-at-a-time, and _srcv is about to change
  _srcv.valid = false;        // the buffers below are about to be overwritten: no stale view on failure
  if (d.leaves_off < 8) return false;
  if (e.is_fetch ? (_fetch == nullptr) : (e.src == nullptr)) return false;
  uint16_t mfl = (uint16_t)(d.leaves_off - 8);
  if (mfl == 0 || mfl > sizeof(_src_manifest)) return false;
  if (d.block_count == 0 || (uint64_t)d.block_count * 4 > OTA_PROOFGEN_SCRATCH) return false;
  // not resident: most nodes never serve an external mota, so this RAM is only taken on first use
  if (!_src_leaves && !(_src_leaves = (uint8_t*)malloc(OTA_PROOFGEN_SCRATCH))) return false;
  // read the manifest-minus-leaves + leaves[] from the backing — an external folder MotaSource, or (for a
  // completed download we re-seed) our own fetch store. Container offsets are absolute, so a store read
  // at the same offsets works identically.
  bool ok = e.is_fetch ? _fetch->read(8, _src_manifest, mfl)
                       : e.src->read(e.src_idx, 8, _src_manifest, mfl);
  if (!ok || !mota_parse_manifest(_src_manifest, mfl, _srcv.m)) return false;
  if (memcmp(_srcv.m.merkle_root, d.mid, 4) != 0) return false;       // descriptor/bytes disagree
  if (_srcv.m.block_count != d.block_count) return false;
  // a block is read into a fixed OTA_MAX_BLOCK buffer when served: refuse a container that says otherwise
  // (a folder may hold arbitrary files), and one whose descriptor disagrees with its own manifest.
  if (_srcv.m.block_size() > OTA_MAX_BLOCK || _srcv.m.payload_size != d.payload_size) return false;
  ok = e.is_fetch ? _fetch->read(d.leaves_off, _src_leaves, d.block_count * 4)
                  : e.src->read(e.src_idx, d.leaves_off, _src_leaves, d.block_count * 4);
  if (!ok) return false;
  _srcv.m.manifest_start = _src_manifest;
  _srcv.m.leaves   = _src_leaves;
  _srcv.m.payload  = nullptr;
  _srcv.mfl = mfl;
  _srcv_rdctx.src = e.is_fetch ? nullptr : e.src; _srcv_rdctx.idx = e.src_idx;
  _srcv_rdctx.payload_off = d.payload_off; _srcv_rdctx.store = e.is_fetch ? _fetch : nullptr;
  _srcv.read = srcReadTramp; _srcv.read_ctx = &_srcv_rdctx;
  _srcv.scratch = _scratch; _srcv.scratch_sz = sizeof(_scratch);
  memcpy(_srcv_mid, d.mid, 4);
  _srcv.valid = true;
  return true;
}

// ServeReadFn trampoline: payload-relative offset -> absolute read of the backing (external source or fetch store).
bool OtaManager::srcReadTramp(void* c, uint32_t off, uint8_t* buf, uint32_t len) {
  SrcReadCtx* x = (SrcReadCtx*)c;
  if (x->store) return x->store->read(x->payload_off + off, buf, len);
  return x->src->read(x->idx, x->payload_off + off, buf, len);
}

// After a download COMPLETEs, advertise + serve the staged container so this node re-seeds it to peers
// (epidemic spread: the origin seeds a few, they seed the next ring -> load on the origin is O(log N), not
// O(N)). The completed container has ALL blocks + leaves, so it serves DATA *and* proofs correctly. Re-uses
// the on-demand source view; serving is reactive + lowest-priority, so it never competes with real traffic.
void OtaManager::serveFetched() {
  if (!_fetch || _fstate != COMPLETE || _fbc == 0 || _floff < 8) return;
  uint16_t mfl = (uint16_t)(_floff - 8);
  if (mfl == 0 || mfl > sizeof(_src_manifest)) return;
  if ((uint64_t)_fbc * 4 > OTA_PROOFGEN_SCRATCH) return;     // proof-gen scratch caps re-seed at <=1024 blocks
  uint8_t head[MOTA_MFL];
  MotaManifest m;
  if (!mota_read_staged_manifest(*_fetch, head, m)) return;
  MotaDesc& d = _fetch_desc;
  memcpy(d.mid, _fid, 4);
  d.target_id = m.target_id; d.fw_version = m.fw_version; d.codec_id = m.codec_id; d.flags = m.flags;
  d.total_size = _ftotal; d.leaves_off = _floff; d.block_count = _fbc;
  d.payload_off = _fpoff; d.payload_size = _fpsize;
  _fetch_served = true;
  refresh_sources();        // add the fetch entry to the catalog; the set-digest change makes the next beacon advertise it
}

void OtaManager::unserveFetched() {
  if (!_fetch_served) return;
  _fetch_served = false;
  _srcv.valid = false;      // the loaded source view may be the fetch we're dropping
  refresh_sources();
}

// sha2-256:4 over the SORTED set of mids we serve — peers use it to tell if our offering changed. Sorting
// makes it canonical across nodes regardless of insert order; for a single mota it is mh4(mid) (unchanged).
void OtaManager::setDigest(uint8_t out[4]) const {
  if (_n_serve == 0) { memset(out, 0, 4); return; }
  uint8_t order[OTA_MAX_SERVE];
  for (uint8_t i = 0; i < _n_serve; i++) order[i] = i;
  for (uint8_t i = 1; i < _n_serve; i++) {                 // insertion sort by mid (n <= 12)
    uint8_t v = order[i]; int j = (int)i - 1;
    while (j >= 0 && memcmp(_serve[order[j]].mid, _serve[v].mid, 4) > 0) { order[j+1] = order[j]; j--; }
    order[j+1] = v;
  }
  uint8_t cat[OTA_MAX_SERVE * 4];
  for (uint8_t i = 0; i < _n_serve; i++) memcpy(cat + (uint32_t)i * 4, _serve[order[i]].mid, 4);
  mh4(out, cat, (size_t)_n_serve * 4);
}

void OtaManager::announce() {       // tiny per-node beacon (constant size, independent of how many mOTAs)
  if (_seed_mode == SEED_OFF || _frozen) return;   // fetch-only node: never advertise
  AdvMsg a;
  memcpy(a.seeder_id, _seeder_id, 4);
  a.n_motas = _n_serve;
  setDigest(a.set_digest);
  a.seed_flags = (_seed_mode == SEED_SUPER ? SEED_CLASS_SUPER : SEED_CLASS_NORMAL) | (serveBusy() ? SEED_BUSY : 0);
  uint8_t b[16];
  emit(b, encode_adv(b, sizeof(b), a), true);
}

// OTA_QUERY: two roles. (1) OVERHEAR-SUPPRESSION — any node that has a pending query for the same
// {source,digest} cancels it (someone else already asked; the broadcast HAVE is coming). (2) If the query
// is addressed to US, reply with our catalog (broadcast, tagged with our digest so every overhearer caches
// it). All served mOTAs matching filter_target are returned, fragmented if they exceed one packet.
void OtaManager::handleQuery(const uint8_t* m, uint16_t n) {
  QueryMsg q;
  if (!decode_query(m, n, q)) return;
  if (_pq_active && memcmp(_pq_seeder, q.seeder_id, 4) == 0 && memcmp(_pq_digest, q.set_digest, 4) == 0)
    _pq_active = false;                                      // (1) suppress our own pending query
  if (_n_serve == 0 || memcmp(q.seeder_id, _seeder_id, 4) != 0) return;   // (2) only WE answer queries to us
  if (!serveAllowed()) return;
  uint8_t dg[4]; setDigest(dg);
  uint8_t rowbuf[OTA_MAX_SERVE * OTA_HAVE_ROW_BYTES];
  uint8_t nm = 0;
  for (uint8_t i = 0; i < _n_serve; i++) {
    const ServeEntry& e = _serve[i];
    if (q.filter_target != 0 && q.filter_target != e.target_id) continue;
    uint8_t* row = rowbuf + (uint32_t)nm * OTA_HAVE_ROW_BYTES;
    memcpy(row, e.mid, 4);
    wr_u32le(row + 4, e.target_id); wr_u32le(row + 8, e.fw_version);
    row[12] = e.codec_id; row[13] = e.flags;
    uint32_t hc = e.have_count > 0xFFFFu ? 0xFFFFu : e.have_count;   // blocks we hold (awareness for fetchers)
    row[14] = (uint8_t)(hc & 0xFF); row[15] = (uint8_t)(hc >> 8);
    nm++;
  }
  const uint8_t per = (uint8_t)((MAX_PACKET_PAYLOAD - 12) / OTA_HAVE_ROW_BYTES);  // rows per HAVE fragment
  uint8_t ftotal = (uint8_t)((nm + per - 1) / per); if (ftotal == 0) ftotal = 1;
  for (uint8_t fi = 0; fi < ftotal; fi++) {
    uint8_t bse = (uint8_t)(fi * per);
    uint8_t cnt = (uint8_t)((nm - bse > per) ? per : (nm - bse));
    HaveMsg hv; memcpy(hv.seeder_id, _seeder_id, 4); memcpy(hv.set_digest, dg, 4);
    hv.frag_idx = fi; hv.frag_total = ftotal; hv.n_rows = cnt;
    hv.rows = cnt ? (rowbuf + (uint32_t)bse * OTA_HAVE_ROW_BYTES) : nullptr;
    uint8_t b[MAX_PACKET_PAYLOAD];
    emitServe(b, encode_have(b, sizeof(b), hv), true);             // broadcast: all neighbours cache it
  }
}

void OtaManager::handleGetManifest(const uint8_t* m, uint16_t n) {
  GetManifestMsg gm;
  if (!decode_get_manifest(m, n, gm)) return;
  if (!serveAllowed()) return;
  ServeView* v = resolve(gm.manifest_id);
  if (!v) return;
  // A signed v2 manifest (with hw_id[32]) exceeds one LoRa packet, so send it as fragments. Each carries
  // up to OTA_MF_FRAG manifest bytes; the client reassembles by frag_idx. Only the fragments requested in
  // want_mask are sent (0xFFFF = all), so a retry re-sends just the holes, not the whole manifest.
  uint32_t mfl = v->mfl;
  const uint8_t* src = v->m.manifest_start;
  uint8_t ftotal = (uint8_t)((mfl + OTA_MF_FRAG - 1) / OTA_MF_FRAG); if (ftotal == 0) ftotal = 1;
  for (uint8_t fi = 0; fi < ftotal; fi++) {
    if (!(gm.want_mask & (1u << fi))) continue;      // fetcher didn't ask for this manifest fragment
    uint32_t off = (uint32_t)fi * OTA_MF_FRAG;
    uint32_t fl = mfl - off; if (fl > OTA_MF_FRAG) fl = OTA_MF_FRAG;
    ManifestMsg mm;
    memcpy(mm.manifest_id, v->m.merkle_root, 4);
    mm.frag_idx = fi; mm.frag_total = ftotal;
    mm.bytes = src + off; mm.len = (uint16_t)fl;
    uint8_t b[MAX_PACKET_PAYLOAD];
    emitServe(b, encode_manifest(b, sizeof(b), mm));
  }
}

// Serve the target's merkle leaves[] in fragments (for a motatool folder-capture warm-start). Only the
// fragments set in want_mask are emitted, so a want_mask retry re-sends just the holes — never a full burst
// (same anti-deadlock rationale as OTA_MANIFEST). This is the only leaf-diff piece that runs on every node.
void OtaManager::handleGetLeaves(const uint8_t* m, uint16_t n) {
  GetLeavesMsg gl;
  if (!decode_get_leaves(m, n, gl)) return;
  if (!serveAllowed()) return;
  ServeView* v = resolve(gl.manifest_id);
  if (!v || !v->m.leaves) return;
  uint32_t leaves_len = v->m.block_count * 4;
  uint8_t ftotal = (uint8_t)((leaves_len + OTA_LEAVES_FRAG - 1) / OTA_LEAVES_FRAG); if (ftotal == 0) ftotal = 1;
  for (uint8_t fi = 0; fi < ftotal; fi++) {
    if (!(gl.want_mask & (1u << fi))) continue;      // fetcher didn't ask for this leaves fragment
    uint32_t off = (uint32_t)fi * OTA_LEAVES_FRAG;
    uint32_t fl = leaves_len - off; if (fl > OTA_LEAVES_FRAG) fl = OTA_LEAVES_FRAG;
    LeavesMsg lm;
    memcpy(lm.manifest_id, v->m.merkle_root, 4);
    lm.frag_idx = fi; lm.frag_total = ftotal;
    lm.bytes = v->m.leaves + off; lm.len = (uint16_t)fl;
    uint8_t b[MAX_PACKET_PAYLOAD];
    emitServe(b, encode_leaves(b, sizeof(b), lm));
  }
}

// Smallest mask covering `nf` fragments: bit k set for k in [0, nf). Caps at 16 (matches _reasm_mask and
// the manifest reassembly), which bounds a block at 16 fragments — our 1 KB blocks are 7.
static inline uint16_t frag_full_mask(uint32_t nf) {
  return (nf >= 16) ? 0xFFFFu : (uint16_t)((1u << nf) - 1);
}

// Emit one block's data as self-describing DATA fragments (frag_off); only the fragments whose bit is set
// in `want_mask` are sent (bit k = the slice at k*OTA_FRAG_DATA). The proof is fetched separately.
void OtaManager::emitBlockData(const uint8_t* mid, uint32_t idx, const uint8_t* data, uint32_t blen,
                               uint16_t want_mask) {
  uint32_t k = 0;
  for (uint32_t fo = 0; fo < blen; fo += OTA_FRAG_DATA, k++) {
    if (!(want_mask & (1u << k))) continue;         // fetcher didn't ask for this fragment
    uint32_t fl = (fo + OTA_FRAG_DATA <= blen) ? OTA_FRAG_DATA : (blen - fo);
    DataMsg dm;
    memcpy(dm.manifest_id, mid, 4);
    dm.block_idx = (uint16_t)idx; dm.frag_off = (uint16_t)fo;
    dm.data = data + fo; dm.data_len = (uint16_t)fl;
    uint8_t b[MAX_PACKET_PAYLOAD];
    emitServe(b, encode_data(b, sizeof(b), dm));
  }
}

// True if we recently overheard ANOTHER holder broadcast this block's DATA — so we should not re-serve it
// (avoids N sources duplicate-broadcasting one block; keeps OTA airtime minimal). See noteOverheardData().
bool OtaManager::recentlyServed(const uint8_t* mid, uint32_t blk) const {
  for (uint8_t i = 0; i < 8; i++)
    if (_recent_blk[i] == blk && memcmp(_recent_mid[i], mid, 4) == 0 &&
        (uint32_t)(_now_ms - _recent_at[i]) < OTA_SERVE_SUPPRESS_MS) return true;
  return false;
}

void OtaManager::noteOverheardData(const uint8_t* m, uint16_t n) {
  DataMsg dm;
  if (!decode_data(m, n, dm)) return;
  _recent_blk[_recent_i] = dm.block_idx; _recent_at[_recent_i] = _now_ms;
  memcpy(_recent_mid[_recent_i], dm.manifest_id, 4);
  _recent_i = (uint8_t)((_recent_i + 1) & 7);
}

void OtaManager::handleReq(const uint8_t* m, uint16_t n) {
  ReqMsg rq;
  if (!decode_req(m, n, rq)) return;
  uint32_t idx = rq.block_idx;
  if (!forMe(rq.seeder) || !serveAllowed()) return;  // meant for another holder / we're not serving now
  bool addressed = (rq.seeder[0] | rq.seeder[1] | rq.seeder[2] | rq.seeder[3]) != 0;   // named us (forMe passed)
  ServeView* v = resolve(rq.manifest_id);
  if (v) {                                          // serve a fully-held mota (own fw / folder / completed fetch)
    // unaddressed ("anyone"): skip if another holder just broadcast it — don't duplicate
    if (idx >= v->m.block_count || (!addressed && recentlyServed(rq.manifest_id, idx))) return;
    uint32_t bs = v->m.block_size();
    uint32_t off = idx * bs;
    uint32_t blen = (off + bs <= v->m.payload_size) ? bs : (v->m.payload_size - off);
    if (blen > OTA_MAX_BLOCK) return;               // (serve()/loadSource already refuse such a container)
    // A block held by an asynchronous source (host folder over serial/TCP) is read WITHOUT blocking:
    // start the read here, answer from service() when the bytes are in. One at a time — a request that
    // arrives meanwhile is dropped and simply retried by its fetcher.
    if (v == &_srcv && _srcv_rdctx.src && _srcv_rdctx.src->read_async()) {
      if (_ps.active) return;
      if (!_ps_buf && !(_ps_buf = (uint8_t*)malloc(OTA_MAX_BLOCK))) return;
      if (!_srcv_rdctx.src->read_start(_srcv_rdctx.idx, _srcv_rdctx.payload_off + off, _ps_buf, blen)) return;
      _ps.active = true; _ps.src = _srcv_rdctx.src;
      memcpy(_ps.mid, v->m.merkle_root, 4); _ps.idx = idx; _ps.blen = blen; _ps.mask = rq.want_mask;
      return;
    }
    uint8_t blk[OTA_MAX_BLOCK];
    const uint8_t* data;
    if (v->read) { if (!v->read(v->read_ctx, off, blk, blen)) return; data = blk; }
    else         { data = v->m.payload + off; }
    emitBlockData(v->m.merkle_root, idx, data, blen, rq.want_mask);
    return;
  }
  // Partial re-serve (swarm DURING the transfer): we're fetching this mid and already hold this block — serve
  // its requested DATA (not proofs; we may lack sibling leaves) from our staging store, so peers can source
  // from us, not only the origin. Reactive + lowest-priority, so real traffic is never impacted.
  if (_fetch && _fstate == FETCHING && memcmp(rq.manifest_id, _fid, 4) == 0) {
    if (addressed || idx >= _fbc || !blockPresent(idx) || recentlyServed(_fid, idx)) return;
    uint8_t blk[OTA_MAX_BLOCK];
    uint32_t blen = blockLen(idx);
    if (!_fetch->read(_fpoff + idx * _fbs, blk, blen)) return;
    emitBlockData(_fid, idx, blk, blen, rq.want_mask);
  }
}

void OtaManager::handleReqProof(const uint8_t* m, uint16_t n) {
  ReqProofMsg rp;
  if (!decode_req_proof(m, n, rp)) return;
  if (!forMe(rp.seeder) || !serveAllowed()) return;
  ServeView* v = resolve(rp.manifest_id);
  if (!v) return;
  if (rp.block_idx >= v->m.block_count) return;
  if ((uint64_t)v->m.block_count * 4 > v->scratch_sz) return;     // proof-gen needs block_count*4 scratch
  uint8_t proof[32 * 4];
  uint8_t np = merkle_gen_proof(v->m.leaves, v->m.block_count, rp.block_idx, v->scratch, proof);
  ProofMsg pm;
  memcpy(pm.manifest_id, v->m.merkle_root, 4);
  pm.block_idx = rp.block_idx; pm.n_proof = np; pm.proof = proof;
  uint8_t b[MAX_PACKET_PAYLOAD];
  emitServe(b, encode_proof(b, sizeof(b), pm));
}

// ---------------- fetch ----------------

// A tiny per-node BEACON: record the source; ask it for its catalog (OTA_QUERY) only when we're
// interested AND its set-digest is one we haven't catalogued yet (so a stable mesh is query-free).
void OtaManager::handleAdv(const uint8_t* m, uint16_t n) {
  AdvMsg a;
  if (!decode_adv(m, n, a)) return;
  bool have_sid = (_seeder_id[0] | _seeder_id[1] | _seeder_id[2] | _seeder_id[3]) != 0;
  if (have_sid && memcmp(a.seeder_id, _seeder_id, 4) == 0) return;   // our own beacon, re-flooded
  if (a.n_motas == 0) return;                                        // source offers nothing

  int slot = -1, lru = 0;                                            // find/insert the source (LRU evict)
  for (int i = 0; i < _n_src; i++) {
    if (memcmp(_sources[i].seeder, a.seeder_id, 4) == 0) { slot = i; break; }
    if ((uint32_t)(_now_ms - _sources[i].last_ms) > (uint32_t)(_now_ms - _sources[lru].last_ms)) lru = i;  // oldest (wrap-safe)
  }
  bool fresh = (slot < 0);
  if (fresh) { slot = (_n_src < OTA_MAX_SOURCES) ? _n_src++ : lru; _sources[slot] = Source{}; }
  Source& s = _sources[slot];
  bool changed = fresh || memcmp(s.digest, a.set_digest, 4) != 0;
  memcpy(s.seeder, a.seeder_id, 4); memcpy(s.digest, a.set_digest, 4);
  s.n_motas = a.n_motas; s.seed_flags = a.seed_flags; s.last_ms = _now_ms;
  if (changed) s.have_catalog = false;

  // interested = auto-fetch enabled, or a manual pull/want is pending. (Browsing queries via queryAll().)
  bool interested = (_autofetch != AUTOFETCH_OFF) || _have_desired_mid || _desired_target;
  if (interested && !s.have_catalog) scheduleQuery(a.seeder_id, a.set_digest);  // jittered + suppressible
}

// Schedule a catalog query after a random jitter (id ⊕ digest, so neighbours pick different delays). The
// node with the shortest jitter sends; the rest overhear that QUERY (or the broadcast HAVE) and suppress.
void OtaManager::scheduleQuery(const uint8_t* seeder, const uint8_t* digest) {
  if (_pq_active && memcmp(_pq_seeder, seeder, 4) == 0 && memcmp(_pq_digest, digest, 4) == 0) return;  // already pending
  memcpy(_pq_seeder, seeder, 4); memcpy(_pq_digest, digest, 4);
  uint32_t j = (rd_u32le(seeder) ^ rd_u32le(digest) ^ rd_u32le(_seeder_id)) % OTA_QUERY_SPREAD_MS;
  _pq_at = _now_ms + OTA_QUERY_MIN_MS + j;
  _pq_active = true;
}

void OtaManager::sendQuery(const uint8_t* seeder, const uint8_t* digest, uint32_t filter_target) {
  QueryMsg q; memcpy(q.seeder_id, seeder, 4); memcpy(q.set_digest, digest, 4); q.filter_target = filter_target;
  uint8_t b[16];
  emit(b, encode_query(b, sizeof(b), q), true);     // FLOODED so neighbours overhear it and suppress
}

// User-initiated browse (`ota neighbors`): ask every known source now (no jitter — infrequent + explicit).
void OtaManager::queryAll() { for (uint8_t i = 0; i < _n_src; i++) sendQuery(_sources[i].seeder, _sources[i].digest, 0); }

// A catalog reply: record each mOTA (deduped by mid; distinct-source count for the UI), and if a row
// matches our fetch interest (auto-fetch own-target, or a pending pull/want), begin fetching it.
void OtaManager::handleHave(const uint8_t* m, uint16_t n) {
  HaveMsg hv;
  if (!decode_have(m, n, hv)) return;
  bool have_sid = (_seeder_id[0] | _seeder_id[1] | _seeder_id[2] | _seeder_id[3]) != 0;
  if (have_sid && memcmp(hv.seeder_id, _seeder_id, 4) == 0) return;   // our own catalog
  // PASSIVE: any overheard HAVE marks its source catalogued + cancels a pending query for it (storm
  // suppression) — every node caches the rows below, even one that never queried.
  for (uint8_t i = 0; i < _n_src; i++)
    if (memcmp(_sources[i].seeder, hv.seeder_id, 4) == 0 && memcmp(_sources[i].digest, hv.set_digest, 4) == 0)
      _sources[i].have_catalog = true;
  if (_pq_active && memcmp(_pq_seeder, hv.seeder_id, 4) == 0 && memcmp(_pq_digest, hv.set_digest, 4) == 0)
    _pq_active = false;
  for (uint8_t r = 0; r < hv.n_rows && hv.rows; r++) {
    const uint8_t* row = hv.rows + (uint32_t)r * OTA_HAVE_ROW_BYTES;
    const uint8_t* mid = row;
    uint32_t target = rd_u32le(row + 4), fwver = rd_u32le(row + 8);
    uint8_t codec = row[12], flags = row[13];
    uint32_t have_count = rd_u16le(row + 14);   // this source's progress
    int slot = -1, lru = 0;                                           // upsert into the catalog (dedup by mid)
    for (int i = 0; i < _n_cat; i++) {
      if (memcmp(_catalog[i].mid, mid, 4) == 0) { slot = i; break; }
      if ((uint32_t)(_now_ms - _catalog[i].last_ms) > (uint32_t)(_now_ms - _catalog[lru].last_ms)) lru = i;
    }
    if (slot < 0) {
      slot = (_n_cat < OTA_MAX_CATALOG) ? _n_cat++ : lru;
      _catalog[slot] = CatRow{};
      memcpy(_catalog[slot].mid, mid, 4);
      memcpy(_catalog[slot].seeders[0], hv.seeder_id, 4);
      _catalog[slot].n_seeders = 1;
    } else {
      CatRow& cc = _catalog[slot];                                   // count DISTINCT sources (no double-count)
      bool known = false;
      for (uint8_t k = 0; k < cc.n_seeders; k++)
        if (memcmp(cc.seeders[k], hv.seeder_id, 4) == 0) { known = true; break; }
      if (!known && cc.n_seeders < OTA_CAT_SEEDERS) memcpy(cc.seeders[cc.n_seeders++], hv.seeder_id, 4);
    }
    CatRow& c = _catalog[slot];
    c.target_id = target; c.fw_version = fwver; c.codec = codec; c.flags = flags; c.last_ms = _now_ms;
    if (isSuper(hv.seeder_id)) c.has_super = true;
    if (have_count > c.have_max) c.have_max = have_count;             // best-known progress among sources
    if (wantRow(mid, target, codec, flags, fwver)) startFetch(mid, target);
  }
}

// The catalog row is an unauthenticated hint: it only decides whether asking for the manifest is worth it.
// The real gates run on the manifest itself (acceptManifest) before a single byte is staged.
bool OtaManager::wantRow(const uint8_t* mid, uint32_t target, uint8_t codec, uint8_t flags,
                         uint32_t fw_version) const {
  // one session at a time. A COMPLETE download stays put until the operator installs or cancels it — an
  // advert must never overwrite a finished (possibly about-to-be-installed) update.
  if (!_fetch || (_fstate != IDLE && _fstate != FAILED)) return false;
  if (!codecOk(codec)) return false;                                              // can't apply this codec
  if (_have_desired_mid)                                                          // manual pull of a specific mid
    return memcmp(mid, _desired_mid, 4) == 0 && (_desired_target == 0 || target == _desired_target);
  if (_desired_target) return target == _desired_target;                          // cross-target want (role switch)
  if (_autofetch == AUTOFETCH_OFF) return false;                                  // discover only
  if (target != _target) return false;                                            // auto-fetch = our own target
  if (_autofetch == AUTOFETCH_SIGNED && !(flags & MFLAG_SIGNED)) return false;    // signed-only policy
  if (fw_version <= _my_version) return false;                                    // never auto-downgrade / re-flash
  if (_bad_valid && memcmp(mid, _bad_mid, 4) == 0) return false;                  // already refused/failed
  return true;
}

bool OtaManager::isSuper(const uint8_t* seeder) const {
  for (uint8_t i = 0; i < _n_src; i++)
    if (memcmp(_sources[i].seeder, seeder, 4) == 0)
      return (_sources[i].seed_flags & SEED_CLASS_MASK) == SEED_CLASS_SUPER;
  return false;
}

// Who to address the next REQ / REQ_PROOF to. Every OTA packet is a flood, so an unaddressed request is
// answered by every holder in range; naming one keeps it to a single reply. Order: super seeders that are
// not busy, then the rest. Two tries at the chosen holder, a third to "anyone", then rotate to the next —
// so a silent/departed seeder costs two retries, not the transfer.
void OtaManager::pickSeeder(uint8_t out[4]) {
  memset(out, 0, 4);
  if (_stall_n % 3 == 2) return;                                   // fallback round: anyone
  const CatRow* row = nullptr;
  for (uint8_t i = 0; i < _n_cat; i++) if (memcmp(_catalog[i].mid, _fid, 4) == 0) { row = &_catalog[i]; break; }
  if (!row || row->n_seeders == 0) return;                         // unknown holders (e.g. resumed after boot)
  uint8_t order[OTA_CAT_SEEDERS]; uint8_t n = 0;
  for (uint8_t pass = 0; pass < 2; pass++)                         // pass 0: preferred, pass 1: the rest
    for (uint8_t k = 0; k < row->n_seeders; k++) {
      bool pref = false;
      for (uint8_t s = 0; s < _n_src; s++)
        if (memcmp(_sources[s].seeder, row->seeders[k], 4) == 0)
          pref = (_sources[s].seed_flags & SEED_CLASS_MASK) == SEED_CLASS_SUPER && !(_sources[s].seed_flags & SEED_BUSY);
      if (pref == (pass == 0)) order[n++] = k;
    }
  memcpy(out, row->seeders[order[(_stall_n / 3) % n]], 4);
}

void OtaManager::failFetch() {
  _fstate = FAILED;
  memcpy(_bad_mid, _fid, 4); _bad_valid = true;
  freeLeaves();
}

// Every gate a manifest must pass before we stage (or re-adopt) its container. The manifest is what the
// signature covers, so these are the first checks made on authenticated-able data (ADV/HAVE rows are hints).
bool OtaManager::acceptManifest(const MotaManifest& m) {
  if (!codecOk(m.codec_id)) return false;                          // can't apply this codec
  if (m.block_size() > OTA_MAX_BLOCK) return false;                // must fit the reassembly buffer
  if (_fmanual) {
    if (_desired_target && m.target_id != _desired_target) return false;   // not what the operator picked
  } else {
    if (m.target_id != _target) return false;                       // auto: our own target only
    if (m.fw_version <= _my_version) return false;                 // auto: newer only
    if (_autofetch == AUTOFETCH_SIGNED && !m.is_signed()) return false;
  }
  return !_mcheck || _mcheck(_mcheck_ctx, m, _fmanual);            // device policy: signature / hw / base
}

// All blocks are in and the leaves reduce to the root: commit, make sure the bytes really reached the
// backing store, then re-seed. `live` = finished just now over the air (announce it); false = re-adopted.
void OtaManager::completeFetch(bool live) {
  _fetch->finalize();
  if (!_fetch->ok()) { failFetch(); return; }
  _fstate = COMPLETE;
  serveFetched();
  if (live && _fetch_served) announce();                           // our offering changed: tell the mesh now
}

// Forget the block currently being reassembled / awaited (back to NO_BLOCK). Safe to call between blocks:
// the next DATA fragment re-derives the slice mask for whatever block it belongs to.
void OtaManager::clearReassembly() {
  _reasm_block = NO_BLOCK; _reasm_mask = 0; _reasm_need = 0; _awaiting_proof = false;
}

// De-sync the first REQ across the swarm: hold it a random fraction of OTA_REQ_SPREAD_MS so N nodes that
// just discovered the same mid don't burst-request block 0 in lockstep (loop() fires it once the hold
// elapses). Assumes the per-node RNG is already seeded; also forgets any peer-REQ note from a prior session.
void OtaManager::armFirstReqHold() {
  _req_hold_at = _now_ms + (rngNext() % OTA_REQ_SPREAD_MS);
  _peer_req_block = NO_BLOCK; _peer_req_at = 0;
}

// Begin (or resume) fetching a chosen mid: try a staged-partial resume first, else request the manifest.
void OtaManager::startFetch(const uint8_t* mid, uint32_t target, bool validate) {
  (void)target;
  if (!_fetch || _fstate == FETCHING || _fstate == WANT_MANIFEST || _fstate == WANT_LEAVES || _fstate == PAUSED) return;
  _fmanual = _have_desired_mid || _desired_target != 0;   // operator-requested vs auto-fetch (sets the gates)
  _stall_n = 0; _stall_wait = 0;
  _validate = validate;                          // motatool folder-capture warm-start (seed leaf-diff)
  // A validate pull is a FRESH seed capture, not a resume: the store already holds the seed's payload (not a
  // real partial), so never adopt it via resumeStaged — always re-begin and run the manifest→leaves→diff.
  if (!validate && resumeStaged(mid)) return;    // (non-validate) resume a partial container left in flash
  memcpy(_fid, mid, 4);
  seedBlockRng();                                // per-node block-pick/jitter sequence (distinct per node)
  _fstate = WANT_MANIFEST;
  _mf_total = 0; _mf_mask = 0; _mf_len = 0; _mf_retries = 0; _loop_last_mfmask = 0;   // fresh manifest reassembly
  GetManifestMsg gm; memcpy(gm.manifest_id, _fid, 4); gm.want_mask = 0xFFFF;   // first ask: send all fragments
  uint8_t b[16];
  emit(b, encode_get_manifest(b, sizeof(b), gm), false);
}

void OtaManager::handleManifest(const uint8_t* m, uint16_t n) {
  ManifestMsg mm;
  if (!decode_manifest(m, n, mm) || !_fetch) return;
  if (_fstate != WANT_MANIFEST || memcmp(mm.manifest_id, _fid, 4) != 0) return;
  if (mm.frag_total == 0 || mm.frag_total > OTA_MF_MAXFRAG || mm.frag_idx >= mm.frag_total) return;

  // reassemble the (possibly multi-fragment) manifest into _mf_buf; place fragment frag_idx at its offset
  uint32_t foff = (uint32_t)mm.frag_idx * OTA_MF_FRAG;
  if (foff + mm.len > sizeof(_mf_buf)) return;
  if (mm.frag_total != _mf_total) { _mf_total = mm.frag_total; _mf_mask = 0; _mf_len = 0; }  // (re)start
  memcpy(_mf_buf + foff, mm.bytes, mm.len);
  _mf_mask |= (uint16_t)(1u << mm.frag_idx);
  if (mm.frag_idx == mm.frag_total - 1) _mf_len = foff + mm.len;     // last fragment fixes the length
  uint16_t full = (mm.frag_total >= 16) ? 0xFFFF : (uint16_t)((1u << mm.frag_total) - 1);
  if (_mf_mask != full || _mf_len == 0) return;                     // wait until every fragment is in

  const uint8_t* mf = _mf_buf;                   // fully reassembled manifest-minus-leaves
  uint32_t mfl = _mf_len;
  // Parse with the one container parser (bounds: block_size_log2 <= 24, 1 <= block_count <= 0xFFFF) and
  // authenticate BEFORE staging: the manifest must be the content we asked for (its merkle_root IS the
  // id every later block is proven against) and pass every policy gate (target / version / signature+
  // allowlist / hardware / delta base). Anything else would stage attacker-chosen geometry into flash.
  MotaManifest pm;
  if (mfl != MOTA_MFL || !mota_parse_manifest(mf, mfl, pm)) { failFetch(); return; }
  if (memcmp(pm.merkle_root, _fid, 4) != 0) { failFetch(); return; }
  if (!acceptManifest(pm)) { failFetch(); return; }
  uint32_t payload_size = pm.payload_size;
  uint32_t bs = pm.block_size();
  uint32_t bc = pm.block_count;
  memcpy(_froot, pm.merkle_root, 4);

  uint32_t leaves_off = 8 + mfl;
  uint32_t payload_off = leaves_off + bc * 4;
  uint32_t total = payload_off + payload_size + 5;

  // Hand the store the parsed layout BEFORE begin(), so a partition-backed store (ESP32) can choose
  // placement and refuse an unfittable fetch up front: a FULL payload streams to the inactive slot,
  // a delta's whole container is staged together. (image_size at mf+11, is_full from flags at mf+1.)
  if (!_fetch->plan_layout(pm.is_full(), pm.image_size, payload_off, payload_size)) { failFetch(); return; }
  unserveFetched();   // the store is about to be overwritten by this new fetch — stop re-seeding the old one
  if (!_fetch->begin(total)) { failFetch(); return; }
  // declare the metadata extent so a flash store can pin it (leaves are written all transfer long)
  if (!_fetch->set_meta_size(payload_off)) { failFetch(); return; }
  uint8_t hdr[8];
  memcpy(hdr, MOTA_MAGIC, 4);
  wr_u32le(hdr + 4, total);
  if (!_fetch->write(0, hdr, 8) ||
      !_fetch->write(8, mf, mfl) ||
      !_fetch->write(total - 5, MOTA_TRAILER, 5)) { failFetch(); return; }

  _fflags = pm.flags;   // manifest flags (FULL/SIGNED) of the fetch in progress (auto-install gate)
  _fpoff = payload_off; _floff = leaves_off; _fpsize = payload_size; _fbc = bc; _fbs = bs;
  _ftotal = total; _have = 0;
  allocPresent(false);                           // nothing committed yet
  clearReassembly();                             // fresh transfer: drop any prior per-block state
  _loop_last_have = 0; _loop_last_mask = 0;
  if (_rng == 0) seedBlockRng();
  // Warm-start (folder-capture): if requested and the image is small enough for the fixed leaves bitmap,
  // bulk-fetch the target leaves and diff the seed already staged in the store; else just transfer normally.
  if (_validate && beginLeafDiff()) {
    OTA_DBG("OTA: WANT_LEAVES bc=%u (seed leaf-diff)\n", (unsigned)bc);
    return;
  }
  _fstate = FETCHING;
  armFirstReqHold();
  OTA_DBG("OTA: FETCHING bc=%u bs=%u total=%u\n", (unsigned)bc, (unsigned)bs, (unsigned)total);
}

// --- leaf-diff warm-start (fetcher side; motatool folder-capture only) -----------------------------

void OtaManager::freeLeaves() {
  if (_leaves_buf) { free(_leaves_buf); _leaves_buf = nullptr; }
  _lv_total = 0; _lv_mask = 0; _diffing = false; _diff_idx = 0;
}

// Enter WANT_LEAVES: allocate the target-leaves buffer and request them (bitmap-fragmented). Returns false
// — caller falls back to a normal full fetch — if the image is too big for the fixed uint16 leaves bitmap or
// the heap allocation fails. Called from handleManifest once geometry is known.
bool OtaManager::beginLeafDiff() {
  freeLeaves();
  if (_fbc == 0 || _fbc > OTA_DIFF_MAX_BLOCKS) return false;   // must fit the fixed want_mask (16 fragments)
  _leaves_buf = (uint8_t*)malloc((size_t)_fbc * 4);
  if (!_leaves_buf) return false;
  _lv_total = 0; _lv_mask = 0; _lv_retries = 0; _loop_last_lvmask = 0;
  _fstate = WANT_LEAVES;
  GetLeavesMsg gl; memcpy(gl.manifest_id, _fid, 4); gl.want_mask = 0xFFFF;   // first ask: all fragments
  uint8_t b[16];
  emit(b, encode_get_leaves(b, sizeof(b), gl), false);
  return true;
}

// Reassemble the target leaves[] (like the manifest), authenticate them against _froot, then diff the seed.
void OtaManager::handleLeaves(const uint8_t* m, uint16_t n) {
  LeavesMsg lv;
  if (!decode_leaves(m, n, lv) || !_fetch || !_leaves_buf) return;
  if (_fstate != WANT_LEAVES || memcmp(lv.manifest_id, _fid, 4) != 0) return;
  uint32_t leaves_len = _fbc * 4;
  uint8_t ftotal = (uint8_t)((leaves_len + OTA_LEAVES_FRAG - 1) / OTA_LEAVES_FRAG); if (ftotal == 0) ftotal = 1;
  if (lv.frag_total != ftotal || lv.frag_idx >= ftotal) return;
  uint32_t foff = (uint32_t)lv.frag_idx * OTA_LEAVES_FRAG;
  if (foff + lv.len > leaves_len) return;                       // slice out of range
  if (lv.frag_total != _lv_total) { _lv_total = lv.frag_total; _lv_mask = 0; }   // (re)start
  memcpy(_leaves_buf + foff, lv.bytes, lv.len);
  _lv_mask |= (uint16_t)(1u << lv.frag_idx);
  OTA_DBG("OTA: LEAVES rx frag=%u/%u len=%u mask=%04x\n",
          (unsigned)lv.frag_idx, (unsigned)lv.frag_total, (unsigned)lv.len, (unsigned)_lv_mask);
  uint16_t full = (ftotal >= 16) ? 0xFFFF : (uint16_t)((1u << ftotal) - 1);
  if (_lv_mask != full) return;                                 // wait for every fragment
  uint8_t root[4]; merkle_root(root, _leaves_buf, _fbc);        // authenticate the leaves against the manifest root
  if (memcmp(root, _froot, 4) != 0) {                           // can't trust them -> just fetch normally
    OTA_DBG("OTA: leaves root mismatch -> full fetch\n");
    freeLeaves(); _fstate = FETCHING; armFirstReqHold(); requestMissing(); return;
  }
  // leaves authenticated -> diff the seed against them a batch at a time in loop() (559 store reads must not
  // block the mesh loop / starve the radio / trip the watchdog). Stay WANT_LEAVES; diffStep() drives it.
  _diffing = true; _diff_idx = 0;
  OTA_DBG("OTA: leaves ok (root match); diffing seed...\n");
}

// Diff up to OTA_DIFF_BATCH seed blocks per call: every block whose seed bytes (already staged in the store
// payload) hash to the authenticated target leaf is marked present; the rest stay missing and are pulled over
// LoRa. When all blocks are diffed, continue as a normal FETCHING of the holes (or finalize if none differ).
void OtaManager::diffStep() {
  uint8_t blk[OTA_MAX_BLOCK];
  for (uint32_t k = 0; k < OTA_DIFF_BATCH && _diff_idx < _fbc; k++, _diff_idx++) {
    uint32_t blen = blockLen(_diff_idx);
    if (!_fetch->read(_fpoff + _diff_idx * _fbs, blk, blen)) continue;      // read fail -> leave missing
    uint8_t leaf[4]; merkle_leaf(leaf, blk, blen);
    if (memcmp(leaf, _leaves_buf + (size_t)_diff_idx * 4, 4) == 0 &&        // seed block == target block
        _fetch->write(_floff + _diff_idx * 4, _leaves_buf + (size_t)_diff_idx * 4, 4)) {
      markPresent(_diff_idx);
      _have++;
    }
  }
  if (_diff_idx < _fbc) return;                                            // more to diff on the next tick
  OTA_DBG("OTA: leaf-diff %u/%u already valid; fetching the rest\n", (unsigned)_have, (unsigned)_fbc);
  freeLeaves();                                                            // clears _diffing + frees the buffer
  if (_have >= _fbc) {                                                      // seed covered the whole image
    completeFetch(true);
    return;
  }
  _fstate = FETCHING; armFirstReqHold(); requestMissing();
}

bool OtaManager::resumeStaged(const uint8_t* want_mid) {
  if (!_fetch || _fstate == FETCHING || _fstate == WANT_MANIFEST) return false;
  if (!_fetch->reopen()) return false;                  // nothing persisted in the store
  uint32_t total = _fetch->staged_size();
  // read + parse the stored manifest to recompute the geometry (also checks it against the staged size)
  uint8_t mbuf[MOTA_MFL];
  MotaManifest m;
  if (!mota_read_staged_manifest(*_fetch, mbuf, m)) return false;
  if (want_mid && memcmp(m.merkle_root, want_mid, 4) != 0) return false;   // a different fw is staged
  if (!want_mid) _fmanual = false;                      // boot/blind re-adopt: judged by the auto-fetch gates
  if (!acceptManifest(m)) return false;                 // same gates as a fresh fetch (it may predate a policy)
  uint32_t bs = m.block_size();
  uint32_t bc = m.block_count;
  uint32_t leaves_off = 8 + MOTA_MFL;
  uint32_t payload_off = leaves_off + bc * 4;

  memcpy(_fid, m.merkle_root, 4);
  memcpy(_froot, m.merkle_root, 4);
  _fflags = m.flags;
  _fpoff = payload_off; _floff = leaves_off; _fpsize = m.payload_size; _fbc = bc; _fbs = bs;
  _ftotal = total;
  _have = 0;
  allocPresent(true);                                               // one bulk pass over the staged leaves
  for (uint32_t i = 0; i < bc; i++) if (blockPresent(i)) _have++;   // count blocks whose leaf survived
  clearReassembly();
  _loop_last_have = 0; _loop_last_mask = 0;
  OTA_DBG("OTA: RESUME have=%u/%u total=%u\n", (unsigned)_have, (unsigned)bc, (unsigned)total);

  if (_have >= bc) {                                  // already complete -> verify root + finalize
    if (bc * 4 <= sizeof(_scratch) && _fetch->read(_floff, _scratch, bc * 4)) {
      uint8_t root[4]; merkle_root(root, _scratch, bc);
      if (memcmp(root, _froot, 4) != 0) { failFetch(); return true; }
    }
    completeFetch(false);
    return true;
  }
  _fstate = FETCHING;                                 // resume fetching the holes
  _stall_n = 0; _stall_wait = 0;
  // De-sync the first REQ exactly like a fresh fetch, so a coordinated reboot (whole-site power-cycle)
  // doesn't make every resuming node REQ in lockstep.
  seedBlockRng();
  armFirstReqHold();
  _loop_last_have = _have; _loop_last_mask = _reasm_mask;   // "no progress yet" -> loop will request after the hold
  return true;
}

uint32_t OtaManager::blockLen(uint32_t i) const {
  uint32_t off = i * _fbs;
  return (off + _fbs <= _fpsize) ? _fbs : (_fpsize - off);
}

bool OtaManager::blockPresent(uint32_t i) const {
  if (_present) return (_present[i >> 3] >> (i & 7)) & 1;
  uint8_t leaf[4];
  if (!_fetch->read(_floff + i * 4, leaf, 4)) return false;
  return !(leaf[0]==0xFF && leaf[1]==0xFF && leaf[2]==0xFF && leaf[3]==0xFF);
}

void OtaManager::handleData(const uint8_t* m, uint16_t n) {
  DataMsg dm;
  if (!decode_data(m, n, dm) || !_fetch) return;
  if (_fstate != FETCHING || memcmp(dm.manifest_id, _fid, 4) != 0) return;
  if (dm.block_idx >= _fbc) return;
  if (blockPresent(dm.block_idx)) return;                   // already stored + verified
  uint32_t blen = blockLen(dm.block_idx);
  if (dm.frag_off % OTA_FRAG_DATA != 0) return;             // canonical FRAG_DATA-aligned slices only
  if (dm.frag_off >= blen) return;                          // slice out of the block
  // a slice is exactly OTA_FRAG_DATA bytes, or the block's tail: a short fragment would otherwise set its
  // bit and leave stale bytes behind it (the block then fails its proof and is fetched again)
  uint32_t want_len = (blen - dm.frag_off < OTA_FRAG_DATA) ? (blen - dm.frag_off) : OTA_FRAG_DATA;
  if (dm.data_len != want_len) return;
  if (dm.block_idx != _reasm_block) {                       // (re)start reassembly for this block
    _reasm_block = dm.block_idx; _reasm_mask = 0; _awaiting_proof = false;
    uint32_t nf = (blen + OTA_FRAG_DATA - 1) / OTA_FRAG_DATA;
    _reasm_need = (nf >= 16) ? 0xFFFF : (uint16_t)((1u << nf) - 1);
  }
  uint32_t kf = dm.frag_off / OTA_FRAG_DATA;
  if (kf >= 16) return;
  memcpy(_reasm_buf + dm.frag_off, dm.data, dm.data_len);
  _reasm_mask |= (uint16_t)(1u << kf);
  if (_reasm_mask != _reasm_need || _awaiting_proof) return;  // wait for all slices (or proof already asked)
  // block fully reassembled -> request its proof (data + proof are fetched separately)
  _awaiting_proof = true;
  ReqProofMsg rp; memcpy(rp.manifest_id, _fid, 4); rp.block_idx = (uint16_t)_reasm_block;
  pickSeeder(rp.seeder);
  uint8_t b[16]; emit(b, encode_req_proof(b, sizeof(b), rp), false);
}

void OtaManager::handleProof(const uint8_t* m, uint16_t n) {
  ProofMsg pm;
  if (!decode_proof(m, n, pm) || !_fetch) return;
  if (_fstate != FETCHING || memcmp(pm.manifest_id, _fid, 4) != 0) return;
  if (!_awaiting_proof || pm.block_idx != _reasm_block) return;   // not the block we're verifying
  uint32_t blen = blockLen(_reasm_block);
  if (!merkle_verify(_reasm_buf, blen, _reasm_block, pm.proof, pm.n_proof, _froot, _fbc)) {
    clearReassembly();                                                      // bad -> drop, re-fetch the block
    return;
  }
  // verified -> commit the payload block, then its leaf (the present marker). A write failure here means a
  // FOLDER destination's seeder link dropped mid-transfer: PAUSE (hold progress on the host, stop
  // requesting, do NOT fall back to RAM/flash). The block is left uncommitted (its leaf stays 0xFF), so on
  // reconnect resumeStaged() re-requests exactly it. (A flash store never fails these writes.)
  uint8_t leaf[4]; merkle_leaf(leaf, _reasm_buf, blen);
  if (!_fetch->write(_fpoff + (uint32_t)_reasm_block * _fbs, _reasm_buf, blen) ||
      !_fetch->write(_floff + (uint32_t)_reasm_block * 4, leaf, 4)) {
    _fstate = PAUSED; _pause_ticks = 0; clearReassembly(); return;
  }
  markPresent(_reasm_block);
  _have++;
  OTA_DBG("OTA: block %u OK  have=%u/%u\n", (unsigned)_reasm_block, (unsigned)_have, (unsigned)_fbc);
  clearReassembly();
  // periodically persist progress (meta/leaf page + open payload) so a reboot can resume (no-op for RAM);
  // cadence is runtime-tunable via `ota config checkpoint <N>` (0 = never)
  if (_checkpoint_blocks && _have % _checkpoint_blocks == 0) _fetch->checkpoint();
  if (_have < _fbc) { requestMissing(); return; }            // next block
  // all blocks present -> final root cross-check + finalize
  // (above the scratch size the per-block proofs already guaranteed integrity vs the root)
  if (_fbc * 4 <= sizeof(_scratch) && _fetch->read(_floff, _scratch, _fbc * 4)) {
    uint8_t root[4]; merkle_root(root, _scratch, _fbc);
    if (memcmp(root, _froot, 4) != 0) { failFetch(); return; }
  }
  completeFetch(true);                                               // commit + re-seed (epidemic spread)
  OTA_DBG("OTA: transfer %s\n", _fstate == COMPLETE ? "COMPLETE" : "FAILED(root)");
}

void OtaManager::requestMissing() {
  if (_fstate != FETCHING) return;
  // Per-block serial flow (split data/proof). If the current block's data is fully reassembled and we
  // are waiting on its proof, (re)send the proof request rather than re-fetching the data — this also
  // recovers from a lost PROOF reply.
  if (_awaiting_proof && _reasm_block != NO_BLOCK) {
    ReqProofMsg rp; memcpy(rp.manifest_id, _fid, 4); rp.block_idx = (uint16_t)_reasm_block;
    pickSeeder(rp.seeder);
    uint8_t b[16]; emit(b, encode_req_proof(b, sizeof(b), rp), false);
    OTA_DBG("OTA: REQ_PROOF block=%u (have=%u/%u)\n",
            (unsigned)_reasm_block, (unsigned)_have, (unsigned)_fbc);
    return;
  }
  // Otherwise request the DATA fragments of the next missing block. One block at a time keeps the
  // server's TX queue tiny so OTA never floods the mesh (docs/ota_protocol.md §8); a block's fragments
  // are self-describing (frag_off) so they may be served by ANY peer, BitTorrent-style.
  uint32_t start = pickMissingBlock();
  if (start >= _fbc) return;
  _req_start = start; _req_count = 1;
  // Ask only for fragments we still lack: the holes of the in-flight partial block (_reasm_need & ~mask),
  // or all fragments of a fresh block. A lost fragment then costs one fragment to re-fetch, not the whole
  // block — and the re-REQ can't collide with a multi-fragment burst (half-duplex) as before.
  uint32_t nf = (blockLen(start) + OTA_FRAG_DATA - 1) / OTA_FRAG_DATA;
  uint16_t need = frag_full_mask(nf);
  uint16_t have = (start == _reasm_block) ? _reasm_mask : 0;
  uint16_t want = (uint16_t)(need & ~have);
  if (want == 0) want = need;                       // safety: never send an empty request
  ReqMsg rq; memcpy(rq.manifest_id, _fid, 4);
  rq.block_idx = (uint16_t)start; rq.want_mask = want;
  pickSeeder(rq.seeder);
  uint8_t b[16];
  OTA_DBG("OTA: REQ block=%u want=%04x (have=%u/%u mask=%04x)\n",
          (unsigned)start, (unsigned)want, (unsigned)_have, (unsigned)_fbc, (unsigned)_reasm_mask);
  emit(b, encode_req(b, sizeof(b), rq), false);
}

// Choose which block to request next. Swarm-aware so N fetchers of the same mid spread their load instead
// of marching in lockstep on the same block:
//  - finish an in-flight partially-reassembled block first (don't waste received fragments);
//  - otherwise pick a RANDOM missing block (de-correlates fetchers -> they collectively pull different
//    blocks, and every broadcast DATA fills everyone's hole);
//  - skip a block a peer just REQ'd (its DATA is already coming over the air) unless it's all that's left.
// Returns _fbc if nothing to request.
uint32_t OtaManager::pickMissingBlock() {
  if (_fbc == 0) return _fbc;
  // (1) keep finishing a block we've already started reassembling (recover its lost fragments)
  if (_reasm_block < _fbc && !blockPresent(_reasm_block) && _reasm_mask != 0) return _reasm_block;
  // (2) count missing blocks
  uint32_t miss = 0;
  for (uint32_t i = 0; i < _fbc; i++) if (!blockPresent(i)) miss++;
  if (miss == 0) return _fbc;
  bool suppress = (_peer_req_block < _fbc) && ((uint32_t)(_now_ms - _peer_req_at) < OTA_REQ_SUPPRESS_MS);
  // (3) pick the k-th missing block (k from the per-node RNG), optionally skipping the peer-REQ'd one
  uint32_t k = rngNext() % miss;
  uint32_t seen = 0, chosen = _fbc, firstAny = _fbc;
  for (uint32_t i = 0; i < _fbc; i++) {
    if (blockPresent(i)) continue;
    if (firstAny == _fbc) firstAny = i;
    if (seen == k) { chosen = i; }
    seen++;
  }
  if (suppress && chosen == _peer_req_block) {          // pick a different missing block than the one in flight elsewhere
    for (uint32_t i = 0; i < _fbc; i++) {
      uint32_t j = (chosen + 1 + i) % _fbc;
      if (!blockPresent(j) && j != _peer_req_block) { chosen = j; break; }
    }
    // if the suppressed block is the ONLY one left, chosen stays == it (we still need it eventually)
  }
  return (chosen < _fbc) ? chosen : firstAny;
}

// Observe a peer's OTA_REQ for the mid we're fetching: its block's DATA is broadcast, so it will fill our
// hole too — note it so pickMissingBlock() spends our next REQ on a DIFFERENT block (swarm de-dup).
void OtaManager::noteOverheardReq(const uint8_t* m, uint16_t n) {
  if (_fstate != FETCHING) return;
  ReqMsg rq;
  if (!decode_req(m, n, rq) || memcmp(rq.manifest_id, _fid, 4) != 0) return;
  _peer_req_block = rq.block_idx;
  _peer_req_at = _now_ms;
}

void OtaManager::loop() {
  if (_frozen) return;
  // fire a scheduled catalog query once its jitter has elapsed (unless overhearing already suppressed it)
  if (_pq_active && (int32_t)(_now_ms - _pq_at) >= 0) {
    _pq_active = false;
    sendQuery(_pq_seeder, _pq_digest, 0);    // unfiltered: one broadcast HAVE serves everyone
  }
  if (_fstate == WANT_MANIFEST) {
    // Retry GET_MANIFEST ONLY when a tick passed with no new fragment — re-bursting every tick would congest
    // the link and burn the retry cap while fragments are still arriving (mirrors FETCHING + WANT_LEAVES).
    // Give up after a cap of stalled retries so an unreachable mid doesn't pin the single fetch slot forever.
    if (_mf_mask == _loop_last_mfmask) {
      if (++_mf_retries > OTA_MANIFEST_MAX_RETRY) { failFetch(); return; }
      GetManifestMsg gm; memcpy(gm.manifest_id, _fid, 4);
      // request only the manifest fragments still missing; 0xFFFF ("send all") until we know frag_total
      gm.want_mask = (_mf_total > 0) ? (uint16_t)(frag_full_mask(_mf_total) & ~_mf_mask) : 0xFFFF;
      if (gm.want_mask == 0) gm.want_mask = 0xFFFF;    // safety: never send an empty request
      uint8_t b[16];
      emit(b, encode_get_manifest(b, sizeof(b), gm), false);
    }
    _loop_last_mfmask = _mf_mask;
    return;
  }
  if (_fstate == WANT_LEAVES) {
    if (_diffing) { diffStep(); return; }   // leaves in — diff the seed a batch at a time (non-blocking)
    // Re-request ONLY when a whole tick passed with no new fragment — otherwise re-bursting the holes every
    // tick congests the link (and burns the retry cap) while fragments are still streaming in. On a stall,
    // ask for just the missing bitmap (anti-burst); give up (FAILED) after a cap of stalled retries.
    if (_lv_mask == _loop_last_lvmask) {
      if (++_lv_retries > OTA_LEAVES_MAX_RETRY) { failFetch(); return; }
      GetLeavesMsg gl; memcpy(gl.manifest_id, _fid, 4);
      gl.want_mask = (_lv_total > 0) ? (uint16_t)(frag_full_mask(_lv_total) & ~_lv_mask) : 0xFFFF;
      if (gl.want_mask == 0) gl.want_mask = 0xFFFF;    // safety: never send an empty request
      OTA_DBG("OTA: GET_LEAVES retry=%u want=%04x (mask=%04x/%u)\n",
              (unsigned)_lv_retries, (unsigned)gl.want_mask, (unsigned)_lv_mask, (unsigned)_lv_total);
      uint8_t b[16];
      emit(b, encode_get_leaves(b, sizeof(b), gl), false);
    }
    _loop_last_lvmask = _lv_mask;
    return;
  }
  // PAUSED = the destination (a host folder) stopped accepting writes. Try to pick it up again now and
  // then; a link that is still down fails fast, and the reconnect handler resumes immediately anyway.
  if (_fstate == PAUSED) {
    if (++_pause_ticks >= 20) {
      _pause_ticks = 0;
      uint8_t mid[4]; memcpy(mid, _fid, 4);
      bool manual = _fmanual;
      if (!resumeStaged(mid)) _fmanual = manual;
    }
    return;
  }
  if (_fstate != FETCHING) return;
  if ((int32_t)(_now_ms - _req_hold_at) < 0) return;   // swarm: initial random hold (de-sync N fetchers)
  // retry only when a whole tick passed with NO progress — neither a committed block nor a new fragment
  // of the in-flight block. This avoids re-request spam while a block's fragments are still streaming in.
  // Retries back off exponentially (immediate for the first few, then 2,4,8.. ticks, capped) so a fetch
  // whose seeder went away stops flooding the mesh with requests, and it FAILs after OTA_FETCH_MAX_STALL
  // of them. The staged partial stays in the store: a later pull/advert of the same mid resumes it.
  if (_have == _loop_last_have && _reasm_mask == _loop_last_mask) {
    if (_stall_wait) {
      _stall_wait--;
    } else if (_stall_n >= OTA_FETCH_MAX_STALL) {
      _fetch->checkpoint();
      failFetch();
      return;
    } else {
      requestMissing();
      _stall_n++;
      if (_stall_n > 6) { uint32_t w = 1u << (_stall_n - 6 > 7 ? 7 : _stall_n - 6); _stall_wait = (uint16_t)(w > 100 ? 100 : w); }
    }
  } else {
    _stall_n = 0; _stall_wait = 0;
  }
  _loop_last_have = _have;
  _loop_last_mask = _reasm_mask;
}

// ---------------- dispatch ----------------

void OtaManager::on_message(const uint8_t* msg, uint16_t len) {
  if (_frozen) return;
  switch (ota_msg_type(msg, len)) {
    case OTA_ADV:          handleAdv(msg, len); break;
    case OTA_QUERY:        handleQuery(msg, len); break;
    case OTA_HAVE:         handleHave(msg, len); break;
    case OTA_GET_MANIFEST: handleGetManifest(msg, len); break;
    case OTA_MANIFEST:     handleManifest(msg, len); break;
    case OTA_GET_LEAVES:   handleGetLeaves(msg, len); break;
    case OTA_LEAVES:       handleLeaves(msg, len); break;
    case OTA_REQ:          noteOverheardReq(msg, len); handleReq(msg, len); break;
    case OTA_DATA:         handleData(msg, len); noteOverheardData(msg, len); break;
    case OTA_REQ_PROOF:    handleReqProof(msg, len); break;
    case OTA_PROOF:        handleProof(msg, len); break;
    default: break;
  }
}

} // namespace ota
} // namespace mesh
