#include "SerialBLEInterface.h"
#include <string.h>

#define BLUEZ          "org.bluez"
#define GATT_SERVICE   "org.bluez.GattService1"
#define GATT_CHRC      "org.bluez.GattCharacteristic1"
#define ADVERT         "org.bluez.LEAdvertisement1"
#define AGENT          "org.bluez.Agent1"

// The objects of this program on the bus. BlueZ reads the service from the object
// manager at APP_PATH.
#define APP_PATH       "/org/meshcore/gatt"
#define SERVICE_PATH   APP_PATH "/service0"
#define RX_PATH        SERVICE_PATH "/rx"
#define TX_PATH        SERVICE_PATH "/tx"
#define ADVERT_PATH    "/org/meshcore/advert"
#define AGENT_PATH     "/org/meshcore/agent"

// See the following for generating UUIDs:
// https://www.uuidgenerator.net/

#define SERVICE_UUID           "6e400001-b5a3-f393-e0a9-e50e24dcca9e" // UART service UUID
#define CHARACTERISTIC_UUID_RX "6e400002-b5a3-f393-e0a9-e50e24dcca9e"
#define CHARACTERISTIC_UUID_TX "6e400003-b5a3-f393-e0a9-e50e24dcca9e"

#define BLE_WRITE_MIN_INTERVAL   60      // millis
#define REGISTER_RETRY_DELAY     10000   // millis
#define ATT_NOTIFY_OVERHEAD      3       // bytes of the MTU that a notification uses itself

#define SELF  ((SerialBLEInterface*)self)

void SerialBLEInterface::begin(const char* prefix, char* name, uint32_t pin_code) {
  (void)pin_code;
  if (!linuxConfigBool("ble", true)) return;

  _name = std::string(prefix) + name;
  _adapter = std::string("/org/bluez/") + linuxConfig("ble_adapter", "hci0");
  const char* pairing = linuxConfig("ble_pairing", "justworks");
  _passkey = strcmp(pairing, "passkey") == 0;
  if (!_passkey && strcmp(pairing, "justworks") != 0) {
    fprintf(stderr, "The setting ble_pairing is 'justworks' or 'passkey', not '%s'\n", pairing);
    exit(2);
  }

  // methods are for BlueZ only: without SD_BUS_VTABLE_UNPRIVILEGED, sd-bus refuses callers
  // that are not root or this user
  static const sd_bus_vtable service_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("UUID", "s", getProperty, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Primary", "b", getProperty, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END
  };
  static const sd_bus_vtable characteristic_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("UUID", "s", getProperty, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Service", "o", getProperty, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Flags", "as", getProperty, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Value", "ay", getProperty, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_METHOD("WriteValue", "aya{sv}", "", onWriteValue, 0),
    SD_BUS_METHOD("StartNotify", "", "", onStartNotify, 0),
    SD_BUS_METHOD("StopNotify", "", "", onStopNotify, 0),
    SD_BUS_VTABLE_END
  };
  static const sd_bus_vtable advert_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("Type", "s", getProperty, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("ServiceUUIDs", "as", getProperty, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("LocalName", "s", getProperty, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Discoverable", "b", getProperty, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_METHOD("Release", "", "", onAdvertRelease, 0),
    SD_BUS_VTABLE_END
  };
  static const sd_bus_vtable agent_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Release", "", "", onAgentCall, 0),
    SD_BUS_METHOD("RequestPinCode", "o", "s", onAgentCall, 0),
    SD_BUS_METHOD("DisplayPinCode", "os", "", onAgentCall, 0),
    SD_BUS_METHOD("RequestPasskey", "o", "u", onAgentCall, 0),
    SD_BUS_METHOD("DisplayPasskey", "ouq", "", onAgentCall, 0),
    SD_BUS_METHOD("RequestConfirmation", "ou", "", onAgentCall, 0),
    SD_BUS_METHOD("RequestAuthorization", "o", "", onAgentCall, 0),
    SD_BUS_METHOD("AuthorizeService", "os", "", onAgentCall, 0),
    SD_BUS_METHOD("Cancel", "", "", onAgentCall, 0),
    SD_BUS_VTABLE_END
  };

  int r = sd_bus_open_system(&_bus);
  if (r >= 0) r = sd_bus_add_object_manager(_bus, NULL, APP_PATH);
  if (r >= 0) r = sd_bus_add_object_vtable(_bus, NULL, SERVICE_PATH, GATT_SERVICE, service_vtable, this);
  if (r >= 0) r = sd_bus_add_object_vtable(_bus, NULL, RX_PATH, GATT_CHRC, characteristic_vtable, this);
  if (r >= 0) r = sd_bus_add_object_vtable(_bus, NULL, TX_PATH, GATT_CHRC, characteristic_vtable, this);
  if (r >= 0) r = sd_bus_add_object_vtable(_bus, NULL, ADVERT_PATH, ADVERT, advert_vtable, this);
  if (r >= 0) r = sd_bus_add_object_vtable(_bus, NULL, AGENT_PATH, AGENT, agent_vtable, this);
  // the link state of the clients, and a restart of bluetoothd
  if (r >= 0) r = sd_bus_add_match(_bus, NULL,
      "type='signal',sender='" BLUEZ "',interface='org.freedesktop.DBus.Properties',"
      "member='PropertiesChanged',arg0='org.bluez.Device1'", onDeviceChanged, this);
  if (r >= 0) r = sd_bus_add_match(_bus, NULL,
      "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
      "member='NameOwnerChanged',arg0='" BLUEZ "'", onBluezOwner, this);
  if (r < 0) {
    fprintf(stderr, "BLE: no connection to the system D-Bus: %s\n", strerror(-r));
    _bus = sd_bus_unref(_bus);
    return;
  }
  linuxWatchFd(sd_bus_get_fd(_bus));
}

int SerialBLEInterface::getProperty(sd_bus* bus, const char* path, const char* iface, const char* property,
                                    sd_bus_message* reply, void* self, sd_bus_error* err) {
  bool rx = strcmp(path, RX_PATH) == 0;
  if (strcmp(property, "UUID") == 0) {
    return sd_bus_message_append(reply, "s", strcmp(iface, GATT_SERVICE) == 0 ? SERVICE_UUID
                                 : rx ? CHARACTERISTIC_UUID_RX : CHARACTERISTIC_UUID_TX);
  }
  if (strcmp(property, "Primary") == 0 || strcmp(property, "Discoverable") == 0) {
    return sd_bus_message_append(reply, "b", 1);
  }
  if (strcmp(property, "Service") == 0) return sd_bus_message_append(reply, "o", SERVICE_PATH);
  if (strcmp(property, "Flags") == 0) {
    // the link must be encrypted (paired), as on the other boards
    if (rx) {
      return sd_bus_message_append(reply, "as", 3, "write", "write-without-response",
                                   SELF->_passkey ? "encrypt-authenticated-write" : "encrypt-write");
    }
    return sd_bus_message_append(reply, "as", 2, "notify",
                                 SELF->_passkey ? "encrypt-authenticated-notify" : "encrypt-notify");
  }
  if (strcmp(property, "Value") == 0) {
    return sd_bus_message_append_array(reply, 'y', SELF->_tx_value.buf, rx ? 0 : SELF->_tx_value.len);
  }
  if (strcmp(property, "Type") == 0) return sd_bus_message_append(reply, "s", "peripheral");
  if (strcmp(property, "ServiceUUIDs") == 0) return sd_bus_message_append(reply, "as", 1, SERVICE_UUID);
  if (strcmp(property, "LocalName") == 0) return sd_bus_message_append(reply, "s", SELF->_name.c_str());
  return -EINVAL;
}

// -------- registration with BlueZ

void SerialBLEInterface::report(const char* what, const char* error) {
  if (_last_error != error) {   // the registration is tried again and again: say it once
    _last_error = error;
    fprintf(stderr, "BLE: %s: %s\n", what, error);
  }
}

void SerialBLEInterface::registerAll() {
  _retry_at = millis() + REGISTER_RETRY_DELAY;

  sd_bus_error error = SD_BUS_ERROR_NULL;
  if (sd_bus_set_property(_bus, BLUEZ, _adapter.c_str(), "org.bluez.Adapter1", "Powered", &error, "b", 1) < 0) {
    report("cannot switch on the adapter", error.message ? error.message : "no answer from bluetoothd");
    sd_bus_error_free(&error);
    return;
  }

  // The agent answers the pairing requests of the clients. "NoInputNoOutput" pairs without
  // a code ("Just Works"); with "DisplayOnly" BlueZ makes a code, which the agent prints.
  sd_bus_call_method_async(_bus, NULL, BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent",
                           onCallDone, this, "os", AGENT_PATH, _passkey ? "DisplayOnly" : "NoInputNoOutput");
  sd_bus_call_method_async(_bus, NULL, BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "RequestDefaultAgent",
                           onCallDone, this, "o", AGENT_PATH);
  // Not with a blocking call: BlueZ reads the objects of this program before it answers.
  if (!_app_registered && sd_bus_call_method_async(_bus, NULL, BLUEZ, _adapter.c_str(), "org.bluez.GattManager1",
        "RegisterApplication", onAppRegistered, this, "oa{sv}", APP_PATH, 0) >= 0) {
    _pending++;
  }
  if (!_adv_registered && sd_bus_call_method_async(_bus, NULL, BLUEZ, _adapter.c_str(), "org.bluez.LEAdvertisingManager1",
        "RegisterAdvertisement", onAdvertRegistered, this, "oa{sv}", ADVERT_PATH, 0) >= 0) {
    _pending++;
  }
}

static bool failed(sd_bus_message* m, const char** message) {
  const sd_bus_error* error = sd_bus_message_get_error(m);
  if (error == NULL || strcmp(error->name, "org.bluez.Error.AlreadyExists") == 0) return false;
  *message = error->message ? error->message : error->name;
  return true;
}

int SerialBLEInterface::onAppRegistered(sd_bus_message* m, void* self, sd_bus_error* err) {
  const char* message;
  SELF->_pending--;
  if (failed(m, &message)) {
    SELF->report("cannot register the service", message);
  } else {
    SELF->_app_registered = true;
  }
  return 0;
}

int SerialBLEInterface::onAdvertRegistered(sd_bus_message* m, void* self, sd_bus_error* err) {
  const char* message;
  SELF->_pending--;
  if (failed(m, &message)) {
    SELF->report("cannot advertise", message);
  } else {
    SELF->_adv_registered = true;
    SELF->_last_error.clear();
    BLE_DEBUG_PRINTLN("advertising as %s", SELF->_name.c_str());
  }
  return 0;
}

int SerialBLEInterface::onCallDone(sd_bus_message* m, void* self, sd_bus_error* err) {
  const char* message;
  if (failed(m, &message)) SELF->report("bluetoothd", message);
  return 0;
}

int SerialBLEInterface::onAdvertRelease(sd_bus_message* m, void* self, sd_bus_error* err) {
  SELF->_adv_registered = false;   // BlueZ removed it (the adapter went away): process() registers it again
  return sd_bus_reply_method_return(m, NULL);
}

int SerialBLEInterface::onBluezOwner(sd_bus_message* m, void* self, sd_bus_error* err) {
  // bluetoothd stopped or started: all that was registered there is gone
  SELF->_app_registered = SELF->_adv_registered = false;
  SELF->_connected.clear();
  SELF->closeSession();
  SELF->_retry_at = millis() + 1000;
  return 0;
}

// -------- pairing agent

int SerialBLEInterface::onAgentCall(sd_bus_message* m, void* self, sd_bus_error* err) {
  const char* member = sd_bus_message_get_member(m);
  const char* device;
  uint32_t passkey;

  if (strcmp(member, "DisplayPasskey") == 0) {
    if (sd_bus_message_read(m, "ou", &device, &passkey) >= 0) {
      fprintf(stderr, "BLE: pairing code %06u\n", (unsigned)passkey);
    }
  } else if (strcmp(member, "RequestPinCode") == 0 || strcmp(member, "RequestPasskey") == 0
          || (SELF->_passkey && strcmp(member, "RequestConfirmation") == 0)) {
    // this program has no keyboard, and with a code it does not pair without one
    return sd_bus_error_set(err, "org.bluez.Error.Rejected", "not supported");
  }
  return sd_bus_reply_method_return(m, NULL);
}

// -------- the client

void SerialBLEInterface::openSession() {
  if (!_session) {
    BLE_DEBUG_PRINTLN("client connected");
    _session = true;
    _send_len = 0;
    _mtu_warned = false;
  }
}

void SerialBLEInterface::closeSession() {
  if (_session) BLE_DEBUG_PRINTLN("client disconnected");
  _session = false;
  _recv_len = _send_len = 0;
  _device.clear();
  _mtu = 0;
}

int SerialBLEInterface::onDeviceChanged(sd_bus_message* m, void* self, sd_bus_error* err) {
  const char* path = sd_bus_message_get_path(m);
  const char* key;
  int connected = -1;

  if (sd_bus_message_skip(m, "s") < 0 || sd_bus_message_enter_container(m, 'a', "{sv}") < 0) return 0;
  while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
    if (sd_bus_message_read(m, "s", &key) < 0) break;
    if (strcmp(key, "Connected") == 0) {
      sd_bus_message_read(m, "v", "b", &connected);
    } else {
      sd_bus_message_skip(m, "v");
    }
    sd_bus_message_exit_container(m);
  }

  if (connected > 0) {
    SELF->_connected.insert(path);
  } else if (connected == 0) {
    SELF->_connected.erase(path);
    // An iPhone writes as the device of its identity address, but its link is a second
    // device with a private address. Thus also: no device is connected any more.
    if (SELF->_device == path || SELF->_connected.empty()) SELF->closeSession();
  }
  return 0;
}

int SerialBLEInterface::onStartNotify(sd_bus_message* m, void* self, sd_bus_error* err) {
  if (SELF->_enabled) SELF->openSession();
  return sd_bus_reply_method_return(m, NULL);
}

int SerialBLEInterface::onStopNotify(sd_bus_message* m, void* self, sd_bus_error* err) {
  SELF->closeSession();
  return sd_bus_reply_method_return(m, NULL);
}

int SerialBLEInterface::onWriteValue(sd_bus_message* m, void* self, sd_bus_error* err) {
  const void* data;
  size_t len;
  const char* key;
  const char* device;
  uint16_t mtu;

  if (strcmp(sd_bus_message_get_path(m), RX_PATH) != 0) {
    return sd_bus_error_set(err, "org.bluez.Error.NotSupported", "not writable");
  }
  int r = sd_bus_message_read_array(m, 'y', &data, &len);
  if (r >= 0) r = sd_bus_message_enter_container(m, 'a', "{sv}");
  if (r < 0) return r;
  while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
    if (sd_bus_message_read(m, "s", &key) < 0) break;
    if (strcmp(key, "device") == 0 && sd_bus_message_read(m, "v", "o", &device) >= 0) {
      SELF->_device = device;
    } else if (strcmp(key, "mtu") == 0 && sd_bus_message_read(m, "v", "q", &mtu) >= 0) {
      SELF->_mtu = mtu;
    } else {
      sd_bus_message_skip(m, "v");
    }
    sd_bus_message_exit_container(m);
  }

  if (!SELF->_enabled) return sd_bus_error_set(err, "org.bluez.Error.NotPermitted", "disabled");
  if (len == 0 || len > MAX_FRAME_SIZE) {
    BLE_DEBUG_PRINTLN("onWrite(), frame too big, len=%d", (int)len);
    return sd_bus_error_set(err, "org.bluez.Error.InvalidValueLength", "not a frame");
  }
  SELF->openSession();   // a bonded client that comes back writes without a new subscription
  if (SELF->_recv_len >= FRAME_QUEUE_SIZE) {
    BLE_DEBUG_PRINTLN("onWrite(), recv_queue is full!");
    return sd_bus_error_set(err, "org.bluez.Error.Failed", "busy");
  }
  Frame& frame = SELF->_recv_queue[SELF->_recv_len++];
  frame.len = len;
  memcpy(frame.buf, data, len);
  return sd_bus_reply_method_return(m, NULL);
}

void SerialBLEInterface::disconnectClient() {
  // only a device that is known to be the client: others can be connected for other programs
  std::string target = _connected.count(_device) ? _device
                     : _connected.size() == 1 ? *_connected.begin() : "";
  if (!target.empty()) {
    sd_bus_call_method_async(_bus, NULL, BLUEZ, target.c_str(), "org.bluez.Device1", "Disconnect", NULL, NULL, "");
  }
}

// ---------- public methods

void SerialBLEInterface::enable() {
  if (_enabled) return;

  _enabled = true;
  _retry_at = 0;   // process() registers the service and the advertisement
}

void SerialBLEInterface::disable() {
  _enabled = false;
  if (_bus == NULL) return;

  BLE_DEBUG_PRINTLN("SerialBLEInterface::disable");
  if (_adv_registered) {
    sd_bus_call_method_async(_bus, NULL, BLUEZ, _adapter.c_str(), "org.bluez.LEAdvertisingManager1",
                             "UnregisterAdvertisement", NULL, NULL, "o", ADVERT_PATH);
    _adv_registered = false;
  }
  if (_session) disconnectClient();
  closeSession();
}

void SerialBLEInterface::process() {
  if (_bus == NULL) return;

  // not more than the receive queue can take: the rest waits in the socket
  while (_recv_len < FRAME_QUEUE_SIZE) {
    int r = sd_bus_process(_bus, NULL);
    if (r > 0) continue;
    if (r < 0 && r != -EINTR) {
      fprintf(stderr, "BLE: lost the system D-Bus: %s\n", strerror(-r));
      linuxUnwatchFd(sd_bus_get_fd(_bus));
      _bus = sd_bus_unref(_bus);
      closeSession();
      return;
    }
    break;
  }

  if (_enabled && _pending == 0 && !(_app_registered && _adv_registered) && millis() >= _retry_at) {
    registerAll();
  }

  if (_send_len > 0 && millis() >= _last_write + BLE_WRITE_MIN_INTERVAL) {   // space the writes apart
    _last_write = millis();
    _tx_value = _send_queue[0];
    _send_len--;
    for (int i = 0; i < _send_len; i++) {   // delete top item from queue
      _send_queue[i] = _send_queue[i + 1];
    }

    if (_mtu != 0 && (unsigned)_tx_value.len + ATT_NOTIFY_OVERHEAD > _mtu) {
      // BlueZ cuts a notification to the MTU of the client, and half a frame is worse than none
      if (!_mtu_warned) fprintf(stderr, "BLE: the MTU of the client (%u) is too small for a frame of %d bytes\n", _mtu, (int)_tx_value.len);
      _mtu_warned = true;
    } else {
      BLE_DEBUG_PRINTLN("writeBytes: sz=%d, hdr=%d", (int)_tx_value.len, (int)_tx_value.buf[0]);
      sd_bus_emit_properties_changed(_bus, TX_PATH, GATT_CHRC, "Value", NULL);   // = one notification
    }
  }
}

size_t SerialBLEInterface::writeFrame(const uint8_t src[], size_t len) {
  if (len > MAX_FRAME_SIZE) {
    BLE_DEBUG_PRINTLN("writeFrame(), frame too big, len=%d", (int)len);
    return 0;
  }

  if (_session && len > 0) {
    if (_send_len >= FRAME_QUEUE_SIZE) {
      BLE_DEBUG_PRINTLN("writeFrame(), send_queue is full!");
      return 0;
    }

    _send_queue[_send_len].len = len;  // add to send queue
    memcpy(_send_queue[_send_len].buf, src, len);
    _send_len++;

    return len;
  }
  return 0;
}

bool SerialBLEInterface::isWriteBusy() const {
  return millis() < _last_write + BLE_WRITE_MIN_INTERVAL;   // still too soon to start another write?
}

size_t SerialBLEInterface::checkRecvFrame(uint8_t dest[]) {
  if (_recv_len == 0) return 0;

  size_t len = _recv_queue[0].len;
  memcpy(dest, _recv_queue[0].buf, len);
  BLE_DEBUG_PRINTLN("readBytes: sz=%d, hdr=%d", (int)len, (int)dest[0]);
  _recv_len--;
  for (int i = 0; i < _recv_len; i++) {   // delete top item from queue
    _recv_queue[i] = _recv_queue[i + 1];
  }
  return len;
}
