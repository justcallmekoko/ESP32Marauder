#include <unity.h>

#include <cmath>
#include <cstring>

#include "RemoteIdModel.h"

void setUp() {}
void tearDown() {}

void test_layout_profiles() {
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(RemoteIdLayout::SplitListGrid),
                          static_cast<uint8_t>(remoteIdLayoutForDisplay(320, 240)));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(RemoteIdLayout::SplitListGrid),
                          static_cast<uint8_t>(remoteIdLayoutForDisplay(240, 320)));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(RemoteIdLayout::Compact),
                          static_cast<uint8_t>(remoteIdLayoutForDisplay(240, 135)));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(RemoteIdLayout::ListOnly),
                          static_cast<uint8_t>(remoteIdLayoutForDisplay(240, 240)));
}

void test_store_deduplicates_and_merges_transports() {
  RemoteIdRecord records[2];
  RemoteIdStore store(records, 2);
  const uint8_t mac[6] = {1, 2, 3, 4, 5, 6};
  RemoteIdRecord& first = store.observe(mac, RemoteIdTransport::WifiBeacon, -70, 100);
  std::strncpy(first.uasId, "TEST-123", sizeof(first.uasId) - 1);
  first.hasUasId = true;
  RemoteIdRecord& second = store.observe(mac, RemoteIdTransport::BleLegacy, -55, 200);

  TEST_ASSERT_EQUAL_UINT32(1, store.size());
  TEST_ASSERT_EQUAL_UINT32(2, second.packetCount);
  TEST_ASSERT_EQUAL_INT8(-55, second.rssi);
  TEST_ASSERT_EQUAL_UINT8(5, second.transportMask);
  TEST_ASSERT_EQUAL_PTR(&second, store.findByUasId("TEST-123"));
  TEST_ASSERT_EQUAL_PTR(&second, store.findByMac(mac));
}

void test_store_evicts_oldest_record() {
  RemoteIdRecord records[2];
  RemoteIdStore store(records, 2);
  const uint8_t one[6] = {1, 0, 0, 0, 0, 0};
  const uint8_t two[6] = {2, 0, 0, 0, 0, 0};
  const uint8_t three[6] = {3, 0, 0, 0, 0, 0};
  store.observe(one, RemoteIdTransport::WifiBeacon, -60, 100);
  store.observe(two, RemoteIdTransport::WifiBeacon, -60, 200);
  store.observe(three, RemoteIdTransport::WifiBeacon, -60, 300);

  TEST_ASSERT_EQUAL_UINT32(2, store.size());
  TEST_ASSERT_EQUAL_UINT8(3, store.at(0)->mac[0]);
  TEST_ASSERT_EQUAL_UINT8(2, store.at(1)->mac[0]);
}

void test_projection_is_true_north_and_east_right() {
  const int32_t originLat = 400000000;
  const int32_t originLon = -740000000;
  RemoteIdGridPoint north = remoteIdProjectToGrid(
      originLat + 10000, originLon, originLat, originLon, 200, 100, 200.0f);
  RemoteIdGridPoint east = remoteIdProjectToGrid(
      originLat, originLon + 10000, originLat, originLon, 200, 100, 200.0f);

  TEST_ASSERT_TRUE(north.y < 50);
  TEST_ASSERT_INT_WITHIN(1, 100, north.x);
  TEST_ASSERT_TRUE(east.x > 100);
  TEST_ASSERT_INT_WITHIN(1, 50, east.y);
}

void test_projection_clamps_off_grid_points_to_edge() {
  RemoteIdGridPoint point = remoteIdProjectToGrid(
      410000000, -740000000, 400000000, -740000000, 200, 100, 50.0f, 8);
  TEST_ASSERT_FALSE(point.visible);
  TEST_ASSERT_TRUE(point.offGrid);
  TEST_ASSERT_EQUAL_INT16(8, point.y);
  TEST_ASSERT_TRUE(point.x >= 8 && point.x < 192);
}

void test_scale_includes_aircraft_and_operator() {
  RemoteIdRecord records[1];
  records[0].hasLocation = true;
  records[0].latitudeE7 = 400010000;
  records[0].longitudeE7 = -740000000;
  records[0].hasOperatorLocation = true;
  records[0].operatorLatitudeE7 = 400000000;
  records[0].operatorLongitudeE7 = -739980000;
  const float radius = remoteIdGridScaleMeters(records, 1, 400000000, -740000000);
  TEST_ASSERT_TRUE(radius > 180.0f);
}

void test_distance_and_bearing() {
  const int32_t lat = 400000000;
  const int32_t lon = -740000000;
  const float distance = remoteIdDistanceMeters(lat, lon, lat + 10000, lon);
  const float bearing = remoteIdBearingDegrees(lat, lon, lat + 10000, lon);
  TEST_ASSERT_FLOAT_WITHIN(2.0f, 111.2f, distance);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 0.0f, bearing);
}

void test_distance_and_bearing_cross_antimeridian() {
  const int32_t lat = 100000000;
  const float distance = remoteIdDistanceMeters(
      lat, 1799000000, lat, -1799000000);
  const float bearing = remoteIdBearingDegrees(
      lat, 1799000000, lat, -1799000000);
  TEST_ASSERT_FLOAT_WITHIN(100.0f, 21901.0f, distance);
  TEST_ASSERT_FLOAT_WITHIN(1.0f, 90.0f, bearing);
}

void test_live_list_hit_test_tracks_latest_visible_records() {
  const RemoteIdListWindow portrait =
      remoteIdListWindowForDisplay(240, 320, 10);
  TEST_ASSERT_EQUAL_UINT32(6, portrait.count);
  TEST_ASSERT_EQUAL_UINT32(4, portrait.first);
  TEST_ASSERT_EQUAL_INT32(4, remoteIdListHitTest(
      240, 320, 10, 10, portrait.top + 2));
  TEST_ASSERT_EQUAL_INT32(9, remoteIdListHitTest(
      240, 320, 10, 10, portrait.top + 5 * portrait.rowHeight + 2));
  TEST_ASSERT_EQUAL_INT32(-1, remoteIdListHitTest(
      240, 320, 10, 10, portrait.top - 1));
  TEST_ASSERT_EQUAL_INT32(-1, remoteIdListHitTest(
      240, 320, 10, 0, portrait.top + 2));
  TEST_ASSERT_EQUAL_INT32(-1, remoteIdListHitTest(
      240, 320, 10, 10, portrait.top + portrait.rowHeight - 1));

  const RemoteIdListWindow landscape =
      remoteIdListWindowForDisplay(320, 240, 10);
  TEST_ASSERT_EQUAL_UINT32(4, landscape.count);
  TEST_ASSERT_EQUAL_UINT32(6, landscape.first);
  TEST_ASSERT_EQUAL_INT32(6, remoteIdListHitTest(
      320, 240, 10, 10, landscape.top + 2));
  TEST_ASSERT_EQUAL_INT32(9, remoteIdListHitTest(
      320, 240, 10, 10, landscape.top + 3 * landscape.rowHeight + 2));
}

void test_live_list_windows_cover_small_official_displays() {
  const RemoteIdListWindow miniV3 =
      remoteIdListWindowForDisplay(128, 128, 10);
  TEST_ASSERT_EQUAL_UINT32(5, miniV3.count);
  TEST_ASSERT_EQUAL_UINT32(5, miniV3.first);
  const RemoteIdListWindow poom =
      remoteIdListWindowForDisplay(128, 64, 10);
  TEST_ASSERT_EQUAL_UINT32(1, poom.count);
  TEST_ASSERT_EQUAL_UINT32(9, poom.first);
}

void test_list_selection_clamps_and_wraps_visible_rows() {
  TEST_ASSERT_EQUAL_UINT32(5, remoteIdListSelectionForDisplay(
      128, 128, 10, 0));
  TEST_ASSERT_EQUAL_UINT32(9, remoteIdListSelectionForDisplay(
      128, 128, 10, 99));
  TEST_ASSERT_EQUAL_UINT32(9, remoteIdMoveListSelection(
      128, 128, 10, 5, -1));
  TEST_ASSERT_EQUAL_UINT32(5, remoteIdMoveListSelection(
      128, 128, 10, 9, 1));
  TEST_ASSERT_EQUAL_UINT32(9, remoteIdMoveListSelection(
      128, 64, 10, 9, 1));
}

void test_button_selection_includes_exit_action() {
  RemoteIdControlSelection selection = remoteIdMoveControlSelection(
      128, 128, 10, 9, false, 1);
  TEST_ASSERT_TRUE(selection.exitSelected);
  selection = remoteIdMoveControlSelection(
      128, 128, 10, selection.row, selection.exitSelected, 1);
  TEST_ASSERT_FALSE(selection.exitSelected);
  TEST_ASSERT_EQUAL_UINT32(5, selection.row);
  selection = remoteIdMoveControlSelection(
      128, 128, 10, selection.row, selection.exitSelected, -1);
  TEST_ASSERT_TRUE(selection.exitSelected);

  selection = remoteIdMoveControlSelection(128, 64, 0, 0, false, 1);
  TEST_ASSERT_TRUE(selection.exitSelected);
}

void test_distance_formatter_uses_kilometers() {
  char text[16] = {};
  remoteIdFormatDistanceKm(1234.0f, text, sizeof(text));
  TEST_ASSERT_EQUAL_STRING("1.23km", text);
  remoteIdFormatDistanceKm(42.0f, text, sizeof(text));
  TEST_ASSERT_EQUAL_STRING("0.04km", text);
}

void test_navigation_distance_formatter_uses_readable_units() {
  char text[16] = {};
  remoteIdFormatDistance(42.0f, text, sizeof(text));
  TEST_ASSERT_EQUAL_STRING("42m", text);
  remoteIdFormatDistance(1234.0f, text, sizeof(text));
  TEST_ASSERT_EQUAL_STRING("1.23km", text);
  remoteIdFormatDistance(12345.0f, text, sizeof(text));
  TEST_ASSERT_EQUAL_STRING("12.3km", text);
}

void test_grid_radius_formatter_switches_to_kilometers() {
  char text[16] = {};
  remoteIdFormatGridRadius(999.4f, text, sizeof(text));
  TEST_ASSERT_EQUAL_STRING("999m", text);
  remoteIdFormatGridRadius(1000.0f, text, sizeof(text));
  TEST_ASSERT_EQUAL_STRING("1.0km", text);
  remoteIdFormatGridRadius(2450.0f, text, sizeof(text));
  TEST_ASSERT_EQUAL_STRING("2.5km", text);
}

void test_stale_detection_handles_millis_wrap() {
  TEST_ASSERT_FALSE(remoteIdIsStale(500, 0xFFFFFF00U, 1000));
  TEST_ASSERT_TRUE(remoteIdIsStale(1000, 0xFFFFFF00U, 1000));
}

void test_callback_after_clock_sample_keeps_record() {
  const uint32_t sampledTimes[] = {1000, 0xFFFFFFFEU};
  for (uint32_t sampled : sampledTimes) {
    RemoteIdRecord records[1];
    RemoteIdStore store(records, 1);
    const uint8_t mac[6] = {1, 2, 3, 4, 5, 6};
    store.observe(mac, RemoteIdTransport::WifiBeacon, -35, sampled + 3);
    TEST_ASSERT_FALSE(remoteIdIsStale(sampled, sampled + 3, 1000));
    TEST_ASSERT_EQUAL_UINT32(0, store.updateLifecycle(sampled, 1000));
    TEST_ASSERT_EQUAL_UINT32(0, store.pruneStale(sampled, 30000));
    TEST_ASSERT_EQUAL_UINT32(1, store.size());
    TEST_ASSERT_FALSE(store.at(0)->isLost);
    TEST_ASSERT_EQUAL_UINT32(1, store.updateLifecycle(sampled + 1003, 1000));
    TEST_ASSERT_EQUAL_UINT32(1, store.pruneStale(sampled + 30003, 30000));
  }
}

void test_store_prunes_expired_records_and_preserves_target() {
  RemoteIdRecord records[3];
  RemoteIdStore store(records, 3);
  const uint8_t expired[6] = {1, 0, 0, 0, 0, 0};
  const uint8_t target[6] = {2, 0, 0, 0, 0, 0};
  const uint8_t active[6] = {3, 0, 0, 0, 0, 0};
  store.observe(expired, RemoteIdTransport::WifiBeacon, -80, 100);
  RemoteIdRecord& selected =
      store.observe(target, RemoteIdTransport::WifiBeacon, -70, 100);
  std::strncpy(selected.uasId, "TARGET", sizeof(selected.uasId) - 1);
  selected.hasUasId = true;
  store.observe(active, RemoteIdTransport::BleLegacy, -60, 950);

  TEST_ASSERT_EQUAL_UINT32(1, store.pruneStale(1100, 500, "TARGET"));
  TEST_ASSERT_EQUAL_UINT32(2, store.size());
  TEST_ASSERT_NOT_NULL(store.findByUasId("TARGET"));
  TEST_ASSERT_NOT_NULL(store.findByMac(active));
  TEST_ASSERT_NULL(store.findByMac(expired));
}

void test_lifecycle_marks_lost_and_reacquired() {
  RemoteIdRecord records[1];
  RemoteIdStore store(records, 1);
  const uint8_t mac[6] = {1, 2, 3, 4, 5, 6};
  store.observe(mac, RemoteIdTransport::WifiBeacon, -70, 100);
  TEST_ASSERT_EQUAL_UINT32(1, store.updateLifecycle(1100, 1000));
  TEST_ASSERT_TRUE(store.at(0)->isLost);
  TEST_ASSERT_EQUAL_UINT16(1, store.at(0)->lostCount);
  TEST_ASSERT_EQUAL_UINT32(1100, store.at(0)->lastLostMs);
  store.observe(mac, RemoteIdTransport::BleLegacy, -60, 1200);
  TEST_ASSERT_FALSE(store.at(0)->isLost);
  TEST_ASSERT_EQUAL_UINT16(1, store.at(0)->reacquiredCount);
  TEST_ASSERT_EQUAL_UINT32(1200, store.at(0)->lastReacquiredMs);
}

void test_store_tracks_packet_rate_and_can_erase_duplicate_mac() {
  RemoteIdRecord records[2];
  RemoteIdStore store(records, 2);
  const uint8_t first[6] = {1, 0, 0, 0, 0, 0};
  const uint8_t second[6] = {2, 0, 0, 0, 0, 0};
  store.observe(first, RemoteIdTransport::WifiBeacon, -70, 100);
  store.observe(first, RemoteIdTransport::WifiBeacon, -70, 600);
  RemoteIdRecord& rated = store.observe(first, RemoteIdTransport::WifiBeacon, -70, 1100);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 3.0f, rated.packetRateHz);
  RemoteIdRecord& kept = store.observe(second, RemoteIdTransport::BleLegacy, -60, 1200);
  TEST_ASSERT_TRUE(store.eraseByMac(first, &kept));
  TEST_ASSERT_EQUAL_UINT32(1, store.size());
  TEST_ASSERT_EQUAL_PTR(&records[0], store.findByMac(second));
}

void test_coordinate_validation_rejects_unavailable_and_out_of_range() {
  TEST_ASSERT_TRUE(remoteIdCoordinatesValid(407123456, -740123456));
  TEST_ASSERT_FALSE(remoteIdCoordinatesValid(0, 0));
  TEST_ASSERT_FALSE(remoteIdCoordinatesValid(900000001, 0));
  TEST_ASSERT_FALSE(remoteIdCoordinatesValid(0, 1800000001));
}

void test_basic_id_selection_prefers_stable_device_serial() {
  TEST_ASSERT_TRUE(remoteIdShouldReplaceBasicId(0, false, 2));
  TEST_ASSERT_TRUE(remoteIdShouldReplaceBasicId(2, true, 1));
  TEST_ASSERT_FALSE(remoteIdShouldReplaceBasicId(1, true, 2));
  TEST_ASSERT_TRUE(remoteIdShouldReplaceBasicId(1, true, 1));
}

void test_route_identity_keeps_one_track_across_transport_macs() {
  RemoteIdRecord record;
  std::strncpy(record.uasId, "186975016595", sizeof(record.uasId) - 1);
  record.hasUasId = true;
  const uint8_t firstMac[6] = {1, 2, 3, 4, 5, 6};
  const uint8_t secondMac[6] = {6, 5, 4, 3, 2, 1};
  std::memcpy(record.mac, secondMac, sizeof(record.mac));

  TEST_ASSERT_TRUE(remoteIdIdentityMatches("186975016595", firstMac, record));
  TEST_ASSERT_FALSE(remoteIdIdentityMatches("OTHER", firstMac, record));
  TEST_ASSERT_FALSE(remoteIdIdentityMatches("OTHER", secondMac, record));
  TEST_ASSERT_TRUE(remoteIdIdentityMatches(nullptr, secondMac, record));
}

void test_transport_formatter_handles_single_and_combined_methods() {
  char output[16];
  remoteIdFormatTransports(static_cast<uint8_t>(RemoteIdTransport::BleLegacy),
                           output, sizeof(output));
  TEST_ASSERT_EQUAL_STRING("B4", output);
  remoteIdFormatTransports(
      static_cast<uint8_t>(RemoteIdTransport::WifiBeacon) |
          static_cast<uint8_t>(RemoteIdTransport::BleLegacy),
      output, sizeof(output));
  TEST_ASSERT_EQUAL_STRING("WB+B4", output);
  remoteIdFormatTransports(0, output, sizeof(output));
  TEST_ASSERT_EQUAL_STRING("--", output);
}

void test_location_history_uses_ten_compact_meter_offsets() {
  TEST_ASSERT_EQUAL_UINT32(4, sizeof(RemoteIdHistoryPoint));
  RemoteIdRecord record;
  const int32_t startLat = 400000000;
  const int32_t lon = -740000000;
  TEST_ASSERT_TRUE(remoteIdUpdateLocation(record, startLat, lon));
  for (int i = 1; i <= 12; ++i)
    TEST_ASSERT_TRUE(remoteIdUpdateLocation(record, startLat + i * 1000, lon));

  TEST_ASSERT_EQUAL_UINT8(REMOTE_ID_HISTORY_CAPACITY, record.historyCount);
  TEST_ASSERT_INT_WITHIN(1, -11, record.history[9].northM);
  TEST_ASSERT_INT_WITHIN(2, -111, record.history[0].northM);
  TEST_ASSERT_EQUAL_INT16(0, record.history[9].eastM);
}

void test_history_reprojects_with_current_grid_scale() {
  RemoteIdRecord record;
  remoteIdUpdateLocation(record, 400000000, -740000000);
  remoteIdUpdateLocation(record, 400010000, -740000000);
  const RemoteIdGridPoint near = remoteIdProjectHistoryToGrid(
      record, record.history[0], 400000000, -740000000,
      200, 100, 200.0f);
  const RemoteIdGridPoint zoomedOut = remoteIdProjectHistoryToGrid(
      record, record.history[0], 400000000, -740000000,
      200, 100, 400.0f);
  TEST_ASSERT_INT_WITHIN(1, 50, near.y);
  TEST_ASSERT_INT_WITHIN(1, 50, zoomedOut.y);
  TEST_ASSERT_INT_WITHIN(1, 100, near.x);
  TEST_ASSERT_INT_WITHIN(1, 100, zoomedOut.x);
}

void test_scale_includes_history_tail() {
  RemoteIdRecord record;
  record.hasLocation = true;
  record.latitudeE7 = 400000000;
  record.longitudeE7 = -740000000;
  record.historyCount = 1;
  record.history[0].eastM = 400;
  const float radius = remoteIdGridScaleMeters(
      &record, 1, 400000000, -740000000, 50.0f);
  TEST_ASSERT_TRUE(radius > 450.0f);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_layout_profiles);
  RUN_TEST(test_store_deduplicates_and_merges_transports);
  RUN_TEST(test_store_evicts_oldest_record);
  RUN_TEST(test_projection_is_true_north_and_east_right);
  RUN_TEST(test_projection_clamps_off_grid_points_to_edge);
  RUN_TEST(test_scale_includes_aircraft_and_operator);
  RUN_TEST(test_distance_and_bearing);
  RUN_TEST(test_distance_and_bearing_cross_antimeridian);
  RUN_TEST(test_live_list_hit_test_tracks_latest_visible_records);
  RUN_TEST(test_live_list_windows_cover_small_official_displays);
  RUN_TEST(test_list_selection_clamps_and_wraps_visible_rows);
  RUN_TEST(test_button_selection_includes_exit_action);
  RUN_TEST(test_distance_formatter_uses_kilometers);
  RUN_TEST(test_navigation_distance_formatter_uses_readable_units);
  RUN_TEST(test_grid_radius_formatter_switches_to_kilometers);
  RUN_TEST(test_stale_detection_handles_millis_wrap);
  RUN_TEST(test_callback_after_clock_sample_keeps_record);
  RUN_TEST(test_store_prunes_expired_records_and_preserves_target);
  RUN_TEST(test_lifecycle_marks_lost_and_reacquired);
  RUN_TEST(test_store_tracks_packet_rate_and_can_erase_duplicate_mac);
  RUN_TEST(test_coordinate_validation_rejects_unavailable_and_out_of_range);
  RUN_TEST(test_basic_id_selection_prefers_stable_device_serial);
  RUN_TEST(test_route_identity_keeps_one_track_across_transport_macs);
  RUN_TEST(test_transport_formatter_handles_single_and_combined_methods);
  RUN_TEST(test_location_history_uses_ten_compact_meter_offsets);
  RUN_TEST(test_history_reprojects_with_current_grid_scale);
  RUN_TEST(test_scale_includes_history_tail);
  return UNITY_END();
}
