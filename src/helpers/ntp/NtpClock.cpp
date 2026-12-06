#if defined(ENABLE_WIFI_INTERFACE) || defined(ETHERNET_ENABLED)

#include "NtpClock.h"
#include <Arduino.h>
#include <RTClib.h>
#include <ctype.h>
#include <strings.h>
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

namespace {
constexpr char fallbackHost[] = "pool.ntp.org";
constexpr uint16_t port = 123;
constexpr uint32_t retryMs = 30000;
constexpr uint32_t pending = UINT32_MAX;
enum Phase { Idle, Resolving, Waiting };
Phase phase = Idle;
KeyValueStore* prefs;
bool enabled = true;
bool online = false;
uint32_t nextPoll = 0, nextAttempt = 0;
uint32_t minimumEpoch, maximumEpoch;
IPAddress server;
ntp::Cookie cookie;
ntp::LastReply last;

// EthernetUDP uses the RAK13800's W5100S hardware sockets. WiFiUDP uses lwIP on
// ESP32 and Pico, so it also works over the ESP32's CH390 Ethernet interface.
#if defined(NRF52_PLATFORM)
EthernetUDP udp;
uint32_t resolved = 0;

void startLookup() {
  DNSClient dns;
  dns.begin(Ethernet.dnsServerIP());
  IPAddress ip;
  // The RAK DNS API is synchronous. Limit its wait on the radio loop.
  resolved = dns.getHostByName(fallbackHost, ip, 1000) == 1 && uint32_t(ip) != pending
             ? uint32_t(ip) : 0;
}
#else
WiFiUDP udp;
std::atomic<uint32_t> resolved{0};

void resolvedHost(const char*, const ip_addr_t* ip, void*) {
  const uint32_t address = ip && IP_IS_V4(ip) ? ip4_addr_get_u32(ip_2_ip4(ip)) : 0;
  resolved = address == pending ? 0 : address;
}

void lookup(void*) {
#if defined(ESP32) && LWIP_DHCP_GET_NTP_SRV
  // lwIP records the DHCP time server here even with its SNTP polling stopped.
  const ip_addr_t* dhcp = sntp_getserver(0);
  if (!ip_addr_isany(dhcp)) {
    resolvedHost(nullptr, dhcp, nullptr);
    return;
  }
#endif
  ip_addr_t ip;
  const err_t result = dns_gethostbyname_addrtype(fallbackHost, &ip, resolvedHost, nullptr,
                                                  LWIP_DNS_ADDRTYPE_IPV4);
  if (result != ERR_INPROGRESS) resolvedHost(nullptr, result == ERR_OK ? &ip : nullptr, nullptr);
}

void startLookup() {
  resolved = pending;
#if defined(ESP32)
  if (tcpip_try_callback(lookup, nullptr) != ERR_OK) resolved = 0;
#else
  ethernet_arch_lwip_begin();
  lookup(nullptr);
  ethernet_arch_lwip_end();
#endif
}
#endif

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
}

namespace ntp {

void begin(uint32_t minEpoch) {
  const uint32_t buildFloor = DateTime(__DATE__, __TIME__).unixtime() - 86400;
  minimumEpoch = minEpoch ? minEpoch : buildFloor;
  maximumEpoch = buildFloor + 10UL * 365 * 86400;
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
    online = false;
    finish(0);
    return;
  }
  online = true;
  if (!enabled) return;
  if (phase == Idle) {
    // After a disconnect let any old DNS callback finish before issuing a fresh lookup.
    if (int32_t(now - nextAttempt) < 0 || resolved == pending) return;
    phase = Resolving;
    startLookup();
  }
  nextPoll = now + 100;
  if (phase == Resolving) {
    const uint32_t ip = resolved;
    if (ip == pending) return;
    server = IPAddress(ip);
    phase = Waiting;
    if (ip && sendRequest()) nextAttempt = millis() + 2000;
    else finish(retryMs);
    return;
  }
  if (int32_t(now - nextAttempt) >= 0) {
    finish(retryMs);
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
  const uint32_t epoch = replyEpoch(packet, size, cookie, minimumEpoch, maximumEpoch);
  if (!epoch) return;
#if !defined(NRF52_PLATFORM)
  if (time_t(epoch) < 0) return;  // older ESP32 SDKs use a signed 32-bit time_t
#endif
  last.accept(clock, epoch);
#if !defined(NRF52_PLATFORM)
  // A board with an external RTC can have a separate libc clock.
  if (time(nullptr) != time_t(epoch)) {
    timeval tv = {time_t(epoch), 0};
    settimeofday(&tv, nullptr);
  }
#endif
  finish(NTP_SYNC_INTERVAL_MS);
}

bool handleCommand(const char* command, char* reply, size_t replySize, const char* waitingFor) {
  size_t length = strlen(command);
  while (length && isspace(static_cast<unsigned char>(command[length - 1]))) --length;
  const auto matches = [&](const char* name) {
    return length == strlen(name) && strncasecmp(command, name, length) == 0;
  };
  const bool turnOn = matches("ntp on") || matches("set ntp on");
  if (matches("ntp") || matches("ntp status")) {
    if (!enabled) snprintf(reply, replySize, "NTP off");
    else if (waitingFor || !online) {
      snprintf(reply, replySize, "NTP on, waiting for %s", waitingFor ? waitingFor : "network");
    } else if (!last.received) snprintf(reply, replySize, "NTP on, waiting for server");
    else snprintf(reply, replySize, "NTP on, last reply %lu UTC epoch", (unsigned long)last.received);
  } else if (turnOn || matches("ntp off") || matches("set ntp off")) {
    if (enabled != turnOn && (!prefs || !prefs->setByKey("ntp", turnOn ? "on" : "off"))) {
      snprintf(reply, replySize, "Error saving NTP setting");
    } else {
      if (enabled != turnOn) {
        enabled = turnOn;
        last = {};
        nextPoll = millis();
        finish(0);
      }
      snprintf(reply, replySize, "OK - NTP %s", turnOn ? "on" : "off");
    }
  } else if (matches("ntp sync")) {
    if (!enabled) snprintf(reply, replySize, "Enable NTP with ntp on");
    else {
      if (phase == Idle) nextAttempt = nextPoll = millis();
      snprintf(reply, replySize, "OK - NTP sync requested");
    }
  } else {
    return false;
  }
  return true;
}
}
#endif
