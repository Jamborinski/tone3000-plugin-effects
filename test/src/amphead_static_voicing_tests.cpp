// STATIC voicing guards (spec spc-1796771454993-89799, item 5/6).
//
// Static is a deliberate APPROXIMATION of the Fitted circuit voicing: three
// RBJ bands per circuit (AmpHeadStaticCircuits.h) driven by the simplified
// (v-5)/5 pot law. The Fitted guards (amphead_tone_direction_tests.cpp,
// amphead_knob_pop_tests.cpp) stay the contract for the exact pipeline;
// these pin what Static must guarantee alongside them:
//   1. Noon transparency: all pots at noon => exact passthrough (by
//      construction every band gain is 0 => every band inactive).
//   2. Band dominance: at each pot's extreme, the movement at that pot's
//      table band centre follows the table's gain sign and dominates the
//      far edge (direction preserved on the reduced bands).
//   3. Static-vs-Fitted fidelity is REPORTED (informational — Static is an
//      approximation; the reduction tool gates character offline). A loose
//      cap still fails on wiring regressions.
//   4. ValueTree round-trip + migration (absent "static" property = Fitted).
//
// Pop-freeness of mode switches and Static knob moves lives in
// amphead_knob_pop_tests.cpp (StaticModeSwitchNoPop / StaticKnobJumpNoPop),
// which owns the burst measurement infra.

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdio>
#include <string>

#include "AmpHeadStaticCircuits.h"
#include "AmpHeadToneStack.h"

namespace {

constexpr int kSampleRate = 48000;
constexpr int kNumSamples = 8192;
constexpr int kTail = 2048;
constexpr double kMinMeaningfulGainDb = 0.25;  // reduction dead-zone floor
constexpr double kSignDeadbandDb = 0.1;
constexpr double kDominanceTolDb = 0.25;
constexpr double kFidelityWiringCapDb = 35.0;  // sanity, NOT a fidelity gate

void fillSine(juce::AudioBuffer<float>& buf, double freq) {
  auto* data = buf.getWritePointer(0);
  for (int i = 0; i < kNumSamples; ++i)
    data[i] = static_cast<float>(std::sin(2.0 * M_PI * freq * i / kSampleRate));
}

void fillBroadband(juce::AudioBuffer<float>& buf) {
  auto* data = buf.getWritePointer(0);
  for (int i = 0; i < kNumSamples; ++i) {
    double s = 0.0;
    for (double f : {40.0, 250.0, 1000.0, 4000.0, 12000.0})
      s += 0.2 * std::sin(2.0 * M_PI * f * i / kSampleRate);
    data[i] = static_cast<float>(s);
  }
}

double tailRms(const juce::AudioBuffer<float>& buf) {
  double sum = 0.0;
  for (int i = kNumSamples - kTail; i < kNumSamples; ++i) {
    const double v = buf.getSample(0, i);
    sum += v * v;
  }
  return std::sqrt(sum / kTail);
}

// Steady-state level (dB vs the input) at one sine probe; three renders
// settle the mode crossfade (20 ms) and the coefficient lerp (5 ms) well
// inside the first render, so the tail window is steady.
double levelDb(AmpHeadToneStack& stack, double freq) {
  juce::AudioBuffer<float> in(1, kNumSamples);
  fillSine(in, freq);
  juce::AudioBuffer<float> out(1, kNumSamples);
  for (int r = 0; r < 3; ++r) {
    out.copyFrom(0, 0, in, 0, 0, kNumSamples);
    stack.process(out);
  }
  const double inRms = tailRms(in);
  const double outRms = tailRms(out);
  return inRms > 1e-12 ? 20.0 * std::log10(outRms / inRms) : 0.0;
}

void setPots(AmpHeadToneStack& stack, float b, float m, float t) {
  stack.setBandGain(0, b);
  stack.setBandGain(1, m);
  stack.setBandGain(2, t);
}

int findStyle(const char* id) {
  const auto& stacks = AmpHeadToneStack::allToneStacks();
  for (int i = 1; i < (int)stacks.size(); ++i)
    if (stacks[i].id == id)
      return i;
  return -1;
}

}  // namespace

TEST(AmpHeadStaticVoicingTest, NoonTransparencyAllCircuits) {
  const auto& stacks = AmpHeadToneStack::allToneStacks();
  for (int idx = 1; idx < (int)stacks.size(); ++idx) {
    AmpHeadToneStack stack;
    stack.prepare(kSampleRate);
    stack.setStyle(idx);
    stack.setStaticVoicing(true);
    juce::AudioBuffer<float> in(1, kNumSamples);
    fillBroadband(in);
    juce::AudioBuffer<float> out(1, kNumSamples);
    for (int r = 0; r < 3; ++r) {  // settle past the 20 ms mode fade
      out.copyFrom(0, 0, in, 0, 0, kNumSamples);
      stack.process(out);
    }
    // All pots at noon => every band gain 0 => every band inactive => the
    // cascade is skipped and the passthrough is float->double->float exact.
    int mismatches = 0;
    for (int i = 0; i < kNumSamples; ++i)
      if (out.getSample(0, i) != in.getSample(0, i))
        ++mismatches;
    EXPECT_EQ(mismatches, 0)
        << stacks[idx].id
        << ": static noon is not transparent (" << mismatches
        << " samples differ) — a band is active at noon or the passthrough "
           "is broken";
  }
}

TEST(AmpHeadStaticVoicingTest, BandDominanceOnReducedBands) {
  const auto& stacks = AmpHeadToneStack::allToneStacks();
  ASSERT_EQ((int)(sizeof(t3k::amphead::kStaticBands) /
                  sizeof(t3k::amphead::kStaticBands[0])),
            AmpHeadToneStack::kNumCircuits);
  for (int idx = 1; idx < (int)stacks.size(); ++idx) {
    const auto* row = &t3k::amphead::kStaticBands[idx - 1];
    ASSERT_STREQ(row->id, stacks[idx].id);
    const int mask = AmpHeadToneStack::activeBands(idx);
    AmpHeadToneStack stack;
    stack.prepare(kSampleRate);
    stack.setStyle(idx);
    stack.setStaticVoicing(true);
    setPots(stack, 5.0f, 5.0f, 5.0f);
    // Noon references (knobs at noon => identity => 0 dB at every probe).
    for (int pot = 0; pot < 3; ++pot) {
      if ((mask & (1 << pot)) == 0)
        continue;
      const float gDn = row->downGainDb[pot];
      const float gUp = row->upGainDb[pot];
      if (std::abs(gDn) < kMinMeaningfulGainDb &&
          std::abs(gUp) < kMinMeaningfulGainDb)
        continue;  // negligible band on both sides (reduction dead-zone floor)
      const double fStar = row->freqHz[pot];
      // The far edge: a high band is checked against LF, a low band against
      // HF — every table band sits far from one of the two edges.
      const double fEdge = (fStar >= 800.0) ? 40.0 : 12500.0;
      for (float end : {0.0f, 10.0f}) {
        // The asymmetric law: this end's band gain is downGainDb (v=0) or
        // upGainDb (v=10). A negligible side realizes ~nothing there — no
        // movement to guard.
        const double gEnd = (end >= 5.0f) ? static_cast<double>(gUp)
                                          : static_cast<double>(gDn);
        if (std::abs(gEnd) < kMinMeaningfulGainDb)
          continue;
        setPots(stack, 5.0f, 5.0f, 5.0f);
        setPots(stack, pot == 0 ? end : 5.0f, pot == 1 ? end : 5.0f,
                pot == 2 ? end : 5.0f);
        // Static noon is exactly 0 dB at every probe (transparency guard),
        // so the movement IS the realized level here.
        const double moveStar = levelDb(stack, fStar);
        const double moveEdge = levelDb(stack, fEdge);
        // Direction: the band-centre movement follows THIS side's table
        // gain's sign (below noon interpolates 0 -> downGainDb, above noon
        // 0 -> upGainDb — asymmetry changes magnitude, not band assignment).
        if (std::abs(moveStar) >= kSignDeadbandDb) {
          EXPECT_EQ(std::signbit(moveStar), std::signbit(gEnd))
              << stacks[idx].id << " pot " << pot << " at " << end
              << ": moved " << moveStar << " dB at its band centre " << fStar
              << " Hz — sign opposite the pot-law gain " << gEnd << " dB";
        }
        // Dominance: the band centre moves at least as much as the far edge.
        EXPECT_GE(std::abs(moveStar) + kDominanceTolDb, std::abs(moveEdge))
            << stacks[idx].id << " pot " << pot << " at " << end << ": the far "
            << "edge (" << fEdge << " Hz, " << moveEdge
            << " dB) dominates the band centre (" << fStar << " Hz, "
            << moveStar << " dB) — band dominance lost on the reduced bands";
      }
    }
  }
}

TEST(AmpHeadStaticVoicingTest, StaticVsFittedFidelityReport) {
  // INFORMATIONAL: worst |devStatic - devFitted| per sampled circuit over
  // pot positions x probes, deviations measured vs each mode's own noon.
  // Static is an approximation by design (the reduction tool
  // tools/gen_static_circuits.cpp gates character offline); this runtime
  // report catches WIRING regressions via the loose cap below.
  const char* ids[] = {"ftmb", "eser", "aria", "dmbj"};
  const double probes[] = {40.0, 125.0, 500.0, 1000.0, 2500.0, 6300.0, 12500.0};
  constexpr int kNumProbes = 7;
  struct Pos {
    const char* name;
    float b, m, t;
  };
  const Pos positions[] = {
      {"noon", 5, 5, 5},       {"bass0", 0, 5, 5},  {"bass10", 10, 5, 5},
      {"mid0", 5, 0, 5},       {"mid10", 5, 10, 5}, {"treb0", 5, 5, 0},
      {"treb10", 5, 5, 10},    {"all0", 0, 0, 0},   {"all10", 10, 10, 10},
  };
  for (const char* id : ids) {
    const int idx = findStyle(id);
    ASSERT_GT(idx, 0) << "circuit " << id << " missing from the dropdown";
    AmpHeadToneStack fit;
    fit.prepare(kSampleRate);
    fit.setStyle(idx);
    AmpHeadToneStack stat;
    stat.prepare(kSampleRate);
    stat.setStyle(idx);
    stat.setStaticVoicing(true);
    std::array<double, kNumProbes> noonFit{}, noonStat{};
    for (int p = 0; p < kNumProbes; ++p) {
      noonFit[p] = levelDb(fit, probes[p]);
      noonStat[p] = levelDb(stat, probes[p]);
    }
    double worst = 0.0;
    std::string worstWhere;
    int degenerate = 0;
    std::string degenerateWhere;
    for (const auto& pos : positions) {
      setPots(fit, pos.b, pos.m, pos.t);
      setPots(stat, pos.b, pos.m, pos.t);
      for (int p = 0; p < kNumProbes; ++p) {
        const double devFit = levelDb(fit, probes[p]) - noonFit[p];
        const double devStat = levelDb(stat, probes[p]) - noonStat[p];
        if (!std::isfinite(devFit) || !std::isfinite(devStat)) {
          // Safety net: a non-finite FITTED deviation has nothing to compare
          // against — flag it, don't fail on it. (Historically the (0,0,0)
          // all-min corner was exactly silent for 9 circuits — the closed
          // -form numerator collapsed there; the generated dispatcher now
          // floors the degenerate pot positions, 27b697ee, so this should no
          // longer fire.) Fitted numerics are contract-frozen.
          ++degenerate;
          if (degenerateWhere.empty())
            degenerateWhere = std::string(pos.name) + " @" +
                              std::to_string((int)probes[p]) + "Hz";
          continue;
        }
        const double err = std::abs(devStat - devFit);
        if (err > worst) {
          worst = err;
          worstWhere = std::string(pos.name) + " @" +
                       std::to_string((int)probes[p]) + "Hz";
        }
      }
    }
    std::printf("  [StaticFidelity] %-5s worst %.2f dB (%s)%s\n", id, worst,
                worstWhere.c_str(),
                degenerate ? " [degenerate corners skipped: " :
                             " [no degenerate corners]");
    if (degenerate)
      std::printf("    first at %s, %d probe-points total)\n",
                  degenerateWhere.c_str(), degenerate);
    EXPECT_LT(worst, kFidelityWiringCapDb)
        << id << ": static-vs-fitted deviation error " << worst
        << " dB exceeds the wiring-regression cap " << kFidelityWiringCapDb
        << " dB (approximation error alone should stay well under it)";
  }
}

TEST(AmpHeadStaticVoicingTest, StaticVoicingValueTreeRoundTripAndMigration) {
  AmpHeadToneStack stack;
  stack.prepare(kSampleRate);
  stack.setStyle(3);
  stack.setStaticVoicing(true);
  const auto tree = stack.toValueTree();
  EXPECT_TRUE(static_cast<bool>(tree.getProperty("static", false)));

  AmpHeadToneStack restored;
  restored.prepare(kSampleRate);
  restored.setStyle(3);
  restored.restoreFromValueTree(tree);
  EXPECT_TRUE(restored.isStaticVoicing());

  // Migration: an old preset without the "static" property => Fitted.
  auto legacy = tree;
  legacy.removeProperty("static", nullptr);
  ASSERT_FALSE(legacy.hasProperty("static"));
  AmpHeadToneStack legacyStack;
  legacyStack.prepare(kSampleRate);
  legacyStack.setStyle(3);
  legacyStack.restoreFromValueTree(legacy);
  EXPECT_FALSE(legacyStack.isStaticVoicing());
}