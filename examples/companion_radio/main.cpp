#include <Arduino.h>   // needed for PlatformIO
#include <Mesh.h>
#include "MyMesh.h"

#if defined(ENABLE_WIFI_INTERFACE) && defined(ENABLE_ESP_MDNS)
#define HAS_ESP_MDNS
#include <ESPmDNS.h>
#endif

// Believe it or not, this std C function is busted on some platforms!
static uint32_t _atoi(const char* sp) {
  uint32_t n = 0;
  while (*sp && *sp >= '0' && *sp <= '9') {
    n *= 10;
    n += (*sp++ - '0');
  }
  return n;
}

// interface manager
#include <helpers/MultiSerialInterface.h>
MultiSerialInterface interface_manager;

// include bluetooth interface
#if defined(BLE_PIN_CODE)
  #ifdef ESP32
    // include esp32 bluetooth interface
    #include <helpers/esp32/SerialBLEInterface.h>
    SerialBLEInterface bluetooth_interface;
  #elif defined(NRF52_PLATFORM)
    // include nrf52 bluetooth interface
    #include <helpers/nrf52/SerialBLEInterface.h>
    SerialBLEInterface bluetooth_interface;
  #elif defined(RP2040_PLATFORM)
    // include rp2040 (Pico W / CYW43) bluetooth interface
    #include <helpers/rp2040/SerialBLEInterface.h>
    SerialBLEInterface bluetooth_interface;
  #else
    #error "SerialBLEInterface is not defined for this platform"
  #endif
#endif

// include wifi interface
#ifdef ENABLE_WIFI_INTERFACE
  #ifndef WIFI_SSID
    #define WIFI_SSID ""
  #endif
  #ifndef WIFI_PWD
    #define WIFI_PWD ""
  #endif
  #ifndef TCP_PORT
    #define TCP_PORT 5000
  #endif
  #ifndef WIFI_RETRY_INTERVAL
    #if defined(RP2040_PLATFORM)
      #define WIFI_RETRY_INTERVAL 30000   // each attempt blocks loop(), so retry less often
    #else
      #define WIFI_RETRY_INTERVAL 10000   // millis between reconnect attempts
    #endif
  #endif
  #ifndef WIFI_RETRY_TIMEOUT
    #define WIFI_RETRY_TIMEOUT 5000     // RP2040: cap on how long one join may block loop()
  #endif
  #if defined(ESP32) || defined(RP2040_PLATFORM)
    #include <helpers/wifi/SerialWifiInterface.h>
    SerialWifiInterface wifi_interface;
  #else
    #error "SerialWifiInterface is not defined for this platform"
  #endif
#endif

// include usb interface
#if defined(ENABLE_USB_INTERFACE)
  #include <helpers/ArduinoSerialInterface.h>
  // The ESP32 transports with native USB (CDC-on-boot), named once here:
  //   COMPANION_USB_HWCDC        USB-Serial-JTAG (ARDUINO_USB_MODE == 1)
  //   COMPANION_USB_TINYUSB_OTG  USB-OTG with the TinyUSB CDC stack
  // Neither is defined on a UART-backed Serial (no CDC-on-boot), nor on
  // nRF52/RP2040, whose TinyUSB-CDC has its own branch below.
  #if defined(ESP32) && defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
    #if defined(ARDUINO_USB_MODE) && ARDUINO_USB_MODE == 1
      #define COMPANION_USB_HWCDC
    #else
      #define COMPANION_USB_TINYUSB_OTG
      #include <tusb.h>    // tud_cdc_n_connected(): the predicate USBCDC::write() gates on, see setup()
    #endif
  #endif
  ArduinoSerialInterface usb_serial_interface;
  #ifndef USB_CLIENT_IDLE_TIMEOUT
    // how long a USB client is still considered present after its last frame,
    // for targets which cannot report DTR (see setConnectedCheck below)
    #define USB_CLIENT_IDLE_TIMEOUT   (10*60*1000UL)
  #endif
  #if defined(COMPANION_USB_HWCDC)
  #include <helpers/UsbLinkDebounce.h>
  // Debounced link state: the HWCDC indication drops out on isolated missed
  // SOF ticks, and acting on a single false sample retires a live session
  // (the debounce itself is UsbLinkDebounce).
  #define USB_LINK_DOWN_CONFIRM_MS  500
  static UsbLinkDebounce usb_link(USB_LINK_DOWN_CONFIRM_MS);
  static bool usb_link_up() {
    if (usb_link.sample((bool)Serial, millis(), usb_serial_interface.getFrameCount())) return true;

    // Confirmed. Retire the activity mark HERE, not from the outer loop: any
    // caller may be the one that confirms it, and a link that returns before
    // the loop looks again would otherwise cancel the pending loss and leave
    // the next session inheriting eligibility it never earned.
    if (usb_serial_interface.hasActivity()) {
      usb_serial_interface.resetActivity();
    }
    return false;
  }
  #endif
#endif

// include ethernet interface
#if defined(ETHERNET_ENABLED)
  #include <helpers/ethernet/EthernetInterface.h>
  ETHERNET_CLASS ethernet_interface;
#endif

// include hardware serial interface
#if defined(SERIAL_RX)
  #include <helpers/ArduinoSerialInterface.h>
  ArduinoSerialInterface hardware_serial_interface;
  HardwareSerial companion_serial(1);
#endif

// platform file system
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  #include <InternalFileSystem.h>
  #if defined(QSPIFLASH)
    #include <CustomLFS_QSPIFlash.h>
    DataStore store(InternalFS, QSPIFlash, rtc_clock);
  #else
    #if defined(EXTRAFS)
      #include <CustomLFS.h>
      CustomLFS ExtraFS(0xD4000, 0x19000, 128);
      DataStore store(InternalFS, ExtraFS, rtc_clock);
    #else
      DataStore store(InternalFS, rtc_clock);
    #endif
  #endif
#elif defined(RP2040_PLATFORM)
  #include <LittleFS.h>
  DataStore store(LittleFS, rtc_clock);
#elif defined(ESP32)
  #include <SPIFFS.h>
  DataStore store(SPIFFS, rtc_clock);
#endif

/* GLOBAL OBJECTS */
StdRNG fast_rng;
SimpleMeshTables tables;
MyMesh the_mesh(radio_driver, fast_rng, rtc_clock, tables, store);

/* END GLOBAL OBJECTS */

void halt() {
  while (1) ;
}

/* WIFI RECONNECT TRACKERS */
#ifdef ENABLE_WIFI_INTERFACE
  bool wifi_needs_reconnect = false;
  unsigned long last_wifi_reconnect_attempt = 0;
  char wifi_ssid[33] = WIFI_SSID;   // replaced by stored prefs at boot, if set
  char wifi_pwd[64] = WIFI_PWD;
  bool wifi_was_connected = false;
  bool wifi_enabled = false;   // set at boot from prefs; false also when the effective SSID is blank
#endif

#if defined(DISPLAY_CLASS) && defined(EINK_REFRESH_LOOP)
static void loopDuringDisplayRefresh();
#endif

void setup() {
#if defined(COMPANION_USB_HWCDC)
  // BEFORE begin(): setTxBufferSize() frees the old ring without masking the
  // HWCDC interrupt, so resizing a live buffer can hand a TX-empty ISR freed
  // memory. While the ISR is still inactive the same call is harmless.
  Serial.setTxBufferSize(4096);
#endif
  Serial.begin(115200);
  board.begin();

#ifdef HAS_EXTERNAL_WATCHDOG
  external_watchdog.begin();
#endif

#ifdef DISPLAY_CLASS
  DisplayDriver* disp = NULL;
  if (display.begin()) {
    disp = &display;
    disp->startFrame();
  #ifdef ST7789
    disp->setTextSize(2);
  #endif
    disp->drawTextCentered(disp->width() / 2, 28, "Loading...");
    disp->endFrame();
  }
#endif

  if (!radio_init()) { halt(); }

  fast_rng.begin(radio_driver.getRngSeed());

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  InternalFS.begin();
  #if defined(QSPIFLASH)
    if (!QSPIFlash.begin()) {
      // debug output might not be available at this point, might be too early. maybe should fall back to InternalFS here?
      MESH_DEBUG_PRINTLN("CustomLFS_QSPIFlash: failed to initialize");
    } else {
      MESH_DEBUG_PRINTLN("CustomLFS_QSPIFlash: initialized successfully");
    }
  #else
  #if defined(EXTRAFS)
      ExtraFS.begin();
  #endif
  #endif
  store.begin();
  the_mesh.begin();
#elif defined(RP2040_PLATFORM)
  LittleFS.begin();
  store.begin();
  the_mesh.begin();
#elif defined(ESP32)
  SPIFFS.begin(true);
  store.begin();
  the_mesh.begin();
#else
  #error "need to define filesystem"
#endif

#ifdef BLE_PIN_CODE // 123456 by default
  if (the_mesh.getNodePrefs()->ble_pin == 0) {
#ifdef DISPLAY_CLASS
    if (disp != NULL && BLE_PIN_CODE == 123456) {
      StdRNG rng;
      the_mesh.setBLEPin(rng.nextInt(100000, 999999)); // random pin each session
    } else {
      the_mesh.setBLEPin(BLE_PIN_CODE); // otherwise static pin
    }
#else
    the_mesh.setBLEPin(BLE_PIN_CODE); // otherwise static pin
#endif
  } else {
    the_mesh.setBLEPin(the_mesh.getNodePrefs()->ble_pin);
  }
#else
  the_mesh.setBLEPin(0);
#endif

// add bluetooth interface
#if defined(BLE_PIN_CODE)
  char *prefix = BLE_NAME_PREFIX;
  char *ble_name = the_mesh.getNodePrefs()->node_name;
  if (the_mesh.getNodePrefs()->ble_name[0]) {
    prefix = "";
    ble_name = the_mesh.getNodePrefs()->ble_name;
  }
  bluetooth_interface.begin((const char *) prefix, ble_name, the_mesh.getBLEPin());
  interface_manager.addInterface(InterfaceType::Bluetooth, &bluetooth_interface);
#endif

// add wifi interface
#ifdef ENABLE_WIFI_INTERFACE
  // use wifi ssid and password from prefs if ssid is not empty, otherwise use the build flag defaults
  if (the_mesh.getNodePrefs()->wifi_ssid[0]) {
    strcpy(wifi_ssid, the_mesh.getNodePrefs()->wifi_ssid);
    strcpy(wifi_pwd, the_mesh.getNodePrefs()->wifi_pwd);
  }
  // only start wifi if enabled and ssid is not empty
  wifi_enabled = the_mesh.getNodePrefs()->wifi_enabled;
  if (wifi_enabled && wifi_ssid[0]) {
#if defined(ESP32)
    board.setInhibitSleep(true);   // prevent sleep when WiFi is active
    WiFi.setAutoReconnect(true);

    WiFi.onEvent([](WiFiEvent_t event, WiFiEventInfo_t info){
        if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
            WIFI_DEBUG_PRINTLN("WiFi disconnected (reason=%s). Flagging for reconnect...",
              WiFi.disconnectReasonName((wifi_err_reason_t)info.wifi_sta_disconnected.reason));
            wifi_needs_reconnect = true;
        } else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
            WIFI_DEBUG_PRINTLN("WiFi connected successfully!");
            wifi_needs_reconnect = false;
        }
    });
#endif

    WIFI_DEBUG_PRINTLN("connecting to %s", wifi_ssid);

#if defined(RP2040_PLATFORM)
    // the join itself blocks inside the core (CYW43::begin busy-waits for the
    // association), so every attempt stalls the mesh loop. beginNoBlock() only skips the
    // extra DHCP wait. Give the first connect a full window, then bound the retries below.
    WiFi.beginNoBlock(wifi_ssid, wifi_pwd);
    last_wifi_reconnect_attempt = millis();   // let DHCP finish before the poll can retry
#else
    WiFi.begin(wifi_ssid, wifi_pwd);
#endif
    wifi_interface.begin(TCP_PORT);
    interface_manager.addInterface(InterfaceType::WiFi, &wifi_interface);
  } else {
    WIFI_DEBUG_PRINTLN("wifi disabled");
  }
#endif

// add usb interface
#if defined(ENABLE_USB_INTERFACE)
  usb_serial_interface.begin(Serial);
  // NOTE: flow control is enabled per transport below, NOT unconditionally.
  // It must only run on native CDC links; on a UART-backed Serial (no
  // CDC-on-boot) it would pace and drop against a buffer whose size the sketch
  // may change, while isConnected() there has no link state to go by and
  // always answers "connected". Whole-frame drop and pacing further need a TX
  // buffer that can hold a whole frame: that holds on HWCDC (4096 bytes) and
  // nRF52/RP2040 (256), but not on ESP32 TinyUSB-OTG (64-byte FIFO), where the
  // buffer never reaches whole-frame size, so only the no-session drop is
  // effective there.
#if defined(COMPANION_USB_HWCDC)
  // ESP32 USB-Serial-JTAG (HWCDC): has NO DTR concept -- (bool)Serial is true
  // as soon as the host has merely enumerated the device (SOF/IN-EMPTY), and
  // write() blocks up to 100ms per call against a stalled host with only a
  // 256 byte TX buffer. Bigger buffer + short timeout + activity-based
  // connection detection (a real client must have sent a frame recently).
  // whole-frame writes (a frame waits at most SERIAL_TX_WAIT_MS for room) +
  // pacing of the contact sync stream: prevents torn frames / blocking writes
  // when the host stalls or nothing drains the port
  usb_serial_interface.enableFlowControl(true);
  Serial.setTxTimeoutMs(5);   // buffer was sized before begin(), see setup()
  usb_serial_interface.setConnectedCheck([]() {
    return usb_link_up() && usb_serial_interface.frameWithin(USB_CLIENT_IDLE_TIMEOUT);
  });
  // Push notifications must survive a client that only listens, so the session
  // does not use the ten minute window above (which ages out a client that
  // left without unplugging): once a real frame has arrived it stands until
  // the link drops. resetActivity() clears the activity flag on link-down, so
  // this does not resurrect a ghost session.
  usb_serial_interface.setEstablishedCheck([]() {
    return usb_link_up() && usb_serial_interface.hasActivity();
  });
#elif defined(COMPANION_USB_TINYUSB_OTG)
  // ESP32 USB-OTG (TinyUSB CDC): USBCDC::operator bool() is NOT the right test --
  // it only turns true once the host asserts DTR *and* RTS. Clients that leave
  // RTS low on purpose (the usual way to keep the auto-reset circuit on these
  // boards quiet) can exchange data perfectly well, and would have every reply
  // silently dropped. USBCDC::write() and availableForWrite() gate on
  // tud_cdc_n_connected(): the port is mounted, not suspended, and DTR is set.
  // The connection state uses the same predicate, so it cannot say "connected"
  // while writes are refused; the raw DTR bit would stay latched across a
  // suspend-only cable pull. A suspended port reads as link loss, as on HWCDC.
  // Queried live rather than latched from the line-state event, because USB is
  // up before setup() runs -- a host that asserts DTR before we could register
  // a handler would never be seen, and USBCDC suppresses duplicate events.
  usb_serial_interface.enableFlowControl(true);
  usb_serial_interface.setConnectedCheck([]() {
    return tud_cdc_n_connected(0);
  });
#elif defined(NRF52_PLATFORM) || defined(RP2040_PLATFORM)
  // TinyUSB-CDC: (bool)Serial reflects real DTR (host has the port open); a
  // false "always connected" would hide the BLE pairing PIN on the display
  // and suppress new-message notifications.
  // (classic ESP32 with a UART bridge keeps the old assume-connected behaviour
  //  AND stays without flow control -- see the note above)
  usb_serial_interface.enableFlowControl(true);
  usb_serial_interface.setConnectedCheck([]() { return (bool)Serial; });
  // RP2040: A host that suspends the bus reads as no session here ((bool)Serial
  // is false while suspended), so pushes are dropped before SerialUSB::write(),
  // which would have asked the host for a USB remote wakeup. That frame was
  // lost there too; waking the host safely needs changes in the core.
#endif
  interface_manager.addInterface(InterfaceType::USB, &usb_serial_interface);
#endif

// add ethernet interface
#if defined(ETHERNET_ENABLED)
  ethernet_interface.begin();
  interface_manager.addInterface(InterfaceType::Ethernet, &ethernet_interface);
#endif

#ifdef HAS_ESP_MDNS
  const char* nodeName = the_mesh.getNodeName();

  // "meshcore_" prefix + sanitized node name, capped at 63 chars (max DNS label length)
  char mdnsName[64];
  const size_t prefixLen = snprintf(mdnsName, sizeof(mdnsName), "meshcore_");
  size_t pos = prefixLen;
  for (size_t i = 0; nodeName[i] != '\0' && pos < sizeof(mdnsName) - 1; ++i) {
    const char c = nodeName[i];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_') {
      mdnsName[pos++] = c;
    }
  }
  mdnsName[pos] = '\0';

  if (!MDNS.begin(mdnsName)) {
    WIFI_DEBUG_PRINTLN("mDNS failed to start!");
  } else {
    MDNS.addService("meshcore", "tcp", TCP_PORT);
    MDNS.addServiceTxt("meshcore", "tcp", "node-name", nodeName);
    MDNS.addServiceTxt("meshcore", "tcp", "firmware-version", FIRMWARE_VERSION);
    char protocol[12];
    snprintf(protocol, sizeof(protocol), "%d", (int)FIRMWARE_VER_CODE);
    MDNS.addServiceTxt("meshcore", "tcp", "protocol-version", (const char*)protocol);
    MDNS.addServiceTxt("meshcore", "tcp", "build-date", __DATE__);
    MDNS.addServiceTxt("meshcore", "tcp", "build-time", __TIME__);
  }
#endif

// add hardware serial interface
#if defined(SERIAL_RX)
  companion_serial.setPins(SERIAL_RX, SERIAL_TX);
  companion_serial.begin(115200);
  hardware_serial_interface.begin(companion_serial);
  interface_manager.addInterface(InterfaceType::HardwareSerial, &hardware_serial_interface);
#endif

  the_mesh.startInterface(interface_manager);
  sensors.begin();

#if ENV_INCLUDE_GPS == 1
  the_mesh.applyGpsPrefs();
#endif

#ifdef DISPLAY_CLASS
  ui_task.begin(disp, &sensors, the_mesh.getNodePrefs(), &interface_manager, &the_mesh, the_mesh.getBLEPin(), FIRMWARE_VERSION, FIRMWARE_BUILD_DATE);
  the_mesh.setListener(&ui_task);
#ifdef EINK_REFRESH_LOOP
  if (disp != NULL) disp->setBusyHook(loopDuringDisplayRefresh);
#endif
#endif

  board.onBootComplete();
}

// Work that must keep running even while the UI is blocked (e.g. by an e-ink refresh).
// Called from loop() and from the display busy hook, so both always run the same set.
static void loopCore() {
#if defined(COMPANION_USB_HWCDC)
  // HWCDC: client activity must not survive the USB session it happened in.
  // (bool)Serial goes true on mere enumeration, so without this a re-plug
  // within the 10min activity window counts as "client connected" before the
  // new session has sent a single frame. Poll the link so a loss is noticed
  // even when nothing else asks: the retirement itself happens inside
  // usb_link_up(), at the moment the loss is confirmed. Nothing is drained and
  // the parser is not touched.
  // Known limit: a host SUSPEND reads as link-down too -- HWCDC has no DTR,
  // and a suspended host and a pulled cable both just stop the SOF ticks -- so
  // the session is retired. After a resume the client gets no pushes until it
  // sends one frame; local alerts (buzzer, display wake) follow the strict
  // connection test, isConnected(), and so keep firing until the client has
  // sent that frame.
  (void)usb_link_up();
#endif
  the_mesh.loop();
  interface_manager.loop();
  sensors.loop();
}

#if defined(DISPLAY_CLASS) && defined(EINK_REFRESH_LOOP)
// Runs from inside the e-ink busy wait, so radio/BLE/sensors keep going during a panel refresh.
// Must not touch the display: UI listener callbacks only update state and schedule the next frame.
static void loopDuringDisplayRefresh() {
  static bool active = false;
  if (active) return;
  active = true;
  loopCore();
  active = false;
}
#endif

void loop() {
  loopCore();
#ifdef DISPLAY_CLASS
  ui_task.loop();
#endif
  rtc_clock.tick();
  board.loop();
#ifdef HAS_EXTERNAL_WATCHDOG
  external_watchdog.loop();
#endif

  if (!the_mesh.hasPendingWork()) {
#if defined(NRF52_PLATFORM)
    board.sleep(0); // nrf ignores seconds param, sleeps whenever possible
#endif
  }

#ifdef ENABLE_WIFI_INTERFACE
  if (wifi_enabled) {
    // RP2040 has no WiFi event callbacks, so poll the link state instead
  #if defined(RP2040_PLATFORM)
      wifi_needs_reconnect = (WiFi.status() != WL_CONNECTED);
      if (wifi_was_connected == wifi_needs_reconnect) {   // link state changed
        wifi_was_connected = !wifi_needs_reconnect;
        if (wifi_was_connected) {
          WIFI_DEBUG_PRINTLN("connected, listening on %s:%d", WiFi.localIP().toString().c_str(), TCP_PORT);
        } else {
          WIFI_DEBUG_PRINTLN("link lost");
        }
      }
  #endif

    // Safely attempt to reconnect if flagged. On RP2040 each attempt blocks the mesh loop
    // for up to WIFI_RETRY_TIMEOUT, so retry less often and cap how long a join may stall.
    if (wifi_needs_reconnect && (millis() - last_wifi_reconnect_attempt > WIFI_RETRY_INTERVAL)) {
      WIFI_DEBUG_PRINTLN("Attempting manual WiFi reconnect to %s (status %d)...", wifi_ssid, WiFi.status());
    #if defined(RP2040_PLATFORM)
        WiFi.setTimeout(WIFI_RETRY_TIMEOUT);
        WiFi.beginNoBlock(wifi_ssid, wifi_pwd);   // no reconnect() on this platform
    #else
        WiFi.disconnect();
        WiFi.reconnect();
    #endif
      last_wifi_reconnect_attempt = millis();
    }
  }
#endif
}
