#include "OtaConfig.h"
#include "OtaContext.h"
#include "OtaByteIO.h"

#if defined(NRF52_PLATFORM)
  #include <InternalFileSystem.h>
  #define OTA_CFG_FS InternalFS
  using namespace Adafruit_LittleFS_Namespace;
#elif defined(ESP32_PLATFORM)
  #include <SPIFFS.h>
  #define OTA_CFG_FS SPIFFS
#endif

namespace mesh {
namespace ota {

// File layout (little-endian): "OC" ver(1) autofetch autoinstall seed_mode serve_pct max_hops
// checkpoint(2) advert_mins(2) console_pw[16] install_flags pending_mid[4] pending_from[8] blocked_mid[4]
// n_keys keys[n*32]. (install_flags: bit0 = pending install, bit1 = blocked_mid valid.)
static const char* OTA_CFG_PATH = "/ota_cfg";
static const uint8_t OTA_CFG_VER = 1;
static const uint32_t OTA_CFG_FIXED = 3 + 5 + 2 + 2 + 16 + 17 + 1;

#if defined(OTA_CFG_FS)

bool ota_config_load(OtaContext& c) {
  uint8_t b[OTA_CFG_FIXED + MAX_OTA_SIGNERS * 32];
  #if defined(NRF52_PLATFORM)
    File f = OTA_CFG_FS.open(OTA_CFG_PATH, FILE_O_READ);
  #else
    if (!OTA_CFG_FS.exists(OTA_CFG_PATH)) return false;
    File f = OTA_CFG_FS.open(OTA_CFG_PATH, "r");
  #endif
  if (!f) return false;
  int n = f.read(b, sizeof(b));
  f.close();
  if (n < (int)OTA_CFG_FIXED || b[0] != 'O' || b[1] != 'C' || b[2] != OTA_CFG_VER) return false;
  uint8_t nk = b[OTA_CFG_FIXED - 1];
  if (nk > MAX_OTA_SIGNERS || n < (int)(OTA_CFG_FIXED + (uint32_t)nk * 32)) return false;
  // range-check every field: a damaged file must never switch a policy ON
  c.manager.set_autofetch(b[3] <= OtaManager::AUTOFETCH_SIGNED ? b[3] : OtaManager::AUTOFETCH_OFF);
  c.autoinstall = (b[4] == OtaContext::AUTOINSTALL_TRUSTED) ? b[4] : OtaContext::AUTOINSTALL_OFF;
  c.manager.set_seed_mode(b[5]);
  c.manager.set_serve_pct(b[6]);
  c.manager.set_max_hops(b[7] <= 8 ? b[7] : OTA_HOP_LIMIT_DEFAULT);
  uint16_t cp = rd_u16le(b + 8), adv = rd_u16le(b + 10);
  c.manager.set_checkpoint_blocks(cp <= 4096 ? cp : OTA_CHECKPOINT_BLOCKS);
  c.manager.set_advert_mins(adv <= 10080 ? adv : OTA_ADVERT_INTERVAL_MINS);
  memcpy(c.console_pw, b + 12, 16); c.console_pw[16] = 0;
  c.pending_install = (b[28] & 1) != 0; c.blocked = (b[28] & 2) != 0;
  memcpy(c.pending_mid, b + 29, 4); memcpy(c.pending_from, b + 33, 8); memcpy(c.blocked_mid, b + 41, 4);
  c.allow.clear();
  for (uint8_t i = 0; i < nk; i++) c.allow.add(b + OTA_CFG_FIXED + (uint32_t)i * 32);
  return true;
}

bool ota_config_save(const OtaContext& c) {
  uint8_t b[OTA_CFG_FIXED + MAX_OTA_SIGNERS * 32];
  memset(b, 0, sizeof(b));
  b[0] = 'O'; b[1] = 'C'; b[2] = OTA_CFG_VER;
  b[3] = c.manager.autofetch(); b[4] = c.autoinstall;
  b[5] = c.manager.seed_mode(); b[6] = c.manager.serve_pct(); b[7] = c.manager.max_hops();
  wr_u16le(b + 8, c.manager.checkpoint_blocks()); wr_u16le(b + 10, c.manager.advert_mins());
  memcpy(b + 12, c.console_pw, 16);
  b[28] = (c.pending_install ? 1 : 0) | (c.blocked ? 2 : 0);
  memcpy(b + 29, c.pending_mid, 4); memcpy(b + 33, c.pending_from, 8); memcpy(b + 41, c.blocked_mid, 4);
  uint8_t nk = c.allow.count();
  b[OTA_CFG_FIXED - 1] = nk;
  for (uint8_t i = 0; i < nk; i++) memcpy(b + OTA_CFG_FIXED + (uint32_t)i * 32, c.allow.get(i), 32);
  uint32_t len = OTA_CFG_FIXED + (uint32_t)nk * 32;
  #if defined(NRF52_PLATFORM)
    OTA_CFG_FS.remove(OTA_CFG_PATH);
    File f = OTA_CFG_FS.open(OTA_CFG_PATH, FILE_O_WRITE);
  #else
    File f = OTA_CFG_FS.open(OTA_CFG_PATH, "w", true);
  #endif
  if (!f) return false;
  bool ok = f.write(b, len) == len;
  f.close();
  return ok;
}

#else   // no filesystem known for this platform: settings last until reboot

bool ota_config_load(OtaContext&) { return false; }
bool ota_config_save(const OtaContext&) { return false; }

#endif

} // namespace ota
} // namespace mesh
