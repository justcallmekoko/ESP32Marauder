#include <unity.h>

#include "FastPairVerdict.h"

using marauder::FastPairAdvInfo;
using marauder::FastPairProbeFacts;
using marauder::FastPairVerdict;

void setUp() {}
void tearDown() {}

void test_discoverable_adv_yields_model_id() {
  // AD: flags, then 0x16 service data: UUID 0xFE2C LE, 0x00 header,
  // 24-bit Model ID 0xAABBCC MSB-first.
  const uint8_t adv[] = {0x02, 0x01, 0x06,
                         0x07, 0x16, 0x2C, 0xFE, 0x00, 0xAA, 0xBB, 0xCC};
  FastPairAdvInfo info;
  TEST_ASSERT_TRUE(marauder::parseFastPairAdv(adv, sizeof(adv), info));
  TEST_ASSERT_TRUE(info.has_service);
  TEST_ASSERT_TRUE(info.model_id_known);
  TEST_ASSERT_EQUAL_UINT32(0xAABBCC, info.model_id);
  TEST_ASSERT_FALSE(info.account_key_adv);
}

void test_account_key_adv_detected() {
  const uint8_t adv[] = {0x05, 0x16, 0x2C, 0xFE, 0x01, 0x11, 0x22};
  FastPairAdvInfo info;
  TEST_ASSERT_TRUE(marauder::parseFastPairAdv(adv, sizeof(adv), info));
  TEST_ASSERT_TRUE(info.has_service);
  TEST_ASSERT_TRUE(info.account_key_adv);
  TEST_ASSERT_FALSE(info.model_id_known);
}

void test_truncated_trailing_structure_tolerated() {
  const uint8_t adv[] = {0x04, 0x16, 0x2C, 0xFE, 0x01, 0x05, 0xFF, 0x01};
  FastPairAdvInfo info;
  TEST_ASSERT_TRUE(marauder::parseFastPairAdv(adv, sizeof(adv), info));
  TEST_ASSERT_TRUE(info.has_service);
}

void test_service_without_fast_pair_is_negative() {
  const uint8_t adv[] = {0x02, 0x01, 0x06, 0x03, 0x03, 0x0F, 0x18};
  FastPairAdvInfo info;
  TEST_ASSERT_FALSE(marauder::parseFastPairAdv(adv, sizeof(adv), info));
  TEST_ASSERT_FALSE(info.has_service);
}

void test_unreachable_target_is_skip() {
  FastPairProbeFacts facts;
  facts.has_fp_service = true;

  auto result = marauder::fastPairConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)FastPairVerdict::SKIP, (uint8_t)result.verdict);
  TEST_ASSERT_TRUE(result.reason.find("connection failed") != std::string::npos);
}

void test_service_vanished_after_connect_is_skip() {
  FastPairProbeFacts facts;
  facts.connected = true;

  auto result = marauder::fastPairConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)FastPairVerdict::SKIP, (uint8_t)result.verdict);
  TEST_ASSERT_TRUE(result.reason.find("0xFE2C") != std::string::npos);
}

void test_unsigned_answer_with_pairing_off_is_red() {
  FastPairProbeFacts facts;
  facts.connected = true;
  facts.has_fp_service = true;
  facts.has_kbp_char = true;
  facts.write_sent = true;
  facts.responded = true;
  facts.response_len = 67;
  facts.pairing_mode_known = true;
  facts.pairing_mode = false;

  auto result = marauder::fastPairConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)FastPairVerdict::RED, (uint8_t)result.verdict);
  TEST_ASSERT_TRUE(result.reason.find("WhisperPair") != std::string::npos);
}

void test_unsigned_answer_in_pairing_mode_is_amber() {
  FastPairProbeFacts facts;
  facts.connected = true;
  facts.has_fp_service = true;
  facts.has_kbp_char = true;
  facts.write_sent = true;
  facts.responded = true;
  facts.pairing_mode_known = true;
  facts.pairing_mode = true;

  auto result = marauder::fastPairConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)FastPairVerdict::AMBER, (uint8_t)result.verdict);
}

void test_unsigned_answer_with_unknown_mode_is_amber() {
  FastPairProbeFacts facts;
  facts.connected = true;
  facts.has_fp_service = true;
  facts.has_kbp_char = true;
  facts.write_sent = true;
  facts.responded = true;

  auto result = marauder::fastPairConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)FastPairVerdict::AMBER, (uint8_t)result.verdict);
  TEST_ASSERT_TRUE(result.reason.find("unknown") != std::string::npos);
}

void test_silent_target_is_green() {
  FastPairProbeFacts facts;
  facts.connected = true;
  facts.has_fp_service = true;
  facts.has_kbp_char = true;
  facts.write_sent = true;

  auto result = marauder::fastPairConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)FastPairVerdict::GREEN, (uint8_t)result.verdict);
}

void test_peer_att_error_is_green() {
  FastPairProbeFacts facts;
  facts.connected = true;
  facts.has_fp_service = true;
  facts.has_kbp_char = true;
  facts.write_sent = true;
  facts.peer_error = true;

  auto result = marauder::fastPairConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)FastPairVerdict::GREEN, (uint8_t)result.verdict);
  TEST_ASSERT_TRUE(result.reason.find("rejected") != std::string::npos);
}

void test_write_failure_is_skip() {
  FastPairProbeFacts facts;
  facts.connected = true;
  facts.has_fp_service = true;
  facts.has_kbp_char = true;

  auto result = marauder::fastPairConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)FastPairVerdict::SKIP, (uint8_t)result.verdict);
}

void test_verdict_names() {
  TEST_ASSERT_EQUAL_STRING("RED", marauder::fastPairVerdictName(FastPairVerdict::RED));
  TEST_ASSERT_EQUAL_STRING("AMBER", marauder::fastPairVerdictName(FastPairVerdict::AMBER));
  TEST_ASSERT_EQUAL_STRING("GREEN", marauder::fastPairVerdictName(FastPairVerdict::GREEN));
  TEST_ASSERT_EQUAL_STRING("SKIP", marauder::fastPairVerdictName(FastPairVerdict::SKIP));
}

void test_numeric_risk_levels() {
  TEST_ASSERT_EQUAL_UINT8(3, (uint8_t)marauder::fastPairRiskLevel(FastPairVerdict::RED));
  TEST_ASSERT_EQUAL_UINT8(2, (uint8_t)marauder::fastPairRiskLevel(FastPairVerdict::AMBER));
  TEST_ASSERT_EQUAL_UINT8(1, (uint8_t)marauder::fastPairRiskLevel(FastPairVerdict::GREEN));
  TEST_ASSERT_EQUAL_UINT8(255, (uint8_t)marauder::fastPairRiskLevel(FastPairVerdict::SKIP));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_discoverable_adv_yields_model_id);
  RUN_TEST(test_account_key_adv_detected);
  RUN_TEST(test_truncated_trailing_structure_tolerated);
  RUN_TEST(test_service_without_fast_pair_is_negative);
  RUN_TEST(test_unreachable_target_is_skip);
  RUN_TEST(test_service_vanished_after_connect_is_skip);
  RUN_TEST(test_unsigned_answer_with_pairing_off_is_red);
  RUN_TEST(test_unsigned_answer_in_pairing_mode_is_amber);
  RUN_TEST(test_unsigned_answer_with_unknown_mode_is_amber);
  RUN_TEST(test_silent_target_is_green);
  RUN_TEST(test_peer_att_error_is_green);
  RUN_TEST(test_write_failure_is_skip);
  RUN_TEST(test_verdict_names);
  RUN_TEST(test_numeric_risk_levels);
  return UNITY_END();
}
