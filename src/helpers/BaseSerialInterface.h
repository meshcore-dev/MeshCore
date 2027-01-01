#pragma once

#include <Arduino.h>

#define MAX_FRAME_SIZE  176   // +4 for transport codes (region scoping)

class BaseSerialInterface {
protected:
  BaseSerialInterface() { }

public:
  virtual void enable() = 0;
  virtual void disable() = 0;
  virtual bool isEnabled() const = 0;

  virtual bool isConnected() const = 0;

  // Notification eligibility, as opposed to isConnected()'s "a client is
  // actively talking to us". Defaults to isConnected(); transports whose
  // isConnected() additionally demands RECENT traffic (USB-CDC without DTR)
  // override it, so a client that only listens keeps getting push frames.
  virtual bool isSessionEstablished() const { return isConnected(); }

  virtual void loop() {};

  // A paced bulk stream (contact sync) answers the command that just arrived
  // and is metered by isWriteBusy() until it ends. A multiplexer pins that
  // backpressure to the interface which delivered the command for the whole
  // stream, so neither a sink nobody drains nor an unrelated command on another
  // interface can starve or overrun the client that asked. Single transports
  // have nothing to pin.
  virtual void beginPacedStream() {}
  virtual void endPacedStream() {}

  virtual bool isWriteBusy() const = 0;
  // What the return value means is defined by each transport (see
  // ArduinoSerialInterface::writeFrame() for the serial one).
  // MultiSerialInterface::writeFrame() is a broadcast: it returns len only
  // when every enabled interface took the frame, so a 0 from it is not a
  // signal that offering the same frame again is safe. writeReplyFrame()
  // returns the requester's own result, and so does writeStreamFrame() for the
  // interface pinned by beginPacedStream().
  virtual size_t writeFrame(const uint8_t src[], size_t len) = 0;
  // Reply to the request most recently returned by checkRecvFrame().
  virtual size_t writeReplyFrame(const uint8_t src[], size_t len) { return writeFrame(src, len); }
  // A frame of the paced stream. A multiplexer sends it only to the interface
  // pinned by beginPacedStream(), not to every interface.
  virtual size_t writeStreamFrame(const uint8_t src[], size_t len) { return writeFrame(src, len); }
  virtual size_t checkRecvFrame(uint8_t dest[]) = 0;
};
