#pragma once

#include <stdio.h>          // snprintf (hw_id mismatch message)
#include <string.h>         // strncmp/strncpy (hw_id)
#include "OtaManager.h"
#include "OtaStore.h"
#include "SignerAllowlist.h"
#include "OtaApply.h"
#include "OtaFormat.h"
#include "OtaSelf.h"          // ota_self_firmware() — prefer self-describing EndF identity at begin()
#include "OtaBlInfo.h"        // bootloader OTA-apply capability marker (nRF52); cached after first read
#if defined(NRF52_PLATFORM) && defined(OTA_FLASH_STORE)
  #include "OtaStoreFlashNrf52.h"
#elif defined(ESP32_PLATFORM) && defined(OTA_FLASH_STORE)
  #include "OtaStoreFlashEsp32.h"
#endif
#if defined(OTA_FOLDER_SERIAL)
  #include "MotaSourceSerial.h"   // relay an external folder served by a host daemon over the USB serial
  #ifndef OTA_FOLDER_SERIAL_STREAM
    #define OTA_FOLDER_SERIAL_STREAM Serial      // default: the same USB console the CLI uses (no extra HW)
  #endif
  #ifndef OTA_FOLDER_SERIAL_BAUD
    #define OTA_FOLDER_SERIAL_BAUD 115200
  #endif
  // The console Serial is already begun by the example; a DEDICATED UART (override the stream) needs init,
  // so define OTA_FOLDER_SERIAL_BEGIN to have attach_folder() call .begin(baud) on it.
#endif

// Per-device OTA singleton shared by the CLI (OtaCli) and the mesh adapter (the example's MyMesh).
// Holds the session engine, a staging store (fetch), a RAM serve buffer, and the signer allowlist.
// nRF52 stages into FLASH (OtaStoreFlashNrf52): a delta can be 100 KB+, too big to hold in RAM, and the
// COMPLETE container must persist so the bootloader can apply it after reboot. A flash page-erase halts
// the CPU (~85 ms) and starves the LoRa RX, so the store COALESCES writes to the 4 KB page (the erase
// unit) and commits each page once, off the per-packet path (see OtaManager.h) — RAM stays O(one page).
// ESP32 stages in the inactive A/B slot (OtaStoreFlashEsp32). Both persist progress so a fetch resumes
// after a reboot. A build without OTA_FLASH_STORE falls back to a RAM store (transfer only, no apply).

namespace mesh {
namespace ota {

class FolderMotaStore;   // pull destination over the seeder link (full type only where instantiated/used)

#ifndef OTA_SERVE_BUF_SIZE
#define OTA_SERVE_BUF_SIZE 16384
#endif
#ifndef OTA_FETCH_BUF_SIZE
#define OTA_FETCH_BUF_SIZE 16384
#endif

struct OtaContext {
  OtaManager manager;
#if defined(NRF52_PLATFORM) && defined(OTA_FLASH_STORE)
  OtaStoreFlashNrf52 fetch_store;            // persistent flash staging (survives reboot; large deltas)
#elif defined(ESP32_PLATFORM) && defined(OTA_FLASH_STORE)
  OtaStoreFlashEsp32 fetch_store;            // stages in the inactive A/B slot (delta + full, RX-safe)
#else
  OtaStoreRam<OTA_FETCH_BUF_SIZE> fetch_store;
#endif
  SignerAllowlist allow;
  uint8_t* serve_buf = nullptr;  // `ota dev stage` upload buffer (heap, only while a dev upload exists)
  uint32_t serve_expected = 0;   // size declared by `ota stage`
  bool     serving = false;      // manager.serve() succeeded
  // flash-backed self-serve: cached merkle leaves (heap, freed on re-serve) + assembled manifest of our
  // own running firmware. The payload is read from flash per block; only the metadata is held in RAM.
  // serve_self_proof is the proof-gen working buffer (>= block_count*4) — sized to OUR image's block
  // count (the manager's fixed 4 KB scratch only covers <=1024 blocks; a >1 MB image needs more).
  uint8_t* serve_self_leaves = nullptr;
  uint8_t* serve_self_proof  = nullptr;
  uint8_t  serve_self_manifest[MOTA_MFL];   // fixed-layout full+unsigned manifest-minus-leaves (197 B)
  ApplyState apply_st;           // pending apply (P6)

  // OTA policy (persisted in the OTA module's own config file, see OtaConfig.h; autofetch lives in the manager). Conservative defaults: a fresh
  // node discovers + announces but never fetches/installs without operator intent.
  static const uint8_t AUTOINSTALL_OFF = 0, AUTOINSTALL_TRUSTED = 1;
  uint8_t  autoinstall = AUTOINSTALL_OFF;   // 1 = auto-apply a COMPLETE fetch IF signed + allowlisted
  bool     config_loaded = false;           // a saved OTA config file was read at boot
  bool     config_dirty = false;            // CLI set a policy/key -> the mesh glue persists + clears
  char     hw_id[33] = {0};                 // this device's hardware tag (EndF identity, else MOTA_HW_ID)
  uint32_t fw_version = 0;                  // running firmware version (EndF), 0 = unknown
  // Optional password for the WiFi OTA console (port 5002). Empty (default) = open console, as designed
  // for bench use on a trusted LAN; set one (`ota config consolepw`) to require `login <pw>` first.
  char     console_pw[17] = {0};

  // ---- Pull destinations (`ota pull <#> <dest>`): where a fetched .mota is staged. `flash` (fetch_store,
  //      always present) or `folder` — an external host folder over the seeder link, registered by the app
  //      while a motatool `serve` connection is attached (else no `folder` dest is offered). Captures the
  //      container to the host as <mid>.mota so an exact firmware copy can be pulled for delta-building. ----
  FolderMotaStore* folder_dest = nullptr;   // non-null == a folder destination is currently connected
  char     folder_dest_info[24] = {0};      // human id of the link (e.g. "tcp 192.168.4.5", "serial")
  void set_folder_dest(FolderMotaStore* fs, const char* info) {
    folder_dest = fs;
    strncpy(folder_dest_info, info ? info : "?", sizeof(folder_dest_info) - 1);
    folder_dest_info[sizeof(folder_dest_info) - 1] = 0;
  }
  void clear_folder_dest() { folder_dest = nullptr; folder_dest_info[0] = 0; }

  // Hardware-compatibility gate (brick safety): is a .mota built for hardware tag `mhw` (32 B NUL-padded,
  // signed in the manifest) bootable here? Equal tags = yes. If either side has no tag the question can't
  // be answered: `allow_undeclared` says what to do then — an operator's explicit install may proceed
  // (they vouch for it), anything automatic may not.
  bool hwMatches(const uint8_t* mhw, bool allow_undeclared) const {
    bool declared = false;
    if (mhw) for (int i = 0; i < 32; i++) if (mhw[i]) { declared = true; break; }
    if (!hw_id[0] || !declared) return allow_undeclared;
    return strncmp((const char*)mhw, hw_id, 32) == 0;
  }

  // Install bookkeeping (persisted) so a failed install is never retried automatically. Before rebooting
  // into an update we record its id and the firmware we are leaving (`pending_*`). If a later boot is
  // still that old firmware, the install did not take — the ESP32 bootloader rolled it back, or the nRF52
  // bootloader refused/failed it — and the update's id goes to `blocked_mid`: auto-fetch and auto-install
  // skip it from then on (an operator can still install it by hand). Cleared once the new image is confirmed.
  bool     pending_install = false;
  uint8_t  pending_mid[4] = {0};
  uint8_t  pending_from[8] = {0};
  bool     blocked = false;
  uint8_t  blocked_mid[4] = {0};
  bool isBlocked(const uint8_t* mid) const { return blocked && memcmp(mid, blocked_mid, 4) == 0; }
  // Call once at boot, after the config is loaded: settle a pending install (see above).
  void settleInstall() {
    if (!pending_install) return;
    SelfFwInfo fi;
    if (ota_self_firmware(fi) && fi.valid && memcmp(fi.body_hash, pending_from, 8) == 0) {
      memcpy(blocked_mid, pending_mid, 4); blocked = true;      // same firmware as before: it failed
      pending_install = false; config_dirty = true;
    }
    // else: we are running the new image; confirmInstall() clears the record once it has proven itself
  }
  void confirmInstall() {
    ota_confirm_running_image();
    if (pending_install) { pending_install = false; config_dirty = true; }
  }

  // Why the last fetch/apply was refused by policy (static string; shown by `ota status`). nullptr = n/a.
  const char* refusal = nullptr;

  // OtaManager policy hook (set in begin): everything that must hold for a manifest before its container
  // is staged in OUR flash — valid signature (and a trusted signer where policy demands), compatible
  // hardware, a delta built against the running image. A capture to a host folder only needs a sane
  // signature (the .mota may be for any device). Defined in OtaContext.cpp.
  static bool manifestCheck(void* ctx, const MotaManifest& m, bool manual);

  // Apply the COMPLETE fetched .mota (platform dispatch) and arm it; on success sets apply_pending so the
  // mesh loop reboots once the reply has gone out. `automatic` = the auto-install path (no operator in the
  // loop): additionally requires a signed+trusted image, declared-and-matching hardware, our own target
  // and a newer version. `msg` receives the outcome (at most `cap` bytes).
  bool apply_fetched(char* msg, size_t cap, bool automatic = false);

  // Deferred apply-reboot: a verified `ota applydelta` approves the update but does NOT reboot inline,
  // so the CLI can first deliver the "verified; applying" reply (over LoRa it's the only way the
  // operator learns the apply started). The mesh loop then calls ota_reboot_to_apply() once that reply
  // has actually been transmitted. apply_at/apply_hard are mesh-clock deadlines the loop fills in.
  bool     apply_pending = false;
  uint32_t apply_at = 0;         // earliest reboot time (lets the reply get queued + start sending)
  uint32_t apply_hard = 0;       // hard cap, in case the TX queue never idles on a busy node

  // Bootloader OTA-apply capability (nRF52): can THIS device's bootloader apply a .mota? Read from flash
  // ONCE (the scan is ~40 KB) and cached in RAM. On other platforms present=false (apply is in-app).
  OtaBlCaps _bl_caps;
  bool      _bl_caps_read = false;
  const OtaBlCaps& bootloaderCaps() {
    if (!_bl_caps_read) { _bl_caps = ota_bootloader_caps(); _bl_caps_read = true; }
    return _bl_caps;
  }

  // --- discovery: the "what mOTAs are available around me" view ----------------------------------
  // The catalog (heard mOTAs) + the heard-sources table now live in OtaManager (built from beacons +
  // OTA_HAVE catalog replies, the two-tier discovery). `ota neighbors` renders manager.catalogRow();
  // `ota pull` acts on a mid. Here we only keep the fetch-session age stamp.
  uint32_t session_started_ms = 0;   // when the fetch session last left IDLE (for the age display)
  uint8_t  prev_fstate = OtaManager::IDLE;
  bool     folder_active = false;    // an external `.mota` folder is attached + being relayed

  // Attach/detach an external folder of `.mota` served by a host daemon over the seeder UART (the node
  // then advertises + relays them alongside its own fw). Only built when OTA_FOLDER_SERIAL is configured.
#if defined(OTA_FOLDER_SERIAL)
  bool attach_folder(char* msg, size_t cap) {
    static SeederLink link(OTA_FOLDER_SERIAL_STREAM, 600);
    static SerialMotaSource src(link);
    link.reset();
#ifdef OTA_FOLDER_SERIAL_BEGIN
    OTA_FOLDER_SERIAL_STREAM.begin(OTA_FOLDER_SERIAL_BAUD);     // dedicated UART; console is already up
#endif
    manager.clear_sources();                                   // idempotent re-attach
    if (!manager.add_source(&src)) { strncpy(msg, "ERR no free source slot", cap); return false; }
    folder_active = true;
    snprintf(msg, cap, "OK folder attached (serial) — serving %u mOTA total (own fw + folder)",
             (unsigned)manager.servedCount());
    return true;
  }
#endif
  void detach_folder() { manager.clear_sources(); folder_active = false; }

  void track_session(uint8_t fstate, uint32_t now) {            // stamp the session start (age display)
    if (fstate != prev_fstate) {
      if (prev_fstate == OtaManager::IDLE && fstate != OtaManager::IDLE) session_started_ms = now;
      prev_fstate = fstate;
    }
  }

  void begin(uint32_t target_id, OtaSend send, void* ctx, const char* hw = nullptr) {
    // Prefer the firmware's SELF-DESCRIBING EndF identity (docs §2) over the build-flag values the caller
    // passed — it's correct on any build (command line, IDE, CI), so `ota ls`/`status`
    // and fetch-routing show the right hardware/role instead of 0 / "".
    SelfFwInfo _fi;
    if (ota_self_firmware(_fi) && _fi.valid) {
      if (_fi.target_id) target_id = _fi.target_id;
      if (_fi.hw_id[0]) hw = _fi.hw_id;
      fw_version = _fi.fw_version;
    }
    manager.begin(target_id, send, ctx);
    manager.set_fw_version(fw_version);
    manager.set_manifest_check(manifestCheck, this);
    if (hw) { strncpy(hw_id, hw, sizeof(hw_id) - 1); hw_id[sizeof(hw_id) - 1] = 0; }
    // a node only fetches firmware it can apply: ESP32 A/B -> sequential, nRF52 single-slot -> in-place
#if defined(NRF52_PLATFORM)
    manager.set_apply_codec(CODEC_DETOOLS_INPLACE);
#elif defined(ESP32_PLATFORM)
    manager.set_apply_codec(CODEC_DETOOLS_SEQUENTIAL);   // preferred (streams straight to the slot)
    manager.set_apply_codec2(CODEC_DETOOLS_INPLACE);     // also accepted -> a single in-place .mota fits both
#endif
    manager.set_fetch_store(&fetch_store);
  }
};

OtaContext& ota_ctx();   // process-wide singleton

} // namespace ota
} // namespace mesh
