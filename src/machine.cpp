#include "machine.h"

#include <ArduinoJson.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>

#include "io_pins.h"
#include "profiles_store.h"
#include "pump.h"
#include "sensors.h"
#include "settings.h"

namespace {

using Machine::State;

// ---- shared with other tasks ----------------------------------------------
portMUX_TYPE statusLock = portMUX_INITIALIZER_UNLOCKED;
Machine::Status shared{};               // published copy, guarded by statusLock
volatile bool inhibited = false;
char inhibitReason[32] = "";            // guarded by statusLock
Machine::TickStats tickStats{};         // guarded by statusLock

// Output test page request, guarded by statusLock. The web task writes it; the
// control task passes it to Logic and drops it when TEST ends or is refused.
struct TestRequest {
  bool wanted;
  uint32_t session;     // changes on every start, so a stale page can't drive a new session
  uint32_t lastSeenMs;  // last start / update from the page
  Machine::TestCommand cmd;
};
TestRequest testReq{};
uint32_t testSessions = 0;

// ---- control-task private state -------------------------------------------
Machine::Logic logic;

void writeLoads(bool heater, bool valve, uint8_t pump, bool coffeeLight, bool steamLight) {
  digitalWrite(PIN_HEATER_SSR, heater);
  digitalWrite(PIN_VALVE_SSR, valve);
  Pump::setPower(pump);
  digitalWrite(PIN_COFFEE_LIGHT, coffeeLight);
  digitalWrite(PIN_STEAM_LIGHT, steamLight);
}

void allLoadsOff() { writeLoads(false, false, 0, false, false); }

// ---- one control tick: read hardware -> Logic::tick -> drive loads ----------
void tick() {
  const uint32_t now = millis();

  Machine::Inputs in{};
  in.nowMs = now;
  in.coffeeSwRaw = digitalRead(PIN_COFFEE_SW) == HIGH;
  in.steamSwRaw = digitalRead(PIN_STEAM_SW) == HIGH;
  in.tcSampled = logic.tcDue(now);
  if (in.tcSampled) in.tc = Sensors::readThermocouple();
  in.pressure = Sensors::readPressure();
  Sensors::sampleSpareInputs();  // AIN2 / AIN3, for the IO Status page only
  in.msSinceZeroCross = Pump::msSinceZeroCross();
  in.zeroCrossCount = Pump::zeroCrossCount();
  in.inhibited = inhibited;
  portENTER_CRITICAL(&statusLock);
  const TestRequest req = testReq;
  portEXIT_CRITICAL(&statusLock);
  in.testWanted = req.wanted;
  in.testIdleMs = req.wanted ? now - req.lastSeenMs : 0;
  in.testCmd = req.cmd;
  static Profiles::Profile profile;  // control task only; Logic copies it when a shot starts
  in.profileIndex = ProfileStore::selected(profile);
  in.profile = in.profileIndex ? &profile : nullptr;

  const State before = logic.status().state;
  const bool timedOutBefore = logic.status().pumpTimedOut;

  const Machine::Outputs out = logic.tick(in, Settings::get());
  writeLoads(out.heater, out.valve, out.pump, out.coffeeLight, out.steamLight);

  const Machine::Status &st = logic.status();
  if (st.state != before) {
    Serial.printf("[Machine] %s -> %s\n", Machine::stateName(before), Machine::stateName(st.state));
    if (st.state == State::Fault) Serial.printf("[Machine] FAULT: %s\n", st.fault);
    if (before == State::Test) Serial.printf("[Machine] Output test ended: %s\n", st.testEnd);
  }
  // TEST ended or was refused: drop the request so it can't restart by itself.
  if (req.wanted && st.state != State::Test) {
    portENTER_CRITICAL(&statusLock);
    if (testReq.session == req.session) testReq.wanted = false;
    portEXIT_CRITICAL(&statusLock);
  }
  if (st.pumpTimedOut && !timedOutBefore)
    Serial.println("[Machine] Pump run-time limit reached; cycle the Coffee switch");

  // --- publish ---
  portENTER_CRITICAL(&statusLock);
  shared = st;
  strlcpy(shared.inhibitReason, inhibitReason, sizeof(shared.inhibitReason));
  portEXIT_CRITICAL(&statusLock);
}

void controlTask(void *) {
  esp_task_wdt_add(nullptr);
  TickType_t last = xTaskGetTickCount();
  constexpr uint32_t kStatsTicks = 1000 / CONTROL_PERIOD_MS;  // publish timing once a second
  // Boot (Wi-Fi start, NVS / flash writes) can stall a tick for hundreds of ms; drop
  // that from the worst-ever figure once, so it shows steady-state behaviour.
  constexpr uint32_t kPeakSettleMs = 10000;
  bool peakSettled = false;
  uint64_t sumUs = 0;
  uint32_t maxUs = 0, peakUs = 0, peakAtS = 0, n = 0;
  for (;;) {
    vTaskDelayUntil(&last, pdMS_TO_TICKS(CONTROL_PERIOD_MS));
    esp_task_wdt_reset();
    if (!peakSettled && millis() >= kPeakSettleMs) {
      peakSettled = true;
      peakUs = 0;
    }
    const int64_t t0 = esp_timer_get_time();
    tick();
    // Wall time, so it includes any time the task was preempted mid-tick.
    const uint32_t us = static_cast<uint32_t>(esp_timer_get_time() - t0);
    sumUs += us;
    if (us > maxUs) maxUs = us;
    if (us > peakUs) {
      peakUs = us;
      peakAtS = static_cast<uint32_t>(t0 / 1000000);
    }
    if (++n >= kStatsTicks) {
      portENTER_CRITICAL(&statusLock);
      tickStats = {static_cast<uint32_t>(sumUs / n), maxUs, peakUs, peakAtS};
      portEXIT_CRITICAL(&statusLock);
      sumUs = 0;
      maxUs = n = 0;
    }
  }
}

}  // namespace

namespace Machine {

void safeOutputs() {
  const int pins[] = {PIN_HEATER_SSR, PIN_VALVE_SSR, PIN_PUMP_PSM, PIN_COFFEE_LIGHT, PIN_STEAM_LIGHT};
  for (int p : pins) {
    digitalWrite(p, LOW);
    pinMode(p, OUTPUT);
    digitalWrite(p, LOW);
  }
}

void begin() {
  safeOutputs();
  Settings::begin();
  ProfileStore::begin();
  Sensors::beginThermocouple();
  Sensors::beginPressure();
  pinMode(PIN_COFFEE_SW, INPUT_PULLDOWN);
  pinMode(PIN_STEAM_SW, INPUT_PULLDOWN);
  Pump::begin();

  const bool coffeeOn = digitalRead(PIN_COFFEE_SW) == HIGH;
  logic.begin(millis(), coffeeOn, digitalRead(PIN_STEAM_SW) == HIGH, Pump::zeroCrossCount());
  if (coffeeOn) Serial.println("[Machine] Coffee switch is ON at startup - turn it off to arm the pump");

  esp_task_wdt_init(CONTROL_WDT_TIMEOUT_S, true);  // panic + reboot if the control task stalls
  xTaskCreatePinnedToCore(controlTask, "control", 4096, nullptr, 5, nullptr, 1);
  Serial.println("[Machine] Control task started");
}

void inhibit(const char *reason) {
  portENTER_CRITICAL(&statusLock);
  strlcpy(inhibitReason, reason ? reason : "", sizeof(inhibitReason));
  portEXIT_CRITICAL(&statusLock);
  inhibited = true;
  allLoadsOff();  // immediately; the control task keeps them off from its next tick
  Serial.printf("[Machine] Loads inhibited: %s\n", reason ? reason : "");
}

void release() {
  inhibited = false;
  portENTER_CRITICAL(&statusLock);
  inhibitReason[0] = '\0';
  portEXIT_CRITICAL(&statusLock);
  Serial.println("[Machine] Loads released");
}

uint32_t testStart(String &error) {
  const Status s = status();
  if (s.state == State::Fault) error = "Machine fault - power-cycle to clear";
  else if (s.state == State::Inhibited) error = "Firmware update / reboot in progress";
  else if (s.coffeeSwitch || s.steamSwitch) error = "Turn the Coffee and Steam switches off first";
  else if (s.state != State::Idle && s.state != State::Test) error = "Machine is not idle";
  if (!error.isEmpty()) return 0;
  portENTER_CRITICAL(&statusLock);
  testReq.wanted = true;
  if (++testSessions == 0) ++testSessions;  // 0 means "no session"
  testReq.session = testSessions;
  testReq.lastSeenMs = millis();
  testReq.cmd = TestCommand{false, false, false, false, false, 100};  // everything off
  const uint32_t session = testReq.session;
  portEXIT_CRITICAL(&statusLock);
  Serial.println("[Machine] Output test requested");
  return session;
}

bool testUpdate(uint32_t session, const TestCommand &cmd, String &error) {
  portENTER_CRITICAL(&statusLock);
  const bool ok = testReq.wanted && session == testReq.session;
  if (ok) {
    testReq.cmd = cmd;
    testReq.lastSeenMs = millis();
  }
  portEXIT_CRITICAL(&statusLock);
  if (!ok) {
    const Status s = status();
    error = s.testEnd[0] ? s.testEnd : "Output test is not running";
  }
  return ok;
}

void testStop() {
  portENTER_CRITICAL(&statusLock);
  testReq.wanted = false;
  portEXIT_CRITICAL(&statusLock);
}

TickStats tickStats() {
  portENTER_CRITICAL(&statusLock);
  TickStats t = ::tickStats;
  portEXIT_CRITICAL(&statusLock);
  return t;
}

Status status() {
  portENTER_CRITICAL(&statusLock);
  Status s = shared;
  portEXIT_CRITICAL(&statusLock);
  return s;
}

String json() {
  Status s = status();
  JsonDocument doc;
  doc["type"] = "machine";
  doc["state"] = stateName(s.state);
  // temp / setpoint are relative to the user target (coffee mode: water at the
  // portafilter); boilerTemp / boilerSetpoint are the thermocouple values.
  if (s.tempValid) {
    doc["temp"] = serialized(String(Machine::displayTempC(s), 2));
    doc["boilerTemp"] = serialized(String(s.tempC, 2));
  } else {
    doc["temp"] = nullptr;
    doc["boilerTemp"] = nullptr;
  }
  doc["setpoint"] = s.setpointC;
  doc["boilerSetpoint"] = s.boilerSetpointC;
  doc["tempOffset"] = s.tempOffsetC;
  if (s.pressureValid) doc["pressure"] = serialized(String(s.pressureBar, 2));
  else doc["pressure"] = nullptr;
  doc["pressureTarget"] = s.pressureTargetBar;
  doc["profile"] = s.profile;  // 0 = Flat; while brewing, the one running
  if (s.profileSteps) {
    doc["profileStep"] = s.profileStep;
    doc["profileSteps"] = s.profileSteps;
  }
  if (s.pressureSupplyV > 0) doc["supplyV"] = serialized(String(s.pressureSupplyV, 2));  // measured 5 V rail
  doc["heaterDuty"] = serialized(String(s.heaterDuty, 1));
  doc["pump"] = s.pumpPower;
  doc["heater"] = s.heaterOn;
  doc["valve"] = s.valveOn;
  doc["coffeeLight"] = s.coffeeLight;
  doc["steamLight"] = s.steamLight;
  doc["coffeeSw"] = s.coffeeSwitch;
  doc["steamSw"] = s.steamSwitch;
  doc["waitSwitchCycle"] = s.waitSwitchCycle;
  doc["pumpTimedOut"] = s.pumpTimedOut;
  doc["shotMs"] = s.shotMs;
  doc["mainsHz"] = serialized(String(s.mainsHz, 1));
  // PID terms (% of output) for the Settings page; null while that PID isn't running.
  auto pid = [&doc](const char *key, const PidTerms &t) {
    if (!t.active) {
      doc[key] = nullptr;
      return;
    }
    JsonObject o = doc[key].to<JsonObject>();
    o["ff"] = serialized(String(t.ff, 1));
    o["p"] = serialized(String(t.p, 1));
    o["i"] = serialized(String(t.i, 1));
    o["d"] = serialized(String(t.d, 1));
    o["out"] = serialized(String(t.output, 1));
  };
  pid("tempPid", s.tempPid);
  pid("pressPid", s.pressPid);
  if (s.state == State::Test) {
    doc["testPumpTimedOut"] = s.testPumpTimedOut;
    doc["testHeaterCapped"] = s.testHeaterCapped;
  }
  if (s.testEnd[0]) doc["testEnd"] = s.testEnd;
  if (s.fault[0]) doc["fault"] = s.fault;
  if (s.inhibitReason[0]) doc["inhibit"] = s.inhibitReason;
  String out;
  serializeJson(doc, out);
  return out;
}

}  // namespace Machine
