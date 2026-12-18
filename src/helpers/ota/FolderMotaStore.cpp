#include "FolderMotaStore.h"
#include "MotaSeederProto.h"
#include "OtaByteIO.h"
#include <string.h>

namespace mesh {
namespace ota {

bool FolderMotaStore::begin(uint32_t total_size) {
  uint8_t args[8];
  memcpy(args, _mid, 4);
  wr_u32le(args + 4, total_size);
  if (!txn(MS_OP_BEGIN, args, 8, nullptr, 0)) return false;
  _total = total_size;
  return true;
}

bool FolderMotaStore::write(uint32_t off, const uint8_t* data, uint32_t len) {
  uint8_t req[10 + MOTA_SEEDER_WRITE_MAX];
  memcpy(req, _mid, 4);
  uint32_t done = 0;
  while (done < len) {
    uint16_t chunk = (len - done > MOTA_SEEDER_WRITE_MAX) ? MOTA_SEEDER_WRITE_MAX : (uint16_t)(len - done);
    wr_u32le(req + 4, off + done);
    req[8] = (uint8_t)(chunk & 0xFF); req[9] = (uint8_t)(chunk >> 8);
    memcpy(req + 10, data + done, chunk);
    if (!txn(MS_OP_WRITE, req, (uint16_t)(10 + chunk), nullptr, 0)) return false;
    done += chunk;
  }
  return true;
}

bool FolderMotaStore::read(uint32_t off, uint8_t* buf, uint32_t len) const {
  uint8_t args[10];
  memcpy(args, _mid, 4);
  uint32_t done = 0;
  while (done < len) {
    uint16_t chunk = (len - done > MOTA_SEEDER_WRITE_MAX) ? MOTA_SEEDER_WRITE_MAX : (uint16_t)(len - done);
    wr_u32le(args + 4, off + done);
    args[8] = (uint8_t)(chunk & 0xFF); args[9] = (uint8_t)(chunk >> 8);
    if (!txn(MS_OP_SREAD, args, 10, buf + done, chunk)) return false;
    done += chunk;
  }
  return true;
}

void FolderMotaStore::finalize() {
  txn(MS_OP_FIN, _mid, 4, nullptr, 0);   // publish <midhex>.mota.part as <midhex>.mota (best-effort)
}

bool FolderMotaStore::reopen() {
  uint8_t pl[5];
  if (!txn(MS_OP_STAT, _mid, 4, pl, 5)) return false;
  if (pl[0] == 0) return false;                     // host has no partial/complete file -> start fresh
  uint32_t total = rd_u32le(pl + 1);
  if (total < 13) return false;                     // implausible container
  _total = total;
  return true;
}

} // namespace ota
} // namespace mesh
