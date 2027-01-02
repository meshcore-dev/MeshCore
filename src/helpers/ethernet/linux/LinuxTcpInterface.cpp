#include "LinuxTcpInterface.h"

#include <Arduino.h>

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

bool LinuxTcpInterface::begin() {
  const char* bind_addr = linuxConfig("tcp_bind", "127.0.0.1");
  char port[8];
  snprintf(port, sizeof(port), "%ld", linuxConfigInt("tcp_port", ETHERNET_TCP_PORT));

  struct addrinfo hints, *addr;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_flags = AI_PASSIVE | AI_NUMERICHOST;
  int err = getaddrinfo(bind_addr, port, &hints, &addr);
  if (err != 0) {
    fprintf(stderr, "TCP: cannot listen on %s port %s: %s\n", bind_addr, port, gai_strerror(err));
    exit(2);
  }

  int one = 1;
  _server_fd = socket(addr->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (_server_fd >= 0) setsockopt(_server_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  if (_server_fd < 0 || bind(_server_fd, addr->ai_addr, addr->ai_addrlen) < 0 || listen(_server_fd, 1) < 0) {
    fprintf(stderr, "TCP: cannot listen on %s port %s: %s\n", bind_addr, port, strerror(errno));
    exit(1);
  }
  freeaddrinfo(addr);

  linuxWatchFd(_server_fd);
  ETHERNET_DEBUG_PRINTLN("listening on %s port %s", bind_addr, port);
  return true;
}

void LinuxTcpInterface::dropClient() {
  if (_client_fd < 0) return;
  linuxUnwatchFd(_client_fd);
  close(_client_fd);
  _client_fd = -1;
  _rx_len = _rx_pos = 0;
  ETHERNET_DEBUG_PRINTLN("client disconnected");
}

void LinuxTcpInterface::loop() {
  int fd = accept4(_server_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
  if (fd >= 0) {
    if (_client_fd >= 0) ETHERNET_DEBUG_PRINTLN("closing previous client");
    dropClient();   // one client at a time: the newest one wins, as on the other boards
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    _client_fd = fd;
    linuxWatchFd(_client_fd);
    onClientConnected();
    ETHERNET_DEBUG_PRINTLN("new client accepted");
  }
  fill();   // also notices a client that went away
}

void LinuxTcpInterface::fill() {
  if (_client_fd < 0 || _rx_pos < _rx_len) return;
  ssize_t n = recv(_client_fd, _rx_buf, sizeof(_rx_buf), 0);
  if (n > 0) {
    _rx_len = (int)n;
    _rx_pos = 0;
  } else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
    dropClient();
  }
}

int LinuxTcpInterface::available() {
  fill();
  return _rx_len - _rx_pos;
}

int LinuxTcpInterface::read() {
  return available() > 0 ? _rx_buf[_rx_pos++] : -1;
}

size_t LinuxTcpInterface::write(const uint8_t* buf, size_t size) {
  if (_client_fd < 0) return 0;
  size_t sent = 0;
  while (sent < size) {
    ssize_t n = send(_client_fd, buf + sent, size - sent, MSG_NOSIGNAL);
    if (n > 0) {
      sent += (size_t)n;
    } else if (n < 0 && errno == EINTR) {
      continue;
    } else {   // gone, or too slow to take a whole frame: half a frame would break the framing
      dropClient();
      break;
    }
  }
  return sent;
}
