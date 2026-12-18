// c1_chorus_ceiling_tests.cpp — C-1 Chorus CPU baseline + ceiling guard
// (BENCHMARK tier; the asserted guard never gates the default run).
//
// Protocol (the studio_comp_ceiling_tests.cpp house shape):
//   blk128 @ 48 kHz stereo, 440 Hz sine @ 0.2 amplitude (test_helpers.h
//   makeSine stimulus), ENGINE-LEVEL IN-PLACE: the buffer is filled ONCE
//   with the stimulus and process() is called on it repeatedly, warm 64
//   blocks + 256 timed blocks per pass, median-of-pass-medians. The
//   protocol is run TWICE per configuration and the SECOND (warm) run is
//   the one guarded — the house cold-start policy.
//
// Matrix: ALL EIGHT modes (the 2026-12 eight-mode wave, spec
// spc-1797570028259) at DEFAULT Params (the NSDMI face — only mode varies),
// params seeded BEFORE prepare() (house lesson: prepare() re-applies
// setParams; a post-prepare setParams would ride smoothing ramps instead of
// snapping). A FRESH stimulus per configuration (the C8 contamination fix —
// an engine can drive a shared in-place buffer toward silence and contaminate
// the next config).
//
// Cap law (house keep-efficient, per the StudioComp/Reverb ceiling
// precedent): the cap is 3x the worst measured median. ==== INTEGRATOR
// (DONE 2026-12-17): kC1ChorusCeilingUs below carries the first pinned
// run's measured table + justification (the re-baseline protocol); the
// guard's EXPECT_LE is armed.
//
// Both tests are registered in script/test-dsp.sh BENCHMARK_TESTS.

#include <gtest/gtest.h>

#include "C1Chorus.h"
#include "test_helpers.h"  // makeSine (the campaign stimulus)

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <chrono>
#include <iostream>
#include <vector>

namespace {

constexpr int kFs = 48000;
constexpr int kBlock = 128;

// Integration 2026-12-17, RE-BASELINED for the eight-mode wave (spec
// spc-1797570028259; HEAD 68a7acac + the C-1 eight-mode lane): the
// [c1cpguard-baseline] medians of CpuBaselinePerMode (blk128, stereo 48 kHz,
// 440 Hz @0.2, median-of-3-passes-of-256, warm; protocol run twice, the
// second pinned):
//   Chorus   4.93 us/block      Ensemble  6.72 us/block
//   Vibrato  4.92 us/block      Wide      5.15 us/block
//   Warped   5.29 us/block      Spin      4.84 us/block
//   Swell    4.93 us/block      Random    4.39 us/block
// The reference pair drifted up from the 2026-12-17 first-pin run
// (Chorus 4.42 / Vibrato 4.29 at HEAD 7755a1c9) with the intervening C-1
// lanes — the re-baseline is on the CURRENT tree, per the house policy.
// House cap law: 3x the worst (the StudioComp kStudioCompCeiling*Us
// precedent: 3x 49.87 = 149.6 -> 150.0), rounded up past the ~3% run-to-run
// spread seen between the two protocol runs. The worst mode is Ensemble (the
// second-voice read adds one Lagrange-3 tap per channel per sample).
constexpr double kC1ChorusCeilingUs = 20.5;  // 3x worst Ensemble 6.72 = 20.16

double medianOf(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

// One measurement protocol run: warm blocks then `passes` timed passes of
// `nBlocks` blocks each; returns the median of the pass medians. The buffer
// is filled ONCE with the stimulus and process() runs on it in place.
double measureC1ChorusUs(C1Chorus& e, const juce::AudioBuffer<float>& buf,
                         int passes = 3, int nBlocks = 256, int warm = 64) {
  for (int b = 0; b < warm; ++b)
    e.process(const_cast<juce::AudioBuffer<float>&>(buf));
  std::vector<double> passMedians;
  passMedians.reserve(static_cast<size_t>(passes));
  for (int p = 0; p < passes; ++p) {
    std::vector<double> us;
    us.reserve(static_cast<size_t>(nBlocks));
    for (int b = 0; b < nBlocks; ++b) {
      const auto t0 = std::chrono::steady_clock::now();
      e.process(const_cast<juce::AudioBuffer<float>&>(buf));
      const auto t1 = std::chrono::steady_clock::now();
      us.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    }
    passMedians.push_back(medianOf(std::move(us)));
  }
  return medianOf(std::move(passMedians));
}

// Build + configure one engine at `mode`, default Params otherwise. Params
// seeded BEFORE prepare (house lesson).
void setupC1Chorus(C1Chorus& e, int mode) {
  C1Chorus::Params p;  // house defaults; only mode varies
  p.mode = static_cast<decltype(p.mode)>(mode);
  e.setParams(p);
  e.prepare(kFs);
}

// The campaign stimulus: 440 Hz sine @ 0.2, both channels identical, kBlock
// samples. A NEW buffer per configuration is required (the C8 fix).
juce::AudioBuffer<float> makeStimulus() {
  const auto sine = makeSine(kBlock, 440.0, 0.2f, static_cast<double>(kFs));
  juce::AudioBuffer<float> buf(2, kBlock);
  for (int c = 0; c < 2; ++c)
    for (int i = 0; i < kBlock; ++i)
      buf.setSample(c, i, sine[static_cast<size_t>(i)]);
  return buf;
}

// One full measurement: cold run (the protocol once, discarded) then the
// guarded/warm run. Returns the warm median.
double measureWarm(C1Chorus& e, const juce::AudioBuffer<float>& buf) {
  measureC1ChorusUs(e, buf, /*passes*/ 1, /*nBlocks*/ 32, /*warm*/ 0);
  return measureC1ChorusUs(e, buf);
}

}  // namespace

// BENCHMARK tier: the per-mode CPU baseline (print-only, no assertions).
// Rows: [c1cpguard-baseline] mode=<m> name=<mode> median=<us>/block.
TEST(C1ChorusCeiling, CpuBaselinePerMode) {
  juce::Logger::setCurrentLogger(nullptr);
  std::cerr << "\n[C-1 Chorus CPU baseline] (8 modes, default Params, blk128, "
               "stereo, 48 kHz, 440 Hz sine @0.2; median-of-3-passes-of-256, "
               "warm 64; protocol run twice, the SECOND run pinned)\n";
  for (int m = 0; m < C1Chorus::kNumModes; ++m) {
    C1Chorus e;
    setupC1Chorus(e, m);
    // C8 fix: fresh stimulus per config (an in-place engine can silence the
    // buffer and contaminate the next config).
    const juce::AudioBuffer<float> buf = makeStimulus();
    const double med = measureWarm(e, buf);
    std::cerr << "  " << C1Chorus::modeName(m) << "  median=" << med
              << " us/block" << std::endl;
    std::cout << "  [c1cpguard-baseline] mode=" << m << " name="
              << C1Chorus::modeName(m) << " median=" << med
              << "us/block" << std::endl;
  }
}

// Per-mode CPU ceiling guard (the regression net). EXPECT_LE arms itself
// once the integrator replaces the 0.0 placeholder cap with 3x the measured
// worst (house cap law); while the placeholder stands the test SKIPs loudly
// so the BENCHMARK tier stays green-but-visible.
TEST(C1ChorusCeiling, CpuGuardPerMode) {
  if (kC1ChorusCeilingUs <= 0.0)
    GTEST_SKIP() << "kC1ChorusCeilingUs is the 0.0 placeholder — run "
                    "CpuBaselinePerMode, set the cap to 3x the worst median "
                    "(house 3x-worst law), then re-run";
  juce::Logger::setCurrentLogger(nullptr);
  for (int m = 0; m < C1Chorus::kNumModes; ++m) {
    C1Chorus e;
    setupC1Chorus(e, m);
    const juce::AudioBuffer<float> buf = makeStimulus();
    const double med = measureWarm(e, buf);
    const double headroom = kC1ChorusCeilingUs / std::max(med, 1e-9);
    std::cout << "  [c1cpguard] mode=" << m << " name=" << C1Chorus::modeName(m)
              << " median=" << med << "us/block cap=" << kC1ChorusCeilingUs
              << "us/block headroom=" << headroom << "x" << std::endl;
    EXPECT_LE(med, kC1ChorusCeilingUs)
        << C1Chorus::modeName(m) << " median " << med
        << " us/block over the " << kC1ChorusCeilingUs
        << " us/block ceiling (house keep-efficient 3x-worst cap; a "
           "legitimately heavier engine goes through a re-baseline, never a "
           "silent cap edit)";
  }
}