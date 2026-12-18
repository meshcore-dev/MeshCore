#pragma once

// Persistence of the OTA settings (policy, seeding, signer allowlist, console password) in a small file
// OWNED BY THE OTA MODULE (/ota_cfg on the node's primary filesystem). Keeping it out of the firmware's
// own preferences means no shared struct or file layout is touched, and every role (repeater, companion,
// room server, sensor) persists OTA settings the same way.

namespace mesh {
namespace ota {

struct OtaContext;

// Load the saved settings into `c` (missing/corrupt file -> the conservative defaults stay). Call after
// the filesystem is mounted. Returns true if a valid file was read.
bool ota_config_load(OtaContext& c);
// Write the current settings. Returns false if the file could not be written.
bool ota_config_save(const OtaContext& c);

} // namespace ota
} // namespace mesh
