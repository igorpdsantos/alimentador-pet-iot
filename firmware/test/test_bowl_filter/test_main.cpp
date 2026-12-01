#include <unity.h>
#include "bowl_filter.h"

void setUp() {}
void tearDown() {}

void test_first_reading_is_shown() {
  BowlFilter f;
  TEST_ASSERT_TRUE(bowlFilterUpdate(f, 50.4, 3, 2));
  TEST_ASSERT_EQUAL_FLOAT(50.4, f.shown);
}

void test_noise_inside_band_keeps_value() {
  BowlFilter f;
  bowlFilterUpdate(f, 50, 3, 2);
  const double noise[] = {51.2, 48.5, 52.9, 47.3, 50.8};
  for (double g : noise) TEST_ASSERT_FALSE(bowlFilterUpdate(f, g, 3, 2));
  TEST_ASSERT_EQUAL_FLOAT(50, f.shown);
}

void test_real_change_needs_confirmation_and_uses_mean() {
  BowlFilter f;
  bowlFilterUpdate(f, 50, 3, 2);
  TEST_ASSERT_FALSE(bowlFilterUpdate(f, 30, 3, 2));  // uma leitura só não basta
  TEST_ASSERT_TRUE(bowlFilterUpdate(f, 31, 3, 2));
  TEST_ASSERT_EQUAL_FLOAT(30.5, f.shown);
}

void test_single_spike_is_ignored() {
  BowlFilter f;
  bowlFilterUpdate(f, 50, 3, 2);
  TEST_ASSERT_FALSE(bowlFilterUpdate(f, 80, 3, 2));  // pet apoiou a pata
  TEST_ASSERT_FALSE(bowlFilterUpdate(f, 50.5, 3, 2));
  TEST_ASSERT_FALSE(bowlFilterUpdate(f, 51, 3, 2));
  TEST_ASSERT_EQUAL_FLOAT(50, f.shown);
}

void test_inconsistent_outliers_restart_confirmation() {
  BowlFilter f;
  bowlFilterUpdate(f, 50, 3, 2);
  TEST_ASSERT_FALSE(bowlFilterUpdate(f, 80, 3, 2));
  TEST_ASSERT_FALSE(bowlFilterUpdate(f, 20, 3, 2));  // não bate com o 80: recomeça
  TEST_ASSERT_TRUE(bowlFilterUpdate(f, 21, 3, 2));
  TEST_ASSERT_EQUAL_FLOAT(20.5, f.shown);
}

void test_reset_shows_next_reading_directly() {
  BowlFilter f;
  bowlFilterUpdate(f, 50, 3, 2);
  bowlFilterReset(f);
  TEST_ASSERT_TRUE(bowlFilterUpdate(f, 70, 3, 2));
  TEST_ASSERT_EQUAL_FLOAT(70, f.shown);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_first_reading_is_shown);
  RUN_TEST(test_noise_inside_band_keeps_value);
  RUN_TEST(test_real_change_needs_confirmation_and_uses_mean);
  RUN_TEST(test_single_spike_is_ignored);
  RUN_TEST(test_inconsistent_outliers_restart_confirmation);
  RUN_TEST(test_reset_shows_next_reading_directly);
  return UNITY_END();
}
