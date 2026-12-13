// Arduino pins on the GPIO character device (uAPI v2, Linux 5.10 and later), and the wait
// between two calls of loop().

#include <Arduino.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <linux/gpio.h>

#include <map>
#include <vector>

struct Line {
  int fd = -1;
  uint32_t mode = INPUT;
  int value = 0;              // the level last written
  void (*isr)(void) = NULL;
  int edge = 0;
};

static char chip_path[64] = "/dev/gpiochip0";
static int chip_fd = -1;
static std::map<uint32_t, Line> lines;
static std::vector<int> watched_fds;

static void fail(const char* what, uint32_t pin) {
  fprintf(stderr, "GPIO: cannot %s line %u of %s: %s\n", what, (unsigned)pin, chip_path, strerror(errno));
  exit(1);
}

void linuxSetGpioChip(const char* path) {
  if (path && *path) snprintf(chip_path, sizeof(chip_path), "%s", path);
}

static uint64_t lineFlags(const Line& line) {
  if (line.mode == OUTPUT) return GPIO_V2_LINE_FLAG_OUTPUT;
  uint64_t flags = GPIO_V2_LINE_FLAG_INPUT;
  if (line.mode == INPUT_PULLUP) flags |= GPIO_V2_LINE_FLAG_BIAS_PULL_UP;
  if (line.mode == INPUT_PULLDOWN) flags |= GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN;
  if (line.isr) {
    if (line.edge == RISING || line.edge == CHANGE) flags |= GPIO_V2_LINE_FLAG_EDGE_RISING;
    if (line.edge == FALLING || line.edge == CHANGE) flags |= GPIO_V2_LINE_FLAG_EDGE_FALLING;
  }
  return flags;
}

// requests the line from the kernel, or changes how it is set up
static void configure(uint32_t pin, Line& line) {
  struct gpio_v2_line_config config;
  memset(&config, 0, sizeof(config));
  config.flags = lineFlags(line);
  if (line.mode == OUTPUT) {   // keep the level across the change, so the pin does not glitch
    config.num_attrs = 1;
    config.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
    config.attrs[0].attr.values = line.value ? 1 : 0;
    config.attrs[0].mask = 1;
  }

  if (line.fd >= 0) {
    if (ioctl(line.fd, GPIO_V2_LINE_SET_CONFIG_IOCTL, &config) < 0) fail("set up", pin);
    return;
  }

  if (chip_fd < 0) {
    chip_fd = open(chip_path, O_RDWR | O_CLOEXEC);
    if (chip_fd < 0) {
      fprintf(stderr, "GPIO: cannot open %s: %s\n", chip_path, strerror(errno));
      exit(1);
    }
  }
  struct gpio_v2_line_request request;
  memset(&request, 0, sizeof(request));
  request.offsets[0] = pin;
  request.num_lines = 1;
  snprintf(request.consumer, sizeof(request.consumer), "meshcore");
  request.config = config;
  if (ioctl(chip_fd, GPIO_V2_GET_LINE_IOCTL, &request) < 0) fail("request", pin);
  line.fd = request.fd;
  fcntl(line.fd, F_SETFL, fcntl(line.fd, F_GETFL) | O_NONBLOCK);
}

void pinMode(uint32_t pin, uint32_t mode) {
  Line& line = lines[pin];
  line.mode = mode;
  configure(pin, line);
}

void digitalWrite(uint32_t pin, uint32_t value) {
  auto it = lines.find(pin);
  if (it == lines.end() || it->second.mode != OUTPUT) return;
  Line& line = it->second;
  line.value = value ? 1 : 0;
  struct gpio_v2_line_values values = { (uint64_t)line.value, 1 };
  if (ioctl(line.fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &values) < 0) fail("write", pin);
}

int digitalRead(uint32_t pin) {
  Line& line = lines[pin];
  if (line.fd < 0) configure(pin, line);   // a pin is an input until told otherwise
  struct gpio_v2_line_values values = { 0, 1 };
  if (ioctl(line.fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &values) < 0) fail("read", pin);
  return (values.bits & 1) ? HIGH : LOW;
}

void attachInterrupt(uint32_t pin, void (*isr)(void), int mode) {
  Line& line = lines[pin];
  if (line.mode == OUTPUT) line.mode = INPUT;
  line.isr = isr;
  line.edge = mode;
  configure(pin, line);
}

void detachInterrupt(uint32_t pin) {
  auto it = lines.find(pin);
  if (it == lines.end() || !it->second.isr) return;
  it->second.isr = NULL;
  configure(pin, it->second);
}

unsigned long pulseIn(uint32_t pin, uint32_t state, unsigned long timeout) {
  unsigned long start = micros();
  while (digitalRead(pin) == (int)state) { if (micros() - start > timeout) return 0; }
  while (digitalRead(pin) != (int)state) { if (micros() - start > timeout) return 0; }
  unsigned long pulse_start = micros();
  while (digitalRead(pin) == (int)state) { if (micros() - start > timeout) return 0; }
  return micros() - pulse_start;
}

void tone(uint32_t, unsigned int, unsigned long) { }
void noTone(uint32_t) { }

void linuxWatchFd(int fd) {
  linuxUnwatchFd(fd);
  watched_fds.push_back(fd);
}

void linuxUnwatchFd(int fd) {
  for (size_t i = 0; i < watched_fds.size(); i++) {
    if (watched_fds[i] == fd) { watched_fds.erase(watched_fds.begin() + i); return; }
  }
}

// Interrupt handlers run here, on the thread of loop(), so they never run at the same time
// as the code that they interrupt on a microcontroller.
// timeout_ms < 0: wait up to -timeout_ms for GPIO interrupts only (used by delay()).
void linuxIdle(int timeout_ms) {
  std::vector<struct pollfd> fds;
  std::vector<void (*)(void)> handlers;
  for (auto& entry : lines) {
    if (entry.second.isr && entry.second.fd >= 0) {
      fds.push_back({ entry.second.fd, POLLIN, 0 });
      handlers.push_back(entry.second.isr);
    }
  }
  size_t num_lines = fds.size();
  if (timeout_ms >= 0) {
    for (int fd : watched_fds) fds.push_back({ fd, POLLIN, 0 });
  } else {
    timeout_ms = -timeout_ms;
  }

  if (fds.empty()) {
    if (timeout_ms > 0) usleep(timeout_ms * 1000);
    return;
  }
  if (poll(fds.data(), fds.size(), timeout_ms) <= 0) return;

  for (size_t i = 0; i < num_lines; i++) {
    if (!(fds[i].revents & POLLIN)) continue;
    struct gpio_v2_line_event events[16];
    ssize_t n = read(fds[i].fd, events, sizeof(events));
    for (ssize_t e = 0; e < n / (ssize_t)sizeof(events[0]); e++) handlers[i]();
  }
}
