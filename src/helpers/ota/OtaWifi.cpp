#include "OtaWifi.h"

#if defined(ESP32) && defined(ENABLE_WIFI_INTERFACE) && defined(ENABLE_OTA)

#include <WiFi.h>
#include "OtaContext.h"
#include "OtaCli.h"
#include "MotaSourceSerial.h"
#include "FolderMotaStore.h"

#ifndef OTA_WIFI_SEEDER
  #define OTA_WIFI_SEEDER 1
#endif
#ifndef OTA_WIFI_CONSOLE
  #define OTA_WIFI_CONSOLE 1
#endif
#ifndef OTA_SEEDER_TCP_PORT
  #define OTA_SEEDER_TCP_PORT 5001
#endif
#ifndef OTA_CONSOLE_TCP_PORT
  #define OTA_CONSOLE_TCP_PORT 5002
#endif
#ifndef OTA_WIFI_IO_TIMEOUT_MS
  #define OTA_WIFI_IO_TIMEOUT_MS 3000
#endif

namespace mesh {
namespace ota {

static mesh::MainBoard* s_board = nullptr;   // non-null once ota_wifi_begin() ran (WiFi may be disabled in prefs)

#if OTA_WIFI_SEEDER
static WiFiServer seeder_server(OTA_SEEDER_TCP_PORT);
static WiFiClient seeder_client;                                               // the live connection (reused)
static SeederLink       seeder_link(seeder_client, OTA_WIFI_IO_TIMEOUT_MS);    // one transaction at a time
static SerialMotaSource seeder_source(seeder_link);                            // SERVE: host folder -> LoRa
static FolderMotaStore  seeder_store(seeder_link);                             // PULL: fetched .mota -> host folder
static bool seeder_attached = false;

// One motatool connection at a time. While connected, the link both serves the host folder over LoRa and
// is the `folder` pull destination; both are dropped the moment it closes.
static void seeder_loop() {
  OtaContext& c = ota_ctx();
  if (seeder_client && seeder_client.connected()) return;
  if (seeder_attached) {                           // the previous client just went away
    c.detach_folder();
    c.clear_folder_dest();
    c.manager.announce();                          // served set shrank back to our own firmware
    seeder_attached = false;
  }
  WiFiClient cl = seeder_server.available();
  if (!cl) return;
  seeder_client = cl;
  seeder_link.reset();
  if (!c.manager.add_source(&seeder_source)) { seeder_client.stop(); return; }   // no free source slot
  seeder_attached = true;
  c.folder_active = true;
  char di[24]; snprintf(di, sizeof di, "tcp %s", seeder_client.remoteIP().toString().c_str());
  c.set_folder_dest(&seeder_store, di);
  // a folder pull that PAUSED when the link dropped continues from what the host still holds
  if (c.manager.fetchState() == OtaManager::PAUSED) c.manager.resumeStaged(nullptr);
  c.manager.announce();
}
#endif

#if OTA_WIFI_CONSOLE
static WiFiServer console_server(OTA_CONSOLE_TCP_PORT);
static WiFiClient console_client;
static char    console_line[128];
static uint8_t console_len = 0;
static bool    console_authed = false;

static void console_exec(char* line, char* reply) {
  OtaContext& c = ota_ctx();
  if (c.console_pw[0] && !console_authed) {        // locked console: only `login <pw>` gets through
    if (strncmp(line, "login ", 6) == 0 && strcmp(line + 6, c.console_pw) == 0) {
      console_authed = true; strcpy(reply, "OK");
    } else {
      strcpy(reply, "locked: login <password>");
    }
    return;
  }
  if (!handle_ota_command(line, reply, *s_board))
    strcpy(reply, "only `ota ...` commands are supported on this console");
}

static void console_loop() {
  if (!console_client || !console_client.connected()) {
    WiFiClient cl = console_server.available();
    if (cl) {
      console_client = cl; console_len = 0; console_authed = false;
      console_client.print(ota_ctx().console_pw[0]
        ? "OTA console (locked) — login <password>\r\n> "
        : "OTA console — type `ota ...` (e.g. ota status / ota ls / ota help)\r\n> ");
    }
    return;
  }
  while (console_client.available()) {
    char ch = (char)console_client.read();
    if (ch == '\r' || ch == '\n') {
      if (console_len == 0) continue;              // blank line / the LF of a CRLF pair
      console_line[console_len] = 0;
      char reply[160]; reply[0] = 0;
      console_exec(console_line, reply);
      console_client.print("  -> "); console_client.print(reply); console_client.print("\r\n> ");
      console_len = 0;
    } else if (console_len < sizeof(console_line) - 1) {
      console_line[console_len++] = ch;
    }
  }
}
#endif

void ota_wifi_begin(mesh::MainBoard& board) {
  s_board = &board;
#if !defined(OTA_WIFI_KEEP_MODEM_SLEEP)
  // WiFi modem power-save periodically stalls the SX126x SPI/DIO servicing, and a node that is fetching or
  // serving over LoRa while associated then drops packets. OTA needs the radio responsive, so turn it off
  // (costs idle current; define OTA_WIFI_KEEP_MODEM_SLEEP to keep the platform default).
  WiFi.setSleep(false);
#endif
#if OTA_WIFI_SEEDER
  seeder_server.begin();
#endif
#if OTA_WIFI_CONSOLE
  #ifdef OTA_CONSOLE_PASSWORD
    // build-time default for a node that has no saved OTA config yet; once settings are saved the stored
    // value rules (so `ota config consolepw none` stays open across reboots)
    OtaContext& c = ota_ctx();
    if (!c.config_loaded && !c.console_pw[0]) strncpy(c.console_pw, OTA_CONSOLE_PASSWORD, sizeof(c.console_pw) - 1);
  #endif
  console_server.begin();
#endif
}

void ota_wifi_loop() {
  if (!s_board) return;
#if OTA_WIFI_SEEDER
  seeder_loop();
#endif
#if OTA_WIFI_CONSOLE
  console_loop();
#endif
}

} // namespace ota
} // namespace mesh

#else

namespace mesh { namespace ota {
void ota_wifi_begin(mesh::MainBoard&) {}
void ota_wifi_loop() {}
} }

#endif
