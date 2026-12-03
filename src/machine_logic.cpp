#include "machine_logic.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace Machine {

namespace {
bool isPumpState(State s) { return s == State::Brewing || s == State::HotWater; }
bool isSteamState(State s) { return s == State::Steam || s == State::HotWater; }
}  // namespace

const char *stateName(State s) {
  switch (s) {
    case State::Idle: return "IDLE";
    case State::Brewing: return "BREWING";
    case State::Steam: return "STEAM";
    case State::HotWater: return "HOT_WATER";
    case State::Fault: return "FAULT";
    case State::Inhibited: return "INHIBITED";
    case State::Test: return "TEST";
  }
  return "?";
}

void Logic::begin(uint32_t nowMs, bool coffeeSwRaw, bool steamSwRaw, uint32_t zeroCrossCount) {
  *this = Logic();
  coffeeSw_ = coffeeSwRaw;  // start from the real positions
  steamSw_ = steamSwRaw;
  coffeeArmed_ = false;     // must see Coffee OFF before brewing
  st_.state = State::Idle;
  st_.coffeeSwitch = coffeeSw_;
  st_.steamSwitch = steamSw_;
  tempPid_.setOutputLimits(0, 100);
  pressPid_.setOutputLimits(0, 100);
  static_assert(TEMP_D_EMA_ALPHA > 0 && TEMP_D_EMA_ALPHA <= 1, "TEMP_D_EMA_ALPHA must be in (0, 1]");
  static_assert(PRESS_D_EMA_ALPHA > 0 && PRESS_D_EMA_ALPHA <= 1, "PRESS_D_EMA_ALPHA must be in (0, 1]");
  static_assert(TEMP_I_LIMIT_PCT >= 0 && TEMP_I_LIMIT_PCT <= 100, "TEMP_I_LIMIT_PCT must be 0-100");
  static_assert(PRESS_I_LIMIT_PCT >= 0 && PRESS_I_LIMIT_PCT <= 100, "PRESS_I_LIMIT_PCT must be 0-100");
  tempPid_.setIntegralLimit(TEMP_I_LIMIT_PCT);
  pressPid_.setIntegralLimit(PRESS_I_LIMIT_PCT);
  tempPid_.setDFilter(TEMP_D_EMA_ALPHA);
  pressPid_.setDFilter(PRESS_D_EMA_ALPHA);
  heaterWindowStart_ = hzWindowStart_ = nowMs;
  hzZcStart_ = zeroCrossCount;
  lastTcMs_ = nowMs - TC_READ_PERIOD_MS;  // first tick reads the thermocouple
}

void Logic::setFault(const char *fmt, ...) {
  if (faulted_) return;  // keep the first cause
  faulted_ = true;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(st_.fault, sizeof(st_.fault), fmt, ap);
  va_end(ap);
}

void Logic::debounce(bool raw, bool &state, uint8_t &cnt) {
  if (raw == state) {
    cnt = 0;
  } else if (++cnt >= SWITCH_DEBOUNCE_TICKS) {
    state = raw;
    cnt = 0;
  }
}

// Whether TEST may start or continue this tick. Faults and firmware updates
// are handled by the state selection (they take priority).
bool Logic::testAllowed(const Inputs &in) {
  const char *why = nullptr;
  if (!in.testWanted) {
    if (st_.state == State::Test) why = "Stopped";
  } else if (coffeeSw_ || steamSw_) {
    why = st_.state == State::Test ? "Coffee or Steam switch turned on" : "Turn the Coffee and Steam switches off first";
  } else if (st_.state == State::Test && in.testIdleMs > TEST_TIMEOUT_MS) {
    why = "Test page connection lost";
  } else if (st_.state != State::Test && st_.state != State::Idle) {
    why = "Machine is not idle";
  } else {
    return true;
  }
  if (why) snprintf(st_.testEnd, sizeof(st_.testEnd), "%s", why);
  return false;
}

Outputs Logic::tick(const Inputs &in, const MachineSettings &cfg) {
  const uint32_t now = in.nowMs;
  constexpr float dtTick = CONTROL_PERIOD_MS / 1000.0f;

  // --- inputs ---
  debounce(in.coffeeSwRaw, coffeeSw_, coffeeCnt_);
  debounce(in.steamSwRaw, steamSw_, steamCnt_);
  st_.coffeeSwitch = coffeeSw_;
  st_.steamSwitch = steamSw_;

  bool newTemp = false;
  float tempDt = 0;
  if (in.tcSampled) {
    lastTcMs_ = now;
    if (in.tc.ok) {
      tcFails_ = 0;
      tempDt = st_.tempValid ? (now - lastTcOkMs_) / 1000.0f : 0;
      lastTcOkMs_ = now;
      // Median (drops short spikes), then low-pass. Both restart on the first
      // sample or after the sensor recovers, so they don't hold stale values.
      if (!st_.tempValid) tempMedian_.reset();
      const float med = tempMedian_.add(in.tc.tempC);
      st_.tempC = st_.tempValid ? st_.tempC + TEMP_EMA_ALPHA * (med - st_.tempC) : med;
      st_.tempRawC = in.tc.tempC;
      st_.tempValid = true;
      newTemp = true;
    } else if (++tcFails_ >= SAFETY_TC_FAIL_COUNT) {
      tcFails_ = SAFETY_TC_FAIL_COUNT;  // no wrap-around
      st_.tempValid = false;
      setFault("Temperature sensor: %s", in.tc.error ? in.tc.error : "read failed");
    }
  }

  static_assert(PRESS_EMA_ALPHA > 0 && PRESS_EMA_ALPHA <= 1, "PRESS_EMA_ALPHA must be in (0, 1]");
  const Sensors::PressureReading &pr = in.pressure;
  if (pr.ok) {
    // Smooth the pin voltage, then convert: one smoothed value feeds the PID,
    // the dashboard and the IO Status page. Median first (drops short spikes),
    // then the EMA (pump pulsation).
    if (pressBad_) pressMedian_.reset();  // don't mix in samples from before the bad patch
    const float med = pressMedian_.add(pr.pinMv);
    pressPinMvFilt_ = pressPrimed_ ? pressPinMvFilt_ + PRESS_EMA_ALPHA * (med - pressPinMvFilt_) : med;
    pressPrimed_ = true;
    pressScale_ = pr.supplyScale;
    pressBad_ = false;
  } else if (!pressBad_) {
    pressBad_ = true;
    pressBadSinceMs_ = now;
  }
  st_.pressureValid = pr.ok && pressPrimed_;
  st_.pressureBar = Sensors::pressureBarFromPinMv(pressPinMvFilt_, pressScale_);
  if (pr.supplyV > 0) st_.pressureSupplyV = pr.supplyV;
  // Out of range: show the live sample, not a stale smoothed value.
  st_.pressurePinMv = st_.pressureValid ? static_cast<uint16_t>(lroundf(pressPinMvFilt_)) : pr.pinMv;

  if (now - hzWindowStart_ >= 1000) {
    st_.mainsHz = (in.zeroCrossCount - hzZcStart_) / 2.0f * 1000.0f / (now - hzWindowStart_);
    hzZcStart_ = in.zeroCrossCount;
    hzWindowStart_ = now;
  }

  // --- Coffee switch arming / pump run-time limit ---
  // (TEST keeps the Coffee switch disarmed, so leaving TEST with it on can't
  // start a shot; TEST handles its own pump limit below.)
  if (!coffeeSw_ && st_.state != State::Test) {
    coffeeArmed_ = true;
    st_.pumpTimedOut = false;
  }
  if (st_.state != State::Test && pumpRunning_ && now - pumpStartMs_ >= PUMP_MAX_RUN_MS) st_.pumpTimedOut = true;
  const bool coffeeActive = coffeeSw_ && coffeeArmed_ && !st_.pumpTimedOut;
  st_.waitSwitchCycle = coffeeSw_ && !coffeeActive;

  // --- state selection ---
  State next;
  if (in.inhibited) next = State::Inhibited;
  else if (faulted_) next = State::Fault;
  else if (testAllowed(in)) next = State::Test;
  else if (steamSw_) next = coffeeActive ? State::HotWater : State::Steam;
  else next = coffeeActive ? State::Brewing : State::Idle;

  // --- state entry / exit ---
  if (next != st_.state) {
    if (next == State::Test) {
      st_.testEnd[0] = '\0';
      testPumpStopped_ = false;
      coffeeArmed_ = false;
    }
    if (st_.state == State::Test) {
      if (next == State::Fault) snprintf(st_.testEnd, sizeof(st_.testEnd), "Fault");
      else if (next == State::Inhibited) snprintf(st_.testEnd, sizeof(st_.testEnd), "Firmware update / reboot");
      pumpRunning_ = false;
      tempPid_.reset();
      st_.testPumpTimedOut = st_.testHeaterCapped = false;
    }
    if (next == State::Brewing) {
      pressPid_.reset();
      shotStartMs_ = now;
      profileRunning_ = in.profile != nullptr && in.profileIndex > 0;
      st_.profile = profileRunning_ ? in.profileIndex : 0;
      if (profileRunning_) profileRunner_.start(*in.profile, now);
    }
    if (isPumpState(next) && !pumpRunning_) {
      pumpRunning_ = true;
      pumpStartMs_ = now;
    }
    if (!isPumpState(next)) pumpRunning_ = false;
    if (next == State::Fault || next == State::Inhibited) tempPid_.reset();
    if (next == State::Inhibited) coffeeArmed_ = false;  // no surprise brew if the update is aborted
    st_.state = next;
  }
  if (st_.state == State::Brewing) st_.shotMs = now - shotStartMs_;

  // TEST pump: runs while asked for, stops after PUMP_MAX_RUN_MS until toggled off.
  if (st_.state == State::Test) {
    const bool want = in.testCmd.pump && in.testCmd.pumpPct > 0;
    if (!want) testPumpStopped_ = false;
    if (want && !testPumpStopped_) {
      if (!pumpRunning_) {
        pumpRunning_ = true;
        pumpStartMs_ = now;
      } else if (now - pumpStartMs_ >= PUMP_MAX_RUN_MS) {
        testPumpStopped_ = true;
        pumpRunning_ = false;
      }
    } else {
      pumpRunning_ = false;
    }
    st_.testPumpTimedOut = testPumpStopped_;
  }

  // Coffee mode: the user target is the water at the portafilter, which runs
  // brewTempOffsetC cooler than the thermocouple. Steam / hot water: no offset.
  // Safety checks below always use the thermocouple directly.
  const bool steamMode = isSteamState(st_.state);
  st_.setpointC = steamMode ? cfg.steamTempC : cfg.coffeeTempC;
  st_.tempOffsetC = steamMode ? 0 : cfg.brewTempOffsetC;
  st_.boilerSetpointC = st_.setpointC + st_.tempOffsetC;
  st_.pidTargetC = st_.boilerSetpointC + (st_.state == State::Brewing ? BREW_TEMP_BIAS_C : 0.0f);
  if (st_.state == State::Brewing) {
    st_.pressureTargetBar = profileRunning_ ? profileRunner_.update(now, st_.pressureBar, st_.pressureValid)
                                            : cfg.brewPressureBar;
    st_.profileStep = profileRunning_ ? profileRunner_.stepIndex() + 1 : 0;
    st_.profileSteps = profileRunning_ ? profileRunner_.stepCount() : 0;
  } else {
    profileRunning_ = false;
    st_.pressureTargetBar = 0;
    st_.profile = in.profile != nullptr ? in.profileIndex : 0;
    st_.profileStep = st_.profileSteps = 0;
  }

  // --- safety checks (only while controlling) ---
  if (st_.state != State::Fault && st_.state != State::Inhibited) {
    // Raw reading, so the filter adds no delay to the trip.
    if (st_.tempValid && st_.tempRawC > SAFETY_MAX_TEMP_C) {
      setFault(st_.heaterDuty <= 0 ? "Boiler over-temperature (%.1f C) with heater off - heater SSR may be shorted"
                                   : "Boiler over-temperature (%.1f C)",
               st_.tempRawC);
    }
    // Window restarts at each pump start, so a stale Z-C age from idle doesn't trip instantly.
    if (pumpRunning_ && in.msSinceZeroCross > ZC_TIMEOUT_MS && now - pumpStartMs_ > ZC_TIMEOUT_MS) {
      setFault("No zero-cross signal from the pump dimmer (check Z-C wiring / dimmer power)");
    }
    if (st_.state == State::Brewing && pressBad_ && now - pressBadSinceMs_ >= PRESSURE_FAULT_MS) {
      if (pr.error) setFault("Pressure sensor: %s", pr.error);
      else setFault("Pressure sensor out of range (%.2f V at sensor) - check wiring and 5 V supply", pr.sensorV);
    }
    // Heater-circuit check: hard heating with no pump flow must raise the temperature.
    if (st_.tempValid && st_.heaterDuty >= HEAT_CHECK_MIN_DUTY && !pumpRunning_) {
      if (!heatCheckActive_) {
        heatCheckActive_ = true;
        heatCheckStartMs_ = now;
        heatCheckStartTemp_ = st_.tempC;
      } else if (now - heatCheckStartMs_ >= HEAT_CHECK_WINDOW_MS) {
        if (st_.tempC - heatCheckStartTemp_ < HEAT_CHECK_MIN_RISE_C) {
          setFault("Boiler not heating (%.1f C after %lu s at full power) - check the 165 C high-limit "
                   "thermostat (manual reset), thermal fuse, heater and probe mounting",
                   st_.tempC, (unsigned long)(HEAT_CHECK_WINDOW_MS / 1000));
        }
        heatCheckStartMs_ = now;
        heatCheckStartTemp_ = st_.tempC;
      }
    } else {
      heatCheckActive_ = false;
    }
    if (faulted_) {
      if (st_.state == State::Test) {
        snprintf(st_.testEnd, sizeof(st_.testEnd), "Fault");
        st_.testPumpTimedOut = st_.testHeaterCapped = false;
      }
      st_.state = State::Fault;
      pumpRunning_ = false;
      tempPid_.reset();
    }
  }

  // --- outputs ---
  if (st_.state == State::Fault || st_.state == State::Inhibited) {
    st_.heaterDuty = 0;
    st_.pumpPower = 0;
    st_.heaterOn = st_.valveOn = false;
    const bool blink = st_.state == State::Fault && (now / 500) % 2;
    st_.coffeeLight = st_.steamLight = blink;
    readyLatched_ = false;
  } else if (st_.state == State::Test) {
    // Manual outputs. The safety checks above still ran this tick.
    const TestCommand &t = in.testCmd;
    // Heater cap with 2 C hysteresis on the filtered temperature, so noise
    // can't chatter the SSR; the over-temperature trip still uses the raw reading.
    if (!st_.tempValid || st_.tempC > TEST_HEATER_MAX_C) st_.testHeaterCapped = true;
    else if (st_.tempC < TEST_HEATER_MAX_C - 2.0f) st_.testHeaterCapped = false;
    st_.heaterOn = t.heater && !st_.testHeaterCapped;
    st_.heaterDuty = st_.heaterOn ? 100.0f : 0.0f;
    st_.pumpPower = pumpRunning_ ? (t.pumpPct > 100 ? 100 : t.pumpPct) : 0;
    st_.valveOn = t.valve;
    st_.coffeeLight = t.coffeeLight;
    st_.steamLight = t.steamLight;
    readyLatched_ = false;
  } else {
    // Heater: PID on each new temperature sample, time-proportioned onto the SSR.
    tempPid_.setGains(cfg.tempKp, cfg.tempKi, cfg.tempKd);
    if (!st_.tempValid) {
      st_.heaterDuty = 0;
    } else if (newTemp) {
      st_.heaterDuty = tempPid_.update(st_.pidTargetC, st_.tempC, tempDt > 0 ? tempDt : TC_READ_PERIOD_MS / 1000.0f,
                                       isSteamState(st_.state) ? cfg.tempFfSteamPct : cfg.tempFfBrewPct);
    }
    if (now - heaterWindowStart_ >= HEATER_WINDOW_MS) heaterWindowStart_ = now;
    st_.heaterOn = (now - heaterWindowStart_) < static_cast<uint32_t>(st_.heaterDuty * (HEATER_WINDOW_MS / 100.0f));

    // Pump and valve.
    if (st_.state == State::Brewing) {
      pressPid_.setGains(cfg.pressKp, cfg.pressKi, cfg.pressKd);
      st_.pumpPower = static_cast<uint8_t>(lroundf(pressPid_.update(st_.pressureTargetBar, st_.pressureBar, dtTick,
                                                                       cfg.pressFfPctPerBar * st_.pressureTargetBar)));
    } else {
      st_.pumpPower = st_.state == State::HotWater ? 100 : 0;
    }
    st_.valveOn = st_.state == State::Brewing;

    // Ready lights: on once the temp has come within +/- cfg.readyBandC of the
    // active target, then stay on while it is above the lower edge of the band
    // (overshoot doesn't turn it off, but a boiler still hot from steaming
    // doesn't light the Coffee light until it has cooled into the band).
    const bool steam = isSteamState(st_.state);
    if (!st_.tempValid || st_.tempC < st_.boilerSetpointC - cfg.readyBandC || steam != readySteam_ ||
        st_.boilerSetpointC != readyTargetC_)
      readyLatched_ = false;
    if (st_.tempValid && fabsf(st_.tempC - st_.boilerSetpointC) <= cfg.readyBandC) {
      readyLatched_ = true;
      readySteam_ = steam;
      readyTargetC_ = st_.boilerSetpointC;
    }
    const bool ready = readyLatched_;
    st_.coffeeLight = ready && !isSteamState(st_.state);
    st_.steamLight = ready && isSteamState(st_.state);
  }

  const bool normal = st_.state != State::Fault && st_.state != State::Inhibited && st_.state != State::Test;
  st_.tempPid = {normal && st_.tempValid, tempPid_.ff(), tempPid_.p(), tempPid_.i(), tempPid_.d(), tempPid_.output()};
  st_.pressPid = {normal && st_.state == State::Brewing, pressPid_.ff(), pressPid_.p(), pressPid_.i(), pressPid_.d(),
                  pressPid_.output()};

  return Outputs{st_.heaterOn, st_.valveOn, st_.pumpPower, st_.coffeeLight, st_.steamLight};
}

}  // namespace Machine
