#pragma once

#include <Arduino.h>
#include "MotaSeederProto.h"

// The device end of the mota-seeder link (MotaSeederProto.h): one request/response transaction at a time
// over a Stream (USB serial, a spare UART, a TCP client). Shared by SerialMotaSource (serve a host folder)
// and FolderMotaStore (capture a fetched .mota to it), which on a WiFi node use the SAME connection.
//
// It is a non-blocking state machine: start() sends the request, poll() consumes whatever bytes have
// arrived and reports pending / done / failed, so the hot path (one host read per served block) never
// stalls the mesh loop. txn() is the synchronous form (start + poll until the deadline) for the rare
// control operations.
//
// Two rules bound the time a dead or slow host can cost:
//   - ONE deadline per transaction (not per byte), `timeout_ms` from the request;
//   - after a timeout the link is marked down for OTA_SEEDER_COOLOFF_MS and every request fails at once,
//     so an operation made of many transactions pays for one timeout, not one per transaction.

#ifndef OTA_SEEDER_COOLOFF_MS
  #define OTA_SEEDER_COOLOFF_MS 3000
#endif

namespace mesh {
namespace ota {

class SeederLink {
public:
  SeederLink(Stream& io, uint32_t timeout_ms) : _io(io), _to(timeout_ms) {}

  // Send a request. On an OK response `payload` (may be null iff payload_len == 0) receives exactly
  // `payload_len` bytes; it must stay valid until poll() stops returning 0. False if the link is down or
  // a transaction is already in flight.
  bool start(uint8_t op, const uint8_t* args, uint16_t arglen, uint8_t* payload, uint32_t payload_len);
  // 0 = still waiting, 1 = OK response complete, -1 = failed (error status, bad frame, or timeout).
  int  poll();
  bool busy() const { return _st != IDLE; }
  void abort() { _st = IDLE; }
  // Synchronous transaction (aborts an asynchronous one in flight: the link is strictly one-at-a-time).
  bool txn(uint8_t op, const uint8_t* args, uint16_t arglen, uint8_t* payload, uint32_t payload_len);
  // A (re)connected host: forget the cool-off.
  void reset() { _st = IDLE; _down = false; }

private:
  enum State : uint8_t { IDLE, MAGIC, HDR_OP, HDR_STATUS, PAYLOAD, XSUM };
  int fail(bool timed_out);

  Stream&  _io;
  uint32_t _to;
  State    _st = IDLE;
  uint8_t  _op = 0, _prev = 0, _xs = 0;
  bool     _ok = false;
  uint8_t* _payload = nullptr;
  uint32_t _len = 0, _got = 0;
  uint32_t _t0 = 0;
  bool     _down = false;
  uint32_t _down_at = 0;
};

} // namespace ota
} // namespace mesh
