#pragma once

#include "BaseSerialInterface.h"

#ifndef MAX_INTERFACES
  // ble, usb, wifi, ethernet
  #define MAX_INTERFACES 4
#endif

enum class InterfaceType : uint8_t {
  NONE,
  Bluetooth,
  USB,
  WiFi,
  Ethernet,
  HardwareSerial
};

class MultiSerialInterface : public BaseSerialInterface {
private:

  struct RegisteredInterface {
    InterfaceType type = InterfaceType::NONE;
    BaseSerialInterface* instance = nullptr;
  };

  BaseSerialInterface* _paced = nullptr;   // requester pinned for the running paced stream, else null
  bool _enabled = false;
  RegisteredInterface _interfaces[MAX_INTERFACES] = {};
  BaseSerialInterface* _replyInterface = nullptr;

public:
  bool addInterface(InterfaceType type, BaseSerialInterface* iface) {
    // make sure an interface was provided
    if(iface == nullptr){
      return false;
    }

    // put it in the first free slot
    for(int i = 0; i < MAX_INTERFACES; i++){
      if(_interfaces[i].instance == nullptr){
        _interfaces[i].instance = iface;
        _interfaces[i].type = type;
        return true;
      }
    }

    // no free slots available
    return false;
  }

  bool removeInterface(BaseSerialInterface* iface) {
    // make sure an interface was provided
    if(iface == nullptr){
      return false;
    }
    if (_paced == iface) _paced = nullptr;

    // find and remove interface
    for(int i = 0; i < MAX_INTERFACES; i++){
      if(_interfaces[i].instance == iface){
        if (_replyInterface == iface) _replyInterface = nullptr;
        _interfaces[i] = {};
        return true;
      }
    }

    // interface not found
    return false;
  }

  void enableBluetooth() {
    for(auto iface : _interfaces){
      if(iface.instance && iface.type == InterfaceType::Bluetooth){
        iface.instance->enable();
      }
    }
  }

  void disableBluetooth() {
    for(auto iface : _interfaces){
      if(iface.instance && iface.type == InterfaceType::Bluetooth){
        iface.instance->disable();
      }
    }
  }

  bool isBluetoothEnabled() {
    for(auto iface : _interfaces){
      if(iface.instance && iface.type == InterfaceType::Bluetooth){
        return iface.instance->isEnabled();
      }
    }
    return false; 
  }

  // enable all interfaces
  void enable() override {
    _enabled = true;
    for(auto iface : _interfaces){
      if(iface.instance){
        iface.instance->enable();
      }
    }
  }

  // disable all interfaces
  void disable() override {
    _enabled = false;
    _replyInterface = nullptr;
    for(auto iface : _interfaces){
      if(iface.instance){
        iface.instance->disable();
      }
    }
    _paced = nullptr;
  }

  bool isEnabled() const override { 
    return _enabled; 
  }

  bool isSessionEstablished() const override {
    // like isConnected(), but asks each interface for its own session
    // eligibility -- a transport whose isConnected() demands RECENT traffic
    // (USB-CDC without DTR) would otherwise silence push notifications here.
    // Unlike isConnected(), it only counts interfaces that are enabled
    if(!_enabled){
      return false;
    }
    for(auto iface : _interfaces){
      if(iface.instance && iface.instance->isEnabled() && iface.instance->isSessionEstablished()) {
        return true;
      }
    }
    return false;
  }

  bool isConnected() const override {
    // not connected when disabled
    if(!_enabled){
      return false;
    }
    
    // check if any interface is connected
    for(auto iface : _interfaces){
      if(iface.instance && iface.instance->isConnected()) {
        return true;
      }
    }

    // nothing connected
    return false;
  }

  // loop all interfaces
  void loop() override {
    for(auto iface : _interfaces){
      if(iface.instance){
        iface.instance->loop();
      }
    }
  }

  bool isWriteBusy() const override {
    // not busy when disabled
    if(!_enabled){
      return false;
    }

    // During a paced bulk stream (contact sync) the backpressure is that of
    // the interface which asked for it, pinned by beginPacedStream(): the
    // stream's frames go to the requester only (writeStreamFrame()), and the
    // frames written meanwhile by others (pushes, replies) still go to every
    // interface, best effort (whole-frame drop when their buffer stays full
    // through a bounded wait, see ArduinoSerialInterface::writeFrame), so a
    // sink nobody drains -- a HWCDC port whose host closed the tty but left the
    // cable in keeps its session until the cable is pulled, with a TX ring
    // that never empties -- must not hold up the pacing. Pinned rather than
    // "whoever sent the last command": an unrelated command from another
    // interface mid-stream would otherwise hand the pacing to that interface
    // and let the requester's own queue overrun (frames dropped at its
    // writeFrame while the iterator advances). A pinned requester that has
    // been disabled meanwhile is not paced at all: the stream drains unpaced,
    // as it does on a build without pacing, and its frames are dropped
    // (writeStreamFrame()). Only when nothing is pinned does any busy sink
    // count.
    if(_paced){
      return _paced->isEnabled() && _paced->isWriteBusy();
    }

    // no paced stream: any busy sink counts
    for(auto iface : _interfaces){
      if(iface.instance && iface.instance->isEnabled() && iface.instance->isWriteBusy()){
        return true;
      }
    }

    // nothing busy
    return false;
  }

  // valid in the loop pass whose checkRecvFrame() returned the command that
  // starts the stream: that is when _replyInterface names the requester
  void beginPacedStream() override { _paced = _replyInterface; }
  void endPacedStream() override { _paced = nullptr; }

  size_t writeFrame(const uint8_t src[], size_t len) override {
    // don't write when disabled or nothing provided
    if(!_enabled || len == 0){
      return 0;
    }

    // write frame to all enabled interfaces
    bool allSuccessful = true;
    for(auto iface : _interfaces){
      if(iface.instance && iface.instance->isEnabled()){
        if(iface.instance->writeFrame(src, len) != len){
          allSuccessful = false;
        }
      }
    }

    // report success if all writes completed successfully
    return allSuccessful ? len : 0; 
  }

  size_t writeReplyFrame(const uint8_t src[], size_t len) override {
    if (!_enabled || !_replyInterface || !_replyInterface->isEnabled() || len == 0) return 0;
    return _replyInterface->writeFrame(src, len);
  }

  // A frame of the paced stream goes to the pinned requester only, and to
  // nobody once it is disabled (nobody else asked for it). With nothing
  // pinned it is any frame: sent to every interface, as on dev.
  size_t writeStreamFrame(const uint8_t src[], size_t len) override {
    if (!_enabled || len == 0) return 0;
    if (_paced) return _paced->isEnabled() ? _paced->writeFrame(src, len) : 0;
    return writeFrame(src, len);
  }

  size_t checkRecvFrame(uint8_t dest[]) override {
    _replyInterface = nullptr;
    // don't read when disabled
    if(!_enabled){
      return 0;
    }

    // try to read a frame from any enabled interface
    for(auto iface : _interfaces){
      if(iface.instance && iface.instance->isEnabled()){
        size_t frameSize = iface.instance->checkRecvFrame(dest);
        if(frameSize > 0){
          _replyInterface = iface.instance;
          return frameSize; 
        }
      }
    }

    // no frame received
    return 0;
  }

};
