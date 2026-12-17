#include <unity.h>

#include <cstring>
#include <string>

#include "CookieGuzzler.h"

using namespace CookieGuzzler;

void setUp() {}
void tearDown() {}

void test_amplification_zero_tx_is_zero() {
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 0.0f, amplification(0, 0));
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 0.0f, amplification(0, 500));
}

void test_amplification_basic_ratio() {
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 1.0f, amplification(10, 10));
  TEST_ASSERT_FLOAT_WITHIN(0.0001f, 7.0f, amplification(128, 896));
}

void test_amp_level_thresholds() {
  TEST_ASSERT_EQUAL_UINT8(AMP_LOW, amp_level(0.0f));
  TEST_ASSERT_EQUAL_UINT8(AMP_LOW, amp_level(1.99f));
  TEST_ASSERT_EQUAL_UINT8(AMP_MID, amp_level(2.0f));
  TEST_ASSERT_EQUAL_UINT8(AMP_MID, amp_level(3.99f));
  TEST_ASSERT_EQUAL_UINT8(AMP_HIGH, amp_level(4.0f));
  TEST_ASSERT_EQUAL_UINT8(AMP_HIGH, amp_level(13.0f));
}

void test_amplification_x10_matches_float_and_saturates() {
  TEST_ASSERT_EQUAL_UINT16(0, amplification_x10(0, 100));
  TEST_ASSERT_EQUAL_UINT16(70, amplification_x10(128, 896));
  TEST_ASSERT_EQUAL_UINT16(25, amplification_x10(4, 10));
  // rx huge relative to tx must saturate, not wrap
  TEST_ASSERT_EQUAL_UINT16(UINT16_MAX, amplification_x10(1, 0xFFFFFFFFu));
}

void test_burst_exhausted_rotates_after_limit() {
  TEST_ASSERT_FALSE(burst_exhausted(0, DEFAULT_BURST_LEN));
  TEST_ASSERT_FALSE(burst_exhausted(DEFAULT_BURST_LEN - 1, DEFAULT_BURST_LEN));
  TEST_ASSERT_TRUE(burst_exhausted(DEFAULT_BURST_LEN, DEFAULT_BURST_LEN));
  // zero burst_len falls back to the default
  TEST_ASSERT_FALSE(burst_exhausted(DEFAULT_BURST_LEN - 1, 0));
  TEST_ASSERT_TRUE(burst_exhausted(DEFAULT_BURST_LEN, 0));
}

void test_format_stats_display_string() {
  char buf[64];
  format_stats(buf, sizeof(buf), 128, 896);
  TEST_ASSERT_EQUAL_STRING("TX:128 RX:896 7.0x", buf);

  format_stats(buf, sizeof(buf), 4, 10);
  TEST_ASSERT_EQUAL_STRING("TX:4 RX:10 2.5x", buf);

  format_stats(buf, sizeof(buf), 0, 0);
  TEST_ASSERT_EQUAL_STRING("TX:0 RX:0 0.0x", buf);
}

void test_format_stats_truncation_safe() {
  char buf[8];
  format_stats(buf, sizeof(buf), 128, 896);
  // Must stay NUL-terminated inside the buffer
  TEST_ASSERT_TRUE(strlen(buf) < sizeof(buf));

  char null_buf[64];
  null_buf[0] = 'z';
  format_stats(null_buf, 1, 1, 1);
  TEST_ASSERT_EQUAL_CHAR('\0', null_buf[0]);
}

int main(int argc, char** argv) {
  UNITY_BEGIN();
  RUN_TEST(test_amplification_zero_tx_is_zero);
  RUN_TEST(test_amplification_basic_ratio);
  RUN_TEST(test_amp_level_thresholds);
  RUN_TEST(test_amplification_x10_matches_float_and_saturates);
  RUN_TEST(test_burst_exhausted_rotates_after_limit);
  RUN_TEST(test_format_stats_display_string);
  RUN_TEST(test_format_stats_truncation_safe);
  return UNITY_END();
}
