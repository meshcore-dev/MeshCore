#include "OtaApply.h"
#include "OtaFormat.h"
#include "MotaContainer.h"
#include "Identity.h"
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

#if defined(ESP32_PLATFORM)
  #include <SHA256.h>            // rweather streaming SHA-256 (for hashing the slot in chunks)
  #include "esp_ota_ops.h"
  #include "esp_partition.h"
  #include "esp_system.h"
  extern "C" {
    #include "detools/detools.h" // vendored detools 0.53.0 embeddable decoder (CRLE-only build)
  }
  #if defined(OTA_FLASH_STORE)
    #include "OtaStoreFlashEsp32.h"   // flash-staged container (delta patch / full image in the slot)
    #include "OtaSelf.h"              // SelfFwInfo / ota_self_firmware (running-image base_hash gate)
  #endif
  // Arduino-ESP32 confirms a freshly OTA'd image inside initArduino() — before any of our code has proven
  // the firmware works — unless this (weak) hook says "later". We confirm from the mesh loop instead
  // (ota_confirm_running_image), so an image that crash-loops at boot is rolled back by the bootloader.
  extern "C" bool verifyRollbackLater() { return true; }
#elif defined(NRF52_PLATFORM)
  #include "OtaVerify.h"
  #include "OtaSelf.h"
  #include "OtaFlashLayout_nrf52.h"
  #include "OtaBlInfo.h"            // read the bootloader capability marker before arming an apply
  #include "flash/flash_nrf5x.h"  // Adafruit core internal-flash driver (has its own extern "C")
  #include "nrf.h"
  #include "nrf_soc.h"
  #include "nrf_sdm.h"
#endif

namespace mesh {
namespace ota {

// Bounded printf into the caller's message buffer (always NUL-terminated).
static void setmsg(char* msg, size_t cap, const char* fmt, ...) {
  if (!msg || cap == 0) return;
  va_list ap; va_start(ap, fmt);
  vsnprintf(msg, cap, fmt, ap);
  va_end(ap);
}

// Signature / trust gate shared by every apply path. An UNSIGNED manifest passes (manual installs of
// unsigned images are allowed; auto-install requires signed + trusted and is enforced by the caller's
// policy in OtaContext). A SIGNED manifest must verify AND its signer must be allowlisted.
static bool check_signature(const MotaManifest& m, const SignerAllowlist& allow, ApplyState& st,
                            char* msg, size_t cap) {
  if (!m.is_signed()) return true;
  mesh::Identity signer(m.signer_pubkey);
  st.sig_ok = signer.verify(m.signature, m.manifest_start, (int)m.signed_len);
  st.trusted = st.sig_ok && allow.contains(m.signer_pubkey);
  if (!st.sig_ok)  { setmsg(msg, cap, "bad signature"); return false; }
  if (!st.trusted) { setmsg(msg, cap, "untrusted signer (pubkey not in allowlist)"); return false; }
  return true;
}

#if defined(ESP32_PLATFORM)
static const uint32_t SEC = 4096;   // SPI flash sector (erase unit)

// sha2-256 of slot[0, size) — the produced image, compared to the signed manifest image_hash before arming.
static bool hash_slot(const esp_partition_t* slot, uint32_t size, uint8_t out[32]) {
  SHA256 sha; uint8_t buf[512];
  for (uint32_t off = 0; off < size; ) {
    uint32_t n = size - off; if (n > sizeof(buf)) n = sizeof(buf);
    if (esp_partition_read(slot, off, buf, n) != ESP_OK) return false;
    sha.update(buf, n); off += n;
  }
  sha.finalize(out, 32);
  return true;
}
#endif


#if defined(ESP32_PLATFORM)

bool ota_apply_slot_info(uint32_t* addr, uint32_t* size) {
  const esp_partition_t* p = esp_ota_get_next_update_partition(nullptr);
  if (!p) return false;
  if (addr) *addr = p->address;
  if (size) *size = p->size;
  return true;
}

#if defined(OTA_FLASH_STORE)
// --- detools callback context -----------------------------------------------------------------
// The delta base is the running OTA slot; the reconstructed image is streamed into the inactive slot
// via esp_ota_write (sequential, append-only -- matches detools' sequential output ordering) and
// hashed on the fly so we can check it against the signed manifest image_hash before arming.
struct DetoolsCtx {
  const esp_partition_t* base;    // delta base (running image), read at absolute `from_pos`
  long           from_pos;        // absolute byte offset into `base`
  OtaStoreFlashEsp32* store;      // staged container; patch = payload region [patch_base, +patch_len)
  uint32_t       patch_base;      // container offset where the payload (patch) begins
  uint32_t       patch_len;
  uint32_t       patch_pos;
  esp_ota_handle_t out;           // inactive slot write handle
  SHA256*        sha;             // running hash of the reconstructed output
  uint32_t       out_pos;         // #bytes written to the output slot
  uint32_t       out_max;         // == manifest image_size; esp_ota_begin erased exactly [0, out_max)
  bool           io_ok;
};

static int dt_from_read(void* arg, uint8_t* buf, size_t size) {
  DetoolsCtx* c = (DetoolsCtx*)arg;
  if (c->from_pos < 0 || (uint32_t)(c->from_pos) + size > c->base->size) return -DETOOLS_IO_FAILED;
  if (esp_partition_read(c->base, (size_t)c->from_pos, buf, size) != ESP_OK) { c->io_ok = false; return -DETOOLS_IO_FAILED; }
  c->from_pos += (long)size;
  return DETOOLS_OK;
}
static int dt_from_seek(void* arg, int offset) {          // detools uses relative seeks
  DetoolsCtx* c = (DetoolsCtx*)arg;
  c->from_pos += offset;
  if (c->from_pos < 0 || (uint32_t)c->from_pos > c->base->size) return -DETOOLS_IO_FAILED;
  return DETOOLS_OK;
}
static int dt_patch_read(void* arg, uint8_t* buf, size_t size) {
  DetoolsCtx* c = (DetoolsCtx*)arg;
  if (c->patch_pos + size > c->patch_len) return -DETOOLS_IO_FAILED;
  if (!c->store->read(c->patch_base + c->patch_pos, buf, size)) { c->io_ok = false; return -DETOOLS_IO_FAILED; }
  c->patch_pos += (uint32_t)size;
  return DETOOLS_OK;
}
static int dt_to_write(void* arg, const uint8_t* buf, size_t size) {
  DetoolsCtx* c = (DetoolsCtx*)arg;
  // never write past the erased image extent (a malformed patch must not reach the staged container above)
  if ((uint64_t)c->out_pos + size > c->out_max) { c->io_ok = false; return -DETOOLS_IO_FAILED; }
  if (esp_ota_write(c->out, buf, size) != ESP_OK) { c->io_ok = false; return -DETOOLS_IO_FAILED; }
  c->sha->update(buf, size);
  c->out_pos += (uint32_t)size;
  return DETOOLS_OK;
}

// --- in-place delta on ESP32 (codec 2) ----------------------------------------------------------
// A single in-place `.mota` can target BOTH nRF52 (bootloader applies it) and ESP32. On ESP32 the
// inactive slot is used as the in-place working memory: we copy the running image (the base) into the
// slot's bottom-staged-container-FREE region [0, write_start), then run detools' in-place decoder over
// that region (it reads the base, erases segments, writes the target back), reading the patch from the
// staged container's payload (which lives at/below write_start, disjoint from the working region). The
// decoded image is hashed against the signed image_hash BEFORE arming, so a bad decode never boots; the
// callbacks are bounded to [0, write_start) so they fail gracefully instead of touching the patch.
// (Sequential is still preferred on ESP32 — it streams straight to the slot with no base-copy; in-place
// exists only for single-artifact distribution. Requires the patch built with --inplace-segment 4096.)
struct InPlaceCtx {
  const esp_partition_t* slot;    // in-place working memory = slot[0, mem_max)
  uint32_t       mem_max;         // = container write_start; accesses beyond this are refused
  OtaStoreFlashEsp32* store;      // staged container; patch = payload region [patch_base, +patch_len)
  uint32_t       patch_base, patch_len, patch_pos;
  int            step;            // detools resume cursor (RAM; no cross-reboot resume of the apply)
  bool           io_ok;
  const char*    fail;            // first failure point (shown in the error reply), nullptr until set
};
static inline int ip_fail(InPlaceCtx* c, const char* w) {
  if (!c->fail) c->fail = w;
  c->io_ok = false; return -DETOOLS_IO_FAILED;
}
static int ip_mem_read(void* a, void* dst, uintptr_t src, size_t n) {
  InPlaceCtx* c = (InPlaceCtx*)a;
  if ((uint32_t)src + n > c->mem_max) return ip_fail(c, "rd>max");
  int rc = esp_partition_read(c->slot, (size_t)src, dst, n);
  if (rc != ESP_OK) return ip_fail(c, "rd");
  return DETOOLS_OK;
}
static int ip_mem_write(void* a, uintptr_t dst, void* src, size_t n) {
  InPlaceCtx* c = (InPlaceCtx*)a;
  if ((uint32_t)dst + n > c->mem_max) return ip_fail(c, "wr>max");
  int rc = esp_partition_write(c->slot, (size_t)dst, src, n);
  if (rc != ESP_OK) return ip_fail(c, "wr");
  return DETOOLS_OK;
}
static int ip_mem_erase(void* a, uintptr_t addr, size_t n) {
  InPlaceCtx* c = (InPlaceCtx*)a;
  // esp_partition_erase_range requires a SECTOR-aligned size; detools' final in-place segment is partial
  // (the image tail past the last full sector). addr is sector-aligned (== --inplace-segment), so round
  // the length UP to a full sector. The over-erased bytes are scratch beyond image_size (never hashed),
  // and — since detools processes high→low and erases-before-writing — they are never live patch data.
  if ((uint32_t)addr % SEC != 0) return ip_fail(c, "er!align");
  uint32_t len = ((uint32_t)n + SEC - 1) & ~(SEC - 1);
  if ((uint32_t)addr + len > c->mem_max) return ip_fail(c, "er>max");
  int rc = esp_partition_erase_range(c->slot, (size_t)addr, len);
  if (rc != ESP_OK) return ip_fail(c, "er");
  return DETOOLS_OK;
}
static int ip_step_set(void* a, int s) { ((InPlaceCtx*)a)->step = s; return DETOOLS_OK; }
static int ip_step_get(void* a, int* s) { *s = ((InPlaceCtx*)a)->step; return DETOOLS_OK; }
static int ip_patch_read(void* a, uint8_t* b, size_t n) {
  InPlaceCtx* c = (InPlaceCtx*)a;
  if (c->patch_pos + n > c->patch_len) return ip_fail(c, "patch>len");
  if (!c->store->read(c->patch_base + c->patch_pos, b, n)) return ip_fail(c, "patch_rd");
  c->patch_pos += (uint32_t)n;
  return DETOOLS_OK;
}

static bool esp32_inplace_apply(OtaStoreFlashEsp32& store, const MotaManifest& m, ApplyState& st,
                                char* msg, size_t cap) {
  const esp_partition_t* slot = store.partition();
  const esp_partition_t* base = esp_ota_get_running_partition();
  if (!slot || !base) { setmsg(msg, cap, "no slot/base partition"); return false; }
  SelfFwInfo fi;
  if (!ota_self_firmware(fi) || !fi.valid) { setmsg(msg, cap, "cannot read running firmware (no EndF)"); return false; }
  if (!m.base_hash || memcmp(m.base_hash, fi.body_hash, 8) != 0) { setmsg(msg, cap, "not built for the running firmware (base mismatch)"); return false; }
  uint32_t mem_max = store.write_start();          // working region [0, mem_max); the patch sits at/above it
  if (mem_max == 0) { setmsg(msg, cap, "in-place needs a bottom-staged container"); return false; }
  if (fi.image_len > mem_max || m.image_size > mem_max) { setmsg(msg, cap, "in-place region too small for base/image"); return false; }

  // load the base (running image) into the working region [0, base_len), sector by sector (erase + copy)
  uint8_t buf[512];
  for (uint32_t off = 0; off < fi.image_len; ) {
    uint32_t sec = off & ~(SEC - 1);
    if (esp_partition_erase_range(slot, sec, SEC) != ESP_OK) { setmsg(msg, cap, "base erase failed"); return false; }
    uint32_t secend = sec + SEC; if (secend > fi.image_len) secend = fi.image_len;
    for (uint32_t p = (off > sec ? off : sec); p < secend; ) {
      uint32_t n = secend - p; if (n > sizeof(buf)) n = sizeof(buf);
      if (esp_partition_read(base, p, buf, n) != ESP_OK || esp_partition_write(slot, p, buf, n) != ESP_OK) {
        setmsg(msg, cap, "base copy failed"); return false; }
      p += n;
    }
    off = secend;
  }

  // patch in place over the working region; patch streamed from the staged container payload
  InPlaceCtx c;
  c.slot = slot; c.mem_max = mem_max; c.store = &store;
  c.patch_base = store.meta_bytes(); c.patch_len = m.payload_size; c.patch_pos = 0; c.step = 0; c.io_ok = true;
  c.fail = nullptr;
  int r = detools_apply_patch_in_place_callbacks(ip_mem_read, ip_mem_write, ip_mem_erase,
                                                 ip_step_set, ip_step_get, ip_patch_read,
                                                 (size_t)m.payload_size, &c);
  if (r < 0 || !c.io_ok) {
    setmsg(msg, cap, "in-place decode err %d%s%s", r, c.fail ? " @" : "", c.fail ? c.fail : "");
    return false;
  }
  if ((uint32_t)r != m.image_size) { setmsg(msg, cap, "in-place size %u!=%u", (unsigned)r, (unsigned)m.image_size); return false; }

  // verify the decoded slot image against the signed image_hash BEFORE arming (mismatch -> never boots)
  uint8_t hh[32];
  if (!hash_slot(slot, m.image_size, hh)) { setmsg(msg, cap, "slot read failed"); return false; }
  st.slot_ok = (memcmp(hh, m.image_hash, 32) == 0);
  if (!st.slot_ok) { setmsg(msg, cap, "image_hash MISMATCH after in-place decode"); return false; }
  if (esp_ota_set_boot_partition(slot) != ESP_OK) { setmsg(msg, cap, "set_boot failed"); return false; }
  setmsg(msg, cap, "verified%s; in-place decoded %u B, image hash OK — armed, rebooting to apply",
          m.is_signed() ? " (signer trusted)" : " (unsigned)", (unsigned)m.image_size);
  return true;
}

// Apply the `.mota` staged in the inactive slot by OtaStoreFlashEsp32 (no contiguous RAM copy).
//   FULL: the payload was streamed straight to slot offset 0 during the fetch -> hash the slot image
//         and compare to the signed image_hash, then arm. No decode, no copy.
//   DELTA (sequential): base = the running slot; the patch is read from the staged payload region (the
//         slot's bottom); the reconstructed image is written to the inactive slot via esp_ota_write and
//         hashed vs image_hash. esp_ota_begin only erases [0, image_size], which the fetch-time fit
//         check kept below the bottom-staged container, so the patch survives while we decode over it.
//   DELTA (in-place): copy the running image into the slot's working region then patch in place
//         (esp32_inplace_apply); image_hash-gated before arming. Lets one in-place .mota target both
//         ESP32 and nRF52. Sequential is still preferred on ESP32 (no base-copy).
// The result is verified (signature/trust up front, image_hash after) and the slot armed; the caller
// reboots once the confirmation reply has gone out.
bool ota_apply_detools_mota(OtaStoreFlashEsp32& store, const SignerAllowlist& allow, ApplyState& st,
                            char* msg, size_t cap) {
  st = ApplyState();
  const esp_partition_t* slot = store.partition();
  if (!slot || store.staged_size() < 16) { setmsg(msg, cap, "no staged update"); return false; }
  st.slot_addr = slot->address; st.slot_size = slot->size;

  // read + parse the manifest out of the staged container (header = MAGIC(4) + total(4))
  uint8_t hdr[8];
  if (!store.read(0, hdr, 8) || memcmp(hdr, MOTA_MAGIC, 4) != 0) { setmsg(msg, cap, "bad container"); return false; }
  uint8_t mfbuf[MOTA_MFL];
  MotaManifest m;
  if (!mota_read_staged_manifest(store, mfbuf, m)) { setmsg(msg, cap, "manifest parse failed"); return false; }
  st.image_size = m.image_size; memcpy(st.image_hash, m.image_hash, 32); st.manifest_ok = true;
  if (m.image_size == 0 || m.image_size > slot->size) { setmsg(msg, cap, "image > slot"); return false; }

  // signature / trust BEFORE arming an untrusted image (image_hash below is the target-firmware gate)
  if (!check_signature(m, allow, st, msg, cap)) return false;

  // ---- FULL: payload already in slot[0]; verify hash + arm ----
  if (m.is_full()) {
    if (m.payload_size != m.image_size) { setmsg(msg, cap, "full image: payload size != image size"); return false; }
    uint8_t hh[32];
    if (!hash_slot(slot, m.image_size, hh)) { setmsg(msg, cap, "slot read failed"); return false; }
    st.slot_ok = (memcmp(hh, m.image_hash, 32) == 0);
    if (!st.slot_ok) { setmsg(msg, cap, "image_hash MISMATCH (slot)"); return false; }
    if (esp_ota_set_boot_partition(slot) != ESP_OK) { setmsg(msg, cap, "set_boot failed"); return false; }
    setmsg(msg, cap, "verified%s full image %u B in slot — armed, rebooting to apply",
           m.is_signed() ? " (trusted)" : " (unsigned)", (unsigned)m.image_size);
    return true;
  }

  // ---- DELTA ----
  if (m.codec_id == CODEC_DETOOLS_INPLACE) return esp32_inplace_apply(store, m, st, msg, cap);  // single-artifact codec
  if (m.codec_id != CODEC_DETOOLS_SEQUENTIAL) { setmsg(msg, cap, "unknown delta codec"); return false; }

  // delta must be built for the running firmware (cheap early gate; image_hash is the definitive check)
  if (m.base_hash) {
    SelfFwInfo fi;
    if (!ota_self_firmware(fi) || !fi.valid) { setmsg(msg, cap, "cannot read running firmware (no EndF)"); return false; }
    if (memcmp(m.base_hash, fi.body_hash, 8) != 0) { setmsg(msg, cap, "delta not built for the running firmware (base mismatch)"); return false; }
  }

  const esp_partition_t* base = esp_ota_get_running_partition();
  if (!base) { setmsg(msg, cap, "no running partition"); return false; }
  esp_ota_handle_t h;
  if (esp_ota_begin(slot, m.image_size, &h) != ESP_OK) { setmsg(msg, cap, "ota_begin failed"); return false; }

  SHA256 sha;
  DetoolsCtx ctx;
  ctx.base = base; ctx.from_pos = 0;
  ctx.store = &store; ctx.patch_base = store.meta_bytes(); ctx.patch_len = m.payload_size; ctx.patch_pos = 0;
  ctx.out = h; ctx.sha = &sha; ctx.out_pos = 0; ctx.out_max = m.image_size; ctx.io_ok = true;

  int r = detools_apply_patch_callbacks(dt_from_read, dt_from_seek, dt_patch_read,
                                        (size_t)m.payload_size, dt_to_write, &ctx);
  if (r < 0 || !ctx.io_ok) { esp_ota_abort(h); setmsg(msg, cap, "detools err %d @%u/%u",
                             ctx.io_ok ? r : -DETOOLS_IO_FAILED, (unsigned)ctx.out_pos, (unsigned)m.image_size); return false; }
  if ((uint32_t)r != m.image_size || ctx.out_pos != m.image_size) {
    esp_ota_abort(h); setmsg(msg, cap, "size mismatch %u!=%u", (unsigned)ctx.out_pos, (unsigned)m.image_size); return false; }
  uint8_t hh[32]; sha.finalize(hh, 32);
  st.slot_ok = (memcmp(hh, m.image_hash, 32) == 0);
  if (!st.slot_ok) { esp_ota_abort(h); setmsg(msg, cap, "image_hash MISMATCH after decode"); return false; }
  if (esp_ota_end(h) != ESP_OK) { setmsg(msg, cap, "ota_end failed"); return false; }
  if (esp_ota_set_boot_partition(slot) != ESP_OK) { setmsg(msg, cap, "set_boot failed"); return false; }
  setmsg(msg, cap, "verified%s; decoded %u B, image hash OK — armed, rebooting to apply",
          m.is_signed() ? " (signer trusted)" : " (unsigned)", (unsigned)m.image_size);
  return true;
}

#endif // OTA_FLASH_STORE

void ota_reboot_to_apply() { esp_restart(); }  // boots the slot armed by ota_apply_detools_mota; no return

bool ota_apply_mota_nrf52(const uint8_t*, uint32_t, uint32_t, const SignerAllowlist&, ApplyState& st,
                          char* msg, size_t cap) {
  st = ApplyState(); setmsg(msg, cap, "nRF52-only (ESP32 uses ota_apply_detools_mota)"); return false;
}

bool ota_running_image_pending() {
  const esp_partition_t* run = esp_ota_get_running_partition();
  esp_ota_img_states_t state;
  return run && esp_ota_get_state_partition(run, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
}
void ota_confirm_running_image() {
  if (ota_running_image_pending()) esp_ota_mark_app_valid_cancel_rollback();
}
uint8_t ota_bootloader_last_rc() { return 0; }

#elif defined(NRF52_PLATFORM)  // single-slot: verify + mark APPROVED + hand off to the bootloader

bool ota_apply_slot_info(uint32_t*, uint32_t*) { return false; }   // no A/B slot
bool ota_running_image_pending() { return false; }
void ota_confirm_running_image() {}

void ota_reboot_to_apply() {                   // public: set the apply magic + reset (does not return)
  uint8_t sd_en = 0;
  sd_softdevice_is_enabled(&sd_en);
  if (sd_en) {                                 // POWER is SD-restricted while the SoftDevice runs
    sd_power_gpregret_clr(0, 0xFFFFFFFF);
    sd_power_gpregret_set(0, GPREGRET_OTA_APPLY);
  } else {
    NRF_POWER->GPREGRET = GPREGRET_OTA_APPLY;
  }
  NVIC_SystemReset();                          // does not return
}

uint8_t ota_bootloader_last_rc() {             // bootloader's last in-place-apply code, stashed in GPREGRET2
  uint32_t v = 0;
  uint8_t en = 0; sd_softdevice_is_enabled(&en);
  if (en) sd_power_gpregret_get(1, &v); else v = NRF_POWER->GPREGRET2;
  return (uint8_t)v;
}

bool ota_apply_mota_nrf52(const uint8_t* buf, uint32_t len, uint32_t staged_addr,
                          const SignerAllowlist& allow, ApplyState& st, char* msg, size_t cap) {
  st = ApplyState();
  MotaManifest m;
  if (!mota_parse(buf, len, m)) { setmsg(msg, cap, "parse failed"); return false; }
  if (m.is_full() || m.codec_id != CODEC_DETOOLS_INPLACE) { setmsg(msg, cap, "not an in-place delta"); return false; }
  st.image_size = m.image_size;
  memcpy(st.image_hash, m.image_hash, 32);
  st.manifest_ok = true;

  // 0) THIS device's bootloader must be able to apply this .mota — otherwise staging + approving + rebooting
  //    just bounces back unchanged (a legacy/stock/older-OTAFIX bootloader). Refuse here, before any reboot.
  {
    OtaBlCaps bl = ota_bootloader_caps();
    if (!bl.present) { setmsg(msg, cap, "this bootloader has no OTA-apply support — update the bootloader first"); return false; }
    if (bl.apply_abi < m.format_ver || !(bl.codec_mask & (1u << m.codec_id))) {
      setmsg(msg, cap, "bootloader too old (abi=%u codecs=0x%x; need fmt>=%u codec=%u) — update the bootloader",
             bl.apply_abi, bl.codec_mask, m.format_ver, m.codec_id);
      return false;
    }
  }

  // The gates below run in order and the FIRST failing reason is reported. Everything the bootloader will
  // rely on is checked here, because its in-place decode is destructive from the first erase and it can
  // only compare the 32-byte image_hash AFTER it has rewritten the app.
  VerifyResult vr = ota_verify(buf, len, allow);
  st.sig_ok = vr.sig_ok; st.trusted = vr.trusted;

  // 1) staged bytes: leaves[] must reduce to the signed merkle_root AND every payload block in flash must
  //    still hash to its leaf. (A per-block proof was checked when each block arrived; this re-check from
  //    flash catches a torn page, a failed write, or blocks lost across a power cut.)
  if (!vr.root_ok)    { setmsg(msg, cap, "merkle root mismatch (corrupt .mota)"); return false; }
  if (!vr.payload_ok) { setmsg(msg, cap, "staged payload does not match its hashes (corrupt in flash) — re-download"); return false; }

  // 2) workspace: the bootloader decodes over [APP_BASE, staged container). The patch was built for an
  //    in-place memory of MOTA_NRF52_INPLACE_MEMORY, so the container must sit above that workspace.
  if (!mota_nrf52_inplace_fits(staged_addr, m.image_size)) {
    setmsg(msg, cap, "update too large to apply in place (staged at 0x%X, needs >= 0x%X)", (unsigned)staged_addr,
           (unsigned)(MOTA_NRF52_APP_BASE + MOTA_NRF52_INPLACE_MEMORY));
    return false;
  }

  // 3) target firmware: the delta must be built against THIS running image (base_hash == our EndF body
  //    hash, itself verified against the body by ota_self_firmware).
  SelfFwInfo fi;
  if (!ota_self_firmware(fi) || !fi.valid) { setmsg(msg, cap, "cannot read running firmware (no EndF)"); return false; }
  if (!m.base_hash || memcmp(m.base_hash, fi.body_hash, 8) != 0) { setmsg(msg, cap, "not built for the running firmware (base mismatch)"); return false; }
  st.slot_ok = true;

  // 4) signature (only if the .mota is signed): valid Ed25519 AND signer in this device's allowlist
  if (vr.is_signed) {
    if (!vr.sig_ok)  { setmsg(msg, cap, "bad signature"); return false; }
    if (!vr.trusted) { setmsg(msg, cap, "untrusted signer (pubkey not in allowlist)"); return false; }
  }

  // mark the staged manifest APPROVED in flash (buf is the memory-mapped staging region, so
  // m.approval is a real flash address). NOR-clear over the erased 0xFFFFFFFF -> "APRV".
  uint32_t approval_addr = (uint32_t)(uintptr_t)m.approval;
  if (flash_nrf5x_write(approval_addr, APPROVAL_YES, 4) < 0) { setmsg(msg, cap, "approval write failed"); return false; }
  flash_nrf5x_flush();
  if (memcmp((const void*)(uintptr_t)approval_addr, APPROVAL_YES, 4) != 0) { setmsg(msg, cap, "approval not set"); return false; }

  // Approved. Do NOT reset here — return so the caller can deliver `msg` to the operator first; the
  // deferred ota_reboot_to_apply() (after the reply is sent) does the actual handoff to the bootloader.
  setmsg(msg, cap, "verified%s; applying — rebooting into bootloader once this reply is sent",
         vr.is_signed ? " (signer trusted)" : " (unsigned)");
  return true;
}

#else  // native / other platforms

bool ota_apply_slot_info(uint32_t*, uint32_t*) { return false; }
bool ota_apply_mota_nrf52(const uint8_t*, uint32_t, uint32_t, const SignerAllowlist&, ApplyState& st,
                          char* msg, size_t cap) {
  st = ApplyState(); setmsg(msg, cap, "unsupported"); return false;
}
void ota_reboot_to_apply() {}
bool ota_running_image_pending() { return false; }
void ota_confirm_running_image() {}
uint8_t ota_bootloader_last_rc() { return 0; }

#endif

} // namespace ota
} // namespace mesh
