#include <string.h>

#include <initializer_list>
#include <unity.h>

#include "pressure_profile.h"

using namespace Profiles;

void setUp() {}
void tearDown() {}

static char err[96];

static Profile make(std::initializer_list<Step> steps) {
  Profile p{};
  strcpy(p.name, "Test");
  for (const Step &s : steps) p.steps[p.stepCount++] = s;
  return p;
}

// ---- defaults / validation ----------------------------------------------------
void test_defaults() {
  const Set s = defaults();
  TEST_ASSERT_EQUAL_UINT8(0, s.selected);  // Flat
  TEST_ASSERT_EQUAL_STRING("Profile 1", s.profiles[0].name);
  TEST_ASSERT_EQUAL_STRING("Profile 3", s.profiles[2].name);
  for (const Profile &p : s.profiles) {
    TEST_ASSERT_EQUAL_UINT8(1, p.stepCount);
    TEST_ASSERT_EQUAL_FLOAT(6.0f, p.steps[0].endBar);
    TEST_ASSERT_EQUAL_UINT8(0, p.steps[0].flags);  // no ramp, no end condition
  }
  TEST_ASSERT_TRUE(validate(s, err, sizeof(err)));
}

void test_validate_rejects_bad_profiles() {
  Profile p = defaultProfile(1);
  p.name[0] = 0;
  TEST_ASSERT_FALSE(validate(p, err, sizeof(err)));
  TEST_ASSERT_EQUAL_STRING("Name can't be empty", err);

  p = defaultProfile(1);
  p.stepCount = 0;
  TEST_ASSERT_FALSE(validate(p, err, sizeof(err)));

  p = defaultProfile(1);
  p.steps[0].endBar = 12;
  TEST_ASSERT_FALSE(validate(p, err, sizeof(err)));
  TEST_ASSERT_EQUAL_STRING("Step 1: End Bar must be 0 to 11 bar", err);

  p = make({{9, 2, 0, kStepFlagRamp}});  // ramp without a time
  TEST_ASSERT_FALSE(validate(p, err, sizeof(err)));

  p = make({{9, 0, 0, kStepFlagEndAtTime}});  // end at time without a time
  TEST_ASSERT_FALSE(validate(p, err, sizeof(err)));

  p = make({{9, 0, 121, kStepFlagEndAtTime}});
  TEST_ASSERT_FALSE(validate(p, err, sizeof(err)));

  p = make({{0, 0, 5, kStepFlagEndAtTime}, {9, 2, 8, kStepFlagRamp | kStepFlagEndAtBar}});
  TEST_ASSERT_TRUE(validate(p, err, sizeof(err)));  // 0 bar pause, then a ramp

  Set s = defaults();
  s.selected = PROFILE_COUNT + 1;
  TEST_ASSERT_FALSE(validate(s, err, sizeof(err)));
}

// ---- runner -------------------------------------------------------------------
void test_single_step_holds_end_bar() {
  Runner r;
  r.start(defaultProfile(1), 1000);
  TEST_ASSERT_EQUAL_FLOAT(6.0f, r.update(1000, 0, true));
  TEST_ASSERT_EQUAL_FLOAT(6.0f, r.update(200000, 6, true));  // no time limit, never ends
  TEST_ASSERT_FALSE(r.finished());
  TEST_ASSERT_EQUAL_UINT8(0, r.stepIndex());
}

void test_ramp_is_linear_from_start_bar() {
  Runner r;
  r.start(make({{9, 3, 6, kStepFlagRamp}}), 0);
  TEST_ASSERT_EQUAL_FLOAT(3.0f, r.update(0, 0, true));  // jumps to Start Bar
  TEST_ASSERT_FLOAT_WITHIN(1e-4, 6.0f, r.update(3000, 5, true));
  TEST_ASSERT_FLOAT_WITHIN(1e-4, 9.0f, r.update(6000, 8, true));
  TEST_ASSERT_FLOAT_WITHIN(1e-4, 9.0f, r.update(9000, 9, true));  // then holds End Bar
}

void test_end_at_time_moves_to_next_step() {
  Runner r;
  r.start(make({{2, 0, 5, kStepFlagEndAtTime}, {9, 0, 0, 0}}), 0);
  TEST_ASSERT_EQUAL_FLOAT(2.0f, r.update(4950, 2, true));
  TEST_ASSERT_EQUAL_FLOAT(9.0f, r.update(5000, 2, true));
  TEST_ASSERT_EQUAL_UINT8(1, r.stepIndex());
}

void test_end_at_bar_rising_within_tolerance() {
  Runner r;
  r.start(make({{9, 0, 0, kStepFlagEndAtBar}, {6, 0, 0, 0}}), 0);
  TEST_ASSERT_EQUAL_FLOAT(9.0f, r.update(0, 1, true));
  TEST_ASSERT_EQUAL_FLOAT(9.0f, r.update(1000, 8.7f, true));  // not yet
  TEST_ASSERT_EQUAL_FLOAT(6.0f, r.update(2000, 8.85f, true));  // within 0.2 bar
  TEST_ASSERT_EQUAL_UINT8(1, r.stepIndex());
}

void test_end_at_bar_falling() {
  // Second step drops from 9 to 4 bar: "reached" means coming down to it.
  Runner r;
  r.start(make({{9, 0, 1, kStepFlagEndAtTime}, {4, 0, 0, kStepFlagEndAtBar}, {7, 0, 0, 0}}), 0);
  r.update(0, 0, true);
  TEST_ASSERT_EQUAL_FLOAT(4.0f, r.update(1000, 9, true));  // step 2 starts at 9 bar
  TEST_ASSERT_EQUAL_FLOAT(4.0f, r.update(2000, 6, true));  // still above
  TEST_ASSERT_EQUAL_FLOAT(7.0f, r.update(3000, 4.1f, true));
}

void test_either_condition_ends_step() {
  const Profile p = make({{9, 0, 3, kStepFlagEndAtBar | kStepFlagEndAtTime}, {5, 0, 0, 0}});
  Runner byTime;
  byTime.start(p, 0);
  byTime.update(0, 0, true);
  TEST_ASSERT_EQUAL_FLOAT(5.0f, byTime.update(3000, 4, true));  // time first
  Runner byBar;
  byBar.start(p, 0);
  byBar.update(0, 0, true);
  TEST_ASSERT_EQUAL_FLOAT(5.0f, byBar.update(1000, 9, true));  // pressure first
}

void test_end_at_bar_waits_for_valid_pressure() {
  Runner r;
  r.start(make({{9, 0, 0, kStepFlagEndAtBar}, {6, 0, 0, 0}}), 0);
  TEST_ASSERT_EQUAL_FLOAT(9.0f, r.update(0, 0, false));
  TEST_ASSERT_EQUAL_FLOAT(9.0f, r.update(1000, 9, false));  // invalid reading never ends it
  TEST_ASSERT_EQUAL_FLOAT(6.0f, r.update(2000, 9, true));
}

void test_holds_last_end_bar_after_last_step() {
  Runner r;
  r.start(make({{3, 0, 2, kStepFlagEndAtTime}, {8, 4, 2, kStepFlagRamp | kStepFlagEndAtTime}}), 0);
  r.update(0, 0, true);
  r.update(2000, 3, true);  // -> step 2 (ramp 4 -> 8)
  TEST_ASSERT_FLOAT_WITHIN(1e-4, 6.0f, r.update(3000, 5, true));
  TEST_ASSERT_EQUAL_FLOAT(8.0f, r.update(4000, 8, true));  // last step ends
  TEST_ASSERT_TRUE(r.finished());
  TEST_ASSERT_EQUAL_FLOAT(8.0f, r.update(60000, 8, true));
  TEST_ASSERT_EQUAL_UINT8(1, r.stepIndex());
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_defaults);
  RUN_TEST(test_validate_rejects_bad_profiles);
  RUN_TEST(test_single_step_holds_end_bar);
  RUN_TEST(test_ramp_is_linear_from_start_bar);
  RUN_TEST(test_end_at_time_moves_to_next_step);
  RUN_TEST(test_end_at_bar_rising_within_tolerance);
  RUN_TEST(test_end_at_bar_falling);
  RUN_TEST(test_either_condition_ends_step);
  RUN_TEST(test_end_at_bar_waits_for_valid_pressure);
  RUN_TEST(test_holds_last_end_bar_after_last_step);
  return UNITY_END();
}
