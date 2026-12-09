// Degenerate-corner guards for the Fitted tonestack circuits.
//
// At the all-pots-min corner (0,0,0) the log tapers make RB = RM = RT2
// exactly 0, and in nine circuits (ftmb, b45, bpex, bgn, ad15, slo, rect,
// p50, aria) every numerator monomial carries a wiper-to-rail pot section,
// so the closed-form numerator collapsed to identically zero while the
// denominator kept its RL term: H = 0/RL => the exact pipeline output
// silence. That was a model-mapping artifact (sibling circuits stay finite
// but attenuated there, -14..-38 dB), not real circuit behavior. crte
// degenerates on the whole bass=0/treb=0 face (it is computed but not in
// the 35-circuit dropdown, so unreachable via the UI — covered here at the
// closed-form level).
//
// The fix lives in the generated dispatcher computeCircuit (AmpHeadAmpCircuits.
// cpp, template in tools/gen_amp_circuits.py): on an all-exactly-zero
// numerator it floors every pot position below kDegeneratePotFloor and
// re-evaluates once. These guards pin:
//   1. Closed-form census: no degenerate (all-zero numerator or denominator)
//      positions remain at the corner, the 8 corners, single-pot extremes,
//      and mixed extremes — for all 39 modelled ids incl. crte.
//   2. The crte bass=0/treb=0 face is numerator-nonzero at sampled mid.
//   3. Realization-level non-silence: the real AmpHeadToneStack (Fitted)
//      outputs a finite, bounded, non-zero tail at (0,0,0) for the nine.
//   4. Byte-identity: golden coefficients at non-degenerate positions
//      (captured PRE-fix) are unchanged, proving the guard never fires
//      off-corner.

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "AmpHeadAmpCircuits.h"
#include "AmpHeadToneStack.h"

namespace {

// All 39 modelled circuit ids (the dropdown's 35 plus bht5, crte, drz, fram
// — the latter four are computed but not selectable).
const std::vector<std::string> kAllCircuitIds = {
    "ftmb", "ftb",   "prn",  "fpjr", "6g7",  "brwn", "5f6a", "5e3b", "5e3n",
    "5e2",  "5f2a",  "eser", "5d8",  "dmbj", "dmbr", "b45",  "bpex", "mars",
    "bgn",  "mig60", "mig100h", "vox", "dc30", "hwtt", "hwcp", "ad15", "slo",
    "rect", "p50",   "aria", "svt",  "tilt", "bone", "bnch", "neve", "bht5",
    "crte", "drz",   "fram"};

// The nine dropdown circuits that were exactly silent at (0,0,0) pre-fix.
const std::vector<std::string> kNineSilentAtCorner = {
    "ftmb", "b45", "bpex", "bgn", "ad15", "slo", "rect", "p50", "aria"};

bool allZero(const double* c, int n) {
  for (int i = 0; i < n; ++i)
    if (c[i] != 0.0)
      return false;
  return true;
}

// Realization helpers (the fillSine/levelDb pattern from
// amphead_static_voicing_tests.cpp).
constexpr int kSampleRate = 48000;
constexpr int kNumSamples = 8192;
constexpr int kTail = 2048;
// Boundedness sanity cap: the unity 1 kHz anchor pins the overall level near
// 0 dB, so a bounded corner response is orders of magnitude below this.
constexpr double kRealizationPeakCap = 10.0;

void fillSine(juce::AudioBuffer<float>& buf, double freq) {
  auto* data = buf.getWritePointer(0);
  for (int i = 0; i < kNumSamples; ++i)
    data[i] = static_cast<float>(std::sin(2.0 * M_PI * freq * i / kSampleRate));
}

double tailPeak(const juce::AudioBuffer<float>& buf) {
  double peak = 0.0;
  for (int i = kNumSamples - kTail; i < kNumSamples; ++i) {
    const double v = std::abs(static_cast<double>(buf.getSample(0, i)));
    if (v > peak)
      peak = v;
  }
  return peak;
}

int findStyle(const char* id) {
  const auto& stacks = AmpHeadToneStack::allToneStacks();
  for (int i = 1; i < (int)stacks.size(); ++i)
    // strcmp, not ==: ToneStack::id is a const char* and this id comes from
    // a heap std::string, so pointer equality would always miss.
    if (std::strcmp(stacks[i].id, id) == 0)
      return i;
  return -1;
}

// |H(j*w)| in dB from the ascending-power s-domain coefficients.
double magnitudeDb(const CircCoeffs& c, double w) {
  double re = 0.0, im = 0.0, dre = 0.0, dim = 0.0;
  for (int i = 0; i < c.n; ++i) {
    const double sp = std::pow(w, 2.0 * i);
    if (i % 2) {
      im += c.num[i] * sp * w;
      dim += c.den[i] * sp * w;
    } else {
      re += c.num[i] * sp;
      dre += c.den[i] * sp;
    }
  }
  const double nr = re * re + im * im;
  const double dr = dre * dre + dim * dim;
  if (dr <= 0.0 || !std::isfinite(nr))
      return -INFINITY;
  return 20.0 * std::log10(std::sqrt(nr / dr));
}

}  // namespace

TEST(AmpHeadDegenerateCornerTest, ClosedFormCensusNoAllZeroCoefficients) {
  for (const auto& id : kAllCircuitIds) {
    const std::vector<std::array<double, 3>> positions = {
        {0, 0, 0},  {1, 1, 1},  {0, 0, 1},  {0, 1, 0},  {1, 0, 0},
        {1, 1, 0},  {1, 0, 1},  {0, 1, 1},
        // Single-pot extremes, others at noon.
        {0, 0.5, 0.5}, {1, 0.5, 0.5}, {0.5, 0, 0.5},
        {0.5, 1, 0.5}, {0.5, 0.5, 0}, {0.5, 0.5, 1},
        // Mixed extremes: one pot 0 / rest 1, and one pot 1 / rest 0.
        {0, 1, 1}, {1, 0, 0}, {1, 1, 0}, {0, 0, 1}, {0, 1, 0}, {1, 0, 0},
    };
    for (const auto& p : positions) {
      CircCoeffs c{};
      ASSERT_TRUE(computeCircuit(id.c_str(), p[0], p[1], p[2], c))
          << id << ": dispatcher rejected a known id";
      EXPECT_FALSE(allZero(c.num, c.n))
          << id << " at (" << p[0] << "," << p[1] << "," << p[2]
          << "): numerator is all-zero (degenerate corner)";
      EXPECT_FALSE(allZero(c.den, c.n))
          << id << " at (" << p[0] << "," << p[1] << "," << p[2]
          << "): denominator is all-zero (degenerate corner)";
    }
  }
}

TEST(AmpHeadDegenerateCornerTest, CrateFaceIsNumeratorNonzero) {
  // crte (not in the dropdown) degenerated on the whole bass=0/treb=0 face
  // pre-fix; sample mid across the face.
  for (double y : {0.0, 0.25, 0.5, 0.75, 1.0}) {
    CircCoeffs c{};
    ASSERT_TRUE(computeCircuit("crte", 0.0, y, 0.0, c));
    EXPECT_FALSE(allZero(c.num, c.n))
        << "crte at (0," << y << ",0): numerator is all-zero";
    EXPECT_FALSE(allZero(c.den, c.n))
        << "crte at (0," << y << ",0): denominator is all-zero";
    // Finite, non-silent closed-form response at the audio probes.
    for (double f : {100.0, 1000.0}) {
      const double db = magnitudeDb(c, 2.0 * M_PI * f);
      EXPECT_TRUE(std::isfinite(db)) << "crte at (0," << y << ",0): |H| diverged";
      EXPECT_LT(db, -1.0) << "crte at (0," << y << ",0): |H| unexpectedly huge";
    }
  }
}

TEST(AmpHeadDegenerateCornerTest, FittedCornerOutputIsNonSilentAndBounded) {
  for (const auto& id : kNineSilentAtCorner) {
    const int idx = findStyle(id.c_str());
    ASSERT_GT(idx, 0) << "circuit " << id << " missing from the dropdown";
    AmpHeadToneStack stack;
    stack.prepare(kSampleRate);
    stack.setStyle(idx);  // Fitted is the default voicing.
    stack.setBandGain(0, 0.0f);
    stack.setBandGain(1, 0.0f);
    stack.setBandGain(2, 0.0f);
    for (double freq : {1000.0, 100.0}) {
      juce::AudioBuffer<float> in(1, kNumSamples);
      fillSine(in, freq);
      juce::AudioBuffer<float> out(1, kNumSamples);
      for (int r = 0; r < 3; ++r) {  // settle the crossfade + IIR.
        out.copyFrom(0, 0, in, 0, 0, kNumSamples);
        stack.process(out);
      }
      double peak = 0.0;
      bool allFinite = true;
      for (int i = kNumSamples - kTail; i < kNumSamples; ++i) {
        const double v = out.getSample(0, i);
        if (!std::isfinite(v))
          allFinite = false;
        if (std::abs(v) > peak)
          peak = std::abs(v);
      }
      EXPECT_TRUE(allFinite) << id << " @ " << freq
                             << " Hz (0,0,0): non-finite output sample";
      EXPECT_GT(peak, 0.0)
          << id << " @ " << freq << " Hz (0,0,0): exact silence (degenerate "
          << "corner regression — computeCircuit's floor guard not firing)";
      EXPECT_LT(peak, kRealizationPeakCap)
          << id << " @ " << freq << " Hz (0,0,0): output peak " << peak
          << " exceeds the boundedness cap";
    }
  }
}

TEST(AmpHeadDegenerateCornerTest, NonDegeneratePositionsAreByteIdentical) {
  // Golden coefficient vectors for ftmb captured PRE-fix from the clean
  // checkout (computeFtmb closed forms; the guard provably does not fire at
  // these positions, so computeCircuit must return exactly these values).
  struct Golden {
    double b, m, t;
    double num[4];
    double den[4];
  };
  const Golden goldens[] = {
      {0.5, 0.5, 0.5, {0, 3261.2500000000005, 1.17703125,
                       0.00027171874999999993},
       {1105000, 25984.621249999997, 19.997440937499999,
        0.0012444975781249999}},
      {0.0, 0.5, 0.5, {0, 755, 0.33993749999999989, 0},
       {1080000, 22776.514999999996, 1.55694590625, 0}},
      {0.0, 0.0, 0.5, {0, 18.75, 0.2756249999999999, 0},
       {1075000, 21883.443749999999, 1.4845621874999999, 0}},
      {1.0, 1.0, 1.0, {0, 26597.500000000004, 15.308, 0.0083718749999999991},
       {1510000, 63978.705000000002, 223.29010399999999,
        0.012596881249999999}},
  };
  for (const auto& g : goldens) {
    CircCoeffs c{};
    ASSERT_TRUE(computeCircuit("ftmb", g.b, g.m, g.t, c));
    ASSERT_EQ(c.n, 4);
    for (int i = 0; i < c.n; ++i) {
      // Exact (bit) equality: the guard must not perturb any coefficient at
      // non-degenerate positions.
      EXPECT_EQ(c.num[i], g.num[i])
          << "ftmb at (" << g.b << "," << g.m << "," << g.t << ") num[" << i
          << "] changed — the degenerate-corner guard fired off-corner";
      EXPECT_EQ(c.den[i], g.den[i])
          << "ftmb at (" << g.b << "," << g.m << "," << g.t << ") den[" << i
          << "] changed — the degenerate-corner guard fired off-corner";
    }
  }
}