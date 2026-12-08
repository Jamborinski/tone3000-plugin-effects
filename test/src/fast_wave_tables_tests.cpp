// Accuracy guards for plugin/include/FastWaveTables.h (Tier-B lane 1: the
// TapeEcho / SpringReverb / Tremolo per-sample transcendental substitutions).
// Pins the error bounds the header documents:
//   sinPhase: <= 2e-6 over phase [0,1)   (measured 1.19e-6)
//   tanhSat:  <= 2e-6 over [-12,12]      (measured 1.47e-6 incl. clamp tail)
// The bound is ~1.3x the measured value (float-eval slack across compilers)
// and still 5x under the 1e-5 audibility bar; a regression here means a
// table, scale, or interpolation change that must be re-measured.
#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include "FastWaveTables.h"

namespace {

TEST(FastWaveTablesTest, SinPhaseMatchesStdSin) {
  double maxErr = 0.0;
  // Dense grid over the full cycle.
  const int n = 1 << 20;
  for (int k = 0; k < n; ++k) {
    const float p = static_cast<float>(k) / static_cast<float>(n);
    const double ref =
        std::sin(6.283185307179586 * static_cast<double>(p));
    maxErr = std::max(maxErr, std::fabs(static_cast<double>(
                                  t3k::fastwave::sinPhase(p)) -
                              ref));
  }
  // Exact table nodes and quarter-node midpoints (where the chord error
  // peaks), including the wrap node 2047 -> 0.
  for (int i = 0; i < t3k::fastwave::kSinTableSize; ++i) {
    for (const float f : {0.0f, 0.25f, 0.5f, 0.75f}) {
      const float p = (static_cast<float>(i) + f) /
                      static_cast<float>(t3k::fastwave::kSinTableSize);
      const double ref =
          std::sin(6.283185307179586 * static_cast<double>(p));
      maxErr = std::max(maxErr, std::fabs(static_cast<double>(
                                    t3k::fastwave::sinPhase(p)) -
                                ref));
    }
  }
  EXPECT_LT(maxErr, 2e-6) << "sinPhase max abs error vs std::sin";
}

TEST(FastWaveTablesTest, TanhSatMatchesStdTanh) {
  double maxErr = 0.0;
  // Dense grid over [-12, 12]: covers [-8, 8] (the documented domain) plus
  // the clamped tails (|1 - tanh(8)| = 2.25e-7).
  const int n = 1 << 21;
  for (int k = 0; k <= n; ++k) {
    const float x =
        -12.0f + 24.0f * static_cast<float>(k) / static_cast<float>(n);
    const double ref = std::tanh(static_cast<double>(x));
    maxErr = std::max(maxErr, std::fabs(static_cast<double>(
                                  t3k::fastwave::tanhSat(x)) -
                              ref));
  }
  EXPECT_LT(maxErr, 2e-6) << "tanhSat max abs error vs std::tanh";
}

TEST(FastWaveTablesTest, TanhSatSpecialValues) {
  EXPECT_FLOAT_EQ(t3k::fastwave::tanhSat(0.0f), 0.0f);
  // Odd symmetry keeps the sign of zero (matches std::tanh(-0.0) = -0.0).
  EXPECT_TRUE(std::signbit(t3k::fastwave::tanhSat(-0.0f)));
  // Clamp boundary and beyond.
  EXPECT_FLOAT_EQ(t3k::fastwave::tanhSat(8.0f), 1.0f);
  EXPECT_FLOAT_EQ(t3k::fastwave::tanhSat(-8.0f), -1.0f);
  EXPECT_FLOAT_EQ(t3k::fastwave::tanhSat(64.0f), 1.0f);
  EXPECT_FLOAT_EQ(
      t3k::fastwave::tanhSat(std::numeric_limits<float>::infinity()), 1.0f);
  EXPECT_FLOAT_EQ(
      t3k::fastwave::tanhSat(-std::numeric_limits<float>::infinity()), -1.0f);
  // NaN passes through (std::tanh(NaN) = NaN; downstream isfinite guards
  // rely on it).
  EXPECT_TRUE(std::isnan(
      t3k::fastwave::tanhSat(std::numeric_limits<float>::quiet_NaN())));
  // Monotonic across the clamp boundary.
  EXPECT_LE(t3k::fastwave::tanhSat(7.999f), t3k::fastwave::tanhSat(8.0f));
}

TEST(FastWaveTablesTest, SinPhaseTableEndpoints) {
  // Node values: exact table multiples come back as the (float-rounded)
  // std::sin node; the wrap segment 2047 -> 0 is continuous.
  for (int i = 0; i < t3k::fastwave::kSinTableSize; ++i) {
    const float p =
        static_cast<float>(i) / static_cast<float>(t3k::fastwave::kSinTableSize);
    const double ref =
        std::sin(6.283185307179586 * static_cast<double>(p));
    EXPECT_NEAR(static_cast<double>(t3k::fastwave::sinPhase(p)), ref, 1e-7)
        << "sinPhase node " << i;
  }
}

}  // namespace