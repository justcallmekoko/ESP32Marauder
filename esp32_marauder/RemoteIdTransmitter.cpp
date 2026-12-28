#include "RemoteIdTransmitter.h"

#include <cmath>
#include <cstring>

#include "RemoteIdModel.h"

namespace ridtx {
namespace {

constexpr float kPi = 3.14159265358979f;
constexpr double kAltitudeScale = 0.5;
constexpr double kAltitudeOffset = 1000.0;

// ASTM Wi-Fi RID: VSE OUI FA:0B:BC, vendor type 0x0D, packed messages.
constexpr uint8_t kAsdStanOui[3] = {0xFA, 0x0B, 0xBC};
constexpr uint8_t kOpenDroneIdVendorType = 0x0D;
constexpr uint8_t kMessageSize = 25;
constexpr uint8_t kMessageBasicId = 0;
constexpr uint8_t kMessageLocation = 1;
constexpr uint8_t kMessageSystem = 4;
constexpr uint8_t kMessagePack = 0xF;

float rng_float(RngFn rng, float low, float high) {
  const uint32_t raw = rng();
  const float unit = static_cast<float>(raw >> 8) / 16777216.0f;  // [0, 1)
  return low + unit * (high - low);
}

uint32_t rng_bounded(RngFn rng, uint32_t bound) {
  return bound == 0 ? 0 : rng() % bound;
}

void write_u16_le(uint8_t* out, uint16_t value) {
  out[0] = static_cast<uint8_t>(value & 0xFF);
  out[1] = static_cast<uint8_t>((value >> 8) & 0xFF);
}

void write_u32_le(uint8_t* out, uint32_t value) {
  out[0] = static_cast<uint8_t>(value & 0xFF);
  out[1] = static_cast<uint8_t>((value >> 8) & 0xFF);
  out[2] = static_cast<uint8_t>((value >> 16) & 0xFF);
  out[3] = static_cast<uint8_t>((value >> 24) & 0xFF);
}

void write_i32_le(uint8_t* out, int32_t value) {
  write_u32_le(out, static_cast<uint32_t>(value));
}

uint16_t encode_altitude(double meters) {
  double code = (meters + kAltitudeOffset) / kAltitudeScale;
  if (code < 0.0) code = 0.0;
  if (code > 65534.0) code = 65534.0;
  return static_cast<uint16_t>(std::lround(code));
}

void put_basic_id(uint8_t* msg, const FakeDrone& drone) {
  std::memset(msg, 0, kMessageSize);
  msg[0] = static_cast<uint8_t>(kMessageBasicId << 4);
  // ID type 0 (ANSI unregistered), UA type 2 (rotorcraft).
  msg[1] = static_cast<uint8_t>((0 << 4) | 2);
  size_t i = 0;
  for (; i < 20 && drone.uas_id[i] != '\0'; ++i) msg[2 + i] = drone.uas_id[i];
}

void put_location(uint8_t* msg, const FakeDrone& drone,
                  const Telemetry& telemetry, uint32_t now_ms) {
  std::memset(msg, 0, kMessageSize);
  msg[0] = static_cast<uint8_t>(kMessageLocation << 4);
  // Operational status 2 (airborne); height is above ground.
  uint8_t flags = static_cast<uint8_t>(2 << 4) | 0x04;
  uint16_t direction = telemetry.direction_deg % 360U;
  uint16_t encoded_direction = direction;
  if (direction >= 180U) {
    encoded_direction = direction - 180U;
    flags |= 0x02;  // west flag: decoder adds 180 back
  }
  msg[1] = flags;
  msg[2] = static_cast<uint8_t>(encoded_direction & 0xFF);
  float speed = telemetry.speed_mps;
  if (speed < 0.0f) speed = 0.0f;
  if (speed <= 63.5f) {
    msg[3] = static_cast<uint8_t>(std::lround(speed / 0.25f));
  } else {
    flags |= 0x01;  // high speed flag
    msg[1] = flags;
    float high = (speed - 63.75f) / 0.75f;
    if (high > 254.0f) high = 254.0f;
    msg[3] = static_cast<uint8_t>(std::lround(high));
  }
  msg[4] = 0;  // Level orbit: vertical speed 0.
  write_i32_le(msg + 5, telemetry.latitude_e7);
  write_i32_le(msg + 9, telemetry.longitude_e7);
  write_u16_le(msg + 13, encode_altitude(drone.altitude_geo_m));  // pressure
  write_u16_le(msg + 15, encode_altitude(drone.altitude_geo_m));  // geo
  write_u16_le(msg + 17, encode_altitude(drone.altitude_geo_m));  // height AGL
  msg[19] = 0x33;  // Vertical/horizontal accuracy codes (plausible band).
  msg[20] = 0x03;  // Speed accuracy code.
  write_u16_le(msg + 21, static_cast<uint16_t>((now_ms / 100U) & 0xFFFF));
}

void put_system(uint8_t* msg, const FakeDrone& drone, uint32_t now_ms) {
  std::memset(msg, 0, kMessageSize);
  msg[0] = static_cast<uint8_t>(kMessageSystem << 4);
  // Operator location type 2 (live GNSS), classification type 1.
  msg[1] = static_cast<uint8_t>(2 | (1 << 2));
  write_i32_le(msg + 2, drone.center_lat_e7);
  write_i32_le(msg + 6, drone.center_lon_e7);
  write_u16_le(msg + 10, 0);  // area count
  msg[12] = 0;                // area radius
  write_u16_le(msg + 13, encode_altitude(0.0));   // ceiling  (unset)
  write_u16_le(msg + 15, encode_altitude(0.0));   // floor    (unset)
  msg[17] = static_cast<uint8_t>((1 << 4) | 3);   // EU class/category
  write_u16_le(msg + 18, encode_altitude(drone.altitude_geo_m));
  write_u32_le(msg + 20, now_ms);
}

}  // namespace

void random_identity(FakeDrone& drone, RngFn rng) {
  static const char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  drone.uas_id[0] = 'R';
  drone.uas_id[1] = 'X';
  drone.uas_id[2] = '-';
  for (int i = 0; i < 8; ++i)
    drone.uas_id[3 + i] = kAlphabet[rng_bounded(rng, 36)];
  drone.uas_id[11] = '\0';
  // Locally administered, randomly assigned MAC.
  drone.mac[0] = static_cast<uint8_t>((rng() & 0xFCu) | 0x02u);
  for (int i = 1; i < 6; ++i) drone.mac[i] = static_cast<uint8_t>(rng() & 0xFFu);
}

bool add_drone(FakeDrone* fleet, size_t* count, size_t capacity,
               int32_t center_lat_e7, int32_t center_lon_e7,
               uint32_t now_ms, RngFn rng, size_t* index) {
  if (fleet == nullptr || count == nullptr || capacity == 0) return false;
  size_t slot = capacity;
  for (size_t i = 0; i < capacity; ++i) {
    if (!fleet[i].in_use) {
      slot = i;
      break;
    }
  }
  if (slot == capacity) return false;  // Fleet full.
  FakeDrone& drone = fleet[slot];
  drone = FakeDrone{};
  drone.in_use = true;
  random_identity(drone, rng);
  drone.center_lat_e7 = center_lat_e7;
  drone.center_lon_e7 = center_lon_e7;
  drone.orbit_radius_m = rng_float(rng, 15.0f, 60.0f);
  drone.orbit_period_s = rng_float(rng, 25.0f, 75.0f);
  drone.phase_rad = rng_float(rng, 0.0f, 2.0f * kPi);
  drone.altitude_geo_m = rng_float(rng, 25.0f, 120.0f);
  drone.started_ms = now_ms;
  drone.sequence = static_cast<uint16_t>(rng_bounded(rng, 4096));
  drone.message_counter = static_cast<uint8_t>(rng_bounded(rng, 16));
  *count += 1;
  if (index != nullptr) *index = slot;
  return true;
}

bool remove_drone_at(FakeDrone* fleet, size_t* count, size_t capacity,
                     size_t index) {
  if (fleet == nullptr || count == nullptr || index >= capacity) return false;
  if (!fleet[index].in_use) return false;
  fleet[index] = FakeDrone{};
  if (*count > 0) *count -= 1;
  return true;
}

void clear_fleet(FakeDrone* fleet, size_t* count, size_t capacity) {
  if (fleet == nullptr || count == nullptr) return;
  for (size_t i = 0; i < capacity; ++i) fleet[i] = FakeDrone{};
  *count = 0;
}

Telemetry compute_telemetry(const FakeDrone& drone, uint32_t now_ms) {
  Telemetry telemetry;
  const float elapsed_s =
      static_cast<float>(now_ms - drone.started_ms) / 1000.0f;
  float period = drone.orbit_period_s;
  if (period < 1.0f) period = 1.0f;
  const float angular = 2.0f * kPi * elapsed_s / period;
  const float angle = drone.phase_rad + angular;
  const double east =
      static_cast<double>(drone.orbit_radius_m) * static_cast<double>(cosf(angle));
  const double north =
      static_cast<double>(drone.orbit_radius_m) * static_cast<double>(sinf(angle));
  const RemoteIdLatLng position = remoteIdOffsetMetersToLatLon(
      drone.center_lat_e7, drone.center_lon_e7, east, north);
  telemetry.latitude_e7 = position.latitudeE7;
  telemetry.longitude_e7 = position.longitudeE7;
  telemetry.speed_mps = 2.0f * kPi * drone.orbit_radius_m / period;
  // Tangential heading of a counter-clockwise orbit, degrees from north.
  float heading = atan2f(-sinf(angle), cosf(angle)) * 180.0f / kPi;
  if (heading < 0.0f) heading += 360.0f;
  telemetry.direction_deg = static_cast<uint16_t>(heading) % 360U;
  return telemetry;
}

size_t build_beacon(const FakeDrone& drone, const Telemetry& telemetry,
                    uint8_t channel, uint64_t timestamp_us, uint8_t* frame,
                    size_t capacity) {
  if (frame == nullptr || capacity < kMaxFrameLength) return 0;

  size_t n = 0;
  // Management header (matches wifi_frame_beacon_t, 36 bytes).
  frame[n++] = 0x80;  // Frame control: beacon
  frame[n++] = 0x00;
  frame[n++] = 0x00;  // Duration
  frame[n++] = 0x00;
  for (int i = 0; i < 6; ++i) frame[n++] = 0xFF;  // addr1 broadcast
  for (int i = 0; i < 6; ++i) frame[n++] = drone.mac[i];  // addr2
  for (int i = 0; i < 6; ++i) frame[n++] = drone.mac[i];  // addr3
  const uint16_t seq_ctrl = static_cast<uint16_t>((drone.sequence & 0x0FFF) << 4);
  write_u16_le(frame + n, seq_ctrl);
  n += 2;
  for (int i = 7; i >= 0; --i) frame[n++] = static_cast<uint8_t>((timestamp_us >> (8 * i)) & 0xFF);
  write_u16_le(frame + n, 100);  // Beacon interval (TU)
  n += 2;
  write_u16_le(frame + n, 0x0001);  // Capability: ESS
  n += 2;

  // SSID element: "rid:" + UAS ID (Wi-Fi RID convention).
  char ssid[32];
  ssid[0] = 'r';
  ssid[1] = 'i';
  ssid[2] = 'd';
  ssid[3] = ':';
  size_t id_len = 0;
  while (id_len < sizeof(drone.uas_id) - 1 && drone.uas_id[id_len] != '\0') {
    ++id_len;
  }
  if (id_len > 28) id_len = 28;
  std::memcpy(ssid + 4, drone.uas_id, id_len);
  frame[n++] = 0x00;
  frame[n++] = static_cast<uint8_t>(4 + id_len);
  for (size_t i = 0; i < 4 + id_len; ++i) frame[n++] = static_cast<uint8_t>(ssid[i]);

  // Supported rates.
  frame[n++] = 0x01;
  frame[n++] = 4;
  frame[n++] = 0x8C;
  frame[n++] = 0x12;
  frame[n++] = 0x98;
  frame[n++] = 0x24;

  // DS parameter set: current channel.
  frame[n++] = 0x03;
  frame[n++] = 1;
  frame[n++] = channel;

  // Vendor specific element with a 3-message pack: Basic ID, Location, System.
  constexpr size_t kMessageCount = 3;
  const size_t payload_len = 3 + kMessageCount * kMessageSize;
  frame[n++] = 0xDD;
  frame[n++] = static_cast<uint8_t>(5 + payload_len);
  frame[n++] = kAsdStanOui[0];
  frame[n++] = kAsdStanOui[1];
  frame[n++] = kAsdStanOui[2];
  frame[n++] = kOpenDroneIdVendorType;
  frame[n++] = drone.message_counter;
  frame[n++] = static_cast<uint8_t>(kMessagePack << 4);
  frame[n++] = kMessageSize;
  frame[n++] = static_cast<uint8_t>(kMessageCount);
  const uint32_t now_ms = static_cast<uint32_t>(timestamp_us / 1000ULL);
  put_basic_id(frame + n, drone);
  n += kMessageSize;
  put_location(frame + n, drone, telemetry, now_ms);
  n += kMessageSize;
  put_system(frame + n, drone, now_ms);
  n += kMessageSize;

  return n;
}

}  // namespace ridtx
