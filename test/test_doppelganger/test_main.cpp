#include <unity.h>

#include <cstring>

#include "Doppelganger.h"

using namespace Doppelganger;

void setUp() {}
void tearDown() {}

static Session armed(uint32_t t) {
  Session s;
  init_session(s, t);
  return s;
}

void test_initial_state_is_pending() {
  Session s = armed(1000);
  TEST_ASSERT_EQUAL_UINT8(V_PENDING, s.verdict);
  TEST_ASSERT_EQUAL_UINT8(V_PENDING, verdict_of(s, 999999));
}

void test_first_commit_moves_to_probing() {
  Session s = armed(0);
  apply_event(s, E_COMMIT_TX, 10);
  TEST_ASSERT_EQUAL_UINT8(V_PROBING, s.verdict);
  TEST_ASSERT_EQUAL_UINT32(1, s.commits);
  TEST_ASSERT_EQUAL_UINT32(10, s.first_tx_ms);
}

void test_ap_silence_becomes_no_response() {
  Session s = armed(0);
  apply_event(s, E_COMMIT_TX, 10);
  TEST_ASSERT_EQUAL_UINT8(V_PROBING, refresh(s, 10 + NO_RESPONSE_MS - 1));
  TEST_ASSERT_EQUAL_UINT8(V_NO_RESPONSE, refresh(s, 10 + NO_RESPONSE_MS + 1));
  // A late AP reply upgrades the verdict.
  apply_event(s, E_AP_COMMIT_OK, 10 + NO_RESPONSE_MS + 500);
  TEST_ASSERT_EQUAL_UINT8(V_OBSERVING, s.verdict);
}

void test_only_failures_never_claim_observing() {
  Session s = armed(0);
  apply_event(s, E_COMMIT_TX, 0);
  apply_event(s, E_AP_COMMIT_FAIL, 100);
  TEST_ASSERT_EQUAL_UINT8(V_REJECTED, s.verdict);
  TEST_ASSERT_EQUAL_UINT32(100, s.first_ap_ms);
}

void test_rejected_upgrades_on_later_accept_and_stays_rejected_on_refresh() {
  Session s = armed(0);
  apply_event(s, E_COMMIT_TX, 0);
  apply_event(s, E_AP_COMMIT_FAIL, 100);
  // REJECTED is non-terminal: a later accept upgrades to OBSERVING.
  apply_event(s, E_AP_COMMIT_OK, 200);
  TEST_ASSERT_EQUAL_UINT8(V_OBSERVING, s.verdict);

  // A pure-refusal session stays REJECTED across refresh (and is distinct
  // from the AP-silence NO_RESPONSE verdict).
  Session s2 = armed(0);
  apply_event(s2, E_COMMIT_TX, 0);
  apply_event(s2, E_AP_COMMIT_FAIL, 100);
  TEST_ASSERT_EQUAL_UINT8(V_REJECTED, refresh(s2, 60000));
  TEST_ASSERT_EQUAL_UINT8(V_REJECTED, refresh(s2, 120000));
  TEST_ASSERT_FALSE(s2.terminal);

  // Fail after OBSERVING does not downgrade.
  Session s3 = armed(0);
  apply_event(s3, E_COMMIT_TX, 0);
  apply_event(s3, E_AP_COMMIT_OK, 50);
  apply_event(s3, E_AP_COMMIT_FAIL, 100);
  TEST_ASSERT_EQUAL_UINT8(V_OBSERVING, s3.verdict);
}

void test_ap_accept_or_act_moves_to_observing() {
  Session s = armed(0);
  apply_event(s, E_COMMIT_TX, 0);
  apply_event(s, E_AP_COMMIT_ACT, 50);
  TEST_ASSERT_EQUAL_UINT8(V_OBSERVING, s.verdict);
  TEST_ASSERT_EQUAL_UINT32(50, s.first_ap_ms);

  Session s2 = armed(0);
  apply_event(s2, E_COMMIT_TX, 0);
  apply_event(s2, E_AP_COMMIT_OK, 60);
  TEST_ASSERT_EQUAL_UINT8(V_OBSERVING, s2.verdict);
}

void test_disconnect_while_observing_is_vulnerable_and_sticky() {
  Session s = armed(0);
  apply_event(s, E_COMMIT_TX, 0);
  apply_event(s, E_AP_COMMIT_OK, 100);
  apply_event(s, E_VICTIM_ALIVE, 150);
  apply_event(s, E_VICTIM_DISCONNECT, 3000);
  TEST_ASSERT_EQUAL_UINT8(V_VULNERABLE, s.verdict);
  TEST_ASSERT_TRUE(s.terminal);
  // Later activity must not resurrect the verdict.
  apply_event(s, E_VICTIM_ALIVE, 4000);
  TEST_ASSERT_EQUAL_UINT8(V_VULNERABLE, refresh(s, 60000));
}

void test_disconnect_before_ap_accept_is_ignored() {
  Session s = armed(0);
  apply_event(s, E_COMMIT_TX, 0);
  apply_event(s, E_VICTIM_ALIVE, 10);
  apply_event(s, E_VICTIM_DISCONNECT, 20);
  TEST_ASSERT_EQUAL_UINT8(V_PROBING, s.verdict);
  TEST_ASSERT_FALSE(s.terminal);
}

void test_silence_after_activity_is_vulnerable() {
  Session s = armed(0);
  apply_event(s, E_COMMIT_TX, 0);
  apply_event(s, E_AP_COMMIT_OK, 100);
  apply_event(s, E_VICTIM_ALIVE, 500);
  TEST_ASSERT_EQUAL_UINT8(V_OBSERVING, refresh(s, 500 + SILENCE_VULNERABLE_MS - 1));
  TEST_ASSERT_EQUAL_UINT8(V_VULNERABLE, refresh(s, 500 + SILENCE_VULNERABLE_MS + 1));
  TEST_ASSERT_TRUE(s.terminal);
}

void test_survivor_after_full_observation() {
  Session s = armed(0);
  apply_event(s, E_COMMIT_TX, 0);
  apply_event(s, E_AP_COMMIT_OK, 100);
  apply_event(s, E_VICTIM_ALIVE, 1000);
  // Traffic keeps flowing through the whole observation window.
  for (uint32_t t = 3000; t <= 100 + SURVIVOR_OBSERVE_MS; t += 2000)
    apply_event(s, E_VICTIM_ALIVE, t);
  TEST_ASSERT_EQUAL_UINT8(V_OBSERVING, refresh(s, 100 + SURVIVOR_OBSERVE_MS - 1));
  TEST_ASSERT_EQUAL_UINT8(V_SURVIVED, refresh(s, 100 + SURVIVOR_OBSERVE_MS + 5));
  TEST_ASSERT_TRUE(s.terminal);
  // A post-survival deauth (roam, user action) does not rewrite history.
  apply_event(s, E_VICTIM_DISCONNECT, 100 + SURVIVOR_OBSERVE_MS + 1000);
  TEST_ASSERT_EQUAL_UINT8(V_SURVIVED, s.verdict);
}

void test_no_baseline_when_victim_never_seen_then_recovers() {
  Session s = armed(0);
  apply_event(s, E_COMMIT_TX, 0);
  apply_event(s, E_AP_COMMIT_OK, 100);
  TEST_ASSERT_EQUAL_UINT8(V_OBSERVING, refresh(s, 100 + PROBATION_WINDOW_MS - 1));
  TEST_ASSERT_EQUAL_UINT8(V_NO_BASELINE, refresh(s, 100 + PROBATION_WINDOW_MS + 1));
  TEST_ASSERT_FALSE(s.terminal);
  // Victim starts talking: back to observing, then provable outcomes again.
  apply_event(s, E_VICTIM_ALIVE, 100 + PROBATION_WINDOW_MS + 1000);
  TEST_ASSERT_EQUAL_UINT8(V_OBSERVING, refresh(s, 100 + PROBATION_WINDOW_MS + 1001));
}

void test_no_baseline_plus_disconnect_is_vulnerable() {
  Session s = armed(0);
  apply_event(s, E_COMMIT_TX, 0);
  apply_event(s, E_AP_COMMIT_ACT, 100);
  refresh(s, 100 + PROBATION_WINDOW_MS + 1);  // latches V_NO_BASELINE
  apply_event(s, E_VICTIM_DISCONNECT, 100 + PROBATION_WINDOW_MS + 2000);
  TEST_ASSERT_EQUAL_UINT8(V_VULNERABLE, s.verdict);
}

void test_verdict_strings_all_mapped() {
  TEST_ASSERT_EQUAL_STRING("PENDING", verdict_str(V_PENDING));
  TEST_ASSERT_EQUAL_STRING("PROBING", verdict_str(V_PROBING));
  TEST_ASSERT_EQUAL_STRING("NO RESPONSE", verdict_str(V_NO_RESPONSE));
  TEST_ASSERT_EQUAL_STRING("REJECTED", verdict_str(V_REJECTED));
  TEST_ASSERT_EQUAL_STRING("OBSERVING", verdict_str(V_OBSERVING));
  TEST_ASSERT_EQUAL_STRING("VULNERABLE", verdict_str(V_VULNERABLE));
  TEST_ASSERT_EQUAL_STRING("SURVIVED", verdict_str(V_SURVIVED));
  TEST_ASSERT_EQUAL_STRING("NO BASELINE", verdict_str(V_NO_BASELINE));
}

void test_windows_ordered() {
  // Timing assumptions the wire layer relies on.
  TEST_ASSERT_TRUE(NO_RESPONSE_MS < PROBATION_WINDOW_MS);
  TEST_ASSERT_TRUE(SILENCE_VULNERABLE_MS < SURVIVOR_OBSERVE_MS);
  TEST_ASSERT_TRUE(EXCHANGE_INTERVAL_MS < NO_RESPONSE_MS);
}

int main(int argc, char** argv) {
  UNITY_BEGIN();
  RUN_TEST(test_initial_state_is_pending);
  RUN_TEST(test_first_commit_moves_to_probing);
  RUN_TEST(test_ap_silence_becomes_no_response);
  RUN_TEST(test_only_failures_never_claim_observing);
  RUN_TEST(test_rejected_upgrades_on_later_accept_and_stays_rejected_on_refresh);
  RUN_TEST(test_ap_accept_or_act_moves_to_observing);
  RUN_TEST(test_disconnect_while_observing_is_vulnerable_and_sticky);
  RUN_TEST(test_disconnect_before_ap_accept_is_ignored);
  RUN_TEST(test_silence_after_activity_is_vulnerable);
  RUN_TEST(test_survivor_after_full_observation);
  RUN_TEST(test_no_baseline_when_victim_never_seen_then_recovers);
  RUN_TEST(test_no_baseline_plus_disconnect_is_vulnerable);
  RUN_TEST(test_verdict_strings_all_mapped);
  RUN_TEST(test_windows_ordered);
  return UNITY_END();
}
