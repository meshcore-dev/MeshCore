#pragma once

#include <stdint.h>
#include <stddef.h>
#include "SignerAllowlist.h"

// Apply a COMPLETE, staged `.mota`.
//   ESP32 (A/B): the image is produced in the inactive OTA slot (a FULL payload is already there; a delta
//     is decoded into it), hashed against the signed manifest image_hash, and only then armed as the boot
//     partition. The new image boots in PENDING_VERIFY and must be confirmed by ota_confirm_running_image();
//     a reset before that makes the bootloader fall back to the previous slot (see below).
//   nRF52 (single slot): the running app cannot rewrite itself, so it only verifies + marks the staged
//     container APPROVED; the companion bootloader does the in-place decode after the reboot.
// Every entry point writes a human-readable result into `msg` (at most `cap` bytes, always terminated) and
// returns false on platforms/builds where it does not apply.

namespace mesh {
namespace ota {

struct ApplyState {
  bool     manifest_ok = false;
  bool     sig_ok = false;
  bool     trusted = false;     // signer in allowlist
  bool     slot_ok = false;     // the produced image hashes to manifest.image_hash (nRF52: gates passed)
  uint32_t slot_addr = 0, slot_size = 0;
  uint32_t image_size = 0;
  uint8_t  image_hash[32] = {0};
};

bool ota_apply_slot_info(uint32_t* addr, uint32_t* size);                 // the inactive A/B slot (ESP32)

// ESP32 A/B apply of the container staged in the inactive slot by OtaStoreFlashEsp32 (CODEC_FULL image, or
// a CODEC_DETOOLS_SEQUENTIAL / CODEC_DETOOLS_INPLACE delta). Arms the slot; the caller reboots after the
// confirmation reply has been sent.
#if defined(ESP32_PLATFORM) && defined(OTA_FLASH_STORE)
class OtaStoreFlashEsp32;
bool ota_apply_detools_mota(OtaStoreFlashEsp32& store, const SignerAllowlist& allow, ApplyState& st,
                            char* msg, size_t cap);
#endif

// nRF52 single-slot apply. `buf` is the staged container as memory-mapped flash and `staged_addr` its
// flash address. Runs the gated chain (bootloader can apply -> staged bytes intact -> fits the in-place
// workspace -> built for this firmware -> signature/trust) and, only if all pass, marks the staged
// manifest APPROVED. It does NOT reboot (the caller first reports the result); ota_reboot_to_apply() hands
// off to the bootloader.
bool ota_apply_mota_nrf52(const uint8_t* buf, uint32_t len, uint32_t staged_addr,
                          const SignerAllowlist& allow, ApplyState& st, char* msg, size_t cap);

// Commit the (already approved/armed) update and reboot into it — does NOT return. Call only after a
// successful ota_apply_* AND after the confirmation reply has been delivered.
void ota_reboot_to_apply();

// ESP32 rollback support. A freshly applied image boots in the PENDING_VERIFY state; if the device resets
// before it is confirmed (crash loop, watchdog, brown-out at boot), the bootloader marks it invalid and
// boots the previous slot again. The mesh glue confirms once the firmware has run its main loop for a
// while. No-ops (pending=false) on other platforms and when the running image is already confirmed.
bool ota_running_image_pending();
void ota_confirm_running_image();

// DIAGNOSTIC (nRF52): the bootloader stashes its last in-place-apply bail/progress code in GPREGRET2 (see
// ota_delta.c). Read it back so `ota status` can show why an apply didn't take. 0 / other platforms = n/a.
uint8_t ota_bootloader_last_rc();

} // namespace ota
} // namespace mesh
