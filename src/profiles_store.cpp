#include "profiles_store.h"

#include <ArduinoJson.h>
#include <Preferences.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace ProfileStore {
namespace {

using Profiles::Profile;
using Profiles::Set;
using Profiles::Step;

constexpr uint16_t kVersion = 1;  // bump when Profiles::Set layout changes

struct Stored {
  uint16_t version;
  Set s;
};

Set current;
SemaphoreHandle_t mutex = nullptr;

Set snapshot() {
  xSemaphoreTake(mutex, portMAX_DELAY);
  Set s = current;
  xSemaphoreGive(mutex);
  return s;
}

// Validate, swap in, then write NVS outside the lock (the control task reads every tick).
bool store(const Set &s, String &error) {
  char err[80];
  if (!Profiles::validate(s, err, sizeof(err))) {
    error = err;
    return false;
  }
  xSemaphoreTake(mutex, portMAX_DELAY);
  current = s;
  xSemaphoreGive(mutex);
  Stored st{kVersion, s};
  Preferences p;
  p.begin("guru", false);
  p.putBytes("profiles", &st, sizeof(st));
  p.end();
  return true;
}

}  // namespace

void begin() {
  mutex = xSemaphoreCreateMutex();
  current = Profiles::defaults();
  Stored st;
  Preferences p;
  p.begin("guru", true);
  const bool ok = p.getBytesLength("profiles") == sizeof(st) && p.getBytes("profiles", &st, sizeof(st)) == sizeof(st);
  p.end();
  char err[80];
  if (ok && st.version == kVersion && Profiles::validate(st.s, err, sizeof(err))) {
    current = st.s;
    Serial.println("[Profiles] Loaded from NVS");
  } else {
    Serial.println("[Profiles] Using defaults");
  }
}

uint8_t selected(Profile &out) {
  xSemaphoreTake(mutex, portMAX_DELAY);
  const uint8_t i = current.selected;
  if (i > 0) out = current.profiles[i - 1];
  xSemaphoreGive(mutex);
  return i;
}

bool select(uint8_t index, String &error) {
  if (index > PROFILE_COUNT) {
    error = "Unknown profile";
    return false;
  }
  Set s = snapshot();
  if (s.selected == index) return true;
  s.selected = index;
  return store(s, error);
}

bool saveFromJson(uint8_t n, const String &json, String &error) {
  if (n < 1 || n > PROFILE_COUNT) {
    error = "Unknown profile";
    return false;
  }
  JsonDocument doc;
  if (deserializeJson(doc, json)) {
    error = "Profile data is not valid JSON";
    return false;
  }
  Profile p{};
  const char *name = doc["name"] | "";
  if (strlen(name) > PROFILE_NAME_MAX) {
    error = "Name is too long (20 characters at most)";
    return false;
  }
  strlcpy(p.name, name, sizeof(p.name));
  JsonArrayConst steps = doc["steps"].as<JsonArrayConst>();
  if (steps.size() < 1 || steps.size() > PROFILE_MAX_STEPS) {
    error = "A profile needs 1 to 8 steps";
    return false;
  }
  for (JsonObjectConst js : steps) {
    Step &st = p.steps[p.stepCount++];
    st.endBar = js["endBar"] | NAN;
    st.startBar = js["startBar"] | 0.0f;
    st.timeS = js["timeS"] | 0.0f;
    st.flags = (js["ramp"] | false ? Profiles::kStepFlagRamp : 0) |
               (js["endAtBar"] | false ? Profiles::kStepFlagEndAtBar : 0) |
               (js["endAtTime"] | false ? Profiles::kStepFlagEndAtTime : 0);
  }
  Set s = snapshot();
  s.profiles[n - 1] = p;
  if (!store(s, error)) return false;
  Serial.printf("[Profiles] Saved profile %u \"%s\" (%u steps)\n", n, p.name, p.stepCount);
  return true;
}

bool reset(uint8_t n) {
  if (n < 1 || n > PROFILE_COUNT) return false;
  Set s = snapshot();
  s.profiles[n - 1] = Profiles::defaultProfile(n);
  String unused;
  return store(s, unused);
}

String json(float flatBar) {
  const Set s = snapshot();
  JsonDocument doc;
  doc["selected"] = s.selected;
  doc["flatBar"] = flatBar;
  JsonObject lim = doc["limits"].to<JsonObject>();
  lim["steps"] = PROFILE_MAX_STEPS;
  lim["name"] = PROFILE_NAME_MAX;
  lim["barMax"] = LIMIT_PRESSURE_MAX;
  lim["timeMax"] = PROFILE_STEP_TIME_MAX_S;
  lim["reachedBar"] = PROFILE_REACHED_BAR;
  JsonArray arr = doc["profiles"].to<JsonArray>();
  for (const Profile &p : s.profiles) {
    JsonObject o = arr.add<JsonObject>();
    o["name"] = p.name;
    JsonArray steps = o["steps"].to<JsonArray>();
    for (uint8_t i = 0; i < p.stepCount; ++i) {
      const Step &st = p.steps[i];
      JsonObject j = steps.add<JsonObject>();
      j["endBar"] = st.endBar;
      j["startBar"] = st.startBar;
      j["timeS"] = st.timeS;
      j["ramp"] = (st.flags & Profiles::kStepFlagRamp) != 0;
      j["endAtBar"] = (st.flags & Profiles::kStepFlagEndAtBar) != 0;
      j["endAtTime"] = (st.flags & Profiles::kStepFlagEndAtTime) != 0;
    }
  }
  String out;
  serializeJson(doc, out);
  return out;
}

}  // namespace ProfileStore
