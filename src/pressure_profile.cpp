#include "pressure_profile.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

namespace Profiles {

Profile defaultProfile(uint8_t n) {
  Profile p{};
  snprintf(p.name, sizeof(p.name), "Profile %u", static_cast<unsigned>(n));
  p.stepCount = 1;
  p.steps[0] = Step{PROFILE_DEFAULT_BAR, PROFILE_DEFAULT_BAR, 0, 0};
  return p;
}

Set defaults() {
  Set s{};
  s.selected = 0;
  for (uint8_t i = 0; i < PROFILE_COUNT; ++i) s.profiles[i] = defaultProfile(i + 1);
  return s;
}

static_assert(PROFILE_MAX_STEPS == 8 && LIMIT_PRESSURE_MAX == 11.0f && PROFILE_STEP_TIME_MAX_S == 120.0f,
              "update the limits in the validate() messages");

namespace {
bool barOk(float v) { return isfinite(v) && v >= 0 && v <= LIMIT_PRESSURE_MAX; }
}  // namespace

bool validate(const Profile &p, char *err, size_t errLen) {
  auto fail = [&](const char *fmt, int stepNo) {
    if (err && errLen) snprintf(err, errLen, fmt, stepNo);
    return false;
  };
  const size_t len = strnlen(p.name, sizeof(p.name));
  if (len == 0) return fail("Name can't be empty", 0);
  if (len > PROFILE_NAME_MAX) return fail("Name is too long", 0);
  for (size_t i = 0; i < len; ++i)
    if (static_cast<unsigned char>(p.name[i]) < 0x20) return fail("Name has an invalid character", 0);
  if (p.stepCount < 1 || p.stepCount > PROFILE_MAX_STEPS) return fail("A profile needs 1 to 8 steps", 0);
  for (uint8_t i = 0; i < p.stepCount; ++i) {
    const Step &s = p.steps[i];
    const int n = i + 1;
    if (s.flags & ~(kStepFlagRamp | kStepFlagEndAtBar | kStepFlagEndAtTime)) return fail("Step %d: unknown option", n);
    if (!barOk(s.endBar)) return fail("Step %d: End Bar must be 0 to 11 bar", n);
    if ((s.flags & kStepFlagRamp) && !barOk(s.startBar)) return fail("Step %d: Start Bar must be 0 to 11 bar", n);
    if (!isfinite(s.timeS) || s.timeS < 0 || s.timeS > PROFILE_STEP_TIME_MAX_S)
      return fail("Step %d: Time must be 0 to 120 s", n);
    if ((s.flags & (kStepFlagRamp | kStepFlagEndAtTime)) && s.timeS < 0.1f)
      return fail("Step %d: set a Time (a ramp or 'End at time' needs one)", n);
  }
  return true;
}

bool validate(const Set &s, char *err, size_t errLen) {
  if (s.selected > PROFILE_COUNT) {
    if (err && errLen) snprintf(err, errLen, "Unknown profile");
    return false;
  }
  for (const Profile &p : s.profiles)
    if (!validate(p, err, errLen)) return false;
  return true;
}

// ---- Runner -------------------------------------------------------------------

void Runner::start(const Profile &p, uint32_t nowMs) {
  p_ = p;
  if (p_.stepCount < 1) p_.stepCount = 1;  // validated before saving; belt and braces
  if (p_.stepCount > PROFILE_MAX_STEPS) p_.stepCount = PROFILE_MAX_STEPS;
  done_ = false;
  step_ = 0;
  stepStartMs_ = nowMs;
  needDir_ = true;  // set on the first update, from the step and the measured pressure
}

float Runner::stepTarget(const Step &s, uint32_t elapsedMs) const {
  if (!(s.flags & kStepFlagRamp) || s.timeS <= 0) return s.endBar;
  const float f = elapsedMs / (s.timeS * 1000.0f);
  return f >= 1 ? s.endBar : s.startBar + (s.endBar - s.startBar) * f;
}

void Runner::beginStep(uint8_t i, uint32_t nowMs, float measuredBar, bool measuredValid) {
  step_ = i;
  stepStartMs_ = nowMs;
  const Step &s = p_.steps[i];
  if (s.flags & kStepFlagRamp) {
    dir_ = s.endBar >= s.startBar ? 1 : -1;
    needDir_ = false;
  } else if (measuredValid) {
    dir_ = s.endBar >= measuredBar ? 1 : -1;
    needDir_ = false;
  } else {
    needDir_ = true;  // decide once the pressure reads valid
  }
}

float Runner::update(uint32_t nowMs, float measuredBar, bool measuredValid) {
  // At most one step change per tick: the next step's own conditions are
  // checked from the next tick, against its own start time.
  if (!done_) {
    const Step &s = p_.steps[step_];
    if (needDir_ && measuredValid) {
      dir_ = (s.flags & kStepFlagRamp) ? (s.endBar >= s.startBar ? 1 : -1) : (s.endBar >= measuredBar ? 1 : -1);
      needDir_ = false;
    }
    const uint32_t elapsed = nowMs - stepStartMs_;
    bool end = false;
    if ((s.flags & kStepFlagEndAtTime) && elapsed >= static_cast<uint32_t>(s.timeS * 1000.0f + 0.5f)) end = true;
    if ((s.flags & kStepFlagEndAtBar) && measuredValid && !needDir_) {
      if (dir_ > 0 ? measuredBar >= s.endBar - PROFILE_REACHED_BAR : measuredBar <= s.endBar + PROFILE_REACHED_BAR)
        end = true;
    }
    if (end) {
      if (step_ + 1 < p_.stepCount) beginStep(step_ + 1, nowMs, measuredBar, measuredValid);
      else done_ = true;
    }
  }
  const Step &cur = p_.steps[step_];
  return done_ ? cur.endBar : stepTarget(cur, nowMs - stepStartMs_);
}

}  // namespace Profiles
