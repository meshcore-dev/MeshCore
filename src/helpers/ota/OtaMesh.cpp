// Mesh <-> OTA glue: the definitions of the four Mesh::ota*() hooks declared in OtaMeshHooks.inc. This
// is the ONLY place where the OTA engine meets the mesh (packet type, flooding, timers, persistence), so
// every role — repeater, companion, room server, sensor — gets OTA without per-example wiring, and the
// core Mesh.cpp/Mesh.h carry nothing but the hook calls.

#if defined(ENABLE_OTA)

#include <Mesh.h>
#include "OtaContext.h"
#include "OtaConfig.h"
#include "OtaSelf.h"

// OTA is strictly best-effort background traffic: lowest TX priority (sent only when nothing else is
// queued), and it never takes the last packets of the shared pool.
#ifndef OTA_TX_PRIORITY
  #define OTA_TX_PRIORITY 250
#endif
#ifndef OTA_FWD_MIN_FREE
  #define OTA_FWD_MIN_FREE 4            // relay an OTA flood only while this many pool slots stay free
#endif
#ifndef OTA_TX_MIN_FREE
  #define OTA_TX_MIN_FREE 4             // originate an OTA packet only while this many pool slots stay free
#endif
#ifndef OTA_TICK_MS
  #define OTA_TICK_MS 3000UL            // fetch retry / scheduled-query tick
#endif
#ifndef OTA_ANNOUNCE_BOOT_MS
  #define OTA_ANNOUNCE_BOOT_MS 8000UL   // first beacon ~8 s after boot (radio up)
#endif
#ifndef OTA_ANNOUNCE_BURST
  #define OTA_ANNOUNCE_BURST 4          // a few closely spaced boot beacons so neighbours catch one
#endif
#ifndef OTA_ANNOUNCE_BURST_MS
  #define OTA_ANNOUNCE_BURST_MS 20000UL
#endif
#ifndef OTA_ANNOUNCE_DISABLED_POLL_MS
  #define OTA_ANNOUNCE_DISABLED_POLL_MS 600000UL   // periodic advert off: re-check the setting this often
#endif
#ifndef OTA_CONFIRM_MS
  #define OTA_CONFIRM_MS 60000UL        // a freshly applied image is confirmed after running this long
#endif

namespace mesh {

namespace {
struct GlueState {
  unsigned long next_tick = 0;
  unsigned long next_announce = 0;
  unsigned long confirm_at = 0;
  uint8_t  announce_count = 0;
  bool     resumed = false;             // one-shot boot resume of a partial fetch done
  bool     autoinstall_tried = false;   // for the current COMPLETE fetch
  bool     confirmed = false;
} g;

void send_adapter(void* ctx, const uint8_t* msg, uint16_t len, bool /*flood: every OTA packet is a flood*/) {
  ((Mesh*)ctx)->otaSend(msg, len);
}
uint32_t airtime_adapter(void* ctx, uint16_t len) { return ((Mesh*)ctx)->otaAirtime(len); }
}  // namespace

uint32_t Mesh::otaAirtime(uint16_t len) { return _radio->getEstAirtimeFor(len + 4); }   // + header/path bytes

void Mesh::otaBegin() {
  ota::OtaContext& oc = ota::ota_ctx();
  uint32_t tid = 0;
  const char* hw = "";
  #ifdef MOTA_TARGET_ID
    tid = (uint32_t)(MOTA_TARGET_ID);   // sha2-256:4(env name); the EndF trailer wins if present
  #endif
  #ifdef MOTA_HW_ID
    hw = MOTA_HW_ID;
  #endif
  oc.begin(tid, send_adapter, this, hw);
  oc.manager.set_seeder_id(self_id.pub_key);
  oc.manager.set_airtime_fn(airtime_adapter, this);
  oc.config_loaded = ota::ota_config_load(oc);           // filesystem is mounted by the time the mesh begins
  oc.settleInstall();                   // did the last install take? (else: never auto-retry that update)
  g = GlueState();
  g.next_announce = futureMillis(OTA_ANNOUNCE_BOOT_MS);
  g.confirm_at = futureMillis(OTA_CONFIRM_MS);
}

void Mesh::otaSend(const uint8_t* msg, uint16_t len) {
  if (len > sizeof(Packet::payload)) return;
  if (_mgr->getFreeCount() <= OTA_TX_MIN_FREE) return;   // pool is busy with real traffic: drop (requester retries)
  Packet* p = obtainNewPacket();
  if (!p) return;
  p->header = (PAYLOAD_TYPE_OTA << PH_TYPE_SHIFT) | ROUTE_TYPE_FLOOD;
  memcpy(p->payload, msg, len);
  p->payload_len = len;
  p->setPathHashSizeAndCount(1, 0);
  _tables->markSeen(p);                 // mark as sent, in case it floods back to us
  sendPacket(p, OTA_TX_PRIORITY);
}

DispatcherAction Mesh::otaRecv(Packet* pkt) {
  ota::OtaContext& oc = ota::ota_ctx();
  uint8_t hops = oc.manager.max_hops();
  uint8_t n = pkt->getPathHashCount();  // hops travelled to reach us
  if (n > hops) return ACTION_RELEASE;  // beyond our horizon: neither process nor relay
  // Process EVERY accepted copy: handlers are idempotent and retries deliberately repeat identical
  // requests, so gating on the seen-table would swallow them. It only decides whether to re-flood.
  bool seen = _tables->wasSeen(pkt);
  if (!seen) _tables->markSeen(pkt);
  oc.manager.set_clock(_ms->getMillis());
  oc.manager.on_message(pkt->payload, pkt->payload_len);
  oc.track_session(oc.manager.fetchState(), _ms->getMillis());
  if (!seen && pkt->isRouteFlood() && !pkt->isMarkedDoNotRetransmit()
      && n < hops
      && (n + 1) * pkt->getPathHashSize() <= MAX_PATH_SIZE
      && _mgr->getFreeCount() > OTA_FWD_MIN_FREE
      && allowPacketForward(pkt)) {
    self_id.copyHashTo(&pkt->path[n * pkt->getPathHashSize()], pkt->getPathHashSize());
    pkt->setPathHashCount(n + 1);
    return ACTION_RETRANSMIT_DELAYED(OTA_TX_PRIORITY, getRetransmitDelay(pkt));
  }
  return ACTION_RELEASE;
}

void Mesh::otaLoop() {
  ota::OtaContext& oc = ota::ota_ctx();

  if (oc.config_dirty) {                // a setting changed (CLI) or install bookkeeping: persist it
    oc.config_dirty = false;
    ota::ota_config_save(oc);
  }

  // Deferred apply-reboot: an approved install does not reboot inline, so its reply (over LoRa the
  // operator's only confirmation) can go out first. Reboot once the outbound queue has drained after a
  // short grace, with a hard cap for a node whose queue never idles.
  if (oc.apply_pending) {
    if (oc.apply_at == 0) {
      oc.apply_at = futureMillis(1500);
      oc.apply_hard = futureMillis(15000);
    } else if (millisHasNowPassed(oc.apply_at) &&
               (_mgr->getOutboundTotal() == 0 || millisHasNowPassed(oc.apply_hard))) {
      ota::ota_reboot_to_apply();       // does not return
    }
    return;
  }

  // A freshly applied image (ESP32) is only confirmed after it has run the mesh loop for a while; a
  // reset before that makes the bootloader fall back to the previous firmware.
  if (!g.confirmed && millisHasNowPassed(g.confirm_at)) {
    g.confirmed = true;
    oc.confirmInstall();
  }

  oc.manager.service();                 // finish non-blocking host-folder reads (cheap; every pass)

  if (millisHasNowPassed(g.next_tick)) {
    oc.manager.set_clock(_ms->getMillis());
    // one-shot: continue a PARTIAL fetch left staged in flash before a reboot. A complete one is not
    // re-adopted at boot (it is offered again when the operator or auto-fetch asks for that update).
    if (!g.resumed) {
      g.resumed = true;
      if (oc.manager.fetchState() == ota::OtaManager::IDLE && oc.manager.resumeStaged(nullptr)
          && oc.manager.fetchState() != ota::OtaManager::FETCHING) {
        oc.manager.reset_session();
      }
    }
    oc.manager.loop();
    oc.track_session(oc.manager.fetchState(), _ms->getMillis());
    g.next_tick = futureMillis(OTA_TICK_MS);
  }

  if (millisHasNowPassed(g.next_announce)) {      // beacon: boot burst, then the configured cadence
    bool in_burst = g.announce_count < OTA_ANNOUNCE_BURST;
    uint32_t mins = oc.manager.advert_mins();     // 0 = periodic advert disabled (boot burst only)
    if ((in_burst || mins != 0) && oc.manager.seed_mode() != ota::OtaManager::SEED_OFF) {
      oc.manager.set_clock(_ms->getMillis());
      if (!oc.serving) oc.serving = ota::ota_serve_self(oc, 0);   // become a source of our own firmware
      oc.manager.announce();
    }
    if (g.announce_count < 250) g.announce_count++;
    g.next_announce = futureMillis(in_burst ? OTA_ANNOUNCE_BURST_MS
                                 : mins != 0 ? mins * 60000UL : OTA_ANNOUNCE_DISABLED_POLL_MS);
  }

  // auto-install, once per COMPLETE fetch. apply_fetched(automatic) enforces signed + trusted signer,
  // matching hardware, own target and a newer version.
  if (oc.manager.fetchState() != ota::OtaManager::COMPLETE) {
    g.autoinstall_tried = false;
  } else if (!g.autoinstall_tried && oc.autoinstall == ota::OtaContext::AUTOINSTALL_TRUSTED) {
    g.autoinstall_tried = true;
    char msg[96];
    oc.apply_fetched(msg, sizeof(msg), true);
  }
}

}  // namespace mesh

#endif  // ENABLE_OTA
