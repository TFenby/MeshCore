#pragma once

#include <Mesh.h>
#include <Arduino.h>
#include <nrf_sdm.h>

// Times before this (Jun 2025) are an unset clock still counting up from its default.
// They are never restored, so an unset clock cannot creep into looking set.
#define RETAINED_CLOCK_MIN  1750000000UL

// Wall clock for nRF52 boards without an RTC chip. Like VolatileRTCClock, but the time
// survives warm resets (soft, watchdog, pin) in the .noinit section that
// boards/nrf52840_s140_v7.ld places at the start of RAM. Lost once power has been off long
// enough for RAM to decay; a brown-out short enough to leave RAM intact keeps it.
// Counts RTOS ticks rather than millis(), which wraps after about 48.5 days on this core.
class RetainedRTCClock : public mesh::RTCClock {
  struct Saved { uint32_t secs, inv; };
  static Saved& saved() { static Saved s __attribute__((section(".noinit"))); return s; }

  uint32_t base_time;
  uint64_t ticks;
  TickType_t prev;

  void save() {
    uint32_t now = getCurrentTime();
    Saved& s = saved();
    if (s.secs == now && s.inv == ~now) return;   // once a second is enough
    // .noinit lies just below the RAM base handed to the SoftDevice, which write-protects
    // everything under it while enabled (during `start ota`). Leave it alone then.
    uint8_t sd_enabled = 0;
    sd_softdevice_is_enabled(&sd_enabled);
    if (sd_enabled) return;
    s.secs = now; s.inv = ~now;
  }
public:
  RetainedRTCClock() : base_time(1715770351), ticks(0), prev(xTaskGetTickCount()) {   // 15 May 2024, as VolatileRTCClock
    // The inverse copy is the whole validity check: decayed or never-written RAM will not match it.
    const Saved& s = saved();
    if (s.inv == ~s.secs && s.secs >= RETAINED_CLOCK_MIN) base_time = s.secs;
  }
  uint32_t getCurrentTime() override { return base_time + (uint32_t)(ticks / configTICK_RATE_HZ); }
  void setCurrentTime(uint32_t time) override { base_time = time; ticks = 0; prev = xTaskGetTickCount(); save(); }

  void tick() override {
    TickType_t now = xTaskGetTickCount();
    ticks += (TickType_t)(now - prev);
    prev = now;
    save();   // on every tick, since a watchdog reset gives no chance to save first
  }
};
