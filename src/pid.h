#pragma once

// Small PID controller.
//  - Derivative acts on the measurement, so setpoint changes don't cause a kick.
//  - Anti-windup on the integral, one of two rules:
//      default: I may only use the room FF, P and D leave inside the output limits;
//      setIntegralLimit(L): I is kept so that P + I + D stays within +/- L
//        (I between -L - (P + D) and +L - (P + D); feed-forward not counted).
//    Either way, if P + D (+ FF) alone is already past a bound, I is held at 0
//    rather than pushed to the opposite sign.
//  - Optional EMA low-pass on the derivative (setDFilter): D amplifies
//    measurement noise, so it gets its own smoothing on top of the input filters.
//  - Optional feed-forward: added to the output, and counted in the anti-windup
//    clamp so the integral only covers what the feed-forward doesn't.
class Pid {
 public:
  void setGains(float kp, float ki, float kd) {
    kp_ = kp;
    ki_ = ki;
    kd_ = kd;
  }
  // EMA on the measured rate of change used by D, per update: (0, 1], 1 = off.
  void setDFilter(float alpha) { dAlpha_ = (alpha > 0 && alpha <= 1) ? alpha : 1; }
  // Band rule (see above), in output units. Replaces the output-room rule.
  void setIntegralLimit(float lim) {
    iLim_ = lim >= 0 ? lim : 0;
    iBand_ = true;
  }
  void setOutputLimits(float lo, float hi) {
    lo_ = lo;
    hi_ = hi;
  }
  void reset() {
    integral_ = 0;
    rateFilt_ = 0;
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
    if (primed_) {
      // Filter the rate, not the D term, so a Kd change takes effect at once.
      rateFilt_ += dAlpha_ * ((measured - prevMeasured_) / dt - rateFilt_);
      d = -kd_ * rateFilt_;
    }
    prevMeasured_ = measured;
    primed_ = true;

    integral_ += ki_ * err * dt;
    // Anti-windup (see the class comment).
    const float iMax = iBand_ ? iLim_ - (p + d) : hi_ - (ff + p + d);
    const float iMin = iBand_ ? -iLim_ - (p + d) : lo_ - (ff + p + d);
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
  float dAlpha_ = 1, rateFilt_ = 0;
  float iLim_ = 0;
  bool iBand_ = false;
  float integral_ = 0, prevMeasured_ = 0, last_ = 0, lastFf_ = 0, lastP_ = 0, lastD_ = 0;
  bool primed_ = false;
};
