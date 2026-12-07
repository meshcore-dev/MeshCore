/**
 * \file NtpClock.h
 * \brief NTP client for MeshCore Ethernet and Wi-Fi builds.
 *
 * EthernetUDP and WiFiUDP already handle sockets and datagrams on their respective boards.
 * Using their common UDP interface lets the firmware loop run the same NTP exchange on both.
 * The client sets the mesh clock only after it matches a reply to the outstanding request
 * and checks that the server reports synchronized time. Drive loop() and handleCommand()
 * from the same task because both can change the state of the UDP exchange.
 *
 * Build flags:
 *   NTP_DISABLED            Omit the firmware's NTP startup, polling and CLI wiring.
 *                           A custom task can still call this helper.
 *   NTP_HOST                Default NTP host ("pool.ntp.org"), overridable with `ntp host`.
 *   NTP_MAX_BACKSTEP_SECS   Largest automatic backward correction after first sync,
 *                           in whole seconds (0 through UINT32_MAX, default 120).
 *   NTP_SYNC_INTERVAL_MS    Delay between rounds (SDK polling interval or 3 hours).
 */
#pragma once

#include <stddef.h>
#include <string.h>
#include <type_traits>
#include <MeshCore.h>

class KeyValueStore;

#ifndef NTP_MAX_BACKSTEP_SECS
#define NTP_MAX_BACKSTEP_SECS 120
#endif

namespace ntp {

constexpr auto maxBackstepSecs = NTP_MAX_BACKSTEP_SECS;
static_assert(std::is_integral<decltype(maxBackstepSecs)>::value &&
              maxBackstepSecs >= 0 && maxBackstepSecs <= UINT32_MAX,
              "NTP_MAX_BACKSTEP_SECS must be an integer from 0 to UINT32_MAX");

struct SyncRound {
  enum Next { TryConfiguredHost, RetryLater, Done };
  unsigned failedAttempts = 0;
  bool forced = false;

  Next afterFailure(bool usedDhcp) {
    // The DHCP server and configured NTP host share one attempt.
    if (usedDhcp) return TryConfiguredHost;
    return ++failedAttempts < 4 ? RetryLater : Done;
  }
};

struct LastReply {
  uint32_t received = 0;

  bool accept(mesh::RTCClock& clock, uint32_t epoch, bool forced = false, int64_t systemTime = 0) {
    const uint32_t current = clock.getCurrentTime();
    // An external RTC and libc can disagree. Check both before changing either clock.
    const int64_t latest = systemTime > current ? systemTime : current;
    if (received && !forced && latest - epoch > int64_t(maxBackstepSecs)) return false;
    received = epoch;
    if (current != epoch) clock.setCurrentTime(epoch);
    return true;
  }
};

constexpr size_t packetSize = 48;
using Cookie = uint8_t[8];

// Return Unix seconds only for a synchronized server echoing this request.
inline uint32_t replyEpoch(const uint8_t* packet, size_t length, const Cookie& cookie,
                           uint32_t minimum, uint32_t maximum = UINT32_MAX) {
  if (length < packetSize) return 0;
  const unsigned version = (packet[0] >> 3) & 7;
  if (version < 3 || version > 4 || (packet[0] & 7) != 4 || (packet[0] >> 6) == 3 ||
      packet[1] == 0 || packet[1] >= 16 || memcmp(packet + 24, cookie, sizeof(cookie))) return 0;
  constexpr uint8_t zero[8] = {};
  if (!memcmp(packet + 32, zero, 8) || !memcmp(packet + 40, zero, 8)) return 0;
  const uint32_t seconds = (uint32_t(packet[40]) << 24) | (uint32_t(packet[41]) << 16) |
                           (uint32_t(packet[42]) << 8) | packet[43];
  const uint32_t epoch = seconds - 2208988800U;  // unsigned subtraction spans the 2036 rollover
  return epoch >= minimum && epoch <= maximum ? epoch : 0;
}

// Call before starting DHCP. The default minimum is 48 hours before the firmware build time.
void begin(uint32_t minimumEpoch = 0);
void loadPreferences(KeyValueStore* store);
void loop(mesh::RTCClock& clock);
void loop(mesh::RTCClock& clock, bool networkReady);
bool handleCommand(const char* command, char* reply, size_t replySize, const char* waitingFor = nullptr);

}
