#pragma once

#include "../SerialEthernetInterface.h"

// The companion protocol on a TCP socket of the operating system. Which network that is
// (WiFi, Ethernet, loopback only) is decided by the address that the socket listens on:
// settings tcp_bind (default 127.0.0.1) and tcp_port (default ETHERNET_TCP_PORT).
class LinuxTcpInterface : public SerialEthernetInterface {
  int _server_fd = -1;
  int _client_fd = -1;
  uint8_t _rx_buf[256];
  int _rx_len = 0, _rx_pos = 0;

  void dropClient();
  void fill();

public:
  bool begin();
  void loop() override;

  // BaseSerialInterface methods
  bool isConnected() const override { return _client_fd >= 0; }

  int available() override;
  int read() override;
  size_t write(const uint8_t* buf, size_t size) override;
};
