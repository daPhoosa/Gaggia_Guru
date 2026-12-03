#pragma once
// ---------------------------------------------------------------------------
// Gaggia Guru - espresso machine control constants.
//
// "Default" values are the factory settings; the user can change them from the
// dashboard Settings page (saved in NVS). Everything else here is a fixed
// safety limit or timing constant and can only be changed by recompiling.
// ---------------------------------------------------------------------------

// ---- User-adjustable defaults ---------------------------------------------
#define DEFAULT_COFFEE_TEMP_C      93.0f   // brew water at the portafilter
// Brew Temp Offset: how much hotter the boiler thermocouple reads than the
// water at the portafilter. Coffee mode: PID target = coffee temp + offset and
// the dashboard shows thermocouple - offset. Steam / hot water ignore it.
#define DEFAULT_READY_BAND_C        4.0f   // coffee / steam light: on once within +/- this of the setpoint, off below setpoint - this
// While BREWING (pump running), the heater PID aims this much above the boiler
// target to make up for the cold water coming in. PID only: the shown target and
// the ready light keep using the Coffee setting.
#define BREW_TEMP_BIAS_C            1.0f
#define DEFAULT_BREW_TEMP_OFFSET_C 10.0f
#define DEFAULT_STEAM_TEMP_C      146.0f
#define DEFAULT_BREW_PRESSURE_BAR   6.0f

// Boiler temperature PID (output = heater duty 0-100 %). Tuned on the machine
// (2026-11-30, Ki 2026-12-03). D acts on the measurement (no kick on setpoint change).
#define DEFAULT_TEMP_KP           11.0f    // % per degC
#define DEFAULT_TEMP_KI            0.6f    // % per degC*s
#define DEFAULT_TEMP_KD           70.0f    // % per degC/s

// Brew pressure PID (output = pump power 0-100 %).
#define DEFAULT_PRESS_KP          40.0f    // % per bar
#define DEFAULT_PRESS_KI          40.0f    // % per bar*s
#define DEFAULT_PRESS_KD           0.0f    // % per bar/s
// Feed-forward, added to the PID output (0 = off). Heater: fixed duty for the
// boiler's steady heat loss, one for coffee mode, one for steam / hot water.
// Pump: % per bar of pressure target while brewing.
#define DEFAULT_TEMP_FF_BREW_PCT   1.0f    // %
#define DEFAULT_TEMP_FF_STEAM_PCT  3.0f    // %
#define DEFAULT_PRESS_FF_PCT_PER_BAR 12.0f // % per bar

// Dashboard graph time window (seconds of history shown).
#define DEFAULT_GRAPH_WINDOW_S     60.0f
// Dashboard graph temperature axis (fixed, °C). Brew to steam range; the
// SAFETY_MAX_TEMP_C trip point is above it and clipped at the top edge.
#define DEFAULT_GRAPH_TEMP_MIN_C   60.0f
#define DEFAULT_GRAPH_TEMP_MAX_C  150.0f
// Dashboard graph pressure axis (fixed, bar). Default = sensor full scale.
#define DEFAULT_GRAPH_PRESS_MIN_BAR  0.0f
#define DEFAULT_GRAPH_PRESS_MAX_BAR 12.0f
// Dashboard graph pressure line: 1 = always, 0 = only while brewing (with the target line).
#define DEFAULT_GRAPH_PRESS_ALWAYS   0.0f

// Allowed ranges for user settings (the API rejects values outside these).
#define LIMIT_COFFEE_TEMP_MIN      80.0f
#define LIMIT_COFFEE_TEMP_MAX     120.0f
#define LIMIT_BREW_TEMP_OFFSET_MIN -10.0f  // coffee max + offset max stays well below SAFETY_MAX_TEMP_C
#define LIMIT_BREW_TEMP_OFFSET_MAX  20.0f
#define LIMIT_READY_BAND_MIN        0.5f   // below this the ready light flickers with sensor noise
#define LIMIT_READY_BAND_MAX       10.0f
#define LIMIT_STEAM_TEMP_MIN      120.0f
#define LIMIT_STEAM_TEMP_MAX      150.0f   // keep well below SAFETY_MAX_TEMP_C
#define LIMIT_PRESSURE_MIN          1.0f
#define LIMIT_PRESSURE_MAX         11.0f
#define LIMIT_TEMP_FF_MAX        100.0f   // %
#define LIMIT_PRESS_FF_MAX        20.0f    // % per bar (x 11 bar max target)
#define LIMIT_GAIN_MAX           1000.0f
#define LIMIT_GRAPH_WINDOW_MIN     10.0f
#define LIMIT_GRAPH_WINDOW_MAX    600.0f
#define LIMIT_GRAPH_TEMP_MIN        0.0f   // both graph axis ends lie in this range
#define LIMIT_GRAPH_TEMP_MAX      200.0f
#define LIMIT_GRAPH_TEMP_SPAN_MIN  10.0f   // graphTempMaxC - graphTempMinC must be at least this
#define LIMIT_GRAPH_PRESS_MIN       0.0f   // both graph pressure axis ends lie in this range
#define LIMIT_GRAPH_PRESS_MAX      20.0f
#define LIMIT_GRAPH_PRESS_SPAN_MIN  1.0f   // graphPressMaxBar - graphPressMinBar must be at least this

// ---- Safety limits (fixed) --------------------------------------------------
// Hardware backstop: 165 C manual-reset high-limit thermostat + thermal fuse.
#define SAFETY_MAX_TEMP_C         155.0f   // boiler above this -> FAULT
#define SAFETY_MIN_VALID_TEMP_C     0.0f   // readings outside min..max are treated as bad
#define SAFETY_MAX_VALID_TEMP_C   250.0f
#define SAFETY_TC_FAIL_COUNT          5    // consecutive bad thermocouple reads -> FAULT

// Heater-circuit check: heater driven hard but temperature not rising means
// the high-limit has tripped, the fuse has blown, the element failed or the
// probe came loose. Not evaluated while the pump runs (cold water inflow).
#define HEAT_CHECK_MIN_DUTY        90.0f   // % duty that counts as "heating hard"
#define HEAT_CHECK_WINDOW_MS     120000UL  // must rise within this time...
#define HEAT_CHECK_MIN_RISE_C       2.0f   // ...by at least this much

// Pressure profiles (dashboard: Flat + PROFILE_COUNT editable; see pressure_profile.h).
#define PROFILE_COUNT                  3
#define PROFILE_MAX_STEPS              8
#define PROFILE_NAME_MAX              20     // bytes (UTF-8)
#define PROFILE_DEFAULT_BAR          6.0f    // default profile: one step, this pressure, no time limit
#define PROFILE_STEP_TIME_MAX_S    120.0f    // per step (the pump stops at PUMP_MAX_RUN_MS anyway)
#define PROFILE_REACHED_BAR          0.2f    // "reached End Bar" tolerance
#define PUMP_MAX_RUN_MS          120000UL  // pump stops; Coffee switch must be cycled

// Output test page (manual control). Starts only from IDLE with both switches
// off; ends on Stop, a switch turning on, a fault, an update, or no word from
// the page for TEST_TIMEOUT_MS. All safety checks keep running.
#define TEST_TIMEOUT_MS            5000UL  // test page must check in at least this often
#define TEST_HEATER_MAX_C   LIMIT_STEAM_TEMP_MAX  // manual heater held off above this (2 C hysteresis)
#define ZC_TIMEOUT_MS              1000UL  // pump demanded but no zero-cross -> FAULT
#define PRESSURE_FAULT_MS           500UL  // pressure sensor out of range while brewing -> FAULT

// ---- Sensors ----------------------------------------------------------------
// XDB401: 0.5-4.5 V = 0-12 bar (1.2 MPa) at a 5 V supply (ratiometric), through
// a 10k (top) / 10k (bottom) divider. Pin voltage = sensor voltage * 0.5.
#define PRESSURE_DIVIDER_RATIO     0.5f
#define PRESSURE_V_MIN              0.5f   // sensor output at 0 bar
#define PRESSURE_V_MAX              4.5f   // sensor output at full scale
#define PRESSURE_FULL_SCALE_BAR    12.0f
#define PRESSURE_V_VALID_LOW        0.35f  // below = disconnected / unpowered
#define PRESSURE_V_VALID_HIGH       4.75f  // above = shorted / wrong supply

// The pressure divider is read by the ADS1115 (PCB U3) on the I2C bus:
// AIN0 = pressure divider, AIN1 = 5 V rail through an identical divider. The
// sensor is ratiometric, so dividing by the measured supply cancels 5 V drift.
#define ADS1115_I2C_ADDR          0x48     // ADDR pin to GND
#define I2C_CLOCK_HZ           400000UL
#define PRESSURE_SUPPLY_NOMINAL_V   5.0f   // sensor is specified at this supply
#define PRESSURE_SUPPLY_MIN_V       4.5f   // measured supply outside this range:
#define PRESSURE_SUPPLY_MAX_V       5.5f   // ...no correction (measurement suspect)
#define PRESSURE_SUPPLY_PERIOD_MS  1000UL  // re-measure the 5 V rail this often
#define ADS_SPARE_PERIOD_MS         500UL  // read one spare input (AIN2 / AIN3) this often,
                                          // so each is read about once a second (IO Status page)

// ---- Timing -----------------------------------------------------------------
#define CONTROL_PERIOD_MS            50UL // control task tick
#define TC_READ_PERIOD_MS           200UL // MAX31855 converts in ~100 ms
#define TC_SPI_CLOCK_HZ         1000000UL // MAX31855 SPI clock (chip max 5 MHz); 32 bits = 32 us
#define TEMP_MEDIAN_WINDOW             1  // boiler temp median filter, odd number of samples (1 = off, as now). Runs
                                          // before the EMA: removes spikes up to N/2 samples long, delays a step by
                                          // N/2 samples (e.g. 0.4 s at 5, 200 ms samples).
#define TEMP_EMA_ALPHA               0.5f // boiler temp low-pass per sample, (0, 1], 1 = off (~0.29 s time constant at 0.5, 200 ms);
                                          // feeds PID, display, heater check. Over-temp trip uses the raw reading.
#define TEMP_D_EMA_ALPHA             0.3f // boiler PID: low-pass on the D term's rate of change, per PID update
                                          // (every 200 ms: ~1.9 s time constant at 0.1); (0, 1], 1 = off.
#define PRESS_MEDIAN_WINDOW            7  // pressure median filter, odd number of samples (1 = off), one per control
                                          // tick. Runs before the EMA: removes spikes up to N/2 samples long (3 at 7),
                                          // delays a step by N/2 ticks (0.15 s at 7, 50 ms ticks).
#define PRESS_EMA_ALPHA              0.1f // pressure low-pass per control tick (~0.47 s time constant at 0.1, 50 ms);
                                          // (0, 1], 1 = off. Feeds pressure PID, dashboard, IO Status.
#define PRESS_D_EMA_ALPHA            0.1f // pressure PID: same, per control tick (50 ms: ~0.47 s at 0.1).
#define TEMP_I_LIMIT_PCT           100.0f // boiler PID anti-windup band: I is limited so P + I + D stays within
                                          // +/- this % of heater power (FF not counted; held at 0 if P + D alone is
                                          // outside). E.g. P = +10 -> I from -60 to +40. Output still clamped 0-100 %.
#define PRESS_I_LIMIT_PCT           50.0f // pressure PID: same, % of pump power.
#define HEATER_WINDOW_MS           1000UL // time-proportioning window for the SSR
#define SWITCH_DEBOUNCE_TICKS          2  // consecutive equal samples to accept a switch change
#define CONTROL_WDT_TIMEOUT_S          3  // control task watchdog -> panic reboot (loads OFF)
