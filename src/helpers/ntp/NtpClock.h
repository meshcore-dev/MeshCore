/**
 * \file NtpClock.h
 * \brief NTP client for MeshCore Ethernet and Wi-Fi builds.
 *
 * EthernetUDP and WiFiUDP already handle sockets and datagrams on their respective boards.
 * Using their common UDP interface lets the firmware loop run the same NTP exchange on both.
 * The client sets the mesh clock only after it matches a reply to the outstanding request
 * and checks that the server reports a synchronized time within the accepted date range.
 */
#pragma once

#include <stddef.h>
#include <string.h>
#include <MeshCore.h>

class KeyValueStore;

namespace ntp {

struct LastReply {
  uint32_t received = 0;

  void accept(mesh::RTCClock& clock, uint32_t epoch) {
    received = epoch;
    if (clock.getCurrentTime() != epoch) clock.setCurrentTime(epoch);
  }
};

constexpr size_t packetSize = 48;
using Cookie = uint8_t[8];

// Return Unix seconds only for a synchronized server echoing this request.
inline uint32_t replyEpoch(const uint8_t* packet, size_t length, const Cookie& cookie,
                           uint32_t minimum, uint32_t maximum) {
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

// Call before starting DHCP. By default accept timestamps from the firmware build date.
void begin(uint32_t minimumEpoch = 0);
void loadPreferences(KeyValueStore* store);
void loop(mesh::RTCClock& clock);
void loop(mesh::RTCClock& clock, bool networkReady);
bool handleCommand(const char* command, char* reply, size_t replySize, const char* waitingFor = nullptr);

}
