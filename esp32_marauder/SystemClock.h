#pragma once

#ifndef SystemClock_h
#define SystemClock_h

// Keeps the ESP32 system clock in UTC, set from GPS time.
//
// Once the clock is set, FAT on the SD card stamps files with real
// created/modified times, and new capture files get the date in their name.
// Until then time() counts from 1970 and the card shows 1980-01-01.
// The clock survives a software reset, but not a power cycle.

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <time.h>
#include <sys/time.h>

namespace marauder {
namespace clock {

// Anything before 2024-01-01 means the clock was never set.
static const time_t kValidAfter = 1704067200;

inline bool isSet() {
  return time(nullptr) >= kValidAfter;
}

// Seconds since 1970 for a UTC date, without depending on the TZ setting.
inline time_t epochFromUtc(int year, int month, int day, int hour, int minute, int second) {
  // Days from civil, Howard Hinnant's algorithm.
  year -= month <= 2;
  const int era = (year >= 0 ? year : year - 399) / 400;
  const unsigned yoe = (unsigned)(year - era * 400);
  const unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const int64_t days = (int64_t)era * 146097 + (int64_t)doe - 719468;
  return (time_t)(days * 86400 + hour * 3600 + minute * 60 + second);
}

// Sets the clock from a GPS UTC time when it is unset or off by 2 s or more.
// Returns true when the clock was changed.
inline bool syncFromUtc(int year, int month, int day, int hour, int minute, int second) {
  if (year < 2024 || year > 2099 || month < 1 || month > 12 || day < 1 || day > 31 ||
      hour > 23 || minute > 59 || second > 60)
    return false;
  const time_t gps = epochFromUtc(year, month, day, hour, minute, second);
  const time_t now = time(nullptr);
  const time_t drift = now > gps ? now - gps : gps - now;
  if (isSet() && drift < 2)
    return false;
  struct timeval tv = { gps, 0 };
  settimeofday(&tv, nullptr);
  return true;
}

// Writes "YYYYMMDD_HHMMSS" (UTC). Returns false when the clock is not set.
inline bool fileStamp(char* out, size_t len) {
  if (!isSet() || len < 16)
    return false;
  const time_t now = time(nullptr);
  struct tm t;
  gmtime_r(&now, &t);
  snprintf(out, len, "%04d%02d%02d_%02d%02d%02d",
           t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
  return true;
}

}  // namespace clock
}  // namespace marauder

#endif
