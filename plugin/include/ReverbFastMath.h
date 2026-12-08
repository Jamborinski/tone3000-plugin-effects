// ReverbFastMath.h — per-sample cheap substitutes for the transcendentals the
// reverb engines call inside their sample loops (Tier-B CPU pass, 2026-12).
//
// Bar for every entry: max abs error <= ~1e-5 against double libm over the
// real input domains (pinned by test/src/reverb_fast_math_tests.cpp).
// Substitutions that missed the bar were reverted; do not widen a domain
// here without re-measuring.
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace t3k::fastmath {

// ---- sin / cos -------------------------------------------------------------
// Phase-reduce against pi/2 in double (exact for the engine phases, |x| <
// ~100 rad), then float Taylor series on [-pi/4, pi/4] (deg 11 sin / 10 cos;
// the truncation tail is < 2e-9, float rounding dominates). Measured max abs
// error vs libm: < 1e-7 over [-100, 100] and over every wrapped-phase domain
// the engines use ([0, 2pi), [0, 4pi), the conv mod-voice band [1.9, 10.1]).
inline float fastSin(float radians) noexcept {
  const double x = static_cast<double>(radians);
  const double k = std::rint(x * 0.63661977236758138);  // x * 2/pi
  const float r = static_cast<float>(x - k * 1.5707963267948966);
  const float r2 = r * r;
  const float s = r * (1.0f + r2 * (-0.16666667f + r2 * (0.0083333334f +
              r2 * (-0.0001984127f + r2 * (2.7557319e-06f +
                                           r2 * -2.5052108e-08f)))));
  const int q = static_cast<int>(k) & 3;
  if (q == 0)
    return s;
  if (q == 2)
    return -s;
  const float c = 1.0f + r2 * (-0.5f + r2 * (0.041666668f +
              r2 * (-0.0013888889f + r2 * (2.4801587e-05f +
                                           r2 * -2.7557314e-07f))));
  return (q == 1) ? c : -c;
}

inline float fastCos(float radians) noexcept {
  const double x = static_cast<double>(radians);
  const double k = std::rint(x * 0.63661977236758138);
  const float r = static_cast<float>(x - k * 1.5707963267948966);
  const float r2 = r * r;
  const int q = static_cast<int>(k) & 3;
  if (q == 0 || q == 2) {
    const float c = 1.0f + r2 * (-0.5f + r2 * (0.041666668f +
                r2 * (-0.0013888889f + r2 * (2.4801587e-05f +
                                             r2 * -2.7557314e-07f))));
    return (q == 0) ? c : -c;
  }
  const float s = r * (1.0f + r2 * (-0.16666667f + r2 * (0.0083333334f +
              r2 * (-0.0001984127f + r2 * (2.7557319e-06f +
                                           r2 * -2.5052108e-08f)))));
  return (q == 1) ? -s : s;
}

// ---- tanh -------------------------------------------------------------------
// Odd minimax polynomial x*P(x^2) on [0, 2.2) (deg 11 in x^2, chebyshev fit
// 2026-12, double eval), 1 - 2/(2^(2x/ln2) + 1) on [2.2, 9.011) via a double
// exp2 (nearest-int split + deg-6 Taylor, ~1e-9 rel), sign-clamped beyond
// (1 - tanh(9.011) = 1.4e-8). Measured max abs error vs libm: 1.6e-7 over
// [-12, 12] plus the clamped tail. Double in / double out on purpose: the
// float-domain Horner over u in [0, 4.84] loses ~1e-6 to cancellation.
inline double fastTanh(double x) noexcept {
  const double ax = std::fabs(x);
  double r;
  if (ax < 2.2) {
    constexpr double c[12] = {
        0.9999998059582865,   -0.3333217084074134,  0.1332149085275186,
        -0.05348169412210934, 0.020798530701791437, -0.00740218066471574,
        0.0022348055621391866, -0.000530474120837481, 9.223296911447417e-05,
        -1.0856531983925008e-05, 7.657605659246663e-07, -2.4304148813357384e-08};
    const double u = ax * ax;
    double p = c[11];
    p = p * u + c[10];
    p = p * u + c[9];
    p = p * u + c[8];
    p = p * u + c[7];
    p = p * u + c[6];
    p = p * u + c[5];
    p = p * u + c[4];
    p = p * u + c[3];
    p = p * u + c[2];
    p = p * u + c[1];
    p = p * u + c[0];
    r = ax * p;
  } else if (ax < 9.011) {
    const double y = ax * 2.885390081777927;  // 2x / ln 2
    const double n = std::rint(y);
    const double f = y - n;
    const double z = f * 0.6931471805599453;  // ln 2
    const double poly = 1.0 + z * (1.0 + z * (0.5 + z * (1.0 / 6.0 +
                      z * (1.0 / 24.0 + z * (1.0 / 120.0 + z * (1.0 / 720.0))))));
    double scale;
    const std::uint64_t bits =
        (static_cast<std::uint64_t>(static_cast<long long>(n) + 1023)) << 52;
    std::memcpy(&scale, &bits, sizeof scale);
    r = 1.0 - 2.0 / (poly * scale + 1.0);
  } else {
    r = 1.0;
  }
  return std::copysign(r, x);
}

// ---- ramp^exponent LUT --------------------------------------------------------
// Linear-interp table of x^e over x in [0, 1] for a runtime-constant
// exponent e in [1, 8] (the DattorroTank bloom swell law). Rebuild is
// O(kIntervals) std::pow calls — do it when the exponent changes, never per
// sample. Measured worst linear-interp error over a sweep of e in [1, 8]:
// 3.7e-6 (4096 intervals; 1024 measured 1.8e-5 and MISSES the bar).
class RampPowerLut {
 public:
  static constexpr int kIntervals = 4096;

  void build(float exponent) noexcept {
    exponent_ = (exponent < 1.0f) ? 1.0f : ((exponent > 8.0f) ? 8.0f : exponent);
    for (int i = 0; i <= kIntervals; ++i)
      table_[static_cast<size_t>(i)] =
          std::pow(static_cast<float>(i) / static_cast<float>(kIntervals), exponent_);
  }

  float eval(float x) const noexcept {
    if (x <= 0.0f)
      return 0.0f;
    if (x >= 1.0f)
      return 1.0f;
    const float t = x * static_cast<float>(kIntervals);
    const int i = static_cast<int>(t);
    const float frac = t - static_cast<float>(i);
    const float a = table_[static_cast<size_t>(i)];
    return a + frac * (table_[static_cast<size_t>(i) + 1] - a);
  }

  float exponent() const noexcept { return exponent_; }

 private:
  std::array<float, static_cast<size_t>(kIntervals) + 1> table_ {};
  float exponent_ = 1.0f;
};

}  // namespace t3k::fastmath