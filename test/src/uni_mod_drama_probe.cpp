// UniMod drama probe (2026-12 ear-pass: "I can hear the effect but it's more
// subtle than I would expect"). MEASUREMENT harness for the Uni-Vibe
// character: notch trajectory over the LFO cycle, throb depth, LDR swing vs
// the S1 Table-1 calibration, per-stage contribution, and the feedback
// mapping audit. Diagnostic tests print sweep tables (house style: the hunt
// tables are std::cout, the guards are EXPECT_*); the asserted drama guards
// at the bottom pin the tuned character so it cannot regress silently.
//
// Method notes:
// - The engine is probed COLD-START AT the target params (setParams before
//   prepare, the uni_mod_tests.cpp lesson) so the LFO phase is exactly
//   frac((t+1)*rate/fs) and the LDR trajectory is the periodic steady state
//   after the settle cycles.
// - drive = 0 for the response probes (the clipper is the only nonlinear
//   stage; with drive = 0 the engine is linear time-varying and a per-bin
//   correlation at the probe frequency IS the local magnitude response).
// - Notch depth is measured at the AUDIBLE surface: the Chorus-mode engine
//   output = stack + match-trimmed internal dry leg (the mode mixer).
#include "UniMod.h"

#include "test_helpers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <iomanip>
#include <vector>

// The friend declared in UniMod.h -- test-only introspection.
class UniModDramaProbeAccess {
 public:
  static double ldrR(const UniMod& d, int ch, int n) { return d.ldrR_[ch][n]; }
  static double lfoPhase(const UniMod& d) { return d.lfoPhase_; }
  static void setStageMask(UniMod& d, int mask) { d.stageMask_ = mask; }
};

namespace {

constexpr double kFsP = 48000.0;
constexpr double kTwoPiP = 6.283185307179586;

// The documented probe operating point: engine defaults with drive forced to
// 0 (linear probe) -- speed 0.5 (~1 Hz), intensity 0.65, swirl 0.25, match
// 0.5, tone/width noon, feedback per-call, Chorus mode.
UniMod::Params dramaParams(double feedback = 0.0) {
  UniMod::Params p;  // defaults
  p.drive = 0.0;
  p.feedback = feedback;
  return p;
}

// Render `input` (mono) through a fresh engine; returns channel 0.
std::vector<float> renderMono(const UniMod::Params& p,
                              const std::vector<float>& input,
                              int stageMask = -1) {
  UniMod d;
  d.setParams(p);
  d.prepare(kFsP);
  if (stageMask >= 0) UniModDramaProbeAccess::setStageMask(d, stageMask);
  std::vector<float> out(input.size());
  juce::AudioBuffer<float> buf(1, 512);
  for (size_t off = 0; off < input.size(); off += 512) {
    const int n = static_cast<int>(
        std::min<size_t>(512, input.size() - off));
    buf.clear();
    for (int i = 0; i < n; ++i) buf.setSample(0, i, input[off + i]);
    d.process(buf);
    for (int i = 0; i < n; ++i) out[off + i] = buf.getSample(0, i);
  }
  return out;
}

size_t settleSamples(int settleCycles, double rate) {
  return static_cast<size_t>(settleCycles * std::ceil(kFsP / rate));
}

// Per-LFO-phase-bin magnitude response at one probe frequency.
// Bins the measured region by the analytic LFO phase and correlates the
// output against e^{-j2pi f t} per bin (rectangular window; the probe is a
// pure tone so no leakage correction is needed). Returns gain per bin
// (1.0 = unity through the engine) plus the per-bin sample counts.
struct PhaseBins {
  std::vector<double> gain;
  std::vector<int> counts;
};

PhaseBins phaseBinnedResponse(const UniMod::Params& p, double probeHz,
                              int settleCycles, int measCycles, int nBins) {
  const double rate = UniMod::speedToHz(p.speed);
  const double cycSamples = kFsP / rate;
  const size_t total = static_cast<size_t>((settleCycles + measCycles) *
                                           std::ceil(cycSamples));
  std::vector<float> in(total, 0.0f);
  const double amp = 0.25;
  for (size_t t = 0; t < total; ++t)
    in[t] = static_cast<float>(
        amp * std::sin(kTwoPiP * probeHz * t / kFsP));
  const auto y = renderMono(p, in);

  PhaseBins bins;
  bins.gain.assign(nBins, 0.0);
  bins.counts.assign(nBins, 0);
  std::vector<std::complex<double>> acc(nBins, {0.0, 0.0});
  for (size_t t = settleSamples(settleCycles, rate); t < total; ++t) {
    const double phase = std::fmod((t + 1.0) * rate / kFsP, 1.0);
    const int b = std::min(nBins - 1, static_cast<int>(phase * nBins));
    const double w = -kTwoPiP * probeHz * t / kFsP;
    acc[b] += std::complex<double>(y[t] * std::cos(w), y[t] * std::sin(w));
    bins.counts[b]++;
  }
  for (int b = 0; b < nBins; ++b) {
    const double n = static_cast<double>(bins.counts[b]);
    bins.gain[b] = n > 0 ? 2.0 * std::abs(acc[b]) / (amp * n) : 0.0;
  }
  return bins;
}

// Chord stimulus (same family as uni_mod_tests.cpp makeChord): open-E
// partials, 30 ms attack, held.
std::vector<float> dramaChord(int frames, double amp = 0.2) {
  static const double kFreqs[] = {82.41, 123.47, 164.81, 196.0, 246.94};
  std::vector<float> x(static_cast<size_t>(frames), 0.0f);
  const int attack = static_cast<int>(0.03 * kFsP);
  for (int i = 0; i < frames; ++i) {
    const double t = static_cast<double>(i) / kFsP;
    const double env =
        std::min(1.0, i / static_cast<double>(attack));
    double s = 0.0;
    for (double f : kFreqs) s += std::sin(kTwoPiP * f * t);
    x[i] = static_cast<float>(amp * env * s);
  }
  return x;
}

// Envelope fold over the LFO cycle: block-RMS envelope (256 samples) folded
// by the analytic LFO phase; returns the per-bin mean envelope.
std::vector<double> foldedEnvelope(const std::vector<float>& y, double rate,
                                   int settleCycles, int measCycles,
                                   int nBins) {
  std::vector<double> acc(nBins, 0.0);
  std::vector<int> cnt(nBins, 0);
  const size_t settle = settleSamples(settleCycles, rate);
  const size_t end = std::min(y.size(),
      settle + static_cast<size_t>(measCycles * std::ceil(kFsP / rate)));
  for (size_t off = settle; off + 256 <= end; off += 256) {
    double e = 0.0;
    for (int i = 0; i < 256; ++i) e += y[off + i] * y[off + i];
    e = std::sqrt(e / 256.0);
    const double phase =
        std::fmod((off + 128.0) * rate / kFsP, 1.0);
    const int b = std::min(nBins - 1, static_cast<int>(phase * nBins));
    acc[b] += e;
    cnt[b]++;
  }
  for (int b = 0; b < nBins; ++b)
    if (cnt[b] > 0) acc[b] /= cnt[b];
  return acc;
}

double rmsOf(const std::vector<float>& v, size_t from, size_t to) {
  double acc = 0.0;
  for (size_t i = from; i < to; ++i) acc += v[i] * v[i];
  return to > from ? std::sqrt(acc / (to - from)) : 0.0;
}

// Per-LFO-phase-bin notch trajectory: deepest notch per bin + its frequency,
// count of separate notches below -6 dB (the paper's "double beat" signature
// needs >= 2), and the sweep summary (deepest dB, notch-Hz ratio). Shared by
// the diagnostic print and the asserted drama guards so both run the SAME
// arithmetic.
struct NotchTraj {
  std::vector<double> notchHz, depthDb;  // per phase bin
  std::vector<int> notchCount;
  double deepestDb = 0.0;
  double sweepRatio = 0.0;
  int maxCount = 0;
};

NotchTraj computeNotchTrajectory(const UniMod::Params& p, int settleCycles,
                                 int measCycles, int nBins) {
  // Log grid, 1/12-octave steps 100 Hz .. 16 kHz. Starts ABOVE the 80 Hz
  // DC-block corner on purpose: below it both legs (dry tap + stack input)
  // roll off together and the "notch" metric measures the DC-block skirt,
  // not phase cancellation.
  std::vector<double> freqs;
  for (double f = 100.0; f <= 16000.1; f *= std::pow(2.0, 1.0 / 12.0))
    freqs.push_back(f);
  std::vector<std::vector<double>> gain(freqs.size());
  for (size_t fi = 0; fi < freqs.size(); ++fi)
    gain[fi] = phaseBinnedResponse(p, freqs[fi], settleCycles, measCycles, nBins).gain;

  NotchTraj t;
  t.notchHz.assign(nBins, 0.0);
  t.depthDb.assign(nBins, 0.0);
  t.notchCount.assign(nBins, 0);
  for (int b = 0; b < nBins; ++b) {
    double plateau = 0.0, mn = 1e30;
    size_t argMin = 0;
    for (size_t fi = 0; fi < freqs.size(); ++fi)
      plateau = std::max(plateau, gain[fi][b]);
    // Per-grid-point depth in dB (the count below must compare dB, not the
    // linear gain -- first run compared gain < -6.0 and never fired).
    std::vector<double> depth(freqs.size());
    for (size_t fi = 0; fi < freqs.size(); ++fi) {
      depth[fi] = 20.0 * std::log10(std::max(gain[fi][b], 1e-9) / plateau);
      if (gain[fi][b] < mn) { mn = gain[fi][b]; argMin = fi; }
    }
    t.depthDb[b] = 20.0 * std::log10(std::max(mn, 1e-9) / plateau);
    t.notchHz[b] = freqs[argMin];
    // Local minima below -6 dB, requiring a >= +3 dB rise between them.
    bool inNotch = false;
    double runMin = 1e30;
    for (size_t fi = 0; fi < freqs.size(); ++fi) {
      const double g = depth[fi];
      if (g < -6.0) {
        if (!inNotch) { inNotch = true; t.notchCount[b]++; runMin = g; }
        runMin = std::min(runMin, g);
      } else if (inNotch && g > runMin + 3.0) {
        inNotch = false;
      }
    }
  }
  double fMin = 1e30, fMax = 0.0;
  for (int b = 0; b < nBins; ++b) {
    if (t.depthDb[b] < -3.0) {  // only bins with a real notch count for the sweep
      fMin = std::min(fMin, t.notchHz[b]);
      fMax = std::max(fMax, t.notchHz[b]);
    }
    t.deepestDb = std::min(t.deepestDb, t.depthDb[b]);
    t.maxCount = std::max(t.maxCount, t.notchCount[b]);
  }
  t.sweepRatio = fMax / std::max(fMin, 1e-9);
  return t;
}

// Throb depth: folded-envelope (peak - trough) / mean, in %, of the Chorus
// engine output over the LFO cycle on the chord probe.
struct ThrobMetrics {
  double peak = 0.0, trough = 0.0, mean = 0.0;
  double depthPct = 0.0;
};

ThrobMetrics computeThrob(double feedback, int seconds = 8) {
  UniMod::Params p = dramaParams(feedback);
  p.drive = 0.5;  // defaults otherwise (envelope does not need linearity)
  const double rate = UniMod::speedToHz(p.speed);
  const auto y = renderMono(p, dramaChord(48000 * seconds));
  const auto env = foldedEnvelope(y, rate, 3, 4, 32);
  ThrobMetrics m;
  m.trough = 1e30;
  for (double e : env) {
    m.peak = std::max(m.peak, e);
    m.trough = std::min(m.trough, e);
    m.mean += e;
  }
  m.mean /= env.size();
  m.depthPct = 100.0 * (m.peak - m.trough) / std::max(m.mean, 1e-12);
  return m;
}

}  // namespace

// ---------------------------------------------------------------------------
// STEP 1a -- notch trajectory over the LFO cycle at the defaults.
// ---------------------------------------------------------------------------

// BENCHMARK tier (2026-12-05): diagnostic table (shipped thresholds live in the asserted UniModDrama guards) — opt-in; see script/test-dsp.sh BENCHMARK_TESTS.
TEST(UniModDramaProbe, NotchTrajectoryAtDefaults) {
  constexpr int kSettle = 3, kMeas = 4, kBins = 32;
  const NotchTraj t = computeNotchTrajectory(dramaParams(), kSettle, kMeas, kBins);

  std::cout << "  [notch] bin  phase   notchHz   depthDb  nNotches\n";
  for (int b = 0; b < kBins; ++b)
    std::cout << "  [notch] " << std::setw(3) << b << "  "
              << std::fixed << std::setprecision(3) << b / 32.0 << "  "
              << std::setw(8) << t.notchHz[b] << "  " << std::setw(7)
              << t.depthDb[b] << "  " << t.notchCount[b] << "\n";
  std::cout << "  [notch] deepest=" << t.deepestDb << " dB  notchHz sweep x"
            << t.sweepRatio << "  max simultaneous notches=" << t.maxCount
            << std::endl;

  // Sanity only in the probe test -- the shipped thresholds live in the
  // drama guards below.
  ASSERT_TRUE(std::isfinite(t.deepestDb));
}

// ---------------------------------------------------------------------------
// STEP 1b -- throb depth (envelope modulation of the wet output).
// ---------------------------------------------------------------------------

// BENCHMARK tier (2026-12-05): diagnostic table, no assertions — opt-in; see script/test-dsp.sh BENCHMARK_TESTS.
TEST(UniModDramaProbe, ThrobDepthAtDefaults) {
  for (double fb : {0.0, 1.0}) {
    const ThrobMetrics m = computeThrob(fb);
    std::cout << "  [throb] fb=" << fb << " envPeak=" << m.peak
              << " trough=" << m.trough << " mean=" << m.mean
              << " depth%=" << m.depthPct << " pk/tr="
              << (m.trough > 0 ? m.peak / m.trough : 0.0) << " ("
              << 20.0 * std::log10(m.peak / std::max(m.trough, 1e-12)) << " dB)"
              << std::endl;
  }
}

// ---------------------------------------------------------------------------
// STEP 1c -- LDR swing + wo bands vs the S1 Table-1 calibration.
// ---------------------------------------------------------------------------

// BENCHMARK tier (2026-12-05): diagnostic table, no assertions — opt-in; see script/test-dsp.sh BENCHMARK_TESTS.
TEST(UniModDramaProbe, LdrSwingAndWoBands) {
  UniMod d;
  const UniMod::Params p = dramaParams();
  d.setParams(p);
  d.prepare(kFsP);
  const double rate = UniMod::speedToHz(p.speed);
  const size_t cycles = 8;
  const size_t total = cycles * static_cast<size_t>(std::ceil(kFsP / rate));
  std::vector<float> in(total, 0.0f);
  for (size_t t = 0; t < total; ++t)
    in[t] = 0.25f * static_cast<float>(
        std::sin(kTwoPiP * 440.0 * t / kFsP));
  juce::AudioBuffer<float> buf(1, 64);
  std::vector<double> rMin(UniMod::kNumStages, 1e30),
      rMax(UniMod::kNumStages, 0.0),
      woMin(UniMod::kNumStages, 1e30), woMax(UniMod::kNumStages, 0.0);
  const size_t settleSamples = total / 4;
  for (size_t off = 0; off + 64 <= total; off += 64) {
    buf.clear();
    for (int i = 0; i < 64; ++i) buf.setSample(0, i, in[off + i]);
    d.process(buf);
    if (off < settleSamples) continue;
    for (int n = 0; n < UniMod::kNumStages; ++n) {
      const double r = UniModDramaProbeAccess::ldrR(d, 0, n);
      rMin[n] = std::min(rMin[n], r);
      rMax[n] = std::max(rMax[n], r);
      const double wo = (1.0 + UniMod::kCdcRatio) /
                        (UniMod::kCdcRatio * (r + UniMod::kR6Ohms) *
                         UniMod::kStageCapF[n]) / kTwoPiP;
      woMin[n] = std::min(woMin[n], wo);
      woMax[n] = std::max(woMax[n], wo);
    }
  }
  std::cout << "  [ldr] stage   Rmin(k)   Rmax(M)   woMin(Hz)  woMax(Hz)  "
               "S1bright   S1dark\n";
  for (int n = 0; n < UniMod::kNumStages; ++n) {
    std::cout << "  [ldr] " << n << "       " << std::fixed
              << std::setprecision(1) << rMin[n] / 1e3 << "     "
              << rMax[n] / 1e6 << "     " << std::setprecision(1)
              << woMin[n] << "     " << woMax[n] << "     "
              << UniMod::kStageBrightOhm[n] / 1e3 << "k   "
              << UniMod::kStageDarkOhm[n] / 1e6 << "M\n";
  }
}

// ---------------------------------------------------------------------------
// STEP 1d -- per-stage contribution: notch depth + throb with each stage
// disabled (test-only stage mask) and soloed.
// ---------------------------------------------------------------------------

// BENCHMARK tier (2026-12-05): diagnostic table, no assertions — opt-in; see script/test-dsp.sh BENCHMARK_TESTS.
TEST(UniModDramaProbe, PerStageContribution) {
  // Coarse notch metric: deepest point over a 1/6-octave grid x 16 phase
  // bins at defaults. Cheap but sensitive to "did this stage matter".
  auto deepestNotch = [](int mask) {
    std::vector<double> freqs;
    for (double f = 50.0; f <= 12000.1; f *= std::pow(2.0, 1.0 / 6.0))
      freqs.push_back(f);
    // Per-frequency depth (min over phase bins vs the max at that freq),
    // then the min over freq AND bins.
    double deepest = 0.0;
    for (double f : freqs) {
      const auto bins = phaseBinnedResponse(dramaParams(), f, 3, 2, 16);
      double mn = 1e30, mx = 0.0;
      for (double g : bins.gain) { mn = std::min(mn, g); mx = std::max(mx, g); }
      deepest = std::min(deepest, 20.0 * std::log10(std::max(mn, 1e-9) / mx));
    }
    return deepest;
  };
  auto throbPct = [](int mask) {
    const double rate = UniMod::speedToHz(0.5);
    const auto y = renderMono(dramaParams(0.0), dramaChord(48000 * 5), mask);
    const auto env = foldedEnvelope(y, rate, 2, 2, 16);
    double pk = 0.0, tr = 1e30, mean = 0.0;
    for (double e : env) { pk = std::max(pk, e); tr = std::min(tr, e); mean += e; }
    mean /= env.size();
    return 100.0 * (pk - tr) / std::max(mean, 1e-12);
  };

  struct Row { const char* name; int mask; };
  const Row rows[] = {
      {"all4", 0b1111}, {"no0", 0b1110}, {"no1", 0b1101},
      {"no2", 0b1011},  {"no3", 0b0111}, {"only0", 0b0001},
      {"only1", 0b0010}, {"only2", 0b0100}, {"only3", 0b1000},
  };
  std::cout << "  [stage] config   deepestNotchDb  throbPct\n";
  for (const auto& r : rows)
    std::cout << "  [stage] " << std::setw(7) << r.name << "        "
              << std::fixed << std::setprecision(2) << deepestNotch(r.mask)
              << "        " << throbPct(r.mask) << "\n";
}

// ---------------------------------------------------------------------------
// STEP 1 (steering addendum) -- feedback mapping audit: static loop-gain
// boost at feedback=1.0 vs 0.0, and the modulated notch depth at max
// feedback (the "jet-plane-y" -20 dB reference territory).
// ---------------------------------------------------------------------------

// BENCHMARK tier (2026-12-05): diagnostic table, no assertions — opt-in; see script/test-dsp.sh BENCHMARK_TESTS.
TEST(UniModDramaProbe, FeedbackLoopAudit) {
  // Static boost: intensity=0 (dark static cells), sine grid, fb 0 vs 1.
  std::cout << "  [fb] static boost (intensity=0): freq  gainFb0  gainFb1  boostDb\n";
  double peakBoost = 0.0, peakAt = 0.0;
  for (double f = 50.0; f <= 16000.1; f *= 2.0) {
    auto measure = [&](double fb) {
      UniMod::Params p = dramaParams(fb);
      p.intensity = 0.0;
      p.swirl = 0.0;
      const size_t n = 48000;
      std::vector<float> in(n, 0.0f);
      for (size_t t = 0; t < n; ++t)
        in[t] = 0.25f * static_cast<float>(std::sin(kTwoPiP * f * t / kFsP));
      const auto y = renderMono(p, in);
      double re = 0.0, im = 0.0;
      for (size_t t = n / 2; t < n; ++t) {
        const double w = -kTwoPiP * f * t / kFsP;
        re += y[t] * std::cos(w);
        im += y[t] * std::sin(w);
      }
      return 2.0 * std::hypot(re, im) / (0.25 * (n / 2));
    };
    const double g0 = measure(0.0), g1 = measure(1.0);
    const double boost = 20.0 * std::log10(g1 / std::max(g0, 1e-12));
    if (boost > peakBoost) { peakBoost = boost; peakAt = f; }
    std::cout << "  [fb] " << std::setw(7) << std::fixed
              << std::setprecision(0) << f << "   " << std::setprecision(3)
              << g0 << "   " << g1 << "   " << std::setprecision(2) << boost
              << "\n";
  }
  std::cout << "  [fb] peak static boost=" << peakBoost << " dB at "
            << peakAt << " Hz\n";

  // Modulated notch at max feedback (same trajectory metric as the probe
  // above, coarse grid).
  auto deepest = [](double fb) {
    std::vector<double> freqs;
    for (double f = 50.0; f <= 12000.1; f *= std::pow(2.0, 1.0 / 6.0))
      freqs.push_back(f);
    double deepest = 0.0;
    for (double f : freqs) {
      const auto bins = phaseBinnedResponse(dramaParams(fb), f, 3, 2, 16);
      double mn = 1e30, mx = 0.0;
      for (double g : bins.gain) { mn = std::min(mn, g); mx = std::max(mx, g); }
      deepest = std::min(deepest, 20.0 * std::log10(std::max(mn, 1e-9) / mx));
    }
    return deepest;
  };
  std::cout << "  [fb] deepest notch fb=0: " << deepest(0.0)
            << " dB   fb=1: " << deepest(1.0) << " dB\n";
}
// ---------------------------------------------------------------------------
// ASSERTED drama guards (2026-12 retune, supervisor-approved). The ear-pass
// that started this pass -- "I can hear the effect but it's more subtle than
// I would expect" / "at the default feedback of 0% the effect is barely
// noticeable" -- must not be able to regress silently: these pin the tuned
// Uni-Vibe character with thresholds taken from the measurements below.
// All numbers are the tuned engine at the defaults (speed noon ~1 Hz,
// intensity 0.65, swirl 0.25, match 0.5, drive 0 for the linear response
// probes), measured 2026-12 with kChorusDryMax = 0.6, kLegAlpha = 0.90,
// kLegBetaInv = 0.70.
// ---------------------------------------------------------------------------

TEST(UniModDrama, NotchDepthAndSweepAtDefaults) {
  // Measured (fine grid, 32 phase bins): deepest = -21.56 dB, notch-Hz
  // sweep x16.0 (100 .. 1600 Hz), max simultaneous notches = 2.
  // Thresholds: -20 dB / x8 / 2 notches -- the depth and sweep thresholds
  // sit one clean step inside the measurement (1.56 dB and 2x margin); the
  // notch-count threshold has ZERO margin by design: >= 2 simultaneous
  // notches IS the paper's "double beat" signature (S1 Fig-9), so any retune
  // that collapses it to a single shallow notch must trip here.
  const NotchTraj t = computeNotchTrajectory(dramaParams(), 3, 4, 32);
  std::cout << "  [drama] notch deepest=" << t.deepestDb << " dB sweep x"
            << t.sweepRatio << " notches=" << t.maxCount << std::endl;
  EXPECT_LE(t.deepestDb, -20.0)
      << "deepest notch shallower than -20 dB -- the swept notch no longer "
         "reaches stock-Uni-Vibe depth (Keen: stock 2nd notch ~12 dB, mods "
         "-20 dB)";
  EXPECT_GE(t.sweepRatio, 8.0)
      << "notch sweep range under 8:1 -- the LFO no longer walks the notch "
         "across a musical range";
  EXPECT_GE(t.maxCount, 2)
      << "fewer than 2 simultaneous notches -- the double-beat signature is "
         "gone";
}

TEST(UniModDrama, ThrobDepthAtDefaultsAndMaxFeedback) {
  // Measured: fb=0 -> 95.3% folded-envelope depth, fb=1 -> 136.8%.
  // Thresholds 60% / 100%: >35 points of margin at fb=0 (an audible throb
  // needs the envelope to swing by more than its own mean), and the fb=1
  // threshold pins the steering's feedback-audibility finding -- at max
  // feedback the throb must stay DEEPER than the 100% line, not be damped
  // by the resonance.
  const ThrobMetrics m0 = computeThrob(0.0);
  const ThrobMetrics m1 = computeThrob(1.0);
  std::cout << "  [drama] throb fb0=" << m0.depthPct << "% fb1="
            << m1.depthPct << "%" << std::endl;
  EXPECT_GE(m0.depthPct, 60.0)
      << "throb envelope depth under 60% at fb=0 -- the effect is back to "
         "mild chorus-like coloration (the exact 2026-12 user complaint)";
  EXPECT_GE(m1.depthPct, 100.0)
      << "throb envelope depth under 100% at fb=1 -- feedback must deepen, "
         "not damp, the throb";
}

TEST(UniModDrama, FeedbackSweepDeepensNotch) {
  // Steering (mid-run user observation): "at the default feedback of 0% the
  // effect is barely noticeable but when I bring it up I can hear it". The
  // guard pins the second half: max feedback must resonate the stack into
  // deep notches and deepen them vs open loop (reference: mods -20 dB
  // "jet-plane-y"; measured fb=1 deepest -73.4 dB vs fb=0 -18.6 dB on the
  // coarse 1/6-octave grid). The open-loop depth itself is pinned by
  // NotchDepthAndSweepAtDefaults (-20 dB).
  const NotchTraj t0 = computeNotchTrajectory(dramaParams(0.0), 3, 4, 32);
  const NotchTraj t1 = computeNotchTrajectory(dramaParams(1.0), 3, 4, 32);
  std::cout << "  [drama] notch fb0=" << t0.deepestDb << " dB fb1="
            << t1.deepestDb << " dB" << std::endl;
  EXPECT_LE(t1.deepestDb, -20.0)
      << "feedback=1 deepest notch shallower than the -20 dB mods reference "
         "-- the feedback knob no longer resonates the stack into deep "
         "notches (measured ~-73 dB coarse grid)";
  EXPECT_LT(t1.deepestDb, t0.deepestDb)
      << "feedback=1 did not deepen the notch vs feedback=0 -- the "
         "audibility jump the user reported is gone";
}
