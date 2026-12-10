#pragma once

#include <Mesh.h>
#include <Arduino.h>

// Wall clock for nRF52 boards without an RTC chip. Like VolatileRTCClock, but the time
// survives warm resets (soft, watchdog, pin) in the .noinit section that
// boards/nrf52840_s140_v7.ld places at the start of RAM. Still lost when power is removed.
// Counts RTOS ticks rather than millis(), which wraps after about 48.5 days on this core.
class RetainedRTCClock : public mesh::RTCClock {
  struct Saved { uint32_t secs, inv; };
  static Saved& saved() { static Saved s __attribute__((section(".noinit"))); return s; }

  uint32_t base_time;
  uint64_t ticks;
  TickType_t prev;

  void save() { Saved& s = saved(); s.secs = getCurrentTime(); s.inv = ~s.secs; }
public:
  RetainedRTCClock() : base_time(1715770351), ticks(0), prev(xTaskGetTickCount()) {   // 15 May 2024, as VolatileRTCClock
    if (saved().inv == ~saved().secs) base_time = saved().secs;
  }
  uint32_t getCurrentTime() override { return base_time + (uint32_t)(ticks / configTICK_RATE_HZ); }
  void setCurrentTime(uint32_t time) override { base_time = time; ticks = 0; prev = xTaskGetTickCount(); save(); }

  void tick() override {
    TickType_t now = xTaskGetTickCount();
    ticks += (TickType_t)(now - prev);
    prev = now;
    save();   // every tick: a watchdog reset gives no chance to save first
  }
};
