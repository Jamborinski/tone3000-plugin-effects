// StudioDelay sonic-difference probe.
//
// Renders the REAL engine (plugin/include/effects/studio_delay/StudioDelay.h,
// compiled straight from the plugin tree) for each of the 17 modes with one
// fixed "typical" config, and measures HOW the modes differ sonically:
//
//   (1) Steady-state SPECTRUM -- deterministic white noise through the wet
//       path, DFT at 6 log-spaced bands. Captures the tonal balance each mode
//       imparts (the 13-pole LP cascade vs resonant biquad vs BBD 1/T law vs
//       soft-clip vs phaser). Normalised to a sum-1 distribution so it is a
//       shape, not a level.
//   (2) Impulse-response ECHO STRUCTURE -- a dirac through the wet path.
//       Measures the first-echo sharpness (peak / local-RMS: a clean comb spike
//       is sharp, an allpass-diffused echo is a broad blob) and the total
//       train energy (how long the echo ring lasts).
//
// Then it builds a per-mode signature vector and a 17x17 L2 distance matrix,
// and reports the most-similar and most-distinct mode pairs. This is the
// "do these 17 actually sound different?" answer the dsp-invariants doc
// requires to be MEASURED, not asserted.

#include "StudioDelay.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

namespace {

constexpr double kSr = 48000.0;
// The 6 log-spaced analysis bands (Hz).
const double kBands[6] = {100.0, 250.0, 600.0, 1500.0, 4000.0, 10000.0};
constexpr int kNumBands = 6;

// The fixed "typical" config every mode is measured with, so the only variable
// is the mode. Mod = 0.5 makes the tap wobble visible in the impulse smear.
StudioDelay::Params probeParams(int mode) {
  StudioDelay::Params p;
  p.timeMs = 300.0;
  p.feedback = 0.5;
  p.tone = 0.5;
  p.spread = 0.0;   // L == R -> channel 0 is a clean single-channel readout
  p.mod = 0.5;
  p.modRate = 0.5;
  p.mode = mode;
  p.density = 1.0;  // light diffusion, so the allpass smear is present
  p.ducking = 0.0;
  p.dcBlock = false;
  return p;
}

// Deterministic white noise (fixed seed) so every run is reproducible.
std::vector<float> whiteNoise(int n, float amp, unsigned seed) {
  std::vector<float> out(n);
  std::mt19937 rng(seed);
  std::uniform_real_distribution<float> d(-amp, amp);
  for (auto& x : out) x = d(rng);
  return out;
}

// DFT magnitude at one frequency over a real signal (Goertzel-free direct sum).
double dftMag(const std::vector<float>& x, double hz) {
  double re = 0.0, im = 0.0;
  const double w = 2.0 * M_PI * hz / kSr;
  for (size_t i = 0; i < x.size(); ++i) {
    re += x[i] * std::cos(w * i);
    im -= x[i] * std::sin(w * i);
  }
  return std::sqrt(re * re + im * im) / x.size();
}

struct ModeSonic {
  std::array<double, kNumBands> spec{};   // normalised band distribution
  double sharpness = 0.0;                  // echo peak / local RMS
  double trainRms = 0.0;                   // whole-IR RMS (decay length proxy)
  double echoPeak = 0.0;
};

ModeSonic measureMode(int mode) {
  ModeSonic r;

  // --- (1) Steady-state spectrum -----------------------------------------
  {
    StudioDelay eng;
    eng.prepare(kSr);
    eng.setParams(probeParams(mode));
    eng.reset();
    const int n = 65536;
    const int blk = 4096;
    auto noise = whiteNoise(n, 0.3f, 1234u + static_cast<unsigned>(mode));
    // Block-sized buffer: the engine processes WHATEVER numSamples the buffer
    // carries, so an n-sized buffer here would feed it 61440 samples of
    // uninitialised heap garbage per call (JUCE AudioBuffer does not
    // zero-init) -- the garbage's NaN bit patterns then depend on what the
    // earlier tests allocated and crash a random later test.
    juce::AudioBuffer<float> buf(2, blk);
    std::vector<float> tail;
    tail.reserve(32768);
    // Process in blocks; keep the last 32768 samples of ch0 (steady-state).
    for (int s = 0; s < n; s += blk) {
      for (int c = 0; c < 2; ++c)
        for (int i = 0; i < blk; ++i) buf.setSample(c, i, noise[s + i]);
      eng.process(buf);
      if (s + blk > n - 32768)
        for (int i = std::max(0, n - 32768 - s); i < blk; ++i) tail.push_back(buf.getSample(0, i));
    }
    double sum = 0.0;
    for (int b = 0; b < kNumBands; ++b) { r.spec[b] = dftMag(tail, kBands[b]); sum += r.spec[b]; }
    if (sum > 1e-12)
      for (auto& v : r.spec) v /= sum;
  }

  // --- (2) Impulse-response echo structure --------------------------------
  {
    StudioDelay eng;
    eng.prepare(kSr);
    eng.setParams(probeParams(mode));
    eng.reset();
    const int n = 48000; // 1 s
    juce::AudioBuffer<float> buf(2, n);
    buf.clear();
    buf.setSample(0, 0, 1.0f);
    buf.setSample(1, 0, 1.0f);
    eng.process(buf);
    const int echoC = static_cast<int>(0.300 * kSr); // 14400
    const int win = static_cast<int>(0.020 * kSr);   // +/-20 ms
    double peak = 0.0, localSq = 0.0, totalSq = 0.0;
    for (int i = 0; i < n; ++i) {
      const double v = buf.getSample(0, i);
      totalSq += v * v;
      if (i >= echoC - win && i <= echoC + win) {
        peak = std::max(peak, std::abs(v));
        localSq += v * v;
      }
    }
    const double localRms = std::sqrt(localSq / (2.0 * win));
    r.echoPeak = peak;
    r.sharpness = peak / (localRms + 1e-9);
    r.trainRms = std::sqrt(totalSq / n);
  }

  return r;
}

double l2(const std::vector<double>& a, const std::vector<double>& b) {
  double s = 0.0;
  for (size_t i = 0; i < a.size(); ++i) { const double d = a[i] - b[i]; s += d * d; }
  return std::sqrt(s);
}

} // namespace

// BENCHMARK tier (2026-12-05): sonic-probe artifact harness (trivial sanity EXPECTs only) — opt-in; see script/test-dsp.sh BENCHMARK_TESTS.
TEST(StudioDelaySonicProbe, AnalyzeModes) {
  std::vector<ModeSonic> sonic(StudioDelay::kNumModes);
  for (int m = 0; m < StudioDelay::kNumModes; ++m) sonic[m] = measureMode(m);

  // Normalise the impulse metrics across modes (0..1) so they are comparable
  // to the already-normalised spectrum in the combined signature.
  double maxSharp = 0, maxTrain = 0;
  for (auto& s : sonic) { maxSharp = std::max(maxSharp, s.sharpness); maxTrain = std::max(maxTrain, s.trainRms); }

  std::printf("\n=== StudioDelay 17-mode sonic probe (time=300ms fb=0.5 tone=0.5 mod=0.5 density=1) ===\n");
  std::printf("%-11s | %6s %6s %6s %6s %6s %6s | %7s %8s %7s\n",
              "mode", "100", "250", "600", "1.5k", "4k", "10k", "sharp", "train", "echoPk");
  std::printf("%s\n", std::string(84, '-').c_str());
  for (int m = 0; m < StudioDelay::kNumModes; ++m) {
    std::printf("%-11s |", StudioDelay::modeName(m));
    for (int b = 0; b < kNumBands; ++b) std::printf(" %6.3f", sonic[m].spec[b]);
    std::printf(" | %7.2f %8.4f %7.3f\n", sonic[m].sharpness, sonic[m].trainRms, sonic[m].echoPeak);
  }

  // Per-mode combined signature: 6 normalised bands + normalised sharpness +
  // normalised train energy.
  std::vector<std::vector<double>> sig(StudioDelay::kNumModes);
  for (int m = 0; m < StudioDelay::kNumModes; ++m) {
    sig[m].assign(sonic[m].spec.begin(), sonic[m].spec.end());
    sig[m].push_back(sonic[m].sharpness / (maxSharp + 1e-12));
    sig[m].push_back(sonic[m].trainRms / (maxTrain + 1e-12));
  }

  // 17x17 L2 distance matrix.
  std::vector<std::vector<double>> dist(StudioDelay::kNumModes, std::vector<double>(StudioDelay::kNumModes, 0.0));
  for (int a = 0; a < StudioDelay::kNumModes; ++a)
    for (int b = 0; b < StudioDelay::kNumModes; ++b)
      dist[a][b] = l2(sig[a], sig[b]);

  // Most-similar pairs (smallest non-zero distance) and most-distinct (largest).
  std::vector<std::pair<double, std::pair<int, int>>> pairs;
  for (int a = 0; a < StudioDelay::kNumModes; ++a)
    for (int b = a + 1; b < StudioDelay::kNumModes; ++b)
      pairs.push_back({dist[a][b], {a, b}});
  std::sort(pairs.begin(), pairs.end(), [](auto& x, auto& y) { return x.first < y.first; });

  std::printf("\n=== 8 MOST SIMILAR mode pairs (smallest signature distance) ===\n");
  for (int i = 0; i < 8 && i < (int)pairs.size(); ++i) {
    auto [d, ab] = pairs[i];
    std::printf("  %6.4f  %s <-> %s\n", d, StudioDelay::modeName(ab.first), StudioDelay::modeName(ab.second));
  }
  std::printf("\n=== 8 MOST DISTINCT mode pairs (largest signature distance) ===\n");
  for (int i = (int)pairs.size() - 1; i >= (int)pairs.size() - 8 && i >= 0; --i) {
    auto [d, ab] = pairs[i];
    std::printf("  %6.4f  %s <-> %s\n", d, StudioDelay::modeName(ab.first), StudioDelay::modeName(ab.second));
  }
  std::printf("\n");

  // The probe ran and produced finite, non-degenerate measurements.
  EXPECT_GT(maxSharp, 0.0);
  EXPECT_GT(maxTrain, 0.0);
  for (auto& s : sonic)
    for (auto v : s.spec) EXPECT_TRUE(std::isfinite(v));
}
