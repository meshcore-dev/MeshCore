#pragma once

#include <Arduino.h>
#include <Mesh.h>
#include <RTClib.h>
#include <target.h>

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  #include <InternalFileSystem.h>
#elif defined(RP2040_PLATFORM)
  #include <LittleFS.h>
#elif defined(ESP32)
  #include <SPIFFS.h>
  using File = fs::File;
#endif

#ifdef WITH_RS232_BRIDGE
#include "helpers/bridges/RS232Bridge.h"
#define WITH_BRIDGE
#endif

#ifdef WITH_ESPNOW_BRIDGE
#include "helpers/bridges/ESPNowBridge.h"
#define WITH_BRIDGE
#endif

#include <helpers/AdvertDataHelpers.h>
#include <helpers/ArduinoHelpers.h>
#include <helpers/ClientACL.h>
#include <helpers/ReplyEchoGuard.h>
#include <helpers/CommonCLI.h>
#include <helpers/IdentityStore.h>
#include <helpers/SimpleMeshTables.h>
#include <helpers/FloodSuppression.h>
#include <helpers/NeighbourLinkTable.h>
#include <helpers/StaticPoolPacketManager.h>
#include <helpers/StatsFormatHelper.h>
#include <helpers/TxtDataHelpers.h>
#include <helpers/RegionMap.h>
#include <helpers/RoutingPolicy.h>
#include "RateLimiter.h"

#ifdef WITH_BRIDGE
extern AbstractBridge* bridge;
#endif

struct RepeaterStats {
  uint16_t batt_milli_volts;
  uint16_t curr_tx_queue_len;
  int16_t  noise_floor;
  int16_t  last_rssi;
  uint32_t n_packets_recv;
  uint32_t n_packets_sent;
  uint32_t total_air_time_secs;
  uint32_t total_up_time_secs;
  uint32_t n_sent_flood, n_sent_direct;
  uint32_t n_recv_flood, n_recv_direct;
  uint16_t err_events;                // was 'n_full_events'
  int16_t  last_snr;   // x 4
  uint16_t n_direct_dups, n_flood_dups;
  uint32_t total_rx_air_time_secs;
  uint32_t n_recv_errors;
};

// (MAX_CLIENTS now comes from helpers/ClientACL.h — upstream centralised it there, still 32)

#ifndef MAX_ATTACHED_CLIENTS
  #define MAX_ATTACHED_CLIENTS  16
#endif
#ifndef ATTACHED_CLIENT_FRESH_S
  #define ATTACHED_CLIENT_FRESH_S  (24UL * 3600UL)   // ~24h -- attached leaf clients are stable
#endif

// --- Active TRACE coverage measurement (populates _nbr_links) ---
// Coverage among M's near neighbours is MEASURED by round-trip TRACEs, not inferred
// from overheard flood paths. Capped to the strongest few neighbours to bound airtime.
#ifndef NEAR_NEIGHBOUR_COVERAGE_CAP
  #define NEAR_NEIGHBOUR_COVERAGE_CAP  5    // max near neighbours M guarantees coverage for
#endif
#define TRACE_MEAS_HASH_SIZE           2    // bytes/hash in a coverage TRACE visit-list (2 avoids prefix collisions)
#define TRACE_MEAS_TIMEOUT_MS          8000 // retry once, then give up, if a coverage TRACE does not return in time (3 hops + relay delays + queueing behind floods at pri 5 -- 3s declared busy-net failures premature)
#define TRACE_PENDING_MAX              8    // in-flight coverage traces (<=4 pairs x 2 directions)
// Part 3 -- unidirectional-link handling. M->N is never measured directly; it is inferred
// from coverage-TRACE first-hop outcomes: a [N,*] trace returns iff M's TX reached N. After
// K consecutive first-hop-N 2nd-miss timeouts (and no success), N is treated M-unreachable
// and dropped from the protection set (M owes coverage only to neighbours it can reach).
#define M_REACH_UNREACHABLE_TIMEOUTS  2                  // consec first-hop-N timeouts -> M-unreachable
#define M_REACH_RECONFIRM_MS          (24UL*3600UL*1000UL)  // re-test a confirmed link after this idle (antenna drift)
#define M_REACH_RETEST_MS             (6UL*3600UL*1000UL)   // after this long excluded, a node's pairs are probed again (recovery path)
#ifndef MEAS_TOP_HYST_X4
  #define MEAS_TOP_HYST_X4  12   // 3 dB (x4 SNR units): a challenger must beat the weakest sticky-set member by this much to swap in
#endif

struct NeighbourInfo {
  mesh::Identity id;
  uint32_t advert_timestamp;
  uint32_t heard_timestamp;
  int8_t snr; // multiplied by 4, user should divide to get float value
  // Part 3: M->this-neighbour reachability, inferred from coverage-TRACE first-hop outcomes.
  bool     m_reach_confirmed;     // a [N,*] coverage trace has returned (M->N works)
  uint8_t  m_reach_timeouts;      // consecutive first-hop-N 2nd-miss timeouts since last confirm
  uint32_t m_reach_last_ok_ms;    // millis() of the last first-hop-N success (aging)
  uint32_t m_reach_last_fail_ms;  // millis() of the last hop-1-unobserved 2nd-miss (re-test clock while excluded)
};

// A leaf CLIENT (companion/sensor/room-server) directly attached to this repeater
// (M is its first hop). Tracked so suppression does not starve attached clients of
// floods they need. Match key is the 1-byte path hash (prefix[0]); `prefix` carries
// up to 4 identity bytes for display (4 from an advert, 1 from a message src_hash).
struct AttachedClient {
  uint8_t  prefix[4];   // identity prefix learned (match key = prefix[0])
  uint8_t  prefix_len;  // bytes actually known: 4 (advert) or 1 (msg src_hash)
  uint32_t last_seen;   // RTC seconds
  bool     active;
};

#ifndef FIRMWARE_BUILD_DATE
  #define FIRMWARE_BUILD_DATE   "15 Oct 2026"
#endif

#ifndef FIRMWARE_VERSION
  #define FIRMWARE_VERSION   "v1.18.0"
#endif

#define PACKET_LOG_FILE  "/packet_log"

class MyMesh : public mesh::Mesh, public CommonCLICallbacks {
  FILESYSTEM* _fs;
  uint32_t last_millis;
  uint64_t uptime_millis;
  unsigned long next_local_advert, next_flood_advert;
  bool _logging;
  NodePrefs _prefs;
  ClientACL  acl;
  ReplyEchoGuard _reply_echo;
  CommonCLI _cli;
  uint8_t reply_data[MAX_PACKET_PAYLOAD];
  uint8_t reply_path[MAX_PATH_SIZE];
  uint8_t reply_path_len;
  TransportKeyStore key_store;
  RegionMap region_map, temp_map;
  RegionEntry* load_stack[8];
  RegionEntry* recv_pkt_region;
  TransportKey default_scope;
  uint32_t last_read_time;
  RateLimiter discover_limiter, anon_limiter;
  FloodSuppressionTable _flood_supp;   // redundancy-aware FLOOD suppression state
  NeighbourLinkTable _nbr_links;       // inter-near-neighbour reach edges (coverage inference)
  AttachedClient _attached[MAX_ATTACHED_CLIENTS] = {};  // directly-attached leaf clients (client-aware suppression)
  // Near-neighbour freshness window for the coverage test and the adaptive-density
  // count. Träge (6 h): a repeater briefly unheard (>1 h) but still reachable via the
  // forwarded floods it relays (touchNeighbourByHash) must not drop out of the near
  // set -- that churn would re-measure its coverage pairs. Local adverts (2 min) and
  // every forwarded flood refresh 1-hop neighbours far more often than this window.
  static const uint32_t NEIGHBOUR_FRESH_S = 6UL * 3600UL;
  // Adaptive (neighbour-derived) effective params, recomputed in loop() under #if MAX_NEIGHBOURS.
  uint8_t  _fs_eff_c;            // derived threshold C (0 = off); used when _fs_adaptive_active
  int8_t   _fs_eff_hi;           // derived snr_hi (dB); used when _fs_adaptive_active
  int8_t   _fs_eff_lo;           // derived snr_lo (dB); used when _fs_adaptive_active
  bool     _fs_adaptive_active;  // neighbour data available this cycle? (else static fallback)
  uint8_t  _fs_pending_c;        // debounce: candidate c awaiting a 2nd confirming cycle
  uint32_t _fs_next_recompute_ms;
  uint32_t _fs_seen;        // distinct floods heard (denominator of suppression ratio)
  uint32_t _fs_suppressed;  // floods whose rebroadcast was made redundant (numerator)
  // Observability breakdown of the suppression numerator (surfaced in `get flood.suppress`).
  uint32_t _fs_supp_graph;        // suppressed by the coverage-graph test
  uint32_t _fs_supp_snr_fallback; // suppressed by the SNR-repeat fallback
  // --- Active TRACE coverage measurement state (populates _nbr_links) ---
  struct PendingTrace {
    uint32_t tag;
    uint8_t  a[TRACE_MEAS_HASH_SIZE];   // reacher hash prefix (a reaches b)
    uint8_t  b[TRACE_MEAS_HASH_SIZE];   // reached  hash prefix
    uint32_t sent_ms;
    uint8_t  retries;                    // 0 or 1 (single retry on timeout)
    bool     hop1_seen;                  // we overheard a relaying this trace -> M->a works (hop attribution)
    bool     active;
  };
  PendingTrace _trace_pending[TRACE_PENDING_MAX] = {};
  uint32_t      _trace_tag_next = 1;   // 0 reserved as sendCoverageTrace() failure sentinel
  unsigned long _next_meas_check_ms = 0;   // cadenced diff/expiry check
  unsigned long _meas_jitter_until = 0;    // inter-burst jitter backoff
  uint8_t       _meas_rr_offset = 0;       // round-robin start index into the flat directed-pair list (advanced per probe)
  // Sticky measurement top-set (hysteresis over topNearNeighbours; see coverageTopNeighbours).
  // Hash-keyed so entries survive neighbours[] LRU reordering; indices re-validated each tick.
  struct MeasTopPeer { uint8_t hash[TRACE_MEAS_HASH_SIZE]; int8_t idx; bool used; };
  MeasTopPeer _meas_top[NEAR_NEIGHBOUR_COVERAGE_CAP] = {};
  uint32_t      _meas_sent = 0, _meas_returned = 0, _meas_edge = 0, _meas_timeout = 0, _meas_neg = 0;  // coverage-TRACE observability (surfaced in `near`)
  uint32_t      _meas_reach_tmo = 0;   // 2nd-miss timeouts attributed to hop-1 (M->a) -- (a,b) left unknown (surfaced in `near` as rtmo)
  uint32_t      _meas_harvested = 0, _meas_harvest_neg = 0;  // Part 2: edges/negatives adopted from overheard neighbours' TRACES (surfaced in `near` as harv)
  uint32_t      _meas_passive = 0;   // passive flood-path edge observations (refresh count, not distinct edges; surfaced in `near` as pasv)
  uint32_t pending_discover_tag;
  unsigned long pending_discover_until;
  bool region_load_active;
  unsigned long dirty_contacts_expiry;
#if MAX_NEIGHBOURS
  NeighbourInfo neighbours[MAX_NEIGHBOURS];
#endif
  CayenneLPP telemetry;
  unsigned long set_radio_at, revert_radio_at;
  float pending_freq;
  float pending_bw;
  uint8_t pending_sf;
  uint8_t pending_cr;
  int  matching_peer_indexes[MAX_CLIENTS];
#if defined(WITH_RS232_BRIDGE)
  RS232Bridge bridge;
#elif defined(WITH_ESPNOW_BRIDGE)
  ESPNowBridge bridge;
#endif

  void putNeighbour(const mesh::Identity& id, uint32_t timestamp, float snr);
  void touchNeighbourByHash(const mesh::Packet* packet);  // refresh a KNOWN neighbour's liveness/SNR from an overheard forward
  void learnPassivePathEdges(const mesh::Packet* pkt);    // adopt presence-only a->b edges from consecutive NEAR hops of an overheard flood path
  bool isNearNeighbour(int i, uint32_t now) const;        // fresh (<=NEIGHBOUR_FRESH_S) and SNR>=snr_lo
  bool isExcludedFromProtection(int i, uint32_t now_ms) const;  // M cannot transmit-reach neighbours[i] -> not owed coverage
  bool measProbeAllowed(int i, uint32_t now_ms) const;          // may we PROBE pairs involving neighbours[i]? (excluded: only on the periodic re-test)
  int8_t findNearNeighbour(const uint8_t* h, uint8_t hs, uint32_t now) const;  // index of near neighbour matching hash, else -1
  int8_t findUniqueNearNeighbour(const uint8_t* h, uint8_t hs, uint32_t now) const;  // as above, but -1 unless EXACTLY ONE near neighbour shares the prefix (collision-safe resolution)
  uint8_t topNearNeighbours(int8_t out[], uint8_t max_n, uint32_t now) const;  // fill out[] with up to max_n near-neighbour INDICES, strongest SNR first
  uint8_t coverageTopNeighbours(int8_t out[], uint32_t now);  // STICKY measurement-only top set (hysteresis over topNearNeighbours; suppression keeps the raw ranking)
  int8_t findInTopNear(const uint8_t* h, uint8_t hs, const int8_t* top, uint8_t top_n) const;  // index (into neighbours[]) of a top-N peer matching hash, else -1
  bool allNearNeighboursCovered(const FloodSuppressionEntry& e, uint32_t now) const;  // >=1 top-N near && every one in e.covered
  bool nearReaches(int from_i, int to_j, uint8_t hs) const;  // fresh DIRECTED reach edge: neighbours[from_i] reaches neighbours[to_j] (to_j heard from_i). Freshness is millis-based (TTL is in ms).
  uint32_t sendCoverageTrace(const mesh::Identity& a, const mesh::Identity& b);  // round-trip [a,b,self] TRACE measuring a->b; returns tag (0 on pool-full)
  void stepCoverageMeasurement();  // cadenced: timeout/retry sweep + top-N diff/expiry + send
  bool clientProtectionAllowsSuppress(const mesh::Packet* pkt, uint32_t now) const;  // 3-tier client-aware gate (always active; repeater-originated adverts count as Tier A)
  void addOrRefreshAttachedClient(const uint8_t* prefix, uint8_t plen, uint32_t now);  // seed/refresh attached leaf client (prefix[0] is the match key)
  bool attachedClientMatches(uint8_t hash1, uint32_t now) const; // is hash1 a fresh attached client? (hash1 vs prefix[0])
  void removeAttachedClient(uint8_t hash1);                      // reconcile: node turned out to be a repeater (hash1 vs prefix[0])
  void purgeAttachedClients(uint32_t now);                        // evict stale clients (~24h)
  bool isKnownRepeaterHash1(uint8_t hash1) const;                 // does this 1-byte hash match a known repeater neighbour?
  void cancelPendingFloodOutbound(const uint8_t* hash);   // cancel our scheduled flood rebroadcast (if any)
  void updateAdaptiveFloodParams();                       // derive _fs_eff_c/_fs_eff_hi from neighbour table
  uint8_t effectiveFloodSuppressC() const;                // adaptive? _fs_eff_c : flood_suppress_c
  int8_t effectiveFloodSuppressSnrHi() const;             // adaptive? _fs_eff_hi : flood_suppress_snr_hi
  int8_t effectiveFloodSuppressSnrLo() const;             // adaptive? _fs_eff_lo : flood_suppress_snr_lo
  uint8_t handleLoginReq(const mesh::Identity& sender, const uint8_t* secret, uint32_t sender_timestamp, const uint8_t* data, bool is_flood);
  uint8_t handleAnonRegionsReq(const mesh::Identity& sender, uint32_t sender_timestamp, const uint8_t* data);
  uint8_t handleAnonOwnerReq(const mesh::Identity& sender, uint32_t sender_timestamp, const uint8_t* data);
  uint8_t handleAnonClockReq(const mesh::Identity& sender, uint32_t sender_timestamp, const uint8_t* data);
  int handleRequest(ClientInfo* sender, uint32_t sender_timestamp, uint8_t* payload, size_t payload_len);
  int handleRequest(ClientInfo *sender, uint32_t sender_timestamp, uint8_t req_type, uint8_t *payload, size_t payload_len);
  mesh::Packet* createSelfAdvert();

  File openAppend(const char* fname);
  bool isLooped(const mesh::Packet* packet, const uint8_t max_counters[]);
  bool telemHasChanged(ClientInfo* c);

protected:
  float getAirtimeBudgetFactor() const override {
    return _prefs.airtime_factor;
  }

  bool allowPacketForward(const mesh::Packet* packet) override;
  const char* getLogDateTime() override;
  void logRxRaw(float snr, float rssi, const uint8_t raw[], int len) override;

  void logRx(mesh::Packet* pkt, int len, float score) override;
  void onTraceRecv(mesh::Packet* packet, uint32_t tag, uint32_t auth_code, uint8_t flags, const uint8_t* path_snrs, const uint8_t* path_hashes, uint8_t path_len) override;
  void logTx(mesh::Packet* pkt, int len) override;
  void logTxFail(mesh::Packet* pkt, int len) override;
  int calcRxDelay(float score, uint32_t air_time) const override;

  uint32_t getRetransmitDelay(const mesh::Packet* packet) override;
  uint32_t getDirectRetransmitDelay(const mesh::Packet* packet) override;

  int getInterferenceThreshold() const override {
    return _prefs.interference_threshold;
  }
  bool getCADEnabled() const override {
    return _prefs.cad_enabled;
  }
  int getAGCResetInterval() const override {
    return ((int)_prefs.agc_reset_interval) * 4000;   // milliseconds
  }
  uint8_t getExtraAckTransmitCount() const override {
    return _prefs.multi_acks;
  }

#if ENV_INCLUDE_GPS == 1
  void applyGpsPrefs() {
    if (sensors.getSettingByKey("gps_interval") != nullptr) {
      // gps_interval was introduced only for EnvironmentSensorManager
      // and has little interest ... kept only as a legacy
      char interval[11];
      snprintf(interval, sizeof(interval), "%lu", (unsigned long)_prefs.gps_interval);
      sensors.setSettingValue("gps_interval", interval);
    }
    _prefs.getGpsPrefs()->apply(sensors);
  }
#endif

  mesh::DispatcherAction onRecvPacket(mesh::Packet* pkt) override;

  void onAnonDataRecv(mesh::Packet* packet, const uint8_t* secret, const mesh::Identity& sender, uint8_t* data, size_t len) override;
  int searchPeersByHash(const uint8_t* hash) override;
  void getPeerSharedSecret(uint8_t* dest_secret, int peer_idx) override;
  void onAdvertRecv(mesh::Packet* packet, const mesh::Identity& id, uint32_t timestamp, const uint8_t* app_data, size_t app_data_len);
  void onPeerDataRecv(mesh::Packet* packet, uint8_t type, int sender_idx, const uint8_t* secret, uint8_t* data, size_t len) override;
  bool onPeerPathRecv(mesh::Packet* packet, int sender_idx, const uint8_t* secret, uint8_t* path, uint8_t path_len, uint8_t extra_type, uint8_t* extra, uint8_t extra_len) override;
  void onControlDataRecv(mesh::Packet* packet) override;

  void sendFloodReply(mesh::Packet* packet, unsigned long delay_millis, uint8_t path_hash_size);

public:
  MyMesh(mesh::MainBoard& board, mesh::Radio& radio, mesh::MillisecondClock& ms, mesh::RNG& rng, mesh::RTCClock& rtc, mesh::MeshTables& tables);

  void begin(FILESYSTEM* fs);
  void sendNodeDiscoverReq(uint32_t delay_millis = 0);
  const char* getFirmwareVer() override { return FIRMWARE_VERSION; }
  const char* getBuildDate() override { return FIRMWARE_BUILD_DATE; }
  const char* getRole() override { return "repeater"; }
  const char* getNodeName() { return _prefs.node_name; }
  NodePrefs* getNodePrefs() {
    return &_prefs;
  }
  bool isHiddenNode() const {
    return _prefs.advert_interval == 0 && _prefs.flood_advert_interval == 0;
  }

  void savePrefs() override {
    _cli.savePrefs(_fs);
  }

  void sendFloodScoped(const TransportKey& scope, mesh::Packet* pkt, uint32_t delay_millis, uint8_t path_hash_size);

  // CommonCLICallbacks
  void applyTempRadioParams(float freq, float bw, uint8_t sf, uint8_t cr, int timeout_mins) override;
  bool formatFileSystem() override;
  void sendSelfAdvertisement(int delay_millis, bool flood) override;
  void updateAdvertTimer() override;
  void updateFloodAdvertTimer() override;

  void setLoggingOn(bool enable) override { _logging = enable; }

  void eraseLogFile() override {
    _fs->remove(PACKET_LOG_FILE);
  }

  void dumpLogFile() override;
  void setTxPower(int8_t power_dbm) override;
  void formatNeighborsReply(char *reply) override;
  void formatClientsReply(char *reply) override;                 // list attached leaf clients
  void formatReachReply(char *reply, const uint8_t* hash, uint8_t hash_len) override;  // reach edges of a near repeater
  void formatNearReply(char *reply) override;                    // near coverage peers + snr_lo threshold
  void removeNeighbor(const uint8_t* pubkey, int key_len) override;
  void onBlacklistEntryAdded(const uint8_t* key4) override;
  void formatStatsReply(char *reply) override;
  void formatRadioStatsReply(char *reply) override;
  void formatPacketStatsReply(char *reply) override;
  void formatFloodSuppressRatioReply(char *reply) override;
  void startRegionsLoad() override;
  bool saveRegions() override;
  void onDefaultRegionChanged(const RegionEntry* r) override;

  mesh::LocalIdentity& getSelfId() override { return self_id; }

  void saveIdentity(const mesh::LocalIdentity& new_id) override;
  void clearStats() override;

  void handleCommand(uint32_t sender_timestamp, char* command, char* reply);
  void loop();

#if defined(WITH_BRIDGE)
  void setBridgeState(bool enable) override {
    if (enable == bridge.isRunning()) return;
    if (enable)
    {
      bridge.begin();
    }
    else 
    {
      bridge.end();
    }
  }

  void restartBridge() override {
    if (!bridge.isRunning()) return;
    bridge.end();
    bridge.begin();
  }
#endif

  // To check if there is pending work
  bool hasPendingWork() const;

  bool setRxBoostedGain(bool enable) override;

  #if defined(USE_LR2021)
  virtual bool configSideDetectors(const uint8_t sideDetSFs[], uint8_t num, float bw) override;
  #endif

};
