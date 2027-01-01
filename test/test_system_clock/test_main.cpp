#include <unity.h>
#include <string.h>
#include "SystemClock.h"

using namespace marauder::clock;

void test_epoch_of_unix_start() {
  TEST_ASSERT_EQUAL_INT64(0, (int64_t)epochFromUtc(1970, 1, 1, 0, 0, 0));
}

void test_epoch_of_valid_after_boundary() {
  TEST_ASSERT_EQUAL_INT64((int64_t)kValidAfter, (int64_t)epochFromUtc(2024, 1, 1, 0, 0, 0));
}

void test_epoch_handles_leap_day() {
  // 2024-02-29 12:34:56 UTC
  TEST_ASSERT_EQUAL_INT64(1709210096, (int64_t)epochFromUtc(2024, 2, 29, 12, 34, 56));
}

void test_epoch_at_year_end() {
  // 2026-12-31 23:59:59 UTC
  TEST_ASSERT_EQUAL_INT64(1798761599, (int64_t)epochFromUtc(2026, 12, 31, 23, 59, 59));
}

void test_sync_rejects_unset_gps_dates() {
  // GPS modules report year 0, 1980 or 2000 before they have a real date.
  TEST_ASSERT_FALSE(syncFromUtc(0, 0, 0, 0, 0, 0));
  TEST_ASSERT_FALSE(syncFromUtc(1980, 1, 6, 0, 0, 0));
  TEST_ASSERT_FALSE(syncFromUtc(2000, 1, 1, 0, 0, 0));
  TEST_ASSERT_FALSE(syncFromUtc(2026, 13, 1, 0, 0, 0));
  TEST_ASSERT_FALSE(syncFromUtc(2026, 1, 32, 0, 0, 0));
  TEST_ASSERT_FALSE(syncFromUtc(2026, 1, 1, 24, 0, 0));
}

void test_file_stamp_format() {
  // The host clock is set, so this exercises the formatting.
  char stamp[20];
  TEST_ASSERT_TRUE(fileStamp(stamp, sizeof(stamp)));
  TEST_ASSERT_EQUAL_UINT(15, strlen(stamp));
  TEST_ASSERT_EQUAL_CHAR('_', stamp[8]);
}

void test_file_stamp_needs_room() {
  char small[10];
  TEST_ASSERT_FALSE(fileStamp(small, sizeof(small)));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_epoch_of_unix_start);
  RUN_TEST(test_epoch_of_valid_after_boundary);
  RUN_TEST(test_epoch_handles_leap_day);
  RUN_TEST(test_epoch_at_year_end);
  RUN_TEST(test_sync_rejects_unset_gps_dates);
  RUN_TEST(test_file_stamp_format);
  RUN_TEST(test_file_stamp_needs_room);
  return UNITY_END();
}
