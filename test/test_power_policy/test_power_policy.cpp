#include <gtest/gtest.h>
#include "helpers/PowerPolicy.h"

static const PowerPolicyCfg CFG = {3000, 3100, 3600, 4 * 60, 11 * 60};   // night 04:00-11:00 UTC
static const uint32_t DAY = 1800000000UL - (1800000000UL % 86400UL);       // a known-clock midnight
static const uint32_t NOON = DAY + 12 * 3600, NIGHT = DAY + 5 * 3600;

TEST(PowerPolicy, FailsOpen) {
  PowerPolicyCfg off = CFG; off.cutoff_mv = 0;
  EXPECT_EQ(PWR_RUN_FULL, powerEvaluate(2500, false, NIGHT, off, PWR_RUN_ECO));   // disabled
  EXPECT_EQ(PWR_RUN_FULL, powerEvaluate(2500, true, NIGHT, CFG, PWR_HOLD_LOW));   // external power
  EXPECT_EQ(PWR_RUN_FULL, powerEvaluate(0, false, NIGHT, CFG, PWR_RUN_ECO));      // ADC glitch
  EXPECT_EQ(PWR_RUN_FULL, powerEvaluate(1000, false, NIGHT, CFG, PWR_RUN_ECO));
}

TEST(PowerPolicy, CutoffAndResume) {
  EXPECT_EQ(PWR_HOLD_LOW, powerEvaluate(2999, false, NOON, CFG, PWR_RUN_ECO));
  EXPECT_EQ(PWR_RUN_ECO,  powerEvaluate(3000, false, NOON, CFG, PWR_RUN_ECO));
  EXPECT_EQ(PWR_HOLD_LOW, powerEvaluate(3099, false, NOON, CFG, PWR_HOLD_LOW));  // still holding
  EXPECT_EQ(PWR_RUN_ECO,  powerEvaluate(3100, false, NOON, CFG, PWR_HOLD_LOW));
}

TEST(PowerPolicy, EcoTierHysteresis) {
  EXPECT_EQ(PWR_RUN_FULL, powerEvaluate(3600, false, NIGHT, CFG, PWR_RUN_FULL));
  EXPECT_EQ(PWR_HOLD_NIGHT, powerEvaluate(3599, false, NIGHT, CFG, PWR_RUN_FULL));
  EXPECT_EQ(PWR_RUN_ECO,  powerEvaluate(3699, false, NOON, CFG, PWR_RUN_ECO));
  EXPECT_EQ(PWR_RUN_FULL, powerEvaluate(3700, false, NOON, CFG, PWR_RUN_ECO));
  EXPECT_EQ(PWR_RUN_FULL, powerEvaluate(3700, false, NIGHT, CFG, PWR_HOLD_LOW));  // boot / leaving a hold
}

TEST(PowerPolicy, NightOnlyInEcoTierWithKnownClock) {
  EXPECT_EQ(PWR_HOLD_NIGHT, powerEvaluate(3500, false, NIGHT, CFG, PWR_RUN_ECO));
  EXPECT_EQ(PWR_RUN_ECO,    powerEvaluate(3500, false, NOON, CFG, PWR_RUN_ECO));
  EXPECT_EQ(PWR_RUN_FULL,   powerEvaluate(4000, false, NIGHT, CFG, PWR_RUN_FULL));
  // unknown clock (the 2024 reset default, at 05:00 UTC): never a night hold
  uint32_t unset = 1715770351UL - (1715770351UL % 86400UL) + 5 * 3600;
  EXPECT_FALSE(powerClockKnown(unset));
  EXPECT_EQ(PWR_RUN_ECO, powerEvaluate(3500, false, unset, CFG, PWR_RUN_ECO));
  // a night hold ends at the window end, and at once on external power
  EXPECT_EQ(PWR_HOLD_NIGHT, powerEvaluate(3500, false, DAY + 11 * 3600 - 1, CFG, PWR_HOLD_LOW));
  EXPECT_EQ(PWR_RUN_ECO,    powerEvaluate(3500, false, DAY + 11 * 3600, CFG, PWR_HOLD_LOW));
  EXPECT_EQ(PWR_RUN_FULL,   powerEvaluate(3500, true, NIGHT, CFG, PWR_HOLD_LOW));
}

TEST(PowerPolicy, Window) {
  EXPECT_TRUE(powerInWindow(DAY + 4 * 3600, 240, 660));
  EXPECT_FALSE(powerInWindow(DAY + 4 * 3600 - 1, 240, 660));
  EXPECT_FALSE(powerInWindow(DAY + 11 * 3600, 240, 660));
  EXPECT_TRUE(powerInWindow(DAY + 23 * 3600, 22 * 60, 6 * 60));   // wraps midnight
  EXPECT_TRUE(powerInWindow(DAY + 3600, 22 * 60, 6 * 60));
  EXPECT_FALSE(powerInWindow(DAY + 12 * 3600, 22 * 60, 6 * 60));
  EXPECT_FALSE(powerInWindow(DAY + 5 * 3600, 300, 300));           // equal = off
}

TEST(PowerPolicy, ConfigBounds) {
  EXPECT_TRUE(powerCfgValid(CFG));
  PowerPolicyCfg c = CFG; c.cutoff_mv = 0; c.resume_mv = 0; c.eco_mv = 0;
  EXPECT_TRUE(powerCfgValid(c));                                    // disabled
  c = CFG; c.cutoff_mv = 2899; EXPECT_FALSE(powerCfgValid(c));      // too close to the 2.8 V protector
  c = CFG; c.resume_mv = 3049; EXPECT_FALSE(powerCfgValid(c));
  c = CFG; c.eco_mv = 3099;    EXPECT_FALSE(powerCfgValid(c));
  c = CFG; c.night_end = 1440; EXPECT_FALSE(powerCfgValid(c));
  // settings that would park the node: unreachable resume or eco, or a night longer than 12 h
  c = CFG; c.resume_mv = 3701; c.eco_mv = 3800; EXPECT_FALSE(powerCfgValid(c));
  c = CFG; c.eco_mv = 4001;    EXPECT_FALSE(powerCfgValid(c));
  c = CFG; c.night_start = 1; c.night_end = 0;        EXPECT_FALSE(powerCfgValid(c));   // 23 h 59 min
  c = CFG; c.night_start = 22 * 60; c.night_end = 10 * 60; EXPECT_TRUE(powerCfgValid(c));   // 12 h, wrapping
  c = CFG; c.cutoff_mv = 3400; c.resume_mv = 3700; c.eco_mv = 4000; EXPECT_TRUE(powerCfgValid(c));
}

TEST(PowerPolicy, NightHoldEndsOnEcoThresholds) {
  // In the cutoff..resume band a night hold must end at the window end, not wait for resume_mv.
  // The firmware evaluates a night hold, and the boot after it, with prev = PWR_RUN_ECO.
  EXPECT_EQ(PWR_HOLD_NIGHT, powerEvaluate(3050, false, NIGHT, CFG, PWR_RUN_ECO));
  EXPECT_EQ(PWR_RUN_ECO,    powerEvaluate(3050, false, DAY + 11 * 3600, CFG, PWR_RUN_ECO));
  EXPECT_EQ(PWR_HOLD_LOW,   powerEvaluate(3050, false, DAY + 11 * 3600, CFG, PWR_HOLD_LOW));   // a low hold still needs resume
  EXPECT_EQ(PWR_HOLD_LOW,   powerEvaluate(2999, false, NIGHT, CFG, PWR_RUN_ECO));              // low battery outranks night
}

TEST(PowerPolicy, AHoldDecidedWhileRunningIsStillAHoldOnceHolding) {
  // tick() decides with prev = FULL or ECO; the hold loop then re-evaluates with prev =
  // HOLD_LOW (low battery) or RUN_ECO (night). If those ever disagreed for the same inputs
  // the node would bounce: hold, reboot, run, hold.
  const PowerState running[] = { PWR_RUN_FULL, PWR_RUN_ECO };
  for (uint16_t mv = 2800; mv <= 4300; mv++) {
    for (uint32_t t = DAY; t < DAY + 86400; t += 600) {
      for (PowerState prev : running) {
        PowerState s = powerEvaluate(mv, false, t, CFG, prev);
        if (!powerIsHold(s)) continue;
        PowerState in_hold = powerEvaluate(mv, false, t, CFG, s == PWR_HOLD_LOW ? PWR_HOLD_LOW : PWR_RUN_ECO);
        ASSERT_EQ(s, in_hold) << "mv=" << mv << " t=" << t << " prev=" << (int)prev;
      }
    }
  }
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
