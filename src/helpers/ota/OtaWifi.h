#pragma once

#include <MeshCore.h>

// WiFi side-channels for OTA on an ESP32 node that is on a WiFi network (the WiFi companion build):
//
//   SEEDER  (TCP OTA_SEEDER_TCP_PORT, default 5001): `motatool serve --tcp` connects here. While it is
//           connected the node relays that host folder of .mota over LoRa and offers it as the `folder`
//           destination of `ota get <#> folder`.
//   CONSOLE (TCP OTA_CONSOLE_TCP_PORT, default 5002): a line-based text console for `ota ...` commands
//           (`nc <ip> 5002`), because a WiFi companion has no serial text CLI.
//
// The console is OPEN by default — it is a bench/LAN tool and that is the intended easy path. To lock it,
// set a password (`ota config consolepw <pw>`, or build with -D OTA_CONSOLE_PASSWORD='"..."' for a
// default): a client must then send `login <pw>` before any other command. `ota config consolepw none`
// reopens it. Build with -D OTA_WIFI_CONSOLE=0 / -D OTA_WIFI_SEEDER=0 to leave a listener out entirely.

namespace mesh {
namespace ota {

void ota_wifi_begin(mesh::MainBoard& board);   // call once after WiFi.begin() (skip it while WiFi is disabled)
void ota_wifi_loop();                          // call from loop(); a no-op until ota_wifi_begin() ran

} // namespace ota
} // namespace mesh
