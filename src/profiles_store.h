#pragma once
#include <Arduino.h>

#include "pressure_profile.h"

// Pressure profiles persisted in NVS (namespace "guru", key "profiles"),
// separate from the settings. Thread-safe: the web server writes, the control
// task reads a copy of the selected profile every tick.
namespace ProfileStore {

void begin();  // load from NVS (or defaults)

// Selected index (0 = Flat, 1..PROFILE_COUNT); for a profile, also copies it to `out`.
uint8_t selected(Profiles::Profile &out);

// Validate and store (RAM + NVS). On failure returns false, sets `error`, and nothing changes.
bool select(uint8_t index, String &error);
bool saveFromJson(uint8_t n, const String &json, String &error);  // n = 1..PROFILE_COUNT
bool reset(uint8_t n);                                              // back to the default profile

// {"selected":0,"flatBar":6,"limits":{...},"profiles":[{"name":"..","steps":[{..}]}]}
String json(float flatBar);

}  // namespace ProfileStore
