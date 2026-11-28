#pragma once
// Brew pressure profiles (plain data + logic, no Arduino headers).
//
// The dashboard picks one of four: Flat (the brewPressureBar setting, like
// before) or one of PROFILE_COUNT editable profiles. A profile is a list of
// steps run in order from the start of the shot:
//   - target = End Bar, or with "Start Bar" ticked, jumps to Start Bar and
//     ramps linearly to End Bar over the step's Time;
//   - the step ends when the pressure reaches End Bar (within
//     PROFILE_REACHED_BAR) and/or when Time is up, whichever comes first among
//     the ticked conditions; with neither ticked it never ends;
//   - after the last step ends, its End Bar is held until the shot ends.
// Persisted by profiles_store.cpp; run by Machine::Logic while BREWING.
#include <stddef.h>
#include <stdint.h>

#include "machine_config.h"

namespace Profiles {

constexpr uint8_t kStepFlagRamp = 1;       // has a Start Bar, ramps to End Bar over timeS
constexpr uint8_t kStepFlagEndAtBar = 2;   // step ends when pressure reaches End Bar
constexpr uint8_t kStepFlagEndAtTime = 4;  // step ends when timeS is up

struct Step {
  float endBar;
  float startBar;  // used with kStepFlagRamp
  float timeS;     // ramp length and/or time limit
  uint8_t flags;
};

struct Profile {
  char name[PROFILE_NAME_MAX + 1];
  uint8_t stepCount;
  Step steps[PROFILE_MAX_STEPS];
};

struct Set {
  uint8_t selected;  // 0 = Flat, 1..PROFILE_COUNT = profiles[selected - 1]
  Profile profiles[PROFILE_COUNT];
};

// One 6 bar step, no time limit, named "Profile n" (n = 1..PROFILE_COUNT).
Profile defaultProfile(uint8_t n);
Set defaults();

// False (and a message in err) if the profile can't be run.
bool validate(const Profile &p, char *err, size_t errLen);
bool validate(const Set &s, char *err, size_t errLen);

// Runs one profile through a shot. Copy the profile in at the start of the shot
// so edits made meanwhile don't change a running shot.
class Runner {
 public:
  void start(const Profile &p, uint32_t nowMs);
  // Target pressure for this tick; advances to the next step when the current
  // one ends. measuredValid = false: the "reached End Bar" condition can't fire.
  float update(uint32_t nowMs, float measuredBar, bool measuredValid);
  uint8_t stepIndex() const { return step_; }  // 0-based
  uint8_t stepCount() const { return p_.stepCount; }
  bool finished() const { return done_; }       // past the last step, holding its End Bar

 private:
  float stepTarget(const Step &s, uint32_t elapsedMs) const;
  void beginStep(uint8_t i, uint32_t nowMs, float measuredBar, bool measuredValid);

  Profile p_{};
  uint8_t step_ = 0;
  uint32_t stepStartMs_ = 0;
  int8_t dir_ = 1;  // +1: rising to End Bar, -1: falling to it
  bool done_ = false;
  bool needDir_ = false;  // direction not known yet (no valid pressure at step start)
};

}  // namespace Profiles
