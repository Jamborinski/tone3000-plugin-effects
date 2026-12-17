// studio_comp_ceiling_tests.cpp — StudioCompressor CPU baseline matrix +
// ceiling guard (StudioCompressor CPU-optimization campaign WAVE 0, test-only).
//
// Campaign protocol (the numbers later CPU waves must reproduce):
//   blk128 @ 48 kHz stereo, 440 Hz sine @ 0.2 amplitude (test_helpers.h
//   makeSine stimulus), ENGINE-LEVEL IN-PLACE: the buffer is filled ONCE with
//   the stimulus and process() is called on it repeatedly (the wrapper's
//   process() overwrites the buffer in place — the same shape the recon
//   measured and the house StudioReverbVoiceCpu* helpers use), warm 64 blocks
//   + 256 timed blocks per pass, median-of-passes. The protocol is run TWICE
//   per configuration and the SECOND (warm) run is the one guarded/pinned —
//   the house cold-start policy (reverb_ceiling_p0_tests.cpp RackReverbMode
//   CpuGuard precedent).
//
// Matrix: all 8 modes x all 3 latency modes (None/Stan/HQ) at otherwise
// DEFAULT Params (the NSDMI face — only mode/latencyMode vary), params
// seeded BEFORE prepare() (house lesson: prepare() re-applies setParams and
// snaps the per-mode trim gain; a post-prepare setParams would ride the
// 50 ms trim ramp instead).
//
// Cap law (house keep-efficient relaxation, per the StudioReverb/RackReverb
// ceiling precedent): the cap is PER LATENCY FAMILY = 3x the worst measured
// median inside that family at the WAVE 0 baseline. A later engine commit is
// proven CPU-neutral when every median stays under its family cap; a family
// that legitimately gets heavier goes through a re-baseline (measured table +
// justification in the cap comment + commit body), never a silent cap edit.
//
// BENCHMARK tier: both tests are registered in script/test-dsp.sh
// BENCHMARK_TESTS (machine-dependent timing — they never gate the default
// run; the guard's EXPECT_LE is the assertion, the baseline is print-only).

#include <gtest/gtest.h>

#include "StudioCompressor.h"
#include "test_helpers.h"  // makeSine (the campaign stimulus)

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <chrono>
#include <iostream>
#include <vector>

namespace {

constexpr int kFs = 48000;
constexpr int kBlock = 128;

// Latency-family indices (the wrapper's Params.latencyMode face).
constexpr int kLmNone = 0, kLmStan = 1, kLmHq = 2;

double medianOf(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

// One measurement protocol run: warm blocks then `passes` timed passes of
// `nBlocks` blocks each; returns the median of the pass medians (house
// StudioReverbVoiceCpuUs shape). The buffer is filled ONCE with the stimulus
// and process() is called on it repeatedly (engine-level in-place).
double measureStudioCompUs(StudioCompressor& e, const juce::AudioBuffer<float>& buf,
                           int passes = 3, int nBlocks = 256, int warm = 64) {
  for (int b = 0; b < warm; ++b) e.process(const_cast<juce::AudioBuffer<float>&>(buf));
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

// Build + configure one wrapper instance at (mode, latencyMode), default
// Params otherwise. Params seeded BEFORE prepare (house lesson).
void setupStudioComp(StudioCompressor& e, int mode, int latencyMode) {
  StudioCompressor::Params p;  // house defaults; only mode/latencyMode vary
  p.mode = mode;
  p.latencyMode = static_cast<double>(latencyMode);
  e.setParams(p);
  e.prepare(kFs);
}

// The campaign stimulus buffer: 440 Hz sine @ 0.2, both channels identical,
// kBlock samples (filled once; process() then runs in place on it).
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
double measureWarmStudioCompUs(StudioCompressor& e,
                               const juce::AudioBuffer<float>& buf) {
  measureStudioCompUs(e, buf, /*passes*/ 1, /*nBlocks*/ 32, /*warm*/ 0);
  return measureStudioCompUs(e, buf);
}

}  // namespace

// BENCHMARK tier: the 24-configuration CPU baseline matrix (print-only, no
// assertions). Rows: [sccpu-baseline] mode=<m> latency=<none|stan|hq>
// median=<us>/block.
TEST(StudioCompCeiling, CpuBaselineMatrix) {
  juce::Logger::setCurrentLogger(nullptr);
  std::cerr << "\n[StudioCompressor CPU baseline] (8 modes x 3 latency modes, "
               "default Params, blk128, stereo, 48 kHz, 440 Hz sine @0.2; "
               "median-of-3-passes-of-256, warm 64; protocol run twice, the "
               "SECOND run pinned)\n";
  const juce::AudioBuffer<float> buf = makeStimulus();
  for (int m = 0; m < StudioCompressor::kNumModes; ++m) {
    for (int lm = 0; lm < 3; ++lm) {
      StudioCompressor e;
      setupStudioComp(e, m, lm);
      const double med = measureWarmStudioCompUs(e, buf);
      const char* slug = lm == kLmNone ? "none" : lm == kLmStan ? "stan" : "hq";
      std::cerr << "  " << StudioCompressor::modeName(m) << " " << slug
                << "  median=" << med << " us/block" << std::endl;
      std::cout << "  [sccpu-baseline] mode=" << m << " latency=" << slug
                << " median=" << med << "us/block" << std::endl;
    }
  }
}

// Per-latency-family CPU ceiling guard (the campaign's regression net).
//
// CAP DERIVATION — measured 2026-12-16 on this machine (32-core, GCC
// Release, -O3 baseline codegen, load average ~0.4 at measurement time;
// ccache-hooked build) at the WAVE 0 baseline (engine UNMODIFIED at commit
// 8b3a4dbc + the pin-first commit e40a6434, which touched no engine code).
// Full measured matrix (medians, us/block, warm second run; the two
// consecutive baseline runs agreed within <1% on every row — this box was
// unusually quiet, load average 0.4-0.9):
//   mode  latency   run1     run2
//   0 OPTO       none  49.13    49.87   <- family worst (None)
//   0 OPTO       stan  45.93    46.31   <- family worst (Stan)
//   0 OPTO       hq    93.43    93.46   <- family worst (HQ)
//   1 FET BLUE   none  20.11    20.13
//   1 FET BLUE   stan  20.99    21.02
//   1 FET BLUE   hq    40.52    40.50
//   2 VCA        none   8.23     8.22
//   2 VCA        stan   8.22     8.20
//   2 VCA        hq    14.28    14.27
//   3 BUS        none  16.55    16.50
//   3 BUS        stan  21.26    21.18
//   3 BUS        hq    24.67    24.61
//   4 FET BLACK  none  19.24    19.24
//   4 FET BLACK  stan  20.21    20.22
//   4 FET BLACK  hq    39.78    39.77
//   5 STUDIO VCA none   4.45     4.48
//   5 STUDIO VCA stan   4.46     4.47
//   5 STUDIO VCA hq     4.67     4.69
//   6 DIGITAL    none   7.72     7.75
//   6 DIGITAL    stan   7.72     7.75
//   6 DIGITAL    hq    16.60    16.65
//   7 PARALLEL   none  32.65    32.54
//   7 PARALLEL   stan  32.63    32.52
//   7 PARALLEL   hq    32.62    32.56
// Cap law: 3x the worst measured median WITHIN each latency family (house
// keep-efficient relaxation). Recon cross-check: the campaign recon measured
// Stan/OPTO 46.0 us/blk default and a 95.0 us/blk worst HQ/OPTO; this
// re-measurement lands at 45.93-46.31 (Stan/OPTO, -0.2%..+0.7% vs recon)
// and 93.43-93.46 (HQ/OPTO, -1.6% vs recon) — within the brief's +/-30%
// sanity band, so the matrix is authoritative.
constexpr double kStudioCompCeilingNoneUs = 150.0;  // 3x worst None 49.87 = 149.6
constexpr double kStudioCompCeilingStanUs = 140.0;  // 3x worst Stan 46.31 = 138.9
constexpr double kStudioCompCeilingHqUs = 285.0;    // 3x worst HQ 93.46 = 280.4

TEST(StudioCompCeiling, CpuGuardPerLatencyFamily) {
  const juce::AudioBuffer<float> buf = makeStimulus();
  for (int m = 0; m < StudioCompressor::kNumModes; ++m) {
    for (int lm = 0; lm < 3; ++lm) {
      StudioCompressor e;
      setupStudioComp(e, m, lm);
      // House cold-start policy: run the protocol twice, guard the SECOND.
      const double med = measureWarmStudioCompUs(e, buf);
      const double cap = lm == kLmNone   ? kStudioCompCeilingNoneUs
                         : lm == kLmStan ? kStudioCompCeilingStanUs
                                         : kStudioCompCeilingHqUs;
      const char* slug = lm == kLmNone ? "none" : lm == kLmStan ? "stan" : "hq";
      EXPECT_LE(med, cap)
          << StudioCompressor::modeName(m) << " " << slug << " median " << med
          << " us/block over the " << cap
          << " us/block family ceiling (house keep-efficient 3x-worst cap, "
             "WAVE 0 baseline)";
      std::cout << "  [sccpu-guard] mode=" << m << " latency=" << slug
                << " median=" << med << "us/block cap=" << cap << "us headroom="
                << (cap / med) << "x" << std::endl;
    }
  }
}