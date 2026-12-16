#include <unity.h>

#include "BlerpVerdict.h"
#include "BlerpUiLayout.h"

using marauder::BlerpProbeFacts;
using marauder::BlerpVerdict;

void setUp() {}
void tearDown() {}

void test_unreachable_target_is_skip() {
  BlerpProbeFacts facts;
  facts.connected = false;

  auto result = marauder::blerpConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)BlerpVerdict::SKIP, (uint8_t)result.verdict);
  TEST_ASSERT_TRUE(result.reason.find("connection failed") != std::string::npos);
}

void test_stranger_just_works_encryption_is_red() {
  BlerpProbeFacts facts;
  facts.connected = true;
  facts.encrypted = true;
  facts.authenticated = false;
  facts.key_size = 16;

  auto result = marauder::blerpConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)BlerpVerdict::RED, (uint8_t)result.verdict);
  TEST_ASSERT_TRUE(result.reason.find("unauthenticated") != std::string::npos);
}

void test_weak_key_notes_downgrade() {
  BlerpProbeFacts facts;
  facts.connected = true;
  facts.encrypted = true;
  facts.authenticated = false;
  facts.key_size = 7;

  auto result = marauder::blerpConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)BlerpVerdict::RED, (uint8_t)result.verdict);
  TEST_ASSERT_TRUE(result.reason.find("7-bit") != std::string::npos);
  TEST_ASSERT_TRUE(result.reason.find("downgrade") != std::string::npos);
}

void test_authenticated_stranger_pairing_is_amber() {
  BlerpProbeFacts facts;
  facts.connected = true;
  facts.encrypted = true;
  facts.authenticated = true;
  facts.key_size = 16;

  auto result = marauder::blerpConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)BlerpVerdict::AMBER, (uint8_t)result.verdict);
}

void test_peer_rejection_is_green() {
  BlerpProbeFacts facts;
  facts.connected = true;
  facts.peer_rejected = true;

  auto result = marauder::blerpConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)BlerpVerdict::GREEN, (uint8_t)result.verdict);
  TEST_ASSERT_TRUE(result.reason.find("rejected") != std::string::npos);
}

void test_timeout_is_green() {
  BlerpProbeFacts facts;
  facts.connected = true;
  facts.timed_out = true;

  auto result = marauder::blerpConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)BlerpVerdict::GREEN, (uint8_t)result.verdict);
}

void test_default_facts_are_green() {
  BlerpProbeFacts facts;
  facts.connected = true;

  auto result = marauder::blerpConclude(facts);

  TEST_ASSERT_EQUAL_UINT8((uint8_t)BlerpVerdict::GREEN, (uint8_t)result.verdict);
}

void test_verdict_names() {
  TEST_ASSERT_EQUAL_STRING("RED", marauder::blerpVerdictName(BlerpVerdict::RED));
  TEST_ASSERT_EQUAL_STRING("AMBER", marauder::blerpVerdictName(BlerpVerdict::AMBER));
  TEST_ASSERT_EQUAL_STRING("GREEN", marauder::blerpVerdictName(BlerpVerdict::GREEN));
  TEST_ASSERT_EQUAL_STRING("SKIP", marauder::blerpVerdictName(BlerpVerdict::SKIP));
}

void test_numeric_risk_levels() {
  TEST_ASSERT_EQUAL_UINT8(0, (uint8_t)marauder::BlerpRiskLevel::UNTESTED);
  TEST_ASSERT_EQUAL_UINT8(3, (uint8_t)marauder::blerpRiskLevel(BlerpVerdict::RED));
  TEST_ASSERT_EQUAL_UINT8(2, (uint8_t)marauder::blerpRiskLevel(BlerpVerdict::AMBER));
  TEST_ASSERT_EQUAL_UINT8(1, (uint8_t)marauder::blerpRiskLevel(BlerpVerdict::GREEN));
  TEST_ASSERT_EQUAL_UINT8(255, (uint8_t)marauder::blerpRiskLevel(BlerpVerdict::SKIP));
}

void test_layouts_keep_status_and_findings_visible() {
  struct Screen { int16_t width, height, status; bool touch; uint8_t rows; };
  const Screen screens[] = {
      {128, 64, 8, false, 1},   // smallest OLED layout
      {128, 128, 8, false, 1},  // Mini v3
      {240, 135, 8, false, 1},  // Cardputer ADV, rotated
      {240, 320, 16, true, 5}, // Marauder v8
      {320, 480, 16, true, 10} // CYD 3.5"
  };
  for (const auto& screen : screens) {
    const auto layout = marauder::blerpUiLayout(
        screen.width, screen.height, screen.status, screen.touch, 12);
    TEST_ASSERT_EQUAL_INT(screen.status, layout.header_y);
    TEST_ASSERT_TRUE(layout.activity_y >= layout.header_y + layout.header_h);
    TEST_ASSERT_TRUE(layout.list_y > layout.activity_y);
    TEST_ASSERT_TRUE(layout.footer_y <= screen.height);
    TEST_ASSERT_TRUE(layout.list_bottom <= layout.footer_y);
    TEST_ASSERT_EQUAL_UINT8(screen.rows, layout.visible_rows);
  }
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_unreachable_target_is_skip);
  RUN_TEST(test_stranger_just_works_encryption_is_red);
  RUN_TEST(test_weak_key_notes_downgrade);
  RUN_TEST(test_authenticated_stranger_pairing_is_amber);
  RUN_TEST(test_peer_rejection_is_green);
  RUN_TEST(test_timeout_is_green);
  RUN_TEST(test_default_facts_are_green);
  RUN_TEST(test_verdict_names);
  RUN_TEST(test_numeric_risk_levels);
  RUN_TEST(test_layouts_keep_status_and_findings_visible);
  return UNITY_END();
}
