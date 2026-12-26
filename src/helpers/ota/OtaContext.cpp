#include "OtaContext.h"
#include "Identity.h"

namespace mesh {
namespace ota {

OtaContext& ota_ctx() {
  static OtaContext ctx;
  return ctx;
}

bool OtaContext::manifestCheck(void* ctx, const MotaManifest& m, bool manual) {
  OtaContext& c = *(OtaContext*)ctx;
  c.refusal = nullptr;

  // A signature that is present must verify — a signed manifest that fails is corrupt or forged, whatever
  // the destination. Whether the signer is TRUSTED only matters where policy asks for it.
  bool trusted = false;
  if (m.is_signed()) {
    mesh::Identity signer(m.signer_pubkey);
    if (!signer.verify(m.signature, m.manifest_start, (int)m.signed_len)) { c.refusal = "bad signature"; return false; }
    trusted = c.allow.contains(m.signer_pubkey);
  }
  if (c.manager.fetch_store() != &c.fetch_store) return true;      // capture to a host folder: any device's fw

  if (!manual && c.manager.autofetch() == OtaManager::AUTOFETCH_SIGNED && !trusted) {
    c.refusal = "signer not in allowlist"; return false;
  }
  if (!manual && c.isBlocked(m.merkle_root)) { c.refusal = "this update failed to install before"; return false; }
  if (!c.hwMatches(m.hw_id, manual)) { c.refusal = "built for different hardware"; return false; }
#if defined(NRF52_PLATFORM)
  // single slot: only an in-place delta can be applied (and a full image would not even fit to stage)
  if (m.is_full()) { c.refusal = "full image: this device needs a delta"; return false; }
#endif
  if (!m.is_full()) {
    SelfFwInfo fi;
    if (!ota_self_firmware(fi) || !fi.valid || !m.base_hash || memcmp(m.base_hash, fi.body_hash, 8) != 0) {
      c.refusal = "delta is not for the running firmware"; return false;
    }
  }
  return true;
}

bool OtaContext::apply_fetched(char* msg, size_t cap, bool automatic) {
  // The session must be a finished download INTO OUR FLASH. (A capture to a host folder leaves whatever
  // an earlier fetch staged in flash untouched — that must never be what gets installed.)
  if (manager.fetchState() != OtaManager::COMPLETE || manager.fetch_store() != &fetch_store) {
    snprintf(msg, cap, "no complete update staged in flash"); return false;
  }
  uint8_t mb[MOTA_MFL];
  MotaManifest mm;
  if (!mota_read_staged_manifest(fetch_store, mb, mm) || memcmp(mm.merkle_root, manager.fetchManifestId(), 4) != 0) {
    snprintf(msg, cap, "staged update is not the one that was fetched"); return false;
  }
  // hardware gate (brick safety), independent of signature
  if (!hwMatches(mm.hw_id, !automatic)) {
    char want[33] = {0}; memcpy(want, mm.hw_id, 32);
    snprintf(msg, cap, "refused: built for hw '%s', this device is '%s'", want[0] ? want : "?", hw_id[0] ? hw_id : "?");
    return false;
  }
  if (automatic) {
    if (!mm.is_signed())                   { snprintf(msg, cap, "auto-install: unsigned"); return false; }
    if (mm.target_id != manager.target())  { snprintf(msg, cap, "auto-install: other target"); return false; }
    if (mm.fw_version <= fw_version)       { snprintf(msg, cap, "auto-install: not newer"); return false; }
    if (isBlocked(mm.merkle_root))         { snprintf(msg, cap, "auto-install: this update failed to install before"); return false; }
  }
  bool ok;
#if defined(NRF52_PLATFORM) && defined(OTA_FLASH_STORE)
  ok = ota_apply_mota_nrf52(fetch_store.data(), fetch_store.staged_size(), fetch_store.write_start(),
                            allow, apply_st, msg, cap);
#elif defined(ESP32_PLATFORM) && defined(OTA_FLASH_STORE)
  ok = ota_apply_detools_mota(fetch_store, allow, apply_st, msg, cap);
#else
  ok = false; snprintf(msg, cap, "install not supported in this build (no flash staging)");
#endif
  if (ok) {
    if (automatic && !apply_st.trusted) ok = false;     // (apply verified the signature; belt and braces)
  }
  if (ok) {
    apply_pending = true; manager.freeze();             // nothing may touch the store until the reboot
    SelfFwInfo fi;                                      // remember what we are installing over what
    if (ota_self_firmware(fi) && fi.valid) {
      memcpy(pending_mid, mm.merkle_root, 4); memcpy(pending_from, fi.body_hash, 8);
      pending_install = true; config_dirty = true;
    }
  }
  return ok;
}

} // namespace ota
} // namespace mesh
