#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

static const char WIGLE_CSV_COLUMNS[] =
  "MAC,SSID,AuthMode,FirstSeen,Channel,Frequency,RSSI,"
  "CurrentLatitude,CurrentLongitude,AltitudeMeters,AccuracyMeters,"
  "RCOIs,MfgrId,Type";

constexpr uint16_t wigleFrequencyMHz(uint16_t channel) {
  return (channel >= 1 && channel <= 13)
    ? 2407 + (channel * 5)
    : (channel == 14)
      ? 2484
      : (channel >= 32 && channel <= 177)
        ? 5000 + (channel * 5)
        : 0;
}

static const size_t WIGLE_ROW_SIZE = 256;

// snprintf returns the length it needed, so anything >= capacity was cut short.
constexpr bool formatFits(int written, size_t capacity) {
  return written >= 0 && static_cast<size_t>(written) < capacity;
}

// Returns false when the row did not fit; a partial row must not be saved.
inline bool formatWigleWifiRow(char* out, size_t capacity,
                               const char* mac, const char* ssid,
                               const char* auth, const char* datetime,
                               uint16_t channel, int rssi,
                               const char* lat, const char* lon,
                               float altitude, float accuracy) {
  const int written = snprintf(
    out, capacity, "%s,%s,%s,%s,%u,%u,%d,%s,%s,%.2f,%.2f,,0,WIFI\n",
    mac, ssid, auth, datetime,
    static_cast<unsigned>(channel),
    static_cast<unsigned>(wigleFrequencyMHz(channel)),
    rssi, lat, lon,
    static_cast<double>(altitude), static_cast<double>(accuracy));
  return formatFits(written, capacity);
}

inline bool formatWigleBleRow(char* out, size_t capacity,
                              const char* mac, const char* datetime, int rssi,
                              const char* lat, const char* lon,
                              float altitude, float accuracy) {
  const int written = snprintf(
    out, capacity, "%s,,[BLE],%s,0,0,%d,%s,%s,%.2f,%.2f,,0,BLE\n",
    mac, datetime, rssi, lat, lon,
    static_cast<double>(altitude), static_cast<double>(accuracy));
  return formatFits(written, capacity);
}
