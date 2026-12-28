#include <unity.h>
#include "RidBroadcastControls.h"

static int idle(RidBroadcastControls& c, uint32_t time) {
  return c.update(false, false, false, false, false, false, time);
}
static int click(RidBroadcastControls& c, uint32_t time) {
  c.update(false, false, false, false, true, false, time);
  return idle(c, time + 50);
}

void test_entry_waits_for_launch_key_release() {
  RidBroadcastControls c;
  c.update(false, false, false, false, true, false, 0);
  TEST_ASSERT_EQUAL(-1, idle(c, 100));
  TEST_ASSERT_FALSE(c.placing);
  click(c, 200);
  TEST_ASSERT_TRUE(c.placing);
}
void test_short_click_places_but_hold_returns_without_placement() {
  RidBroadcastControls c;
  idle(c, 0);
  click(c, 100);
  TEST_ASSERT_EQUAL(8, click(c, 300));
  c.update(false, false, false, false, true, false, 500);
  TEST_ASSERT_EQUAL(-1, c.update(false, false, false, false, true, false, 1200));
  TEST_ASSERT_FALSE(c.placing);
  TEST_ASSERT_EQUAL(-1, idle(c, 1300));
  TEST_ASSERT_FALSE(c.placing);
}
void test_back_cancels_select_and_toolbar_remains_reachable() {
  RidBroadcastControls c;
  idle(c, 0); click(c, 100);
  c.update(false, false, false, false, true, false, 200);
  c.update(false, false, false, false, true, true, 250);
  TEST_ASSERT_EQUAL(-1, idle(c, 300));
  TEST_ASSERT_FALSE(c.placing);
  c.update(false, false, true, false, false, false, 400);
  TEST_ASSERT_EQUAL(0, c.action());
  idle(c, 450);
  TEST_ASSERT_EQUAL(0, click(c, 500));
}
void test_cursor_repeats_clamps_and_survives_tool_switching() {
  RidBroadcastControls c;
  idle(c, 0); click(c, 100);
  for (uint32_t t = 200; t < 10000; t += 120)
    c.update(true, false, false, true, false, false, t);
  TEST_ASSERT_EQUAL(1000, c.cursorX);
  TEST_ASSERT_EQUAL(0, c.cursorY);
  c.update(false, false, false, false, false, true, 10100);
  idle(c, 10200); click(c, 10300);
  TEST_ASSERT_TRUE(c.placing);
  TEST_ASSERT_EQUAL(1000, c.cursorX);
  TEST_ASSERT_EQUAL(0, c.cursorY);
}
void setUp() {}
void tearDown() {}
int main() {
  UNITY_BEGIN();
  RUN_TEST(test_entry_waits_for_launch_key_release);
  RUN_TEST(test_short_click_places_but_hold_returns_without_placement);
  RUN_TEST(test_back_cancels_select_and_toolbar_remains_reachable);
  RUN_TEST(test_cursor_repeats_clamps_and_survives_tool_switching);
  return UNITY_END();
}
