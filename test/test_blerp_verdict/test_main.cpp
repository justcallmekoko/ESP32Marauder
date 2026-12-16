#include <unity.h>

#include "BlerpVerdict.h"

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
  return UNITY_END();
}
