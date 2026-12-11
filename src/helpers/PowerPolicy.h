#pragma once

// Battery policy for unattended nodes: pure decision logic, no hardware access.
// Host-tested in test/test_power_policy.
//
//   mv >= eco            run 24/7
//   cutoff <= mv < eco   run, except during the nightly UTC window (needs a known clock)
//   mv < cutoff          hold until mv >= resume

#include <stdint.h>

#ifndef PWRMGT_ECO_HYST_MV
  #define PWRMGT_ECO_HYST_MV  100   // leave the eco tier only this far above eco_mv
#endif

// Any time before this is the unset default of a volatile clock (Jun 2025).
#define PWRMGT_CLOCK_KNOWN_FLOOR  1750000000UL

enum PowerState : uint8_t { PWR_RUN_FULL, PWR_RUN_ECO, PWR_HOLD_NIGHT, PWR_HOLD_LOW };

struct PowerPolicyCfg {
  uint16_t cutoff_mv;    // 0 = policy disabled
  uint16_t resume_mv;
  uint16_t eco_mv;
  uint16_t night_start;  // minutes of day, UTC
  uint16_t night_end;    // == night_start: no night window
};

inline bool powerIsHold(PowerState s) { return s >= PWR_HOLD_NIGHT; }

inline bool powerClockKnown(uint32_t utc) { return utc >= PWRMGT_CLOCK_KNOWN_FLOOR; }

inline bool powerInWindow(uint32_t utc, uint16_t start, uint16_t end) {
  uint16_t m = (uint16_t)((utc % 86400UL) / 60);
  if (start < end) return m >= start && m < end;
  return start > end && (m >= start || m < end);   // wraps midnight; equal = off
}

// Bounds keep a mistyped setting (it can arrive over the mesh) from parking the node:
// the battery protector trips at 2.8 V, so a cutoff below 2900 leaves no margin; resume and
// eco + hysteresis must be voltages a charged pack actually reaches; and a night window
// longer than 12 hours is refused.
inline bool powerCfgValid(const PowerPolicyCfg& c) {
  if (c.night_start >= 1440 || c.night_end >= 1440) return false;
  if ((c.night_end + 1440 - c.night_start) % 1440 > 720) return false;
  if (c.cutoff_mv == 0) return true;
  return c.cutoff_mv >= 2900 && c.cutoff_mv <= 3400
      && c.resume_mv >= c.cutoff_mv + 50 && c.resume_mv <= 3700
      && c.eco_mv >= c.resume_mv && c.eco_mv <= 4000;
}

// prev supplies the hysteresis. Whoever ends a hold must pass the same prev that the boot
// after it will pass, so that the node it reboots into does not hold again:
// PWR_HOLD_LOW for a low-battery hold or a cold boot, PWR_RUN_ECO for a night hold.
inline PowerState powerEvaluate(uint16_t mv, bool external, uint32_t utc,
                                const PowerPolicyCfg& c, PowerState prev) {
  // fail open: disabled, on external power, or an implausible ADC reading
  if (c.cutoff_mv == 0 || external || mv <= 1000) return PWR_RUN_FULL;
  if (mv < (prev == PWR_HOLD_LOW ? c.resume_mv : c.cutoff_mv)) return PWR_HOLD_LOW;
  if (mv >= c.eco_mv + (prev == PWR_RUN_FULL ? 0 : PWRMGT_ECO_HYST_MV)) return PWR_RUN_FULL;
  if (powerClockKnown(utc) && powerInWindow(utc, c.night_start, c.night_end)) return PWR_HOLD_NIGHT;
  return PWR_RUN_ECO;
}
