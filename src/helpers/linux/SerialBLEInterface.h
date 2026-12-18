#pragma once

#include "../BaseSerialInterface.h"
#include <systemd/sd-bus.h>
#include <set>
#include <string>

// The companion protocol on Bluetooth LE, for Linux. The program is a client of BlueZ
// (bluetoothd) on the system D-Bus: it registers the Nordic UART service, an advertisement
// and a pairing agent there. The service and the framing (one frame = one write or one
// notification) are the same as on the other boards.
//
// Settings: ble (default true), ble_adapter (default hci0), ble_pairing (justworks or
// passkey; see variants/linux/README.md).
class SerialBLEInterface : public BaseSerialInterface {
  struct Frame {
    uint8_t len;
    uint8_t buf[MAX_FRAME_SIZE];
  };
  #define FRAME_QUEUE_SIZE 4

  sd_bus* _bus = NULL;
  std::string _adapter;          // object path of the adapter in BlueZ
  std::string _name;             // the name in the advertisement
  bool _passkey = false;         // pairing with a code, not "Just Works"
  bool _enabled = false;
  bool _app_registered = false;
  bool _adv_registered = false;
  int _pending = 0;              // registration calls without an answer yet
  unsigned long _retry_at = 0;
  std::string _last_error;       // to report a repeated failure once

  // A client is "connected" from its subscription or first write until its link goes
  // down. BlueZ does not tell which device subscribed, and a bonded phone that comes back
  // does not subscribe again, so both events open the session.
  bool _session = false;
  std::string _device;               // the device of the latest write
  std::set<std::string> _connected;  // the devices that BlueZ reported as connected
  unsigned _mtu = 0;
  bool _mtu_warned = false;

  unsigned long _last_write = 0;
  int _recv_len = 0, _send_len = 0;
  Frame _recv_queue[FRAME_QUEUE_SIZE], _send_queue[FRAME_QUEUE_SIZE];
  Frame _tx_value = {};              // the value of the TX characteristic

  void registerAll();
  void process();
  void openSession();
  void closeSession();
  void disconnectClient();
  void report(const char* what, const char* error);

  static int onAppRegistered(sd_bus_message* m, void* self, sd_bus_error* err);
  static int onAdvertRegistered(sd_bus_message* m, void* self, sd_bus_error* err);
  static int onCallDone(sd_bus_message* m, void* self, sd_bus_error* err);
  static int onBluezOwner(sd_bus_message* m, void* self, sd_bus_error* err);
  static int onDeviceChanged(sd_bus_message* m, void* self, sd_bus_error* err);
  static int onWriteValue(sd_bus_message* m, void* self, sd_bus_error* err);
  static int onStartNotify(sd_bus_message* m, void* self, sd_bus_error* err);
  static int onStopNotify(sd_bus_message* m, void* self, sd_bus_error* err);
  static int onAdvertRelease(sd_bus_message* m, void* self, sd_bus_error* err);
  static int onAgentCall(sd_bus_message* m, void* self, sd_bus_error* err);
  static int getProperty(sd_bus* bus, const char* path, const char* iface, const char* property,
                         sd_bus_message* reply, void* self, sd_bus_error* err);

public:
  /**
   * init the BLE interface.
   * @param prefix   a prefix for the device name
   * @param name     a name for the device (combined with prefix)
   * @param pin_code not used: on Linux the kernel chooses the code (see ble_pairing)
   */
  void begin(const char* prefix, char* name, uint32_t pin_code);

  // BaseSerialInterface methods
  void enable() override;
  void disable() override;
  bool isEnabled() const override { return _enabled; }

  bool isConnected() const override { return _session; }
  void loop() override { process(); }

  bool isWriteBusy() const override;
  size_t writeFrame(const uint8_t src[], size_t len) override;
  size_t checkRecvFrame(uint8_t dest[]) override;
};

#if BLE_DEBUG_LOGGING
  #define BLE_DEBUG_PRINTLN(F, ...) fprintf(stderr, "BLE: " F "\n", ##__VA_ARGS__)
#else
  #define BLE_DEBUG_PRINTLN(...) {}
#endif
