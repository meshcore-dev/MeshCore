#include "MotaSourceSerial.h"
#include "MotaSeederProto.h"
#include "OtaByteIO.h"
#include <string.h>

namespace mesh {
namespace ota {

uint8_t SerialMotaSource::count() {
  uint8_t n = 0;
  if (!_link.txn(MS_OP_COUNT, nullptr, 0, &n, 1)) return 0;
  return n;
}

bool SerialMotaSource::describe(uint8_t idx, MotaDesc& out) {
  uint8_t args[1] = { idx };
  uint8_t w[MOTA_DESC_WIRE];
  if (!_link.txn(MS_OP_DESCRIBE, args, 1, w, MOTA_DESC_WIRE)) return false;
  memcpy(out.mid, w, 4);
  out.target_id    = rd_u32le(w + 4);
  out.fw_version   = rd_u32le(w + 8);
  out.codec_id     = w[12];
  out.flags        = w[13];
  out.total_size   = rd_u32le(w + 14);
  out.leaves_off   = rd_u32le(w + 18);
  out.block_count  = rd_u32le(w + 22);
  out.payload_off  = rd_u32le(w + 26);
  out.payload_size = rd_u32le(w + 30);
  // bytes [34,38) reserved (zero) — kept for forward compat without changing MOTA_DESC_WIRE
  return true;
}

static bool read_args(uint8_t args[7], uint8_t idx, uint32_t off, uint32_t len) {
  if (len > 0xFFFF) return false;                  // one transaction caps at 64 KB (a block is <= 1 KB)
  args[0] = idx;
  wr_u32le(args + 1, off);
  args[5] = (uint8_t)(len & 0xFF); args[6] = (uint8_t)(len >> 8);
  return true;
}

bool SerialMotaSource::read(uint8_t idx, uint32_t off, uint8_t* buf, uint32_t len) {
  uint8_t args[7];
  return read_args(args, idx, off, len) && _link.txn(MS_OP_READ, args, 7, buf, len);
}

bool SerialMotaSource::read_start(uint8_t idx, uint32_t off, uint8_t* buf, uint32_t len) {
  uint8_t args[7];
  return read_args(args, idx, off, len) && _link.start(MS_OP_READ, args, 7, buf, len);
}

} // namespace ota
} // namespace mesh
