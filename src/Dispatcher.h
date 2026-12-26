#pragma once

#include <MeshCore.h>
#include <Identity.h>
#include <Packet.h>
#include <Utils.h>
#include <string.h>

namespace mesh {

/**
 * \brief  Abstraction of local/volatile clock with Millisecond granularity.
*/
class MillisecondClock {
public:
  virtual unsigned long getMillis() = 0;
};

/**
 * \brief  Abstraction of this device's packet radio.
*/
class Radio {
public:
  virtual void begin() { }

  /**
   * \brief  polls for incoming raw packet.
   * \param  bytes  destination to store incoming raw packet.
   * \param  sz   maximum packet size allowed.
   * \returns 0 if no incoming data, otherwise length of complete packet received.
  */
  virtual int recvRaw(uint8_t* bytes, int sz) = 0;

  /**
   * \returns  estimated transmit air-time needed for packet of 'len_bytes', in milliseconds.
  */
  virtual uint32_t getEstAirtimeFor(int len_bytes) = 0;

  virtual float packetScore(float snr, int packet_len) = 0;

  /**
   * \brief  starts the raw packet send. (no wait)
   * \param  bytes   the raw packet data
   * \param  len  the length in bytes
   * \returns true if successfully started
  */
  virtual bool startSendRaw(const uint8_t* bytes, int len) = 0;

  /**
   * \returns true if the previous 'startSendRaw()' completed successfully.
  */
  virtual bool isSendComplete() = 0;

  /**
   * \brief  a hook for doing any necessary clean up after transmit.
  */
  virtual void onSendFinished() = 0;

  /**
   * \brief  do any processing needed on each loop cycle
   */
  virtual void loop() { }

  virtual int getNoiseFloor() const { return 0; }

  virtual void triggerNoiseFloorCalibrate(int threshold) { }

  virtual void setCADEnabled(bool enable) { }

  virtual void resetAGC() { }

  virtual bool isInRecvMode() const = 0;

  /**
   * \returns  true if the radio is currently mid-receive of a packet.
  */
  virtual bool isReceiving() { return false; }

  virtual float getLastRSSI() const { return 0; }
  virtual float getLastSNR() const { return 0; }
};

/**
 * \brief  An abstraction for managing instances of Packets (eg. in a static pool),
 *        and for managing the outbound packet queue.
*/
class PacketManager {
public:
  virtual Packet* allocNew() = 0;
  virtual void free(Packet* packet) = 0;

  virtual void queueOutbound(Packet* packet, uint8_t priority, uint32_t scheduled_for) = 0;
  virtual Packet* getNextOutbound(uint32_t now) = 0;    // by priority
  virtual Packet* peekNextOutbound(uint32_t now) { return NULL; }   // same as getNextOutbound but non-consuming (default: none)
  virtual int getOutboundCount(uint32_t now) const = 0;
  virtual int getOutboundTotal() const = 0;
  virtual int getFreeCount() const = 0;
  virtual Packet* getOutboundByIdx(int i) = 0;
  virtual Packet* removeOutboundByIdx(int i) = 0;
  virtual void queueInbound(Packet* packet, uint32_t scheduled_for) = 0;
  virtual Packet* getNextInbound(uint32_t now) = 0;
};

typedef uint32_t  DispatcherAction;

#define ACTION_RELEASE           (0)
#define ACTION_MANUAL_HOLD       (1)
#define ACTION_RETRANSMIT(pri)   (((uint32_t)1 + (pri))<<24)
#define ACTION_RETRANSMIT_DELAYED(pri, _delay)  ((((uint32_t)1 + (pri))<<24) | (_delay))

#define ERR_EVENT_FULL              (1 << 0)
#define ERR_EVENT_CAD_TIMEOUT       (1 << 1)
#define ERR_EVENT_STARTRX_TIMEOUT   (1 << 2)
#define ERR_EVENT_WATCHDOG_RESET    (1 << 3)
#define ERR_EVENT_DIAG1             (1 << 8)    // role-specific error flag

// Pool-shedding backpressure: when the free packet pool (slots available for allocNew/RX) drops
// to or below this threshold, skip DIRECT resends (resendPacket) to protect RX liveness. The
// PRIMARY direct forward is never shed (different path) — only redundant resends. Tune per pool
// size (repeaters=32, companions=16); default covers a short RX burst.
#ifndef POOL_SHED_FREE_THRESHOLD
  #define POOL_SHED_FREE_THRESHOLD  6
#endif

// Resend window model. The resend must wait for the DOWNSTREAM relay's forward to arrive and
// cancel it via isRetryMatch. The forward latency decomposes into:
//   - a fixed part: relay processing + LBT/CAD-retry (in 120ms units) + optional dwell + scheduling,
//   - an airtime-proportional part: the relay's forward TX (~1x airtime) + its retransmit_delay.
// The window is therefore modelled as:   W = C0 + K*airtime + margin + (attempt-1)*jitter
// C0 (RESEND_DEFERRAL_FIXED_MS) is a STATIC value calibrated from observer runs — the measured
// fixed forward-latency component, SF-INDEPENDENT because the SF-dependent forward TX airtime is
// carried entirely by the K*airtime term (getEstAirtimeFor already encodes the configured SF/BW/CR).
// So one formula covers any spreading factor without a per-regime constant or an SF branch. The
// former flat 5x-airtime multiplier could not represent the fixed part and under-covered it at low SF
// (SF5/SF8), where airtime is only a few ms while the fixed relay deferral is ~600 ms. (An earlier
// runtime-adaptive C via EWMA on overheard forwards was removed as over-engineering: the forward
// latency is stable, so the EWMA converged to the same value a correctly-set static C0 gives.)
#ifndef RESEND_DEFERRAL_FIXED_MS
  // C0: fixed (airtime-INDEPENDENT) forward-latency component = relay processing + waiting for a
  // busy channel + scheduling. 1500 ms was first calibrated on a test branch that also carried the
  // quiet-dwell TX gate (SF10 long-message A/B, 2026-07-21). Quiet-dwell is NOT part of this change,
  // so the value was checked on a hardware bench without it (2026-11-18: SF8 / BW 62.5, 32 direct
  // messages of 60 and 160 characters over two relays, every third send disturbed by a jammer,
  // passive observer log). There the next hop's forward began 0.65 s (median) to 1.67 s (p90) after
  // the sender's transmission had ended, at most 2.63 s when the relay first had to wait for the
  // jammer. With C0 = 1500 ms all 63 message forwards were inside the window; with 600 ms the resend
  // would have raced four of them - forwards that the relay had to delay because of the jammer.
  // The value is kept: a resend that
  // fires early costs a colliding duplicate, one that waits costs recovery latency only. The cost at
  // low spreading factors is that waiting time: a queued resend holds a pool slot for at least C0.
  #define RESEND_DEFERRAL_FIXED_MS   1500
#endif
#ifndef RESEND_DEFERRAL_AIRTIME_X
  #define RESEND_DEFERRAL_AIRTIME_X  2     // K: forward TX (1x) + mean downstream retransmit_delay (~1x), expressed in airtimes
#endif
#ifndef RESEND_DEFERRAL_MARGIN_MS
  #define RESEND_DEFERRAL_MARGIN_MS  40    // extra safety for scheduling jitter / latency variance
#endif
// Airtime-PROPORTIONAL ceiling on W, replacing the earlier flat RESEND_DEFERRAL_MAX_MS (=1500). The
// flat cap clipped the formula's K*airtime term for any payload > ~85 B at SF10, so long messages were
// pinned at 1500 ms regardless of length — below even the fastest observed forward latency. The
// ceiling now grows with airtime: CAP_BASE + CAP_AIRTIME_X*airtime. CAP_AIRTIME_X (3) >= K (2), so the
// ceiling always sits above the formula for realistic packets and the formula governs; it only bounds
// genuinely pathological cases (very high SF / extreme airtime) to keep recovery latency finite.
#ifndef RESEND_DEFERRAL_CAP_BASE_MS
  #define RESEND_DEFERRAL_CAP_BASE_MS   1500  // ceiling floor (tiny-packet / low-SF case)
#endif
#ifndef RESEND_DEFERRAL_CAP_AIRTIME_X
  #define RESEND_DEFERRAL_CAP_AIRTIME_X 3     // ceiling slope in airtimes (>= K so it never under-covers)
#endif
#ifndef RESEND_BACKOFF_JITTER_MS
  #define RESEND_BACKOFF_JITTER_MS   100   // per-attempt stretch (attempt-1)*100 - the light stretch for 2nd/3rd attempt
#endif

/**
 * \brief  How long a queued resend waits before it may go on air, so that the downstream forward
 *         has time to arrive and cancel it:  W = C0 + K*airtime + margin + (attempt-1)*jitter,
 *         capped at the airtime-proportional ceiling CAP_BASE + CAP_AIRTIME_X*airtime.
 * \param  airtime_ms        airtime of the packet in milliseconds (Radio::getEstAirtimeFor)
 * \param  sending_attempts  the resend attempt about to be queued (1 = the first resend)
 * \return  the window in milliseconds
 */
inline uint32_t resendWindowFor(uint32_t airtime_ms, uint8_t sending_attempts) {
  uint32_t w = (uint32_t)RESEND_DEFERRAL_FIXED_MS
             + airtime_ms * RESEND_DEFERRAL_AIRTIME_X
             + RESEND_DEFERRAL_MARGIN_MS
             + (uint32_t)(sending_attempts - 1) * RESEND_BACKOFF_JITTER_MS;
  uint32_t cap = (uint32_t)RESEND_DEFERRAL_CAP_BASE_MS
               + airtime_ms * RESEND_DEFERRAL_CAP_AIRTIME_X;
  return (w > cap) ? cap : w;
}

// Echo feedback per next hop. Resends are cancelled by overhearing the next hop forward the packet.
// If that never happens, every packet through the hop costs the full number of blind resends. The
// node keeps a small counter per next hop and counts a packet only when its SECOND resend went out
// without a forward of that hop having been overheard since the previous packet: then neither the
// first send nor the first resend produced an echo. After RESEND_FEEDBACK_MAX_MISSES such packets in
// a row, at most ONE resend per packet goes to that hop instead of getMaxResendAttempts(). The next
// overheard forward restores the configured value. Nothing is switched off: a hop that never echoes
// still gets its single extra copy, and on a link that merely loses packets the counter is cleared
// by the next forward that is heard (the second resend only goes out when two transmissions in a
// row were lost). No timers are involved.
#ifndef RESEND_FEEDBACK_ENTRIES
  #define RESEND_FEEDBACK_ENTRIES      8    // next hops tracked
#endif
#ifndef RESEND_FEEDBACK_MAX_MISSES
  #define RESEND_FEEDBACK_MAX_MISSES   3    // packets in a row without any overheard forward
#endif

/**
 * \brief  The low-level task that manages detecting incoming Packets, and the queueing
 *      and scheduling of outbound Packets.
*/
class Dispatcher {
  Packet* outbound;  // current outbound packet

  unsigned long outbound_expiry, outbound_start, total_air_time, rx_air_time;
  unsigned long next_tx_time;
  // How long the packet at the head of the outbound queue has found the channel busy so far
  // (0 = not waiting), and which packet that count belongs to. See checkSend(). The count is
  // kept in the width of millis(), so that it survives the wrap of the clock.
  uint32_t cad_busy_start;
  Packet* cad_busy_pkt;
  unsigned long radio_nonrx_start;
  unsigned long next_floor_calib_time, next_agc_reset_time;
  bool  prev_isrecv_mode;
  uint32_t n_sent_flood, n_sent_direct;
  uint32_t n_recv_flood, n_recv_direct;
  uint32_t n_resent_direct;  // subset of n_sent_direct that were resend TXs (sending_attempts>0)
  unsigned long tx_budget_ms;
  float tx_budget_carry;
  unsigned long last_budget_update;
  unsigned long duty_cycle_window_ms;

  // Per-next-hop echo feedback, see RESEND_FEEDBACK_*.
  struct ResendFeedback {
    uint8_t key[3];    // prefix of the next hop's public key, as carried in the path
    uint8_t key_len;   // 0 = unused entry
    uint8_t misses;    // packets in a row whose 2nd resend went out without an overheard forward
  };
  ResendFeedback _resend_feedback[RESEND_FEEDBACK_ENTRIES];
  static bool nextHopKey(const Packet* packet, const uint8_t*& key, uint8_t& key_len);
  ResendFeedback* findResendFeedback(const uint8_t* key, uint8_t key_len);

  void processRecvPacket(Packet* pkt);
  void updateTxBudget();
  void clearCadBusy() { cad_busy_start = 0; cad_busy_pkt = NULL; }

protected:
  PacketManager* _mgr;
  Radio* _radio;
  MillisecondClock* _ms;
  uint16_t _err_flags;

  Dispatcher(Radio& radio, MillisecondClock& ms, PacketManager& mgr)
    : _radio(&radio), _ms(&ms), _mgr(&mgr)
  {
    outbound = NULL;
    total_air_time = rx_air_time = 0;
    next_tx_time = ms.getMillis();
    clearCadBusy();
    next_floor_calib_time = next_agc_reset_time = 0;
    _err_flags = 0;
    radio_nonrx_start = 0;
    prev_isrecv_mode = true;
    tx_budget_ms = 0;
    tx_budget_carry = 0;
    last_budget_update = 0;
    duty_cycle_window_ms = 3600000;
    memset(_resend_feedback, 0, sizeof(_resend_feedback));
  }

  virtual DispatcherAction onRecvPacket(Packet* pkt) = 0;

  virtual void logRxRaw(float snr, float rssi, const uint8_t raw[], int len) { }   // custom hook

  virtual void logRx(Packet* packet, int len, float score) { }   // hooks for custom logging
  virtual void logTx(Packet* packet, int len) { }
  virtual void logTxFail(Packet* packet, int len) { }
  virtual const char* getLogDateTime() { return ""; }

  virtual float getAirtimeBudgetFactor() const;
  virtual int calcRxDelay(float score, uint32_t air_time) const;
  virtual uint32_t getCADFailRetryDelay() const;
  virtual uint32_t getCADFailMaxDuration() const;
  virtual int getInterferenceThreshold() const { return 0; }    // disabled by default
  virtual bool getCADEnabled() const { return false; }    // hardware CAD disabled by default
  // Channel-busy check used ONLY for resend TX gating (direct packets with sending_attempts>0).
  // Default falls back to CAD carrier sense; examples override with a NON-invasive check
  // (preamble/header IRQ + RSSI margin) so RX stays open to overhear the downstream forward
  // and cancel the resend. Non-const because _radio->isReceiving() is non-const.
  virtual bool isResendChannelActive() { return _radio->isReceiving(); }
  virtual int getAGCResetInterval() const { return 0; }    // disabled by default
  virtual unsigned long getDutyCycleWindowMs() const { return 3600000; }

  /**
   * \returns  maximum number of direct-route resend attempts (0 = disabled, default = 2, max = 3).
   */
  virtual uint8_t getMaxResendAttempts() const { return 2; }

  // Per-next-hop echo feedback (see RESEND_FEEDBACK_*). noteResendTransmitted() is called when a
  // resend went on air, noteResendEcho() when a queued resend was cancelled because a downstream
  // forward was overheard. resendAttemptsAllowed() is what resendPacket() uses instead of
  // getMaxResendAttempts().
  void noteResendTransmitted(const Packet* packet);
  void noteResendEcho(const Packet* queued);
  uint8_t resendAttemptsAllowed(const Packet* packet) const;

public:
  void begin();
  void loop();

  Packet* obtainNewPacket();
  // Returns a packet to the pool. A queued packet must leave the queue through here, not through
  // the manager: this also ends its count at the busy channel (see clearCadBusy()).
  void releasePacket(Packet* packet);
  void sendPacket(Packet* packet, uint8_t priority, uint32_t delay_millis=0);
  /**
   * \brief  re-send the given packet (for retransmission) if conditions apply.
   * \return true, if packet was re-sent.
   */
  bool resendPacket(Packet *packet);

  /**
   * \returns  number of milliseconds delay to apply to retransmitting the given packet.
   */
  virtual uint32_t getRetransmitDelay(const Packet *packet) { return 0; };

  /**
   * \returns  number of milliseconds delay to apply to retransmitting the given packet, for DIRECT mode.
   */
  virtual uint32_t getDirectRetransmitDelay(const Packet *packet) { return 0; };

  unsigned long getTotalAirTime() const { return total_air_time; }
  unsigned long getReceiveAirTime() const {return rx_air_time; }
  unsigned long getRemainingTxBudget() const { return tx_budget_ms; }
  uint32_t getNumSentFlood() const { return n_sent_flood; }
  uint32_t getNumSentDirect() const { return n_sent_direct; }
  uint32_t getNumRecvFlood() const { return n_recv_flood; }
  uint32_t getNumRecvDirect() const { return n_recv_direct; }
  // resend TXs (subset of n_sent_direct): direct-route transmissions with sending_attempts>0, i.e.
  // re-sends rather than first/forward sends. Reported as n_resends / n_sent_direct. Last-hop TRACE
  // forwards are flagged no_retry (Mesh.cpp) and count as first sends.
  uint32_t getNumResentDirect() const { return n_resent_direct; }
  void resetStats() {
    n_sent_flood = n_sent_direct = n_recv_flood = n_recv_direct = n_resent_direct = 0;
    _err_flags = 0;
  }

  // helper methods
  bool millisHasNowPassed(unsigned long timestamp) const;
  unsigned long futureMillis(int millis_from_now) const;

  bool tryParsePacket(Packet* pkt, const uint8_t* raw, int len);

private:
  void checkRecv();
  void checkSend();
};

}
