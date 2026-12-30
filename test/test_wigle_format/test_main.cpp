#include <unity.h>

#include "WigleFormat.h"

#include <cstring>

void setUp() {}
void tearDown() {}

void test_wigle_header_has_fourteen_columns() {
  size_t columns = 1;
  for (const char* cursor = WIGLE_CSV_COLUMNS; *cursor; ++cursor)
    if (*cursor == ',') ++columns;
  TEST_ASSERT_EQUAL_UINT32(14, columns);
  TEST_ASSERT_NOT_EQUAL(nullptr, std::strstr(WIGLE_CSV_COLUMNS, "Frequency"));
  TEST_ASSERT_NOT_EQUAL(nullptr, std::strstr(WIGLE_CSV_COLUMNS, "RCOIs,MfgrId,Type"));
}

void test_wigle_channel_frequency_conversion() {
  TEST_ASSERT_EQUAL_UINT16(2412, wigleFrequencyMHz(1));
  TEST_ASSERT_EQUAL_UINT16(2472, wigleFrequencyMHz(13));
  TEST_ASSERT_EQUAL_UINT16(2484, wigleFrequencyMHz(14));
  TEST_ASSERT_EQUAL_UINT16(5180, wigleFrequencyMHz(36));
  TEST_ASSERT_EQUAL_UINT16(5885, wigleFrequencyMHz(177));
  TEST_ASSERT_EQUAL_UINT16(0, wigleFrequencyMHz(0));
  TEST_ASSERT_EQUAL_UINT16(0, wigleFrequencyMHz(200));
}

void test_wifi_row_format() {
  char row[WIGLE_ROW_SIZE];
  TEST_ASSERT_TRUE(formatWigleWifiRow(
    row, sizeof(row), "AA:BB:CC:DD:EE:FF", "Cafe_1", "[WPA2_PSK]",
    "2026-12-23 17:03:48", 36, -71, "52.2296756", "21.0122287", 113.5f, 2.25f));
  TEST_ASSERT_EQUAL_STRING(
    "AA:BB:CC:DD:EE:FF,Cafe_1,[WPA2_PSK],2026-12-23 17:03:48,36,5180,-71,"
    "52.2296756,21.0122287,113.50,2.25,,0,WIFI\n", row);
}

void test_wifi_row_reports_truncation() {
  char row[WIGLE_ROW_SIZE];
  auto format = [&](size_t capacity) {
    return formatWigleWifiRow(row, capacity, "AA:BB:CC:DD:EE:FF", "x", "[OPEN]",
      "2026-12-23 17:03:48", 1, -40, "1.0", "2.0", 0.0f, 1.0f);
  };
  TEST_ASSERT_TRUE(format(sizeof(row)));
  const size_t length = std::strlen(row);
  TEST_ASSERT_TRUE(format(length + 1));
  TEST_ASSERT_FALSE(format(length));
  TEST_ASSERT_FALSE(formatFits(-1, sizeof(row)));
}

void test_ble_row_format_and_truncation() {
  char row[WIGLE_ROW_SIZE];
  auto format = [&](size_t capacity) {
    return formatWigleBleRow(row, capacity, "aa:bb:cc:dd:ee:ff",
      "2026-12-23 17:03:48", -71, "52.2296756", "21.0122287", 113.5f, 2.25f);
  };
  TEST_ASSERT_TRUE(format(sizeof(row)));
  TEST_ASSERT_EQUAL_STRING(
    "aa:bb:cc:dd:ee:ff,,[BLE],2026-12-23 17:03:48,0,0,-71,"
    "52.2296756,21.0122287,113.50,2.25,,0,BLE\n", row);
  TEST_ASSERT_FALSE(format(std::strlen(row)));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_wigle_header_has_fourteen_columns);
  RUN_TEST(test_wigle_channel_frequency_conversion);
  RUN_TEST(test_wifi_row_format);
  RUN_TEST(test_wifi_row_reports_truncation);
  RUN_TEST(test_ble_row_format_and_truncation);
  return UNITY_END();
}
