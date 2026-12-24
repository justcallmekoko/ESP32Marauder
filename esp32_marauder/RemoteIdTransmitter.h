#pragma once

#include <stddef.h>
#include <stdint.h>

// Fake Remote ID fleet transmitter model. Pure C++ (no Arduino): owns the
// random device identities, the orbit flight model, and the ASTM Wi-Fi RID
// beacon frame builder. UI/TX glue lives in WiFiScanRemoteId.h.

namespace ridtx {

constexpr uint8_t kMaxDrones = 8;
constexpr uint8_t kRidChannel = 6;
constexpr size_t kMaxFrameLength = 200;

typedef uint32_t (*RngFn)(void);

struct FakeDrone {
  bool in_use = false;
  char uas_id[21] = {0};
  uint8_t mac[6] = {0};
  int32_t center_lat_e7 = 0;  // User-placed point: orbit center + operator pos
  int32_t center_lon_e7 = 0;
  float orbit_radius_m = 0.0f;  // Random horizontal orbit radius
  float orbit_period_s = 0.0f;  // Random revolution period
  float phase_rad = 0.0f;       // Random start angle
  float altitude_geo_m = 0.0f;  // Random geometric altitude (AGL assumed)
  uint32_t started_ms = 0;
  uint16_t sequence = 0;
  uint8_t message_counter = 0;
};

struct Telemetry {
  int32_t latitude_e7 = 0;
  int32_t longitude_e7 = 0;
  uint16_t direction_deg = 0;
  float speed_mps = 0.0f;
};

// Random identity: "RX-" + 8 uppercase alphanumerics; locally administered
// random MAC.
void random_identity(FakeDrone& drone, RngFn rng);

// Fleet management. add_drone places a new drone at the given coordinate
// with random identity and random flight parameters. Returns false when the
// fleet is full; index receives the new slot.
bool add_drone(FakeDrone* fleet, size_t* count, size_t capacity,
               int32_t center_lat_e7, int32_t center_lon_e7,
               uint32_t now_ms, RngFn rng, size_t* index);
bool remove_drone_at(FakeDrone* fleet, size_t* count, size_t capacity,
                     size_t index);
void clear_fleet(FakeDrone* fleet, size_t* count, size_t capacity);

// Deterministic circular-orbit position at now_ms. Also fills tangential
// course and constant orbital speed.
Telemetry compute_telemetry(const FakeDrone& drone, uint32_t now_ms);

// Build an 802.11 management beacon carrying ASTM Wi-Fi RID (VSE OUI
// FA:0B:BC, message pack with Basic ID, Location, and System). Returns the
// frame length or 0 on error. frame must hold kMaxFrameLength bytes.
size_t build_beacon(const FakeDrone& drone, const Telemetry& telemetry,
                    uint8_t channel, uint64_t timestamp_us, uint8_t* frame,
                    size_t capacity);

}  // namespace ridtx
