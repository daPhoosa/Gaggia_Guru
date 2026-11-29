#include <unity.h>

#include "pid.h"

void setUp() {}
void tearDown() {}

static Pid make(float kp, float ki, float kd) {
  Pid p;
  p.setGains(kp, ki, kd);
  p.setOutputLimits(0, 100);
  return p;
}

void test_proportional_only() {
  Pid p = make(2, 0, 0);
  TEST_ASSERT_FLOAT_WITHIN(1e-4, 20.0f, p.update(100, 90, 0.1f));  // 2 * 10
}

void test_output_clamped_to_limits() {
  Pid p = make(10, 0, 0);
  TEST_ASSERT_EQUAL_FLOAT(100.0f, p.update(100, 50, 0.1f));  // 500 -> 100
  TEST_ASSERT_EQUAL_FLOAT(0.0f, p.update(100, 150, 0.1f));   // -500 -> 0
}

void test_terms_reported() {
  Pid p = make(2, 1, 4);
  p.update(100, 90, 1.0f);                       // P 20, I 10, D 0 (first update)
  const float out = p.update(100, 92, 1.0f);     // P 16, I 18, D -4 * 2 / 1 = -8
  TEST_ASSERT_FLOAT_WITHIN(1e-4, 16.0f, p.p());
  TEST_ASSERT_FLOAT_WITHIN(1e-4, 18.0f, p.i());
  TEST_ASSERT_FLOAT_WITHIN(1e-4, -8.0f, p.d());
  TEST_ASSERT_FLOAT_WITHIN(1e-4, 26.0f, out);
  TEST_ASSERT_EQUAL_FLOAT(out, p.output());
  p.reset();
  TEST_ASSERT_EQUAL_FLOAT(0.0f, p.p());
  TEST_ASSERT_EQUAL_FLOAT(0.0f, p.i());
  TEST_ASSERT_EQUAL_FLOAT(0.0f, p.d());
  TEST_ASSERT_EQUAL_FLOAT(0.0f, p.output());
}

void test_feed_forward_added_and_clamped() {
  Pid p = make(2, 0, 0);
  TEST_ASSERT_FLOAT_WITHIN(1e-4, 35.0f, p.update(100, 90, 0.1f, 15));  // 15 + 2 * 10
  TEST_ASSERT_FLOAT_WITHIN(1e-4, 15.0f, p.ff());
  TEST_ASSERT_EQUAL_FLOAT(100.0f, p.update(100, 90, 0.1f, 95));         // clamped
}

void test_feed_forward_limits_integral() {
  // With FF covering most of the output, the integral can't push past the limit...
  Pid p = make(0, 1, 0);
  for (int i = 0; i < 1000; ++i) p.update(100, 0, 1.0f, 80);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 20.0f, p.i());
  // ...and it can go negative to take back a too-large FF.
  Pid q = make(0, 1, 0);
  for (int i = 0; i < 1000; ++i) q.update(100, 200, 1.0f, 30);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, -30.0f, q.i());
  TEST_ASSERT_EQUAL_FLOAT(0.0f, q.output());
}

// Band rule: P + I + D kept within +/- L, FF not counted.
void test_integral_band_follows_p() {
  // Below target, P = +10 (Kp 1, error 10): I from -30 to +10.
  Pid p = make(1, 1, 0);
  p.setIntegralLimit(20);
  for (int i = 0; i < 1000; ++i) p.update(100, 90, 1.0f);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 10.0f, p.i());
  // Above target, P = -10: I goes negative, down to -10 (P + I = -20).
  for (int i = 0; i < 1000; ++i) p.update(100, 110, 1.0f);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, -10.0f, p.i());
  TEST_ASSERT_EQUAL_FLOAT(0.0f, p.output());  // output still clamped at 0 %
}

void test_integral_band_ignores_ff() {
  // FF = 50 doesn't use up the band: with P = -10 the I term still reaches -10.
  Pid p = make(1, 1, 0);
  p.setIntegralLimit(20);
  for (int i = 0; i < 1000; ++i) p.update(100, 110, 1.0f, 50);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, -10.0f, p.i());
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 30.0f, p.output());  // 50 - 10 - 10
}

void test_integral_band_holds_zero_when_p_outside() {
  // Warm-up: P = +90 is past the +20 band, so I stays at 0 (not forced negative).
  Pid p = make(9, 1, 0);
  p.setIntegralLimit(20);
  for (int i = 0; i < 100; ++i) p.update(100, 90, 1.0f);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, p.i());
  TEST_ASSERT_EQUAL_FLOAT(90.0f, p.output());
}

void test_d_filter_smooths_rate() {
  Pid p = make(0, 0, 10);
  p.setDFilter(0.5f);
  p.setOutputLimits(-100, 100);                                 // let a negative D show in the output
  p.update(0, 0, 1.0f);                                         // primes, no D
  TEST_ASSERT_FLOAT_WITHIN(1e-4, -5.0f, p.update(0, 1, 1.0f));  // rate 1 -> filtered 0.5 -> D -5
  TEST_ASSERT_FLOAT_WITHIN(1e-4, -5.0f, p.d());
  p.update(0, 2, 1.0f);                                         // rate 1 -> filtered 0.75 -> D -7.5
  TEST_ASSERT_FLOAT_WITHIN(1e-4, -7.5f, p.d());
  p.update(0, 2, 1.0f);                                         // rate 0 -> filtered 0.375
  TEST_ASSERT_FLOAT_WITHIN(1e-4, -3.75f, p.d());
  p.reset();
  p.update(0, 5, 1.0f);
  p.update(0, 5, 1.0f);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, p.d());  // reset clears the filter
}

void test_integral_accumulates() {
  Pid p = make(0, 1, 0);
  float out = 0;
  for (int i = 0; i < 10; ++i) out = p.update(10, 5, 0.5f);  // 1 * 5 * 0.5 * 10
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 25.0f, out);
}

void test_anti_windup_recovers_quickly() {
  // Long saturation must not build a huge integral...
  Pid p = make(1, 1, 0);
  for (int i = 0; i < 1000; ++i) p.update(100, 0, 1.0f);
  // ...so once the measurement passes the setpoint the output drops at once.
  TEST_ASSERT_EQUAL_FLOAT(0.0f, p.update(100, 200, 1.0f));
  // and the integral can't sit beyond the upper limit either
  Pid q = make(0, 1, 0);
  for (int i = 0; i < 1000; ++i) q.update(100, 0, 1.0f);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 100.0f, q.update(100, 0, 1.0f));
  TEST_ASSERT_TRUE(q.update(0, 1, 1.0f) < 100.0f);
}

void test_derivative_on_measurement_no_setpoint_kick() {
  Pid p = make(0, 0, 10);
  p.setOutputLimits(-1000, 1000);
  p.update(50, 50, 0.1f);
  // Setpoint jumps, measurement constant: no derivative kick.
  TEST_ASSERT_EQUAL_FLOAT(0.0f, p.update(100, 50, 0.1f));
  // Measurement rising 1 per 0.1 s -> D = -10 * 10 = -100.
  TEST_ASSERT_FLOAT_WITHIN(1e-3, -100.0f, p.update(100, 51, 0.1f));
}

void test_first_update_has_no_derivative() {
  Pid p = make(0, 0, 10);
  p.setOutputLimits(-1000, 1000);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, p.update(0, 80, 0.1f));
}

void test_zero_dt_returns_last_output() {
  Pid p = make(2, 0, 0);
  float a = p.update(100, 90, 0.1f);
  TEST_ASSERT_EQUAL_FLOAT(a, p.update(100, 0, 0.0f));
}

void test_reset_clears_integral() {
  Pid p = make(0, 1, 0);
  for (int i = 0; i < 10; ++i) p.update(10, 0, 1.0f);
  p.reset();
  TEST_ASSERT_FLOAT_WITHIN(1e-4, 1.0f, p.update(10, 9, 1.0f));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_proportional_only);
  RUN_TEST(test_output_clamped_to_limits);
  RUN_TEST(test_terms_reported);
  RUN_TEST(test_feed_forward_added_and_clamped);
  RUN_TEST(test_feed_forward_limits_integral);
  RUN_TEST(test_integral_band_follows_p);
  RUN_TEST(test_integral_band_ignores_ff);
  RUN_TEST(test_integral_band_holds_zero_when_p_outside);
  RUN_TEST(test_d_filter_smooths_rate);
  RUN_TEST(test_integral_accumulates);
  RUN_TEST(test_anti_windup_recovers_quickly);
  RUN_TEST(test_derivative_on_measurement_no_setpoint_kick);
  RUN_TEST(test_first_update_has_no_derivative);
  RUN_TEST(test_zero_dt_returns_last_output);
  RUN_TEST(test_reset_clears_integral);
  return UNITY_END();
}
