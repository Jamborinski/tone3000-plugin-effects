// reverb_fast_math_tests.cpp — error contract for the Tier-B per-sample
// transcendental substitutes (plugin/include/ReverbFastMath.h). Each
// substitution must hold max abs error <= ~1e-5 against double libm over the
// REAL input domains the engines call it with (the bar that admitted it):
//   fastSin  — wrapped LFO phases [0, 2pi), the coherent-LFO band [0, 4pi),
//              the conv mod-voice band [1.9, 10.1], the pan-rotation band
//              [-pi/4, pi/4]; plus a wide [-100, 100] guard.
//   fastCos  — the pan-rotation band [-pi/4, pi/4] (its only call site).
//   fastTanh — any real input (the limiter/layer law is unbounded); dense
//              [-12, 12] plus the clamped tail.
//   RampPowerLut — x^e linear interp over e in [1, 8] (the bloom exponent
//              range), x in [0, 1].
// A regression here means a substitution missed the bar — fix the poly/table,
// or revert that call site.

#include "ReverbFastMath.h"

#include <gtest/gtest.h>

#include <cmath>
#include <random>

namespace {

double maxAbsSinErr(float lo, float hi, int n) {
  double worst = 0.0;
  for (int i = 0; i <= n; ++i) {
    const float x = lo + (hi - lo) * static_cast<float>(i) / static_cast<float>(n);
    worst = std::max(worst, std::abs(static_cast<double>(t3k::fastmath::fastSin(x)) -
                                     std::sin(static_cast<double>(x))));
  }
  return worst;
}

double maxAbsCosErr(float lo, float hi, int n) {
  double worst = 0.0;
  for (int i = 0; i <= n; ++i) {
    const float x = lo + (hi - lo) * static_cast<float>(i) / static_cast<float>(n);
    worst = std::max(worst, std::abs(static_cast<double>(t3k::fastmath::fastCos(x)) -
                                     std::cos(static_cast<double>(x))));
  }
  return worst;
}

}  // namespace

TEST(ReverbFastMathTest, FastSinMeetsTheBarOnEveryEngineDomain) {
  const double kTwoPi = 6.283185307179586;
  EXPECT_LT(maxAbsSinErr(0.0f, static_cast<float>(kTwoPi), 400000), 1e-5);
  EXPECT_LT(maxAbsSinErr(0.0f, static_cast<float>(2.0 * kTwoPi), 400000), 1e-5);
  // Conv mod-voice band: base*[0.71..1.31]*2pi + {1.90, 4.30} spans this.
  EXPECT_LT(maxAbsSinErr(1.9f, 10.1f, 400000), 1e-5);
  EXPECT_LT(maxAbsSinErr(-0.7853982f, 0.7853982f, 200000), 1e-5);
  // Wide guard: nothing in-tree feeds it more, but the reduction must not
  // blow up before any call site could ever get there.
  EXPECT_LT(maxAbsSinErr(-100.0f, 100.0f, 2000000), 1e-5);
}

TEST(ReverbFastMathTest, FastCosMeetsTheBarOnItsDomain) {
  EXPECT_LT(maxAbsCosErr(-0.7853982f, 0.7853982f, 400000), 1e-5);
  EXPECT_LT(maxAbsCosErr(0.0f, 6.2831853f, 400000), 1e-5);
}

TEST(ReverbFastMathTest, FastTanhMeetsTheBarOverTheRealLine) {
  double worst = 0.0;
  // Dense grid over the range the layer/limiter laws actually reach, plus the
  // coarse far field where the sign-clamp tail takes over.
  for (int i = 0; i <= 2400000; ++i) {
    const double x = -12.0 + 24.0 * static_cast<double>(i) / 2400000.0;
    worst = std::max(worst, std::abs(t3k::fastmath::fastTanh(x) - std::tanh(x)));
  }
  for (int i = 0; i <= 200000; ++i) {
    const double x = -1000.0 + 2000.0 * static_cast<double>(i) / 200000.0;
    worst = std::max(worst, std::abs(t3k::fastmath::fastTanh(x) - std::tanh(x)));
  }
  EXPECT_LT(worst, 1e-5);
  // Odd symmetry and the saturated tail.
  EXPECT_DOUBLE_EQ(t3k::fastmath::fastTanh(0.0), 0.0);
  EXPECT_DOUBLE_EQ(t3k::fastmath::fastTanh(100.0), 1.0);
  EXPECT_DOUBLE_EQ(t3k::fastmath::fastTanh(-100.0), -1.0);
}

TEST(ReverbFastMathTest, RampPowerLutMeetsTheBarAcrossTheBloomExponentRange) {
  t3k::fastmath::RampPowerLut lut;
  double worst = 0.0;
  for (int e = 0; e <= 280; ++e) {
    const float exponent = 1.0f + 7.0f * static_cast<float>(e) / 280.0f;
    lut.build(exponent);
    for (int i = 0; i <= 20000; ++i) {
      const float x = static_cast<float>(i) / 20000.0f;
      worst = std::max(
          worst, std::abs(static_cast<double>(lut.eval(x)) - std::pow(x, exponent)));
    }
  }
  EXPECT_LT(worst, 1e-5);
  // Endpoints and the clamp behavior.
  lut.build(2.5f);
  EXPECT_FLOAT_EQ(lut.eval(0.0f), 0.0f);
  EXPECT_FLOAT_EQ(lut.eval(1.0f), 1.0f);
}