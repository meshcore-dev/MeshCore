#include "ArduinoSerialInterface.h"

#define RECV_STATE_IDLE        0
#define RECV_STATE_HDR_FOUND   1
#define RECV_STATE_LEN1_FOUND  2
#define RECV_STATE_LEN2_FOUND  3

void ArduinoSerialInterface::enable() { 
  _isEnabled = true;
  _state = RECV_STATE_IDLE;
}
void ArduinoSerialInterface::disable() {
  _isEnabled = false;
}

bool ArduinoSerialInterface::isConnected() const { 
  if (_conn_check) return _conn_check();
  return true;   // no way of knowing, so assume yes
}

bool ArduinoSerialInterface::isSessionEstablished() const {
  if (_estab_check) return _estab_check();
  return isConnected();
}

void ArduinoSerialInterface::resetActivity() {
  // The activity mark and the TX stall latch, both evidence about the host
  // that left. The parser is deliberately left alone: a new session must prove
  // itself with a fresh frame, but resetting the framing state mid-stream makes
  // the remainder of an interrupted transfer be scanned as headers, and binary
  // payload then reads as real commands. Letting the in-flight frame absorb the
  // continuation is what this parser has always done, and it recovers on its
  // own.
  // _last_frame_ms is not cleared: every reader checks _active first, and the
  // next frame sets both together.
  _active = false;
  _frame_aged = false;
  _tx_stalled = false;
}

int ArduinoSerialInterface::probeTxHeadroom() const {
  int avail = _serial->availableForWrite();
  if (avail > _max_afw) _max_afw = avail;
  return avail;
}

bool ArduinoSerialInterface::isWriteBusy() const {
  if (_flow_ctl) {
    // never report busy while no session exists: with nothing draining the
    // port the TX buffer sits permanently full (ESP32 HWCDC keeps the ring
    // filled with discarded frames) and a busy=true here would starve the
    // paced bulk streams (contact sync) on ALL other interfaces forever.
    // This is the predicate writeFrame() drops on: busy and drop agree, so a
    // requester whose idle window expired mid-sync (isConnected() false, its
    // session still established) keeps pacing its own stream instead of
    // having frames dropped unannounced while the iterator advances.
    if (!isSessionEstablished()) return false;
    int avail = probeTxHeadroom();
    if (_max_afw < (int)(MAX_FRAME_SIZE + 3)) {
      // this stream's TX buffer can never hold a max-size frame (classic ESP32
      // UART FIFO 128, ESP32 TinyUSB CDC 64, STM32 serial ring 63): pacing against
      // MAX_FRAME_SIZE would report busy forever and starve the paced bulk
      // streams -> fall back to unpaced (possibly blocking) writes instead
      return false;
    }
    // pace bulk streams (contact sync) so a slow/stalled host can't force
    // blocking writes or torn frames
    return avail < (int)(MAX_FRAME_SIZE + 3);
  }
  return false;
}

// Returns len once the frame, or part of it, went out, and 0 only when nothing
// did: an empty frame (refused before the header), an oversized frame, no
// session under flow control, a frame that still does not fit the TX buffer
// after waiting up to SERIAL_TX_WAIT_MS under flow control (or at once, while
// a host that stopped reading is latched), or a header write that returned 0.
// A torn frame counts as taken: a retry on a stream that stays open would hand
// the receiver a header as payload.
size_t ArduinoSerialInterface::writeFrame(const uint8_t src[], size_t len) {
  if (len == 0) {
    // nothing to send: refused before the header goes out
    return 0;
  }
  if (len > MAX_FRAME_SIZE) {
    // frame is too big!
    return 0;
  }
  if (_flow_ctl) {
    if (!isSessionEstablished()) {
      // no session on this port: drop silently instead of
      // clogging the TX buffer with frames no one will ever read.
      // (an established but idle client still gets its frames -- the
      // whole-frame check below keeps that bounded)
      // Reported as 0: nothing went out (see the contract above).
      // The latch is evidence about the host that was here: it ends with its
      // session.
      _tx_stalled = false;
      return 0;
    }
    int avail = probeTxHeadroom();
    if (_tx_stalled) {
      // headroom above the level of the stall: the host drained something, so
      // it reads again. Anything that used headroom up meanwhile must not hide
      // a later drain, hence the lowest level seen is kept.
      if (avail > _stall_avail) _tx_stalled = false;
      else _stall_avail = avail;
    }
    if (_max_afw >= (int)(MAX_FRAME_SIZE + 3) && avail < (int)(len + 3)) {
      // Only on streams whose buffer has proven it can hold a max-size frame
      // (small-buffer transports write through and block like they always did
      // before flow control existed). Give a healthy host a moment to drain
      // first: a frame right behind another one in the same loop pass can
      // exceed what is left of a 256 byte buffer. delay() yields to the USB
      // task (nRF52) and lets the HWCDC ISR drain. The wait is bounded, and a
      // wait that runs out without any drain latches the port: frames that do
      // not fit then drop at once until the buffer drains again. A host that
      // keeps the port open without reading would otherwise cost every frame
      // the wait, and MultiSerialInterface mirrors pushes and replies to every
      // interface, BLE replies included (a contact sync goes to its requester
      // only).
      if (_tx_stalled) return 0;
      const int start_avail = avail;
      const uint32_t start = millis();
      while (avail < (int)(len + 3) && (uint32_t)(millis() - start) < SERIAL_TX_WAIT_MS) {
        delay(1);
        avail = probeTxHeadroom();
      }
      if (avail < (int)(len + 3)) {
        // still no room: drop the frame as a whole, a short write would tear
        // the length-prefixed framing and permanently desync the receiver.
        // Headroom cannot shrink during the wait (nothing else writes), so
        // a slow host that freed some room is not latched, only a silent one.
        if (avail <= start_avail) {
          _tx_stalled = true;
          _stall_avail = avail;
        }
        return 0;
      }
    }
  }

  uint8_t hdr[3];
  hdr[0] = '>';
  hdr[1] = (len & 0xFF);  // LSB
  hdr[2] = (len >> 8);    // MSB

  size_t n = _serial->write(hdr, 3);
  if (n == 0) return 0;
  if (n == 3) _serial->write(src, len);
  if (_tx_stalled) {
    // A frame that fit went out while latched and took headroom with it. What
    // is left is the level to beat, or a drain smaller than that frame would
    // go unseen at the next call. Never raised: more than the old level is
    // a drain.
    int left = probeTxHeadroom();
    if (left < _stall_avail) _stall_avail = left;
  }
  return len;   // a torn frame counts as taken (see above): do not return n
}

size_t ArduinoSerialInterface::checkRecvFrame(uint8_t dest[]) {
  while (_serial->available()) {
    int c = _serial->read();
    if (c < 0) break;

    switch (_state) {
      case RECV_STATE_IDLE:
        if (c == '<') {
          _state = RECV_STATE_HDR_FOUND;
        }
        break;
      case RECV_STATE_HDR_FOUND:
        _frame_len = (uint8_t)c;   // LSB
        _state = RECV_STATE_LEN1_FOUND;
        break;
      case RECV_STATE_LEN1_FOUND:
        _frame_len |= ((uint16_t)c) << 8;   // MSB
        rx_len = 0;
        // Any declared length is accepted and truncated on delivery, as this
        // parser has always done -- clients rely on it, and how far they
        // overshoot is not ours to bound (the Python client encodes the whole
        // string, so a channel message of multibyte characters runs to several
        // hundred bytes). A corrupt length costs exactly what it costs the
        // base: its declared bytes are counted down, then the parser resyncs.
        _state = _frame_len > 0 ? RECV_STATE_LEN2_FOUND : RECV_STATE_IDLE;
        break;
      default:
        if (rx_len < MAX_FRAME_SIZE) {
          rx_buf[rx_len] = (uint8_t)c;   // rest of frame will be discarded if > MAX
        }
        rx_len++;
        if (rx_len >= _frame_len) {  // received a complete frame?
          if (_frame_len > MAX_FRAME_SIZE) _frame_len = MAX_FRAME_SIZE;    // truncate
          memcpy(dest, rx_buf, _frame_len);
          _state = RECV_STATE_IDLE;  // reset state, for next frame
          _last_frame_ms = millis(); // proof that a real client is talking to us
          _active = true;
          _frame_aged = false;
          _frame_count++;
          return _frame_len;
        }
    }
  }
  return 0;
}
