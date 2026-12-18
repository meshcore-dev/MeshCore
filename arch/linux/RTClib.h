#pragma once

#include <stdint.h>
#include <time.h>

// The part of RTClib that the firmware uses for dates: a point in time, split into its
// fields (UTC). There is no RTC chip to drive; the clock is the one of the operating system.
class DateTime {
  uint32_t _unixtime;
  struct tm _tm;
public:
  DateTime(uint32_t unixtime = 0) : _unixtime(unixtime) {
    time_t t = unixtime;
    gmtime_r(&t, &_tm);
  }
  uint16_t year() const { return _tm.tm_year + 1900; }
  uint8_t month() const { return _tm.tm_mon + 1; }
  uint8_t day() const { return _tm.tm_mday; }
  uint8_t hour() const { return _tm.tm_hour; }
  uint8_t minute() const { return _tm.tm_min; }
  uint8_t second() const { return _tm.tm_sec; }
  uint8_t dayOfTheWeek() const { return _tm.tm_wday; }
  uint32_t unixtime() const { return _unixtime; }
};
