#include "SeederLink.h"

namespace mesh {
namespace ota {

int SeederLink::fail(bool timed_out) {
  _st = IDLE;
  if (timed_out) { _down = true; _down_at = millis(); }
  return -1;
}

bool SeederLink::start(uint8_t op, const uint8_t* args, uint16_t arglen, uint8_t* payload, uint32_t payload_len) {
  if (_st != IDLE) return false;
  if (_down) {
    if ((uint32_t)(millis() - _down_at) < OTA_SEEDER_COOLOFF_MS) return false;
    _down = false;
  }
  if (payload_len && !payload) return false;
  while (_io.read() >= 0) {}                       // drop stale/partial bytes before a fresh request
  uint8_t xs = op;
  for (uint16_t i = 0; i < arglen; i++) xs ^= args[i];
  _io.write(MOTA_SEEDER_REQ_MAGIC0); _io.write(MOTA_SEEDER_REQ_MAGIC1);
  _io.write(op);
  if (arglen) _io.write(args, arglen);
  _io.write(xs);
  _io.flush();
  _op = op; _payload = payload; _len = payload_len; _got = 0; _prev = 0; _ok = false;
  _t0 = millis();
  _st = MAGIC;
  return true;
}

// Resync-safe: scan for the response magic (tolerating leading noise), then validate op + status +
// checksum before reporting success.
int SeederLink::poll() {
  if (_st == IDLE) return -1;
  for (;;) {
    int c = _io.read();
    if (c < 0) break;
    uint8_t b = (uint8_t)c;
    switch (_st) {
      case MAGIC:
        if (_prev == MOTA_SEEDER_RSP_MAGIC0 && b == MOTA_SEEDER_RSP_MAGIC1) {
          _xs = (uint8_t)(MOTA_SEEDER_RSP_MAGIC0 ^ MOTA_SEEDER_RSP_MAGIC1);
          _st = HDR_OP;
        }
        _prev = b;
        break;
      case HDR_OP:
        if (b != _op) return fail(false);
        _xs ^= b; _st = HDR_STATUS;
        break;
      case HDR_STATUS:
        _xs ^= b; _ok = (b == MS_STATUS_OK);
        _st = (_ok && _len) ? PAYLOAD : XSUM;      // an error response carries no payload
        break;
      case PAYLOAD:
        _payload[_got++] = b; _xs ^= b;
        if (_got >= _len) _st = XSUM;
        break;
      case XSUM:
        _st = IDLE;
        return (b == _xs && _ok) ? 1 : -1;         // corrupt frame / error status -> caller retries
      default:
        return fail(false);
    }
  }
  if ((uint32_t)(millis() - _t0) >= _to) return fail(true);
  return 0;
}

bool SeederLink::txn(uint8_t op, const uint8_t* args, uint16_t arglen, uint8_t* payload, uint32_t payload_len) {
  abort();
  if (!start(op, args, arglen, payload, payload_len)) return false;
  int r;
  while ((r = poll()) == 0) yield();
  return r > 0;
}

} // namespace ota
} // namespace mesh
