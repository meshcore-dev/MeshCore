// Time, numbers, printing, the console, settings and the entry point of the Linux build.

#include <Arduino.h>

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <map>
#include <string>
#include <vector>

#ifndef LINUX_IDLE_MILLIS
  #define LINUX_IDLE_MILLIS 5   // the longest wait between two calls of loop()
#endif

// ---- time ----------------------------------------------------------------------------

static uint64_t monotonicMicros() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000ULL + ts.tv_nsec / 1000;
}

static const uint64_t start_micros = monotonicMicros();

// Counted from the start of the program. An unsigned long has 64 bits here, so these do
// not wrap as they do on a microcontroller.
unsigned long millis() { return (monotonicMicros() - start_micros) / 1000; }
unsigned long micros() { return monotonicMicros() - start_micros; }

void delay(unsigned long ms) {
  uint64_t end = monotonicMicros() + (uint64_t)ms * 1000;
  for (;;) {
    uint64_t now = monotonicMicros();
    if (now >= end) break;
    uint64_t left = (end - now + 999) / 1000;
    linuxIdle(-(int)(left > 1000 ? 1000 : left));   // negative: wait for GPIO interrupts only
  }
}

void delayMicroseconds(unsigned int us) {
  if (us >= 1000) {
    struct timespec ts = { (time_t)(us / 1000000), (long)(us % 1000000) * 1000 };
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR) { }
  } else {   // too short for the scheduler
    uint64_t end = monotonicMicros() + us;
    while (monotonicMicros() < end) { }
  }
}

void yield() { linuxIdle(0); }

// ---- numbers -------------------------------------------------------------------------

void randomSeed(unsigned long seed) { srandom((unsigned int)seed); }
long random(long max) { return max > 0 ? ::random() % max : 0; }
long random(long min, long max) { return max > min ? min + random(max - min) : min; }

static char* formatNumber(unsigned long long n, bool negative, char* str, int base) {
  char tmp[66];
  int i = 0;
  if (base < 2 || base > 36) base = 10;
  do {
    int digit = n % base;
    tmp[i++] = digit < 10 ? '0' + digit : 'a' + digit - 10;
    n /= base;
  } while (n > 0);
  char* dp = str;
  if (negative) *dp++ = '-';
  while (i > 0) *dp++ = tmp[--i];
  *dp = 0;
  return str;
}

char* ltoa(long value, char* str, int base) {
  bool negative = base == 10 && value < 0;
  unsigned long long n = negative ? -(unsigned long long)value : (base == 10 ? (unsigned long long)value : (unsigned long)value);
  return formatNumber(n, negative, str, base);
}
char* itoa(int value, char* str, int base) {
  if (base == 10) return ltoa(value, str, base);
  return formatNumber((unsigned int)value, false, str, base);
}
char* utoa(unsigned int value, char* str, int base) { return formatNumber(value, false, str, base); }
char* ultoa(unsigned long value, char* str, int base) { return formatNumber(value, false, str, base); }

// ---- Print and Stream ----------------------------------------------------------------

size_t Print::write(const uint8_t* buf, size_t len) {
  size_t n = 0;
  while (len--) n += write(*buf++);
  return n;
}

size_t Print::printNumber(unsigned long long n, int base) {
  char buf[66];
  return write(formatNumber(n, false, buf, base));
}

size_t Print::print(long n, int base) {
  if (base == 10 && n < 0) return write((uint8_t)'-') + printNumber(-(unsigned long long)n, 10);
  return printNumber((unsigned long)n, base);
}

size_t Print::print(long long n, int base) {
  if (base == 10 && n < 0) return write((uint8_t)'-') + printNumber(-(unsigned long long)n, 10);
  return printNumber((unsigned long long)n, base);
}

size_t Print::print(double n, int digits) {
  char buf[48];
  snprintf(buf, sizeof(buf), "%.*f", digits, n);
  return write(buf);
}

size_t Print::printf(const char* format, ...) {
  char stack_buf[256];
  va_list args;
  va_start(args, format);
  int len = vsnprintf(stack_buf, sizeof(stack_buf), format, args);
  va_end(args);
  if (len < 0) return 0;
  if ((size_t)len < sizeof(stack_buf)) return write((const uint8_t*)stack_buf, len);

  char* heap_buf = (char*)malloc(len + 1);
  if (!heap_buf) return 0;
  va_start(args, format);
  vsnprintf(heap_buf, len + 1, format, args);
  va_end(args);
  size_t n = write((const uint8_t*)heap_buf, len);
  free(heap_buf);
  return n;
}

size_t Stream::readBytes(uint8_t* buf, size_t len) {
  size_t n = 0;
  while (n < len) {
    int c = read();
    if (c < 0) break;
    buf[n++] = (uint8_t)c;
  }
  return n;
}

// ---- the console ---------------------------------------------------------------------

HardwareSerial Serial;

size_t HardwareSerial::write(uint8_t c) { return fputc(c, stdout) == EOF ? 0 : 1; }
size_t HardwareSerial::write(const uint8_t* buf, size_t len) { return fwrite(buf, 1, len, stdout); }
void HardwareSerial::flush() { fflush(stdout); }

int HardwareSerial::available() {
  if (_peeked >= 0) return 1;
  if (_eof) return 0;
  struct pollfd pfd = { STDIN_FILENO, POLLIN, 0 };
  if (poll(&pfd, 1, 0) <= 0) return 0;
  unsigned char c;
  ssize_t n = ::read(STDIN_FILENO, &c, 1);
  if (n == 1) {
    _peeked = (c == '\n') ? '\r' : c;   // the firmware CLIs end a line with CR
    return 1;
  }
  if (n == 0 || (errno != EAGAIN && errno != EINTR)) _eof = true;   // closed, or not readable
  return 0;
}

int HardwareSerial::peek() { return available() ? _peeked : -1; }

int HardwareSerial::read() {
  if (!available()) return -1;
  int c = _peeked;
  _peeked = -1;
  return c;
}

// ---- settings ------------------------------------------------------------------------

// The settings are read at their first use. That can be before main(): the global objects
// of the firmware take build flags such as LORA_FREQ in their constructors, and on Linux
// those are settings (variants/linux/target.h). So the arguments of the program come from
// /proc/self/cmdline, and nothing here is a global object with a constructor of its own.
struct Settings {
  std::map<std::string, std::string> values;
  std::string data_dir;
};
static Settings& loadSettings();
static char** saved_argv;

static std::string trim(const std::string& s) {
  size_t b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return "";
  size_t e = s.find_last_not_of(" \t\r\n");
  return s.substr(b, e - b + 1);
}

static bool addSetting(Settings& settings, const std::string& line) {
  size_t eq = line.find('=');
  if (eq == std::string::npos) return false;
  std::string key = trim(line.substr(0, eq));
  if (key.empty()) return false;
  settings.values[key] = trim(line.substr(eq + 1));
  return true;
}

static bool loadConfigFile(Settings& settings, const char* path) {
  FILE* f = fopen(path, "r");
  if (!f) return false;
  char line[512];
  int line_no = 0;
  while (fgets(line, sizeof(line), f)) {
    line_no++;
    std::string s = trim(line);
    if (s.empty() || s[0] == '#' || s[0] == ';') continue;
    if (!addSetting(settings, s)) fprintf(stderr, "%s:%d: ignored, not a 'key = value' line\n", path, line_no);
  }
  fclose(f);
  return true;
}

const char* linuxConfig(const char* key, const char* def) {
  Settings& settings = loadSettings();
  auto it = settings.values.find(key);
  return it == settings.values.end() ? def : it->second.c_str();
}

long linuxConfigInt(const char* key, long def) {
  const char* v = linuxConfig(key);
  if (!v || !*v) return def;
  char* end;
  long n = strtol(v, &end, 0);
  if (*end) {
    fprintf(stderr, "setting %s: '%s' is not a number\n", key, v);
    exit(2);
  }
  return n;
}

double linuxConfigFloat(const char* key, double def) {
  const char* v = linuxConfig(key);
  if (!v || !*v) return def;
  char* end;
  double n = strtod(v, &end);
  if (*end) {
    fprintf(stderr, "setting %s: '%s' is not a number\n", key, v);
    exit(2);
  }
  return n;
}

bool linuxConfigBool(const char* key, bool def) {
  const char* v = linuxConfig(key);
  if (!v || !*v) return def;
  if (!strcasecmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcasecmp(v, "on")) return true;
  if (!strcasecmp(v, "0") || !strcasecmp(v, "false") || !strcasecmp(v, "no") || !strcasecmp(v, "off")) return false;
  fprintf(stderr, "setting %s: '%s' is not true or false\n", key, v);
  exit(2);
}

const char* linuxDataDir() { return loadSettings().data_dir.c_str(); }

void linuxRestart() {
  fflush(stdout);
  if (saved_argv) execv("/proc/self/exe", saved_argv);
  exit(0);   // could not start again: leave it to the service manager
}

// ---- entry point ---------------------------------------------------------------------

static volatile sig_atomic_t stop_requested = 0;
static void onStopSignal(int) { stop_requested = 1; }

static void usage(const char* prog, FILE* out) {
  fprintf(out,
    "Usage: %s [-c FILE] [-d DIR] [KEY=VALUE ...]\n"
    "\n"
    "  -c, --config FILE    settings file, 'key = value' lines\n"
    "                       (default: $CONFIGURATION_DIRECTORY/meshcore.conf, /etc/meshcore/meshcore.conf)\n"
    "  -d, --data-dir DIR   where the node keeps its identity, settings and contacts\n"
    "                       (default: $STATE_DIRECTORY, else ~/.local/state/meshcore)\n"
    "  KEY=VALUE            a setting, overrides the file\n"
    "  -h, --help           this text\n",
    prog);
}

static Settings& loadSettings() {
  static Settings settings;
  static bool loaded = false;
  if (loaded) return settings;
  loaded = true;

  std::vector<std::string> args;   // the arguments, as main() gets them
  FILE* f = fopen("/proc/self/cmdline", "r");
  if (f) {
    std::string arg;
    for (int c; (c = fgetc(f)) != EOF; ) {
      if (c == 0) { args.push_back(arg); arg.clear(); } else arg += (char)c;
    }
    fclose(f);
  } else {
    fprintf(stderr, "/proc/self/cmdline: %s; the arguments are not read\n", strerror(errno));
  }
  const char* prog = args.empty() ? "meshcore" : args[0].c_str();

  const char* config_path = NULL;
  const char* data_dir_arg = NULL;
  std::vector<const char*> overrides;
  for (size_t i = 1; i < args.size(); i++) {
    const char* arg = args[i].c_str();
    if (!strcmp(arg, "-h") || !strcmp(arg, "--help")) {
      usage(prog, stdout);
      exit(0);
    } else if ((!strcmp(arg, "-c") || !strcmp(arg, "--config")) && i + 1 < args.size()) {
      config_path = args[++i].c_str();
    } else if ((!strcmp(arg, "-d") || !strcmp(arg, "--data-dir")) && i + 1 < args.size()) {
      data_dir_arg = args[++i].c_str();
    } else if (arg[0] != '-' && strchr(arg, '=')) {
      overrides.push_back(arg);
    } else {
      usage(prog, stderr);
      exit(2);
    }
  }

  if (config_path) {
    if (!loadConfigFile(settings, config_path)) {
      fprintf(stderr, "%s: %s\n", config_path, strerror(errno));
      exit(2);
    }
  } else {
    const char* dir = getenv("CONFIGURATION_DIRECTORY");   // set by systemd (ConfigurationDirectory=)
    std::string path = std::string(dir && *dir ? dir : "/etc/meshcore");
    path = path.substr(0, path.find(':')) + "/meshcore.conf";
    loadConfigFile(settings, path.c_str());   // optional
  }
  for (const char* override : overrides) addSetting(settings, override);

  std::string& data_dir = settings.data_dir;
  auto it = settings.values.find("data_dir");
  if (data_dir_arg) {
    data_dir = data_dir_arg;
  } else if (it != settings.values.end()) {
    data_dir = it->second;
  } else if (getenv("STATE_DIRECTORY") && *getenv("STATE_DIRECTORY")) {   // set by systemd (StateDirectory=)
    data_dir = getenv("STATE_DIRECTORY");
    data_dir = data_dir.substr(0, data_dir.find(':'));
  } else if (getenv("XDG_STATE_HOME") && *getenv("XDG_STATE_HOME")) {
    data_dir = std::string(getenv("XDG_STATE_HOME")) + "/meshcore";
  } else if (getenv("HOME") && *getenv("HOME")) {
    data_dir = std::string(getenv("HOME")) + "/.local/state/meshcore";
  } else {
    data_dir = "meshcore-data";
  }
  return settings;
}

int main(int argc, char** argv) {
  saved_argv = argv;
  setvbuf(stdout, NULL, _IOLBF, 0);
  umask(077);   // the data directory holds the private key of the node
  loadSettings();   // if nothing has asked for a setting yet

  struct sigaction sa;
  memset(&sa, 0, sizeof(sa));
  sa.sa_handler = onStopSignal;
  sigaction(SIGINT, &sa, NULL);
  sigaction(SIGTERM, &sa, NULL);
  signal(SIGPIPE, SIG_IGN);

  setup();
  while (!stop_requested) {
    loop();
    linuxIdle(LINUX_IDLE_MILLIS);
  }
  fflush(stdout);
  return 0;
}
