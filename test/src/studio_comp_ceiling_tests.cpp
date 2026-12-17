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
//
// C8 CONTAMINATION FIX (WAVE 1, test-only, 2026-12-16): the WAVE 0 harness
// filled ONE stimulus buffer per test and reused it across all 24 configs.
// Because the engine processes IN PLACE and STUDIO VCA (mode 5) drives the
// buffer to exact silence (measured: peak 0.0000 after 350 in-place calls,
// /tmp/zz_decomp_checkpoint.txt §1), the DIGITAL (mode 6) and PARALLEL
// (mode 7) rows were measured on SILENCE, not the 440 Hz sine — silence is
// branch-invariant in the detectors and reads ~13% cheaper than a real sine
// (PARALLEL: 32.6 silent vs 38.8–39.0 fresh). Both tests below now take a
// FRESH makeStimulus() per configuration; the matrix table in the cap comment
// is re-recorded on the fixed harness.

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
// kBlock samples (filled ONCE per configuration; process() then runs in place
// on it — a NEW buffer per config is required, the engine can drive any
// config's buffer to silence and contaminate the next config: the C8 fix).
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
  for (int m = 0; m < StudioCompressor::kNumModes; ++m) {
    for (int lm = 0; lm < 3; ++lm) {
      StudioCompressor e;
      setupStudioComp(e, m, lm);
      // C8 fix: fresh stimulus per config (the engine can silence the buffer
      // in place — a shared buffer contaminates later configs).
      const juce::AudioBuffer<float> buf = makeStimulus();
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
// CAP DERIVATION — cap law computed at the WAVE 0 baseline from the RECORDED
// worst-per-family medians (49.87 none / 46.31 stan / 93.46 hq — all OPTO),
// giving 150 / 140 / 285 us/block. The caps are NOT re-derived by the C8
// re-record below (a test-only wave never loosens the net; the re-recorded
// worst values still sit far under all three caps).
//
// RE-RECORDED TRUE MATRIX — measured 2026-12-16 on this machine (32-core,
// GCC Release, -O3 baseline codegen, load average ~0.7) on the FIXED
// C8 harness (fresh stimulus buffer per configuration; /tmp/zz_wave1_c8_rerun.txt).
// The WAVE 0 table measured DIGITAL (mode 6) and PARALLEL (mode 7) on a
// SILENT buffer: STUDIO VCA (mode 5) drives the shared in-place buffer to
// exact silence, so the modes measured after it saw a zero signal — silence
// is branch-invariant in the detectors and reads ~13% cheaper than the sine
// (PARALLEL: 32.6 silent vs 37.6 fresh; DIGITAL hq 16.6 vs 18.0 fresh).
// True fresh-sine values below; modes 0-5 were always measured on the real
// sine (mode 0 runs first on the shared buffer) and agree with WAVE 0 except
// the known machine-dependent rows.
//   mode  latency   run1     run2     (WAVE 0 run1 for reference)
//   0 OPTO       none  49.83    49.75    (49.13)
//   0 OPTO       stan  56.09    57.77    (45.93)  <- machine-dependent row:
//        this box's OPTO rows swing widely (the decomposition measured
//        45.65-46.38 stan / 38.75 none HERE with the zz harness); the
//        methodology is unchanged by C8 (mode 0 ran first on a fresh buffer
//        in both harnesses). 3x today's worst (57.77) would be 173; the cap
//        stays at the WAVE 0-recorded 140 — the strict side.
//   0 OPTO       hq    92.42    92.19    (93.43)
//   1 FET BLUE   none  20.23    20.07    (20.11)
//   1 FET BLUE   stan  20.23    20.14    (20.99)
//   1 FET BLUE   hq    40.71    40.54    (40.52)
//   2 VCA        none   8.25     8.22     (8.23)
//   2 VCA        stan   8.24     8.22     (8.22)
//   2 VCA        hq    14.35    14.32    (14.28)
//   3 BUS        none  21.04    21.19    (16.55) <- machine-dependent row
//        (the decomposition's fresh-process D-matrix measured 22.16 here)
//   3 BUS        stan  24.95    25.22    (21.26) <- same box drift
//   3 BUS        hq    27.83    27.93    (24.67)
//   4 FET BLACK  none  19.32    19.30    (19.24)
//   4 FET BLACK  stan  19.32    19.32    (20.21)
//   4 FET BLACK  hq    38.94    38.89    (39.78)
//   5 STUDIO VCA none   4.51     4.48     (4.45)
//   5 STUDIO VCA stan   4.49     4.48     (4.46)
//   5 STUDIO VCA hq     4.73     4.71     (4.67)
//   6 DIGITAL    none   8.82     8.84     (7.72  <- WAS MEASURED ON SILENCE)
//   6 DIGITAL    stan   8.84     8.85     (7.72  <- WAS MEASURED ON SILENCE)
//   6 DIGITAL    hq    17.98    17.89    (16.60 <- WAS MEASURED ON SILENCE)
//   7 PARALLEL   none  37.60    37.58    (32.65 <- WAS MEASURED ON SILENCE)
//   7 PARALLEL   stan  37.56    37.57    (32.63 <- WAS MEASURED ON SILENCE)
//   7 PARALLEL   hq    37.57    37.59    (32.62 <- latency-invariant row,
//        as expected: PARALLEL runs the native-rate path at any setting)
// Cap law: 3x the worst measured median WITHIN each latency family at the
// WAVE 0 recorded baseline (house keep-efficient relaxation); the caps below
// are unchanged by the C8 re-record — every re-recorded row sits far under
// its family cap (worst headroom: OPTO stan 57.77 vs 140 = 2.4x).
constexpr double kStudioCompCeilingNoneUs = 150.0;  // 3x WAVE 0 worst None 49.87 = 149.6
constexpr double kStudioCompCeilingStanUs = 140.0;  // 3x WAVE 0 worst Stan 46.31 = 138.9
constexpr double kStudioCompCeilingHqUs = 285.0;    // 3x WAVE 0 worst HQ 93.46 = 280.4

TEST(StudioCompCeiling, CpuGuardPerLatencyFamily) {
  for (int m = 0; m < StudioCompressor::kNumModes; ++m) {
    for (int lm = 0; lm < 3; ++lm) {
      StudioCompressor e;
      setupStudioComp(e, m, lm);
      // House cold-start policy: run the protocol twice, guard the SECOND.
      // C8 fix: fresh stimulus per config (see the C8 note at the top).
      const juce::AudioBuffer<float> buf = makeStimulus();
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