#pragma once

// Runtime battery policy for unattended nRF52 nodes (see helpers/PowerPolicy.h for the rules).
// A board opts in by owning one of these and calling begin() from attachDynamicPrefs(),
// tick() from loop() and handleCommand() from its own handleCommand().
//
// A "hold" is a timed low-power wait in System ON, not SYSTEMOFF: every minute it re-reads
// the battery and the clock, and reboots when the policy says run. The watchdog keeps
// running throughout, so a hold that stops waking resets the node.

#include <Arduino.h>
#include <SPI.h>
#include <nrf_sdm.h>
#include <Mesh.h>
#include <helpers/NRF52Board.h>
#include <helpers/KeyValueStore.h>
#include <helpers/PowerPolicy.h>

#define PWRMGT_CHECK_SECS   60
#define PWRMGT_HOLD_VOTES   3     // consecutive low readings before holding, to ride out TX sag

class NRF52PowerPolicy {
  NRF52Board& _board;
  mesh::RTCClock& _clock;
  KeyValueStore* _prefs = NULL;
  PowerPolicyCfg _cfg = { 3000, 3100, 3600, 0, 0 };
  PowerState _state = PWR_HOLD_LOW;   // so that boot has to reach resume_mv
  bool _first = true;
  uint8_t _votes = 0;
  TickType_t _last_check = 0;
  uint16_t _fake_mv = 0;              // test override, RAM only
  TickType_t _fake_start = 0, _fake_ticks = 0;

  // RTOS ticks, not millis(): millis() does not wrap at 2^32 on this core
  static bool elapsed(TickType_t since, TickType_t ticks) { return (TickType_t)(xTaskGetTickCount() - since) >= ticks; }

  bool faking() { return _fake_mv && !elapsed(_fake_start, _fake_ticks); }
  uint16_t battMilliVolts() { return faking() ? _fake_mv : _board.getBattMilliVolts(); }
  bool external() { return !faking() && _board.isExternalPowered(); }
  PowerState evaluate(PowerState prev) {
    return powerEvaluate(battMilliVolts(), external(), _clock.getCurrentTime(), _cfg, prev);
  }

  void save() {
    char v[40];
    snprintf(v, sizeof(v), "%u,%u,%u,%u,%u", _cfg.cutoff_mv, _cfg.resume_mv, _cfg.eco_mv, _cfg.night_start, _cfg.night_end);
    if (_prefs) _prefs->setByKey("pwr", v);
  }

  void hold(PowerState why) {
    Serial.println(why == PWR_HOLD_LOW ? "PWRMGT: hold (low battery)" : "PWRMGT: hold (night)");
    _board.shutdownPeripherals();              // radio asleep, GPS off, serial flushed
    SPI.end();                                 // SPIM3 keeps drawing current unless uninitialised
    if (NRF_UARTE0->ENABLE) Serial1.end();     // left on by the GPS probe; end() hangs if never begun
    if (why == PWR_HOLD_LOW) NRF_POWER->GPREGRET2 = SHUTDOWN_REASON_LOW_VOLTAGE;   // read back at next boot

    for (;;) {
      for (uint8_t i = 0; i < PWRMGT_CHECK_SECS / 10; i++) {
        delay(10000);                          // tickless idle: the CPU sleeps
        _board.feedWatchdogTimer();
      }
      _clock.tick();
      // Same thresholds as at boot, so the node we reboot into does not hold again.
      if (!powerIsHold(evaluate(PWR_HOLD_LOW))) _board.reboot();
    }
  }

public:
  NRF52PowerPolicy(NRF52Board& board, mesh::RTCClock& clock) : _board(board), _clock(clock) { }

  void begin(KeyValueStore* prefs) {
    _prefs = prefs;
    char v[40] = { 0 };
    unsigned c, r, e, ns, ne;
    if (_prefs && _prefs->getByKey("pwr", v, sizeof(v) - 1) && sscanf(v, "%u,%u,%u,%u,%u", &c, &r, &e, &ns, &ne) == 5) {
      PowerPolicyCfg cfg = { (uint16_t)c, (uint16_t)r, (uint16_t)e, (uint16_t)ns, (uint16_t)ne };
      if (powerCfgValid(cfg)) _cfg = cfg;
    }
  }

  void tick() {
    if (!_first && !elapsed(_last_check, PWRMGT_CHECK_SECS * configTICK_RATE_HZ)) return;
    _last_check = xTaskGetTickCount();

    uint8_t sd_enabled = 0;
    sd_softdevice_is_enabled(&sd_enabled);
    if (sd_enabled) return;                    // an OTA update is in progress

    PowerState s = evaluate(_state);
    bool at_boot = _first;
    _first = false;
    if (!powerIsHold(s)) { _state = s; _votes = 0; return; }
    if (at_boot || ++_votes >= PWRMGT_HOLD_VOTES) hold(s);   // does not return
  }

  bool handleCommand(const char* command, uint32_t sender_timestamp, char* reply) {
    unsigned a, b, c;
    if (strcmp(command, "get pwrmgt.volts") == 0) {
      sprintf(reply, "> %u,%u,%u", _cfg.cutoff_mv, _cfg.resume_mv, _cfg.eco_mv);
    } else if (memcmp(command, "set pwrmgt.volts ", 17) == 0) {
      PowerPolicyCfg cfg = _cfg;
      int n = sscanf(&command[17], "%u %u %u", &a, &b, &c);
      bool ok = false;
      if (n == 3 && a <= 5000 && b <= 5000 && c <= 5000) {
        cfg.cutoff_mv = a; cfg.resume_mv = b; cfg.eco_mv = c;
        ok = powerCfgValid(cfg);
      } else if (n == 1 && a == 0) {           // "set pwrmgt.volts 0" disables the policy
        cfg.cutoff_mv = 0;
        ok = true;
      }
      if (ok) {
        _cfg = cfg; save();
        strcpy(reply, "OK");
      } else {
        strcpy(reply, "Error: <cutoff> <resume> <eco> in mV: cutoff 2900-3400 (0=off), resume>=cutoff+50, eco>=resume");
      }
    } else if (strcmp(command, "get pwrmgt.night") == 0) {
      if (_cfg.night_start == _cfg.night_end) strcpy(reply, "> off");
      else sprintf(reply, "> %02u%02u %02u%02u UTC", _cfg.night_start / 60, _cfg.night_start % 60, _cfg.night_end / 60, _cfg.night_end % 60);
    } else if (memcmp(command, "set pwrmgt.night ", 17) == 0) {
      if (sscanf(&command[17], "%u %u", &a, &b) == 2 && a / 100 < 24 && a % 100 < 60 && b / 100 < 24 && b % 100 < 60) {
        _cfg.night_start = a / 100 * 60 + a % 100;
        _cfg.night_end = b / 100 * 60 + b % 100;
        save();
        strcpy(reply, "OK");
      } else {
        strcpy(reply, "Error: <HHMM> <HHMM> in UTC (equal = off)");
      }
    } else if (strcmp(command, "get pwrmgt.state") == 0) {
      sprintf(reply, "> %s, %u mV%s, clock %s, ext %s",
          _cfg.cutoff_mv == 0 ? "off" : _state == PWR_RUN_ECO ? "run-eco" : "run-full",
          battMilliVolts(), faking() ? " (fake)" : "",
          powerClockKnown(_clock.getCurrentTime()) ? "known" : "unknown", external() ? "yes" : "no");
    } else if (memcmp(command, "set pwrmgt.fake ", 16) == 0) {
      // Testing aid: pretend to be on battery at <mV> for <secs>. Serial console only.
      if (sender_timestamp != 0) {
        strcpy(reply, "Error: serial console only");
      } else if (sscanf(&command[16], "%u %u", &a, &b) == 2 && a <= 5000 && b <= 3600) {
        _fake_mv = a; _fake_start = xTaskGetTickCount(); _fake_ticks = b * configTICK_RATE_HZ;
        strcpy(reply, "OK");
      } else {
        strcpy(reply, "Error: <mV> <secs up to 3600>");
      }
    } else {
      return false;
    }
    return true;
  }
};
