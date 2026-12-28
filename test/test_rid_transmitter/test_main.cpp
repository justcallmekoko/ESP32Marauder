#include <unity.h>

#include <cmath>
#include <cstring>

#include "RemoteIdDecoder.h"
#include "RemoteIdModel.h"
#include "RemoteIdTransmitter.h"

void setUp() {}
void tearDown() {}

// Deterministic LCG for reproducible identity generation.
static uint32_t g_lcg_state = 12345u;
static uint32_t lcg_rng(void) {
  g_lcg_state = g_lcg_state * 1664525u + 1013904223u;
  return g_lcg_state >> 4;
}

static const int32_t kOriginLatE7 = 351045600;   // ~35.10456
static const int32_t kOriginLonE7 = -808672300;  // ~-80.86723

static void test_identity_format_and_bounds() {
  g_lcg_state = 1u;
  ridtx::FakeDrone fleet[ridtx::kMaxDrones];
  size_t count = 0;
  size_t index = 99;
  TEST_ASSERT_TRUE(ridtx::add_drone(fleet, &count, ridtx::kMaxDrones,
                                    kOriginLatE7, kOriginLonE7, 1000u, lcg_rng,
                                    &index));
  TEST_ASSERT_EQUAL_UINT(0, index);
  TEST_ASSERT_EQUAL_UINT(1, count);
  const ridtx::FakeDrone& drone = fleet[index];
  TEST_ASSERT_TRUE(drone.in_use);
  TEST_ASSERT_EQUAL_STRING_LEN("RX-", drone.uas_id, 3);
  TEST_ASSERT_EQUAL_UINT(11, std::strlen(drone.uas_id));
  TEST_ASSERT_EQUAL_UINT8(0x02 | (drone.mac[0] & 0xFC), drone.mac[0]);
  TEST_ASSERT_TRUE(drone.orbit_radius_m >= 15.0f &&
                   drone.orbit_radius_m <= 60.0f);
  TEST_ASSERT_TRUE(drone.orbit_period_s >= 25.0f &&
                   drone.orbit_period_s <= 75.0f);
  TEST_ASSERT_TRUE(drone.altitude_geo_m >= 25.0f &&
                   drone.altitude_geo_m <= 120.0f);
}

static void test_fleet_capacity_and_removal() {
  g_lcg_state = 7u;
  ridtx::FakeDrone fleet[ridtx::kMaxDrones];
  size_t count = 0;
  for (size_t i = 0; i < ridtx::kMaxDrones; ++i) {
    TEST_ASSERT_TRUE(ridtx::add_drone(fleet, &count, ridtx::kMaxDrones,
                                      kOriginLatE7 + static_cast<int32_t>(i),
                                      kOriginLonE7, 0u, lcg_rng, nullptr));
    TEST_ASSERT_EQUAL_UINT(i + 1, count);
  }
  size_t index = 0;
  TEST_ASSERT_FALSE(ridtx::add_drone(fleet, &count, ridtx::kMaxDrones,
                                     kOriginLatE7, kOriginLonE7, 0u, lcg_rng,
                                     &index));
  TEST_ASSERT_EQUAL_UINT(ridtx::kMaxDrones, count);
  TEST_ASSERT_TRUE(ridtx::remove_drone_at(fleet, &count, ridtx::kMaxDrones, 3));
  TEST_ASSERT_FALSE(fleet[3].in_use);
  TEST_ASSERT_EQUAL_UINT(ridtx::kMaxDrones - 1, count);
  TEST_ASSERT_FALSE(ridtx::remove_drone_at(fleet, &count, ridtx::kMaxDrones, 3));
  // Freed slot is reused.
  TEST_ASSERT_TRUE(ridtx::add_drone(fleet, &count, ridtx::kMaxDrones,
                                    kOriginLatE7, kOriginLonE7, 0u, lcg_rng,
                                    &index));
  TEST_ASSERT_EQUAL_UINT(3, index);
  ridtx::clear_fleet(fleet, &count, ridtx::kMaxDrones);
  TEST_ASSERT_EQUAL_UINT(0, count);
}

static void test_orbit_geometry() {
  ridtx::FakeDrone drone;
  drone.in_use = true;
  drone.center_lat_e7 = kOriginLatE7;
  drone.center_lon_e7 = kOriginLonE7;
  drone.orbit_radius_m = 40.0f;
  drone.orbit_period_s = 50.0f;
  drone.phase_rad = 0.0f;
  drone.started_ms = 0;

  // Radius stays constant over the whole revolution.
  for (uint32_t t = 0; t <= 50000u; t += 2500u) {
    const ridtx::Telemetry telemetry = ridtx::compute_telemetry(drone, t);
    const float distance = remoteIdDistanceMeters(
        kOriginLatE7, kOriginLonE7, telemetry.latitude_e7,
        telemetry.longitude_e7);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 40.0f, distance);
    TEST_ASSERT_FLOAT_WITHIN(0.01f,
                             2.0f * 3.14159265f * 40.0f / 50.0f,
                             telemetry.speed_mps);
  }

  // At phase 0 the drone is due east and moving due north.
  const ridtx::Telemetry start = ridtx::compute_telemetry(drone, 0);
  TEST_ASSERT_TRUE(start.longitude_e7 > kOriginLonE7);
  TEST_ASSERT_INT_WITHIN(2, kOriginLatE7, start.latitude_e7);
  TEST_ASSERT_TRUE(start.direction_deg <= 2 || start.direction_deg >= 358);

  // Quarter revolution later it is due north moving due west.
  const ridtx::Telemetry quarter = ridtx::compute_telemetry(drone, 12500);
  TEST_ASSERT_TRUE(quarter.latitude_e7 > kOriginLatE7);
  TEST_ASSERT_INT_WITHIN(30, kOriginLonE7, quarter.longitude_e7);
  TEST_ASSERT_TRUE(quarter.direction_deg >= 268 &&
                   quarter.direction_deg <= 272);
}

static void test_frame_decodes_with_sniffer_decoder() {
  g_lcg_state = 99u;
  ridtx::FakeDrone fleet[ridtx::kMaxDrones];
  size_t count = 0;
  size_t index = 0;
  TEST_ASSERT_TRUE(ridtx::add_drone(fleet, &count, ridtx::kMaxDrones,
                                    kOriginLatE7, kOriginLonE7, 5000u, lcg_rng,
                                    &index));
  ridtx::FakeDrone& drone = fleet[index];

  const ridtx::Telemetry telemetry = ridtx::compute_telemetry(drone, 12000u);
  uint8_t frame[ridtx::kMaxFrameLength];
  const size_t length = ridtx::build_beacon(drone, telemetry, ridtx::kRidChannel,
                                            12000000ULL, frame, sizeof(frame));
  TEST_ASSERT_TRUE(length > 36);
  TEST_ASSERT_TRUE(length <= ridtx::kMaxFrameLength);
  TEST_ASSERT_EQUAL_UINT8(0x80, frame[0]);

  RemoteIdDecoder decoder;
  RemoteIdRecord record;
  TEST_ASSERT_EQUAL_UINT((int)RemoteIdDecodeResult::Decoded,
                         (int)decoder.decodeWifiBeacon(frame, length, record));
  TEST_ASSERT_EQUAL_STRING(drone.uas_id, record.uasId);
  TEST_ASSERT_TRUE(record.hasUasId);
  TEST_ASSERT_EQUAL_UINT8(2, record.uaType);
  TEST_ASSERT_TRUE(record.hasLocation);
  TEST_ASSERT_EQUAL_INT(telemetry.latitude_e7, record.latitudeE7);
  TEST_ASSERT_EQUAL_INT(telemetry.longitude_e7, record.longitudeE7);
  TEST_ASSERT_FLOAT_WITHIN(0.3f, drone.altitude_geo_m, record.altitudeGeoM);
  TEST_ASSERT_TRUE(record.heightIsAboveGround);
  TEST_ASSERT_EQUAL_UINT8(2, record.operationalStatus);
  TEST_ASSERT_FLOAT_WITHIN(0.3f, telemetry.speed_mps,
                           record.horizontalSpeedMps);
  const uint16_t expected_dir = telemetry.direction_deg % 360U;
  const int delta_dir = static_cast<int>(record.directionDeg) -
                        static_cast<int>(expected_dir);
  TEST_ASSERT_TRUE(delta_dir == 0 || delta_dir == 359 || delta_dir == -359 ||
                   std::abs(delta_dir) <= 1);
  // System message carries the operator (placed) point.
  TEST_ASSERT_TRUE(record.hasOperatorLocation);
  TEST_ASSERT_EQUAL_INT(kOriginLatE7, record.operatorLatitudeE7);
  TEST_ASSERT_EQUAL_INT(kOriginLonE7, record.operatorLongitudeE7);
  TEST_ASSERT_EQUAL_UINT8(2, record.operatorLocationType);
}

static void test_direction_west_flag_round_trip() {
  // Headings below and above 180 both survive the west-flag encoding.
  ridtx::FakeDrone drone;
  drone.in_use = true;
  std::strcpy(drone.uas_id, "RX-TESTDIR0");
  drone.mac[0] = 0x02;
  drone.center_lat_e7 = kOriginLatE7;
  drone.center_lon_e7 = kOriginLonE7;
  drone.altitude_geo_m = 50.0f;

  const uint16_t headings[] = {10, 179, 180, 270, 359};
  RemoteIdDecoder decoder;
  for (size_t i = 0; i < sizeof(headings) / sizeof(headings[0]); ++i) {
    ridtx::Telemetry telemetry;
    telemetry.latitude_e7 = kOriginLatE7 + 100;
    telemetry.longitude_e7 = kOriginLonE7 + 100;
    telemetry.direction_deg = headings[i];
    telemetry.speed_mps = 5.0f;
    uint8_t frame[ridtx::kMaxFrameLength];
    const size_t length = ridtx::build_beacon(drone, telemetry, 6, 1000000ULL,
                                              frame, sizeof(frame));
    TEST_ASSERT_TRUE(length > 36);
    RemoteIdRecord record;
    TEST_ASSERT_EQUAL_UINT((int)RemoteIdDecodeResult::Decoded,
                           (int)decoder.decodeWifiBeacon(frame, length, record));
    TEST_ASSERT_EQUAL_UINT(headings[i], record.directionDeg);
  }
}

static void test_grid_unprojection_round_trip() {
  const int16_t width = 280;
  const int16_t height = 160;
  const float radius_m = 200.0f;
  for (int16_t x = 10; x < width - 10; x += 17) {
    for (int16_t y = 10; y < height - 10; y += 13) {
      const RemoteIdLatLng latlng = remoteIdUnprojectGridToLatLon(
          x, y, kOriginLatE7, kOriginLonE7, width, height, radius_m);
      TEST_ASSERT_TRUE(latlng.valid);
      const RemoteIdGridPoint back = remoteIdProjectToGrid(
          latlng.latitudeE7, latlng.longitudeE7, kOriginLatE7, kOriginLonE7,
          width, height, radius_m);
      TEST_ASSERT_TRUE(back.visible);
      TEST_ASSERT_TRUE(std::abs(static_cast<int>(back.x) - x) <= 1);
      TEST_ASSERT_TRUE(std::abs(static_cast<int>(back.y) - y) <= 1);
    }
  }

  // Center pixel maps back to the origin coordinate.
  const RemoteIdLatLng center = remoteIdUnprojectGridToLatLon(
      width / 2, height / 2, kOriginLatE7, kOriginLonE7, width, height,
      radius_m);
  TEST_ASSERT_TRUE(center.valid);
  TEST_ASSERT_INT_WITHIN(1, kOriginLatE7, center.latitudeE7);
  TEST_ASSERT_INT_WITHIN(1, kOriginLonE7, center.longitudeE7);

  // A pixel above center is north of the origin.
  const RemoteIdLatLng north = remoteIdUnprojectGridToLatLon(
      width / 2, 20, kOriginLatE7, kOriginLonE7, width, height, radius_m);
  TEST_ASSERT_TRUE(north.latitudeE7 > kOriginLatE7);
  TEST_ASSERT_INT_WITHIN(1, kOriginLonE7, north.longitudeE7);

  // Degenerate geometry is rejected.
  TEST_ASSERT_FALSE(remoteIdUnprojectGridToLatLon(5, 5, kOriginLatE7,
                                                  kOriginLonE7, 10, 10, 100.0f)
                        .valid);
  TEST_ASSERT_FALSE(remoteIdUnprojectGridToLatLon(5, 5, kOriginLatE7,
                                                  kOriginLonE7, 300, 200, 0.0f)
                        .valid);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_identity_format_and_bounds);
  RUN_TEST(test_fleet_capacity_and_removal);
  RUN_TEST(test_orbit_geometry);
  RUN_TEST(test_frame_decodes_with_sniffer_decoder);
  RUN_TEST(test_direction_west_flag_round_trip);
  RUN_TEST(test_grid_unprojection_round_trip);
  return UNITY_END();
}
