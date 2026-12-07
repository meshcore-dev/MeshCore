#pragma once

#include <MeshCore.h>

// Text-CLI surface for OTA. Called from CommonCLI (serial + LoRa remote-admin) with one hook line, and
// from the WiFi OTA console (OtaWifi.cpp); all the command handling lives here in the OTA module.

namespace mesh {
namespace ota {

// Handle an "ota ..." command. `command` is the full line. Returns false (reply untouched) if it is not
// an `ota` command; otherwise fills `reply` (at most 160 bytes, the CLI buffer) and returns true.
bool handle_ota_command(const char* command, char* reply, mesh::MainBoard& board);

} // namespace ota
} // namespace mesh
