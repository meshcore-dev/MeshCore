#if defined(ENABLE_WIFI_INTERFACE) || defined(ETHERNET_ENABLED)

#include "NtpClock.h"
#include <Arduino.h>
#include <RTClib.h>
#include <ctype.h>
#include <strings.h>
#include <helpers/ConfigSerializer.h>
#include <helpers/KeyValueStore.h>

#if defined(NRF52_PLATFORM)
#include <RAK13800_W5100S.h>
#include <Dns.h>
#include <Adafruit_nRFCrypto.h>
#else
#include <WiFi.h>
#include <WiFiUdp.h>
#include <atomic>
#include <lwip/dns.h>
#include <sys/time.h>
#if defined(ESP32)
#include <esp_netif.h>
#include <esp_sntp.h>
#include <lwip/apps/sntp.h>
#include <lwip/tcpip.h>
#ifdef ETHERNET_USE_CH390
#include <ESP32_CH390.h>
#endif
#endif
#endif

#ifndef NTP_SYNC_INTERVAL_MS
#ifdef CONFIG_LWIP_SNTP_UPDATE_DELAY
#define NTP_SYNC_INTERVAL_MS CONFIG_LWIP_SNTP_UPDATE_DELAY
#else
#define NTP_SYNC_INTERVAL_MS (3UL * 60 * 60 * 1000)
#endif
#endif

#ifndef NTP_HOST
#define NTP_HOST "pool.ntp.org"
#endif
static_assert(NTP_SYNC_INTERVAL_MS > 0 && NTP_SYNC_INTERVAL_MS <= INT32_MAX,
              "NTP_SYNC_INTERVAL_MS must fit a positive signed millis() difference");

namespace {
constexpr uint16_t port = 123;
constexpr uint32_t retryMs = 15000;
constexpr uint32_t pending = UINT32_MAX;
enum Phase { Idle, Resolving, Waiting };
Phase phase = Idle;
enum SyncResult { NoResult, Synced, NetworkFailure, BackstepDeclined };
SyncResult lastResult = NoResult;
ntp::SyncRound syncRound;
bool usingDhcp = false;
KeyValueStore* prefs;
using HostName = char[CONFIG_MAX_TOKEN_LEN];
const char* lookupHost = NTP_HOST;
bool enabled = true;
bool online = false;
uint32_t nextPoll = 0, nextAttempt = 0;
uint32_t minimumEpoch;
IPAddress server;
ntp::Cookie cookie;
ntp::LastReply last;

const char* configuredHost(HostName& saved) {
  saved[0] = saved[sizeof(saved) - 1] = 0;
  return prefs && prefs->getByKey("ntp_host", saved, sizeof(saved) - 1) && saved[0]
         ? saved : NTP_HOST;
}

// EthernetUDP uses the RAK13800's W5100S hardware sockets. WiFiUDP uses lwIP on
// ESP32 and Pico, so it also works over the ESP32's CH390 Ethernet interface.
#if defined(NRF52_PLATFORM)
EthernetUDP udp;
uint32_t resolved = 0;

void startLookup(bool) {
  DNSClient dns;
  dns.begin(Ethernet.dnsServerIP());
  IPAddress ip;
  // The RAK driver waits up to three times per DNS query on the mesh loop.
  resolved = dns.getHostByName(lookupHost, ip, 250) == 1 && uint32_t(ip) != pending
             ? uint32_t(ip) : 0;
}
#else
WiFiUDP udp;
std::atomic<uint32_t> resolved{0};

void resolvedHost(const char*, const ip_addr_t* ip, void*) {
  const uint32_t address = ip && IP_IS_V4(ip) ? ip4_addr_get_u32(ip_2_ip4(ip)) : 0;
  resolved = address == pending ? 0 : address;
}

void lookupConfiguredHost(void*) {
  ip_addr_t ip;
  const err_t result = dns_gethostbyname_addrtype(lookupHost, &ip, resolvedHost, nullptr,
                                                  LWIP_DNS_ADDRTYPE_IPV4);
  if (result != ERR_INPROGRESS) resolvedHost(nullptr, result == ERR_OK ? &ip : nullptr, nullptr);
}

#if defined(ESP32) && LWIP_DHCP_GET_NTP_SRV
void lookupPreferred(void*) {
  // lwIP records the DHCP time server here even with its SNTP polling stopped.
  const ip_addr_t* dhcp = sntp_getserver(0);
  if (!ip_addr_isany(dhcp)) {
    usingDhcp = true;  // Published to the firmware loop with the resolved address.
    resolvedHost(nullptr, dhcp, nullptr);
  } else {
    lookupConfiguredHost(nullptr);
  }
}
#endif

void startLookup(bool preferDhcp) {
  resolved = pending;
#if defined(ESP32)
  auto lookup = lookupConfiguredHost;
#if LWIP_DHCP_GET_NTP_SRV
  usingDhcp = false;
  if (preferDhcp) lookup = lookupPreferred;
#endif
  if (tcpip_try_callback(lookup, nullptr) != ERR_OK) resolved = 0;
#else
  ethernet_arch_lwip_begin();
  lookupConfiguredHost(nullptr);
  ethernet_arch_lwip_end();
#endif
}
#endif

void resolveServer(bool preferDhcp) {
  // lwIP can read the name after this call returns and the CLI has changed the preference.
  static HostName saved;
  lookupHost = configuredHost(saved);
  phase = Resolving;
  startLookup(preferDhcp);
}

bool networkReady() {
#ifdef ETHERNET_USE_CH390
  if (uint32_t(CH390.localIP()) != 0) return true;
#endif
#ifdef ENABLE_WIFI_INTERFACE
  if (WiFi.status() == WL_CONNECTED && uint32_t(WiFi.localIP()) != 0) return true;
#endif
#ifdef NRF52_PLATFORM
  return Ethernet.hardwareStatus() != EthernetNoHardware &&
         Ethernet.linkStatus() != LinkOFF && uint32_t(Ethernet.localIP()) != 0;
#else
  return false;
#endif
}

bool sendRequest() {
  uint8_t packet[ntp::packetSize] = {0x23};  // NTPv4 client
#if defined(NRF52_PLATFORM)
  if (!nRFCrypto.Random.generate(cookie, sizeof(cookie))) return false;
#elif defined(ESP32)
  esp_fill_random(cookie, sizeof(cookie));
#else
  const uint32_t random[] = {rp2040.hwrand32(), rp2040.hwrand32()};
  memcpy(cookie, random, sizeof(cookie));
#endif
  // The server echoes this transmit timestamp in its originate field, so we can
  // match the reply to this request even before the local clock is set.
  memcpy(packet + 40, cookie, sizeof(cookie));
  return udp.begin(0) && udp.beginPacket(server, port) &&
         udp.write(packet, sizeof(packet)) == sizeof(packet) && udp.endPacket();
}

void finish(uint32_t delayMs) {
  // Release the socket between polls so other services can use it on the W5100S.
  if (phase == Waiting) udp.stop();
  phase = Idle;
  nextAttempt = millis() + delayMs;
}

void restartRound() {
  syncRound = {};
  finish(0);
  nextPoll = nextAttempt;
}

void finishRound(SyncResult result) {
  lastResult = result;
  syncRound = {};
  finish(NTP_SYNC_INTERVAL_MS);
}

void serverFailed() {
  const auto next = syncRound.afterFailure(usingDhcp);
  if (next == ntp::SyncRound::TryConfiguredHost) {
    finish(0);
    resolveServer(false);
  } else if (next == ntp::SyncRound::RetryLater) {
    finish(retryMs);
  } else {
    finishRound(NetworkFailure);
  }
}

bool validHost(const char* host, size_t length) {
  size_t label = 0;
  for (size_t i = 0; i < length; ++i) {
    if (host[i] == '.') {
      if (!label || host[i - 1] == '-') return false;
      label = 0;
    } else {
      if (!isalnum(static_cast<unsigned char>(host[i])) && !(label && host[i] == '-')) return false;
      if (++label > 63) return false;
    }
  }
  return length && host[length - 1] != '-';
}

void hostCommand(const char* arg, size_t length, char* reply, size_t replySize) {
  HostName saved;
  const char* host = configuredHost(saved);
  if (length == 0) {
#if defined(ESP32) && LWIP_DHCP_GET_NTP_SRV
    char address[16] = {};
    if (networkReady()) {
      esp_netif_tcpip_exec([](void* out) -> esp_err_t {
        const ip_addr_t* ip = sntp_getserver(0);
        if (!ip_addr_isany(ip) && IP_IS_V4(ip)) ip4addr_ntoa_r(ip_2_ip4(ip), static_cast<char*>(out), 16);
        return ESP_OK;
      }, address);
    }
    if (address[0]) {
      snprintf(reply, replySize, "DHCP %s, host %s", address, host);
      return;
    }
#endif
    snprintf(reply, replySize, "Host %s", host);
    return;
  }

  const bool reset = length == 5 && strncasecmp(arg, "reset", 5) == 0;
  if (!reset && (length >= sizeof(saved) || !validHost(arg, length))) {
    snprintf(reply, replySize, "Invalid NTP host");
    return;
  }
  if (reset) length = 0;
  if (strlen(saved) != length || memcmp(saved, arg, length)) {
    memcpy(saved, arg, length);
    saved[length] = 0;
    if (!prefs || !prefs->setByKey("ntp_host", saved)) {
      snprintf(reply, replySize, "Error saving NTP host");
      return;
    }
  }
  if (enabled) restartRound();
  snprintf(reply, replySize, "OK");
}
}

namespace ntp {

void begin(uint32_t minEpoch) {
  minimumEpoch = minEpoch ? minEpoch : DateTime(__DATE__, __TIME__).unixtime() - 2UL * 86400;
#if defined(ESP32) && LWIP_DHCP_GET_NTP_SRV
  if (esp_netif_init() == ESP_OK) esp_sntp_servermode_dhcp(true);
#endif
}

void loadPreferences(KeyValueStore* store) {
  prefs = store;
  char value[8] = {};
  enabled = !prefs || !prefs->getByKey("ntp", value, sizeof(value) - 1) || strcmp(value, "off") != 0;
  nextPoll = nextAttempt = millis();
}

void loop(mesh::RTCClock& clock) {
  if (int32_t(millis() - nextPoll) >= 0) loop(clock, networkReady());
}

void loop(mesh::RTCClock& clock, bool networkReady) {
  const uint32_t now = millis();
  if (int32_t(now - nextPoll) < 0) return;
  nextPoll = now + 1000;
  if (!networkReady) {
#if defined(ESP32) && LWIP_DHCP_GET_NTP_SRV
    // lwIP retains option 42 when the next lease supplies no time server.
    if (online) esp_sntp_setserver(0, nullptr);
#endif
    if (online) syncRound = {};
    online = false;
    finish(0);
    return;
  }
  if (!online) nextAttempt = now;
  online = true;
  if (!enabled) return;
  if (phase == Idle) {
    // A cancelled lookup still owns its hostname buffer until the DNS callback returns.
    if (int32_t(now - nextAttempt) < 0 || resolved == pending) return;
    resolveServer(true);
  }
  nextPoll = now + 100;
  if (phase == Resolving) {
    const uint32_t ip = resolved;
    if (ip == pending) return;
    server = IPAddress(ip);
    phase = Waiting;
    if (ip && sendRequest()) nextAttempt = millis() + 2000;
    else serverFailed();
    return;
  }
  if (int32_t(now - nextAttempt) >= 0) {
    serverFailed();
    return;
  }
  if (udp.parsePacket() <= 0) return;
  const bool fromServer = udp.remoteIP() == server && udp.remotePort() == port;
  uint8_t packet[packetSize];
  const int size = udp.read(packet, sizeof(packet));
#if defined(ESP32)
  udp.flush();  // WiFiUDP needs unread extension bytes discarded before the next parsePacket()
#endif
  if (!fromServer || size <= 0) return;
  const uint32_t epoch = replyEpoch(packet, size, cookie, minimumEpoch);
  if (!epoch) return;
  int64_t systemTime = 0;
#if !defined(NRF52_PLATFORM)
  if (time_t(epoch) < 0) return;  // older ESP32 SDKs use a signed 32-bit time_t
  systemTime = time(nullptr);
#endif
  if (!last.accept(clock, epoch, syncRound.forced, systemTime)) {
    finishRound(BackstepDeclined);
    return;
  }
#if !defined(NRF52_PLATFORM)
  // A board with an external RTC can have a separate libc clock.
  if (time(nullptr) != time_t(epoch)) {
    timeval tv = {time_t(epoch), 0};
    settimeofday(&tv, nullptr);
  }
#endif
  finishRound(Synced);
}

bool handleCommand(const char* command, char* reply, size_t replySize, const char* waitingFor) {
  size_t length = strlen(command);
  while (length && isspace(static_cast<unsigned char>(command[length - 1]))) --length;
  const auto matches = [&](const char* name) {
    return length == strlen(name) && strncasecmp(command, name, length) == 0;
  };
  const bool turnOn = matches("ntp on") || matches("set ntp on");
  if (length >= 8 && strncasecmp(command, "ntp host", 8) == 0 &&
      (length == 8 || isspace(static_cast<unsigned char>(command[8])))) {
    size_t pos = 8;
    while (pos < length && isspace(static_cast<unsigned char>(command[pos]))) ++pos;
    hostCommand(command + pos, length - pos, reply, replySize);
  } else if (matches("ntp") || matches("ntp status")) {
    if (!enabled) snprintf(reply, replySize, "NTP off");
    else if (waitingFor || !online) {
      snprintf(reply, replySize, "NTP on, waiting for %s", waitingFor ? waitingFor : "network");
    } else if (lastResult == NetworkFailure) snprintf(reply, replySize, "NTP sync failed, no valid reply");
    else if (lastResult == BackstepDeclined) snprintf(reply, replySize, "NTP backstep declined, use ntp sync");
    else if (lastResult == Synced) snprintf(reply, replySize, "NTP on, last reply %lu UTC epoch", (unsigned long)last.received);
    else snprintf(reply, replySize, "NTP on, waiting for server");
  } else if (turnOn || matches("ntp off") || matches("set ntp off")) {
    if (enabled != turnOn && (!prefs || !prefs->setByKey("ntp", turnOn ? "on" : "off"))) {
      snprintf(reply, replySize, "Error saving NTP setting");
    } else {
      if (enabled != turnOn) {
        enabled = turnOn;
        restartRound();
      }
      snprintf(reply, replySize, "OK - NTP %s", turnOn ? "on" : "off");
    }
  } else if (matches("ntp sync")) {
    if (!enabled) snprintf(reply, replySize, "Enable NTP with ntp on");
    else {
      // An explicit sync can authorize an in-flight round without restarting its retry budget.
      syncRound.forced = true;
      if (phase == Idle && !syncRound.failedAttempts) nextAttempt = nextPoll = millis();
      snprintf(reply, replySize, "OK - NTP sync requested");
    }
  } else {
    return false;
  }
  return true;
}
}
#endif
