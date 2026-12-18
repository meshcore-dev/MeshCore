#pragma once

// A small subset of the Arduino API, implemented on Linux user-space interfaces
// (GPIO character device, spidev, POSIX files), so that the firmware builds and runs
// as a native program. Only what MeshCore and its libraries use is provided.

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <type_traits>

#include "WString.h"
#include "Print.h"
#include "Stream.h"

typedef uint8_t byte;
typedef bool boolean;

#define LOW   0
#define HIGH  1

#define INPUT           0
#define OUTPUT          1
#define INPUT_PULLUP    2
#define INPUT_PULLDOWN  3

#define CHANGE   1
#define FALLING  2
#define RISING   3

#define LSBFIRST 0
#define MSBFIRST 1

#define PI 3.1415926535897932384626433832795

// there is no separate program memory
#define PROGMEM
#define PGM_P const char*
#define PSTR(s) (s)
#define F(s) (s)
#define pgm_read_byte(addr)   (*(const uint8_t *)(addr))
#define pgm_read_word(addr)   (*(const uint16_t *)(addr))
#define pgm_read_dword(addr)  (*(const uint32_t *)(addr))
#define pgm_read_ptr(addr)    (*(void * const *)(addr))
#define memcpy_P memcpy
#define strlen_P strlen
#define strcpy_P strcpy
#define strncpy_P strncpy
#define strcmp_P strcmp
class __FlashStringHelper;

template <class A, class B>
constexpr typename std::common_type<A, B>::type min(const A& a, const B& b) { return (b < a) ? b : a; }
template <class A, class B>
constexpr typename std::common_type<A, B>::type max(const A& a, const B& b) { return (a < b) ? b : a; }
#define constrain(amt, low, high) ((amt) < (low) ? (low) : ((amt) > (high) ? (high) : (amt)))

// time, counted from the start of the program
unsigned long millis();
unsigned long micros();
void delay(unsigned long ms);
void delayMicroseconds(unsigned int us);
void yield();

// GPIO. A pin number is a line offset on the GPIO chip (see linuxSetGpioChip).
void pinMode(uint32_t pin, uint32_t mode);
void digitalWrite(uint32_t pin, uint32_t value);
int digitalRead(uint32_t pin);
void attachInterrupt(uint32_t pin, void (*isr)(void), int mode);
void detachInterrupt(uint32_t pin);
#define digitalPinToInterrupt(pin) (pin)
unsigned long pulseIn(uint32_t pin, uint32_t state, unsigned long timeout = 1000000UL);
void tone(uint32_t pin, unsigned int frequency, unsigned long duration = 0);
void noTone(uint32_t pin);

// random numbers
void randomSeed(unsigned long seed);
long random(long max);
long random(long min, long max);

char* itoa(int value, char* str, int base);
char* ltoa(long value, char* str, int base);
char* utoa(unsigned int value, char* str, int base);
char* ultoa(unsigned long value, char* str, int base);

// the console: standard output and standard input
class HardwareSerial : public Stream {
  int _peeked = -1;
  bool _eof = false;
public:
  void begin(unsigned long baud) { (void)baud; }
  void end() { }
  operator bool() const { return true; }

  size_t write(uint8_t c) override;
  size_t write(const uint8_t* buf, size_t len) override;
  using Print::write;
  void flush() override;
  int available() override;
  int read() override;
  int peek() override;
};
extern HardwareSerial Serial;

// ---- Linux-specific additions --------------------------------------------------------

// The GPIO chip that pin numbers refer to. Default: /dev/gpiochip0. Call before the first pinMode().
void linuxSetGpioChip(const char* path);

// Delivers pending GPIO interrupts (calls their handlers on the calling thread), then
// waits up to timeout_ms for an interrupt or for one of the watched descriptors.
void linuxIdle(int timeout_ms);
// Wakes linuxIdle() when fd becomes readable.
void linuxWatchFd(int fd);
void linuxUnwatchFd(int fd);

// Settings: "key = value" lines of the file given with --config, then key=value arguments.
const char* linuxConfig(const char* key, const char* def = NULL);
long linuxConfigInt(const char* key, long def);
double linuxConfigFloat(const char* key, double def);
bool linuxConfigBool(const char* key, bool def);
// The directory that holds the state of this node (--data-dir).
const char* linuxDataDir();
// Starts the program again with the same arguments. Does not return.
void linuxRestart();

void setup();
void loop();
