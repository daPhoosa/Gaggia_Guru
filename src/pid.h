#pragma once

// Small PID controller.
//  - Derivative acts on the measurement, so setpoint changes don't cause a kick.
//  - Integral is clamped so the total output can't wind up past its limits.
//  - Optional feed-forward: added to the output, and counted in the anti-windup
//    clamp so the integral only covers what the feed-forward doesn't.
class Pid {
 public:
  void setGains(float kp, float ki, float kd) {
    kp_ = kp;
    ki_ = ki;
    kd_ = kd;
  }
  void setOutputLimits(float lo, float hi) {
    lo_ = lo;
    hi_ = hi;
  }
  void reset() {
    integral_ = 0;
    primed_ = false;
    lastFf_ = lastP_ = lastD_ = last_ = 0;
  }

  // Terms from the last update (the output is clamped, so it can differ from ff + p + i + d).
  float ff() const { return lastFf_; }
  float p() const { return lastP_; }
  float i() const { return integral_; }
  float d() const { return lastD_; }
  float output() const { return last_; }

  // dt in seconds; ff is the feed-forward term in output units. Returns the clamped output.
  float update(float setpoint, float measured, float dt, float ff = 0) {
    if (dt <= 0) return last_;
    const float err = setpoint - measured;
    const float p = kp_ * err;
    float d = 0;
    if (primed_) d = -kd_ * (measured - prevMeasured_) / dt;
    prevMeasured_ = measured;
    primed_ = true;

    integral_ += ki_ * err * dt;
    // Anti-windup: keep the integral term within what's useful for the output.
    const float iMax = hi_ - (ff + p + d), iMin = lo_ - (ff + p + d);
    if (integral_ > iMax) integral_ = iMax > 0 ? iMax : 0;
    if (integral_ < iMin) integral_ = iMin < 0 ? iMin : 0;

    lastFf_ = ff;
    lastP_ = p;
    lastD_ = d;
    float out = ff + p + integral_ + d;
    if (out > hi_) out = hi_;
    if (out < lo_) out = lo_;
    last_ = out;
    return out;
  }

 private:
  float kp_ = 0, ki_ = 0, kd_ = 0;
  float lo_ = 0, hi_ = 100;
  float integral_ = 0, prevMeasured_ = 0, last_ = 0, lastFf_ = 0, lastP_ = 0, lastD_ = 0;
  bool primed_ = false;
};
