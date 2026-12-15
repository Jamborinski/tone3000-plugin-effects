// Vibrato (EffectKind::Vibrato): the dedicated pitch-vibrato block -- a
// modulated delay read (one line per side, shared LFO phase + a per-side
// phase offset for the Spread) with four LFO-shape modes. The mode battery +
// engine laws are pinned here (the JuneChorus mode-wave / UniMod wave patterns).
//
//   VibratoTest        engine basics + the modulation-family metric
//                      substitution (amplitude invariance, no-impulse,
//                      interior==full jump-RMS; click-index/6-sigma do NOT
//                      apply to a modulation family -- counts are INFO).
//   VibratoSweepTest   the six-knob 0->1 sweep liveness gates.
//   VibratoModeTest    golden digests, churn isolation, pairwise distinctness,
//                      boundedness at fb max, mode clamp/names, zero-seed,
//                      click-free flips, restore-never-fires-an-edge.
//   VibratoChainTest   the real-carrier laws: fresh-block defaults, per-knob
//                      liveness through setBlockParam, the knob-grid no-clip
//                      ceiling, the factory preset rows, the preset Store
//                      round trip, and the real save/restore cycle.
//   VibratoGuardTest   the burst-domain perceptual guards (rate law, Tape
//                      darkness, Modern quadrature, Random warble, feedback
//                      ring) -- each with a NEGATIVE CONTROL (the reference
//                      mode must fail the differentiation criterion).
//   VibratoStabilityTest  sample-rate x block-size x lane grid, silence law,
//                      cold-start determinism.
//   VibratoLevelTest   the level law across all four modes.
// (script/test-dsp.sh's shard plan keys on these names.)

#include "Vibrato.h"

#include "ChainBlock.h"
#include "Processor.h"
#include "PresetStore.h"
#include "model/ChainState.h"

#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr int kBlock = 512;
constexpr double kChainFs = 48000.0;
constexpr int kChainBlock = 512;
// The control smoothing is a 5 ms one-pole (1 ms on the read offset, 25 ms on
// the S&H): 16 prime blocks (~170 ms) = e^-34 on the 5 ms pole -- every live
// scalar has SETTLED before the measurement window (the UniMod prime-law,
// retuned for this engine's taus).
constexpr int kPrimeBlocks = 16;

// --- digest / distinctness helpers (the FNV-1a + nrmsd laws) -----------------
std::uint32_t viDigest(const std::vector<float>& v) {
  std::uint32_t h = 2166136261u;
  for (const float s : v) {
    std::uint32_t w;
    std::memcpy(&w, &s, sizeof(w));
    h ^= w;
    h *= 16777619u;
  }
  return h;
}

double viPairNrmsd(const std::vector<float>& a, const std::vector<float>& b) {
  double num = 0.0, den = 0.0;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
    num += d * d;
    den += static_cast<double>(b[i]) * static_cast<double>(b[i]);
  }
  return den > 0.0 ? std::sqrt(num / den) : 0.0;
}

std::vector<float> viConcat(const std::vector<float>& l,
                            const std::vector<float>& r) {
  std::vector<float> v;
  v.reserve(l.size() + r.size());
  v.insert(v.end(), l.begin(), l.end());
  v.insert(v.end(), r.begin(), r.end());
  return v;
}

// Deterministic noise-like stimulus (xorshift32, fixed seed -- identical bytes
// on every run; the BBD golden-test seed law).
std::vector<float> viNoise(int n, std::uint32_t seed, float amp) {
  std::vector<float> v(static_cast<size_t>(n));
  std::uint32_t s = seed;
  for (int i = 0; i < n; ++i) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    const double u = (static_cast<double>(s) / 4294967295.0) * 2.0 - 1.0;
    v[static_cast<size_t>(i)] = amp * static_cast<float>(u);
  }
  return v;
}

std::vector<float> viSine(int n, double freq, double amp) {
  std::vector<float> v(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
    v[static_cast<size_t>(i)] = static_cast<float>(
        amp * std::sin(2.0 * kPi * freq * static_cast<double>(i) / kFs));
  return v;
}

// The house CONTINUOUS reference (the level-law stimulus): a 440 Hz sine bed
// plus an exponentially-decaying 5-partial pluck every 250 ms -- sustained
// AND transient content in one render.
std::vector<float> viRefStim(int n) {
  std::vector<float> v(static_cast<size_t>(n), 0.0f);
  static const double kFreqs[] = {82.41, 123.47, 164.81, 196.0, 246.94};
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / kFs;
    double s = 0.25 * std::sin(2.0 * kPi * 440.0 * t);
    const int period = 12000;  // 250 ms
    const int ph = i % period;
    if (ph < 33600)  // 700 ms decay window
      for (double f : kFreqs)
        s += 0.05 * std::exp(-static_cast<double>(ph) / 9600.0) *
             std::sin(2.0 * kPi * f * t);
    v[static_cast<size_t>(i)] = static_cast<float>(s);
  }
  return v;
}

// The house deterministic chord stimulus (uni_mod's makeChord, vi-ported):
// open-E partials, 30 ms attack, held, amp scales the sum. The knob-grid
// probe uses it (the house precedent) -- a pure sine sitting ON a feedback
// comb peak is an adversarial input, not the grid's contract.
std::vector<float> viChord(int frames, double amp = 0.2) {
  static const double kFreqs[] = {82.41, 123.47, 164.81, 196.0, 246.94};
  std::vector<float> x(static_cast<size_t>(frames), 0.0f);
  const int attack = static_cast<int>(0.03 * kFs);
  for (int i = 0; i < frames; ++i) {
    const double t = static_cast<double>(i) / kFs;
    const double env = std::min(1.0, static_cast<double>(i) / attack);
    double s = 0.0;
    for (double f : kFreqs)
      s += std::sin(2.0 * kPi * f * t);
    x[static_cast<size_t>(i)] = static_cast<float>(amp * env * s);
  }
  return x;
}

double viRmsOf(const std::vector<float>& v) {
  double acc = 0.0;
  for (const float s : v)
    acc += static_cast<double>(s) * static_cast<double>(s);
  return v.empty() ? 0.0 : std::sqrt(acc / static_cast<double>(v.size()));
}

double viMeanRect(const std::vector<float>& v, size_t from = 0,
                  size_t to = static_cast<size_t>(-1)) {
  double acc = 0.0;
  size_t n = 0;
  for (size_t i = from; i < std::min(to, v.size()); ++i) {
    acc += std::fabs(static_cast<double>(v[i]));
    ++n;
  }
  return n > 0 ? acc / static_cast<double>(n) : 0.0;
}

float viPeakOf(const std::vector<float>& v) {
  float pk = 0.0f;
  for (float s : v)
    pk = std::max(pk, std::fabs(s));
  return pk;
}

double viMaxAbsDiff(const std::vector<float>& a, const std::vector<float>& b) {
  double m = 0.0;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i)
    m = std::max(m, std::fabs(static_cast<double>(a[i]) - b[i]));
  return m;
}

// Factory-default Params at the given mode (the Params struct defaults ARE
// the factory dials: rate .5 depth .5 time .4 spread 0 tone .5 fb 0).
Vibrato::Params viModeParams(int mode) {
  Vibrato::Params p;
  p.mode = mode;
  return p;
}

struct ViRender {
  std::vector<float> L, R;
};

// One engine render at the given mode with optional mutations. Stage 1 is the
// live mode entry (mode != 0 latches the live edge), stage 2 dials the
// mutations on top (same mode: no re-edge). 2-channel buffer = the house
// mono-chain lane (the input average drives BOTH sides; the two wet renders
// come out on L/R -- the spread IS the width), BOTH channels captured (the
// quadrature/spread guards need them).
ViRender viRender(int mode, const std::vector<float>& in,
                  const std::function<void(Vibrato::Params&)>& mut = nullptr) {
  Vibrato c;
  c.prepare(kFs);
  c.setParams(viModeParams(mode));
  Vibrato::Params p = c.params();
  if (mut) mut(p);
  c.setParams(p);
  ViRender r{std::vector<float>(in.size(), 0.0f),
             std::vector<float>(in.size(), 0.0f)};
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      r.L[off + static_cast<size_t>(i)] = buf.getSample(0, i);
      r.R[off + static_cast<size_t>(i)] = buf.getSample(1, i);
    }
  }
  return r;
}

std::vector<float> viRenderL(int mode, const std::vector<float>& in,
                             const std::function<void(Vibrato::Params&)>& mut =
                                 nullptr) {
  return viRender(mode, in, mut).L;
}

// Raised-dial probe: the audition regime with the character knobs pushed
// (feedback HIGH per the standing regime).
void viRaisedDials(Vibrato::Params& p) {
  p.rate = 0.75;
  p.depth = 0.9;
  p.time = 0.55;
  p.spread = 1.0;
  p.tone = 0.6;
  p.feedback = 0.9;
}

// Clean-canvas probe: the character knobs at/below their defaults, feedback
// pushed HIGH (the user regime: 100% wet + high fb).
void viCleanDials(Vibrato::Params& p) {
  p.rate = 0.4;
  p.depth = 0.5;
  p.time = 0.3;
  p.spread = 0.4;
  p.tone = 0.7;
  p.feedback = 0.9;
}

// --- measurement helpers (the BBD perceptual-guard toolkit, vi-ported) -------
// Windowed autocorrelation pitch track: cents deviation, one value per frame
// (hop 256, win 1024, lags for 80..1200 Hz), parabolic interpolation, 0.5 EMA
// smoothing. The series is compared BETWEEN modes, so the absolute offset
// cancels (the June law).
std::vector<double> viCentsSeries(const std::vector<float>& v, size_t from = 0) {
  const int hop = 256, win = 1024;
  const int minLag = static_cast<int>(kFs / 1200.0);
  const int maxLag = static_cast<int>(kFs / 80.0);
  std::vector<double> cents;
  double prev = 0.0;
  bool havePrev = false;
  for (size_t start = from; start + static_cast<size_t>(win) <= v.size();
       start += static_cast<size_t>(hop)) {
    const float* x = v.data() + static_cast<long>(start);
    double bestCorr = -1e30;
    int bestLag = -1;
    double e0 = 0.0;
    for (int i = 0; i < win; ++i)
      e0 += static_cast<double>(x[i]) * static_cast<double>(x[i]);
    if (e0 <= 1e-12) continue;
    for (int lag = minLag; lag <= maxLag; ++lag) {
      double corr = 0.0;
      for (int i = 0; i + lag < win; ++i)
        corr += static_cast<double>(x[i]) * static_cast<double>(x[i + lag]);
      if (corr > bestCorr) {
        bestCorr = corr;
        bestLag = lag;
      }
    }
    if (bestLag < 0 || bestCorr < 0.3 * e0) {
      if (havePrev) cents.push_back(prev);
      continue;
    }
    auto cAt = [&](int l) {
      double corr = 0.0;
      for (int i = 0; i + l < win; ++i)
        corr += static_cast<double>(x[i]) * static_cast<double>(x[i + l]);
      return corr;
    };
    const double y0 = cAt(bestLag - 1), y1 = cAt(bestLag), y2 = cAt(bestLag + 1);
    const double denom = (y0 - 2.0 * y1 + y2);
    const double shift = std::fabs(denom) > 1e-12 ? 0.5 * (y0 - y2) / denom : 0.0;
    const double f0 = kFs / (static_cast<double>(bestLag) + shift);
    const double c = 1200.0 * std::log2(f0 / 440.0);
    if (!havePrev) {
      prev = c;
      havePrev = true;
    } else {
      prev = 0.5 * prev + 0.5 * c;
    }
    cents.push_back(prev);
  }
  return cents;
}

// Dominant modulation rate (Hz) of a cents series: the autocorrelation peak
// of the mean-removed series within [loHz, hiHz]. frameRateHz = the series'
// frame rate (viCentsSeries hops 256 @ 48 kHz = 187.5 Hz).
double viDominantRateHz(const std::vector<double>& cents, double frameRateHz,
                        double loHz, double hiHz) {
  const size_t n = cents.size();
  if (n < 128)
    return 0.0;
  double mean = 0.0;
  for (double c : cents)
    mean += c;
  mean /= static_cast<double>(n);
  std::vector<double> d(n);
  for (size_t i = 0; i < n; ++i)
    d[i] = cents[i] - mean;
  const int minLag = std::max(2, static_cast<int>(frameRateHz / hiHz));
  const int maxLag =
      std::min(static_cast<int>(frameRateHz / loHz), static_cast<int>(n) - 2);
  if (minLag > maxLag)
    return 0.0;
  double best = -1e30;
  int bestLag = minLag;
  for (int lag = minLag; lag <= maxLag; ++lag) {
    double corr = 0.0;
    for (size_t i = 0; i + static_cast<size_t>(lag) < n; ++i)
      corr += d[i] * d[i + static_cast<size_t>(lag)];
    if (corr > best) {
      best = corr;
      bestLag = lag;
    }
  }
  return frameRateHz / static_cast<double>(bestLag);
}

// Per-frame best-lag normalized cross-correlation between L and R (samples):
// the inter-channel time difference's VARYING part. Needs a TONAL stimulus --
// noise decorrelates at every nonzero lag and the series would stay empty
// (the guard-law note; the spread guard measures a tonal image).
std::vector<int> viLagSpreadSeries(const std::vector<float>& l,
                                   const std::vector<float>& r, size_t from,
                                   size_t to, int hop, int win, int maxLag) {
  std::vector<int> out;
  for (size_t start = from; start + static_cast<size_t>(win) <= to &&
                           start < l.size();
       start += static_cast<size_t>(hop)) {
    double bestCorr = -1e30;
    int bestLag = 0;
    for (int lag = -maxLag; lag <= maxLag; ++lag) {
      double dot = 0.0, nl = 0.0, nr = 0.0;
      for (int i = 0; i < win; ++i) {
        const size_t li = start + static_cast<size_t>(i);
        const long ri = static_cast<long>(li) - lag;
        if (ri < 0 || static_cast<size_t>(ri) >= r.size())
          continue;
        const double a = l[li], b = r[static_cast<size_t>(ri)];
        dot += a * b;
        nl += a * a;
        nr += b * b;
      }
      const double c = (nl > 0.0 && nr > 0.0) ? dot / std::sqrt(nl * nr) : -1.0;
      if (c > bestCorr) {
        bestCorr = c;
        bestLag = lag;
      }
    }
    if (bestCorr > 0.2)
      out.push_back(bestLag);
  }
  return out;
}

double viStdOf(const std::vector<int>& v) {
  if (v.size() < 2)
    return 0.0;
  double mean = 0.0;
  for (int x : v)
    mean += static_cast<double>(x);
  mean /= static_cast<double>(v.size());
  double var = 0.0;
  for (int x : v)
    var += (static_cast<double>(x) - mean) * (static_cast<double>(x) - mean);
  return std::sqrt(var / static_cast<double>(v.size() - 1));
}

// Spectral centroid (Hz) over Goertzel bin sums (250 Hz-spaced, 250..16k):
// the perceptual darkness measure. Proxies measured and REJECTED 2026-12-15:
// rms(diff)/rms compressed a 3.0k-vs-6.3k pole gap to ~6%, and the band-
// subtraction residual to ~14% (the residual is dominated by the subtraction
// filter's own mismatch, not by the signal's pole). The centroid tracks the
// pole shift directly (~0.75x tape-vs-classic measured in simulation).
double viCentroidHz(const std::vector<float>& v) {
  double num = 0.0, den = 0.0;
  for (double f = 250.0; f <= 16000.0; f += 250.0) {
    const double p = goertzelPower(v, f, kFs);
    num += f * p;
    den += p;
  }
  return den > 0.0 ? num / den : 0.0;
}

// S&H warble rate (Hz): the Random mode's redraw rate, counted DIRECTLY in
// the DELAY domain. The pitch-domain observable is too weak (measured
// 2026-12-15): a glide shows up as ~10-40 cent glints over a ~2 cent/frame
// tracker jitter floor, about half the iid redraws fall under any threshold,
// and the rectified spike train self-correlates at EVERY multiple of the
// true period (all spike residuals are positive) -- both threshold counting
// and autocorr peak-picking fail on it. In the delay domain the same events
// are huge (hold steps move the read point up to ~55 samples): estimate the
// in->out delay per 1024-sample window by NCC peak + parabolic interp, then
// count glide events (|d delay| > 0.5 samples, 8-frame merge window = the
// 25 ms glide width + margin). The stimulus must be a 110 Hz sine (period
// 436 samples > the 140-wide search range -> the NCC peak cannot wrap;
// a 440 Hz sine wraps inside the range).
double viDelayStepRateHz(const std::vector<float>& in,
                         const std::vector<float>& out) {
  const int W = 1024, HOP = 256;
  const int loLag = 256, hiLag = 396;  // base 6.8 ms @48k = 326 ± 70 samples
  // Hann taper on the correlation product: with a RECTANGULAR window the
  // edge ripple (1024/436 = 2.35 periods -- non-integer, so the Dirichlet
  // edge term is large) tilts the NCC peak as the window slides: measured
  // ±3.5-sample pseudo-oscillation at an 8-frame period on a STATIC delay,
  // which saturates any event counter. Hann kills the ripple ~60 dB below
  // the main lobe.
  static std::vector<double> hann;
  if (hann.empty()) {
    hann.resize(static_cast<size_t>(W));
    for (int i = 0; i < W; ++i)
      hann[static_cast<size_t>(i)] =
          0.5 - 0.5 * std::cos(2.0 * kPi * i / (W - 1));
  }
  const size_t n = std::min(in.size(), out.size());
  std::vector<double> lagSeries;
  for (size_t w = 1024; w + static_cast<size_t>(W) <= n; w += HOP) {
    double cs[static_cast<size_t>(hiLag - loLag + 1)];
    double bestC = -1e300;
    size_t bestI = 0;
    for (int L = loLag; L <= hiLag; ++L) {
      double c = 0.0;
      for (int i = 0; i < W; ++i)
        c += hann[static_cast<size_t>(i)] *
             static_cast<double>(out[w + static_cast<size_t>(i)]) *
             static_cast<double>(in[w + static_cast<size_t>(i) - L]);
      cs[static_cast<size_t>(L - loLag)] = c;
      if (c > bestC) {
        bestC = c;
        bestI = static_cast<size_t>(L - loLag);
      }
    }
    double lagF = static_cast<double>(loLag) + static_cast<double>(bestI);
    if (bestI > 0 && bestI + 1 < static_cast<size_t>(hiLag - loLag)) {
      const double y0 = cs[bestI - 1], y1 = cs[bestI],
                   y2 = cs[bestI + 1];
      const double den = y0 - 2.0 * y1 + y2;
      if (std::fabs(den) > 1e-12)
        lagF += 0.5 * (y0 - y2) / den;
    }
    lagSeries.push_back(lagF);
  }
  if (lagSeries.size() < 20)
    return 0.0;
  // Glide event count: the 1.2-sample threshold clears the residual NCC
  // wobble (measured mean |dlag| 0.2-0.4 samples on a static delay, peaks
  // ~0.5) while catching every step > ~6 samples (|d hold| > 0.11 -> ~79%
  // of iid redraws; the misses scale the rate down ~20%, inside the guard
  // bands with margin: 1.73 Hz law -> ~1.4 measured, 0.4 Hz law -> ~0.32).
  // The 8-frame merge collapses each 25 ms glide (4.7 hops) to one event;
  // the true minimum step spacing (rate dial 1.0 -> 2.5 Hz -> 400 ms) is far
  // wider. The first 20 frames are skipped: the 25 ms glide from shSmooth=0
  // to the first hold is a startup transient, not a redraw.
  int events = 0;
  int lastEvent = -1000;
  for (size_t i = 20; i < lagSeries.size(); ++i) {
    const double step = std::fabs(lagSeries[i] - lagSeries[i - 1]);
    if (step > 1.2 && static_cast<int>(i) - lastEvent > 8) {
      ++events;
      lastEvent = static_cast<int>(i);
    }
  }
  const double seconds = static_cast<double>(lagSeries.size()) * HOP / kFs;
  return seconds > 0.0 ? static_cast<double>(events) / seconds : 0.0;
}

// --- the real-carrier harness (the UniMod renderInChain law) ------------------
void viDisableGate(TONE3000Processor& proc) {
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;  // the input gate must not mask the probe
}

struct ViChain {
  std::vector<float> L, R;
};

// Render the input through a fresh chain carrying ONE Vibrato block. `tweak`
// applies setBlockParam calls (all rejected calls throw -- the whitelist must
// accept every vibrato param). Both channels captured (the spread liveness
// needs ch1). The prime blocks are discarded (setBlockParam's deferred
// revision bump + the 5 ms control glide settle).
ViChain viRenderChain(const std::vector<float>& input,
                      const std::vector<std::pair<const char*, double>>& tweak) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kChainFs, kChainBlock);
  proc.prepareToPlay(kChainFs, kChainBlock);
  viDisableGate(proc);
  const auto id = proc.addEffectBlock(EffectKind::Vibrato, "vib", 0);
  if (id.empty())
    throw std::runtime_error("addEffectBlock rejected: Vibrato");
  for (const auto& [param, value] : tweak) {
    if (!proc.setBlockParam(id, param, value))
      throw std::runtime_error(std::string("setBlockParam rejected: ") + param);
  }
  const int frames = static_cast<int>(input.size());
  juce::AudioBuffer<float> buf(2, kChainBlock);
  juce::MidiBuffer midi;
  for (int b = 0; b < kPrimeBlocks; ++b) {
    buf.clear();
    proc.processBlock(buf, midi);
  }
  ViChain out{std::vector<float>(), std::vector<float>()};
  for (int b = 0; b * kChainBlock < frames; ++b) {
    const int off = b * kChainBlock;
    buf.clear();
    for (int i = 0; i < kChainBlock && off + i < frames; ++i) {
      const float s = input[static_cast<size_t>(off + i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    proc.processBlock(buf, midi);
    for (int i = 0; i < kChainBlock && off + i < frames; ++i) {
      out.L.push_back(buf.getSample(0, i));
      out.R.push_back(buf.getSample(1, i));
    }
  }
  return out;
}

}  // namespace

// ===========================================================================
// (1) Engine basics
// ===========================================================================
TEST(VibratoTest, WetIsNonSilentAndFinite) {
  const auto in = viSine(9600, 440.0, 0.5);  // 200 ms
  const auto r = viRender(0, in);
  ASSERT_FALSE(r.L.empty());
  for (float s : viConcat(r.L, r.R))
    ASSERT_TRUE(std::isfinite(s)) << "wet sample blew up (NaN/Inf)";
  EXPECT_GT(viPeakOf(r.L), 0.05f) << "vibrato wet output is silent";
  EXPECT_EQ(Vibrato{}.latencySamples(), 0) << "zero-latency law";
}

TEST(VibratoTest, DepthFloorWobbleStaysAroundBaseTime) {
  // Depth 0 does NOT mean static: the mode's always-on depth floor (Classic
  // 0.30) keeps the wobble alive. What depth 0 DOES pin: the read hovers
  // around the base delay (0.4 dial -> 6.8 ms -> 326.4 samples @48k) with
  // only the floor wobble (<= +-0.3 * 1.2 ms = +-17 samples) -- the group
  // delay must land within +-45 samples of the base.
  const auto in = viNoise(96000, 0x5EED1234u, 0.4f);
  const auto out = viRenderL(0, in, [](Vibrato::Params& p) { p.depth = 0.0; });
  const int lag = bestCorrelationLag(out, in, 48000, 24000, 512);
  ASSERT_GE(lag, 0);
  std::printf("  [vibrato-lag] depth-0 best lag = %d samples (base 326)\n", lag);
  EXPECT_GE(lag, 326 - 45);
  EXPECT_LE(lag, 326 + 45);
}

TEST(VibratoTest, RateChangesTheWet) {
  const auto in = viNoise(48000, 0xC0FFEEu, 0.4f);
  const auto slow = viRenderL(0, in, [](Vibrato::Params& p) { p.rate = 0.1; });
  const auto fast = viRenderL(0, in, [](Vibrato::Params& p) { p.rate = 0.9; });
  const double d = viPairNrmsd(fast, slow);
  std::printf("  [vibrato-rate] nrmsd(rate 0.9 vs 0.1) = %f\n", d);
  EXPECT_GT(d, 0.1) << "the rate knob did not measurably move the wet";
}

// The modulation-family metric substitution: click-index / 6-sigma click
// counts DO NOT apply to a modulation family (the LFO's own slope is the
// signal); the family gates are amplitude invariance, no-impulse
// (max|delta| < 8x jump-RMS), and interior==full jump-RMS within 10%. The
// 6-sigma count is printed INFO-only.
TEST(VibratoTest, FamilyMetricSubstitution) {
  // BLOCK-ALIGNED length (94 x 512): a ragged 48000-sample tail leaves zero
  // padding after the last processed block, and the real->zero edge fakes an
  // impulse (measured: the "spike" at i=47616 = 93*512 -- the BBD ragged-tail
  // law applies to the jump metrics too).
  const int n = 94 * kBlock;
  for (int m = 0; m < Vibrato::kNumModes; ++m) {
    const auto in = viSine(n, 440.0, 0.5);
    const auto loud = viSine(n, 440.0, 1.0);
    const auto r1 = viRender(m, in);
    const auto r2 = viRender(m, loud);
    // (a) Amplitude invariance: the engine is linear below the +-10 clamp,
    // so doubling the input doubles the wet.
    std::vector<float> doubled;
    doubled.reserve(r1.L.size());
    for (float s : r1.L) doubled.push_back(2.0f * s);
    const double scaleErr = viPairNrmsd(r2.L, doubled);
    EXPECT_LT(scaleErr, 0.01) << "mode " << Vibrato::modeName(m)
                              << " is not amplitude-invariant (" << scaleErr << ")";
    // (b) No-impulse + interior==full + 6-sigma INFO.
    std::vector<double> delta;
    delta.reserve(r1.L.size());
    for (size_t i = 1; i < r1.L.size(); ++i)
      delta.push_back(std::fabs(static_cast<double>(r1.L[i]) - r1.L[i - 1]));
    double sq = 0.0;
    for (double d : delta) sq += d * d;
    const double jumpRms = std::sqrt(sq / static_cast<double>(delta.size()));
    double maxD = 0.0;
    size_t maxDi = 0;
    int sixSigma = 0;
    for (size_t i = 0; i < delta.size(); ++i) {
      if (delta[i] > maxD) {
        maxD = delta[i];
        maxDi = i;
      }
      if (delta[i] > 6.0 * jumpRms) ++sixSigma;
    }
    if (maxD > 8.0 * jumpRms)
      std::printf("  [vibrato-family] mode %s SPIKE at i=%zu: out=%g,%g -> %g\n",
                  Vibrato::modeName(m), maxDi + 1, r1.L[maxDi], r1.L[maxDi + 1],
                  r1.L[maxDi + 2 < r1.L.size() ? maxDi + 2 : maxDi + 1]);
    EXPECT_LT(maxD, 8.0 * jumpRms) << "mode " << Vibrato::modeName(m)
                                   << " has an impulse-like jump";
    // Interior jump-RMS (skip the first/last 512 samples -- the line-fill
    // transient and the render edge must not dominate either measure).
    double isq = 0.0;
    size_t in_ = 0;
    for (size_t i = 512; i + 1 < delta.size() - 512; ++i) {
      isq += delta[i] * delta[i];
      ++in_;
    }
    const double intRms = std::sqrt(isq / static_cast<double>(in_));
    EXPECT_LT(std::fabs(intRms - jumpRms), 0.1 * jumpRms)
        << "mode " << Vibrato::modeName(m)
        << " interior/full jump-RMS diverge (startup transient?)";
    std::printf("  [vibrato-family] mode %s jumpRms=%.5f maxDelta=%.5f "
                "6sigma=%d (INFO)\n",
                Vibrato::modeName(m), jumpRms, maxD, sixSigma);
  }
}

// ===========================================================================
// (2) The six-knob sweep liveness (24 steps 0->1 over a sine bed; stats over
// BOTH channels -- the Spread only moves the right side, so a single-channel
// stat would read a live knob as dead).
// ===========================================================================
namespace {

struct ViSweepResult {
  float maxDelta = 0.0f;
  float maxAbs = 0.0f;
  bool allFinite = true;
  float rms = 0.0f;
};

ViSweepResult viSweepParam(
    const std::function<void(Vibrato::Params&, double)>& setter) {
  Vibrato c;
  c.prepare(kFs);
  Vibrato::Params base;  // factory dials
  setter(base, 0.5);
  c.setParams(base);

  const int warmup = kFs / 20;  // 50 ms to fill the line
  const int stepSamples = kBlock;
  const int numSteps = 24;
  const int total = warmup + numSteps * stepSamples;
  const auto sine = viSine(total, 440.0, 0.5);

  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> outL, outR;
  outL.reserve(total);
  outR.reserve(total);
  auto processBlock = [&](int off) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = sine[static_cast<size_t>(off + i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      outL.push_back(buf.getSample(0, i));
      outR.push_back(buf.getSample(1, i));
    }
  };
  for (int i = 0; i < warmup; i += kBlock)
    processBlock(i);
  for (int step = 0; step < numSteps; ++step) {
    Vibrato::Params p;  // factory dials + the swept knob at this step
    setter(p, static_cast<double>(step) / static_cast<double>(numSteps - 1));
    c.setParams(p);
    processBlock(warmup + step * stepSamples);
  }
  ViSweepResult r;
  const auto both = viConcat(outL, outR);
  double sumSq = 0.0;
  for (size_t i = 0; i < both.size(); ++i) {
    const float y = both[i];
    if (!std::isfinite(y)) {
      r.allFinite = false;
      break;
    }
    r.maxAbs = std::max(r.maxAbs, std::fabs(y));
    sumSq += static_cast<double>(y) * static_cast<double>(y);
    if (i > 0)
      r.maxDelta = std::max(r.maxDelta, std::fabs(y - both[i - 1]));
  }
  r.rms =
      std::sqrt(static_cast<float>(sumSq / static_cast<double>(both.size())));
  return r;
}

void viExpectSweepAlive(const ViSweepResult& r, const char* knob) {
  EXPECT_TRUE(r.allFinite) << knob << " sweep produced a non-finite sample";
  EXPECT_LE(r.maxAbs, 10.0f) << knob << " sweep left the +-10 guard band";
  EXPECT_GT(r.rms, 0.01f) << knob << " sweep rendered silence";
  EXPECT_LT(r.maxDelta, 0.4f) << knob << " sweep stepped the output";
  std::printf("  [vibrato-sweep] %-8s maxDelta=%.4f maxAbs=%.4f rms=%.4f\n",
              knob, r.maxDelta, r.maxAbs, r.rms);
}

}  // namespace

TEST(VibratoSweepTest, Rate) {
  viExpectSweepAlive(viSweepParam([](Vibrato::Params& p, double v) { p.rate = v; }),
                     "rate");
}
TEST(VibratoSweepTest, Depth) {
  viExpectSweepAlive(
      viSweepParam([](Vibrato::Params& p, double v) { p.depth = v; }), "depth");
}
TEST(VibratoSweepTest, Time) {
  viExpectSweepAlive(
      viSweepParam([](Vibrato::Params& p, double v) { p.time = v; }), "time");
}
TEST(VibratoSweepTest, Spread) {
  viExpectSweepAlive(
      viSweepParam([](Vibrato::Params& p, double v) { p.spread = v; }), "spread");
}
TEST(VibratoSweepTest, Tone) {
  viExpectSweepAlive(
      viSweepParam([](Vibrato::Params& p, double v) { p.tone = v; }), "tone");
}
TEST(VibratoSweepTest, Feedback) {
  viExpectSweepAlive(
      viSweepParam([](Vibrato::Params& p, double v) { p.feedback = v; }), "feedback");
}

// ===========================================================================
// (3) The mode battery (the JuneChorus mode-wave laws)
// ===========================================================================
TEST(VibratoModeTest, GoldenDigestPinnedAllFourModes) {
  // Pinned from the first green run AFTER the three pre-ship engine fixes
  // (all four modes are NEW -- there is no pre-wave contract to preserve;
  // re-pin ONLY with an explicit rationale):
  //  - the DC-block pole fix + the Classic damp half-blend (kClassicDampAmount
  //    0.5) changed modes 0-2 (the 5 ms dampMix glide window on non-Classic
  //    entry); old pins 0xFC026A1D/0x4479EF1F/0x69E00664.
  //  - the PRNG seed assignment + immediate first-hold draw changed mode 3
  //    (before: shPrng stayed 0 -> shHold == 0 -> NO modulation at all;
  //    old pin 0x5E847599).
  constexpr std::uint32_t kPin[4] = {0xB46963CCu, 0xE921A7BCu, 0x1DCD9DD6u,
                                     0x16E90605u};
  const auto in = viNoise(48000, 0x5EED1234u, 0.4f);
  for (int m = 0; m < Vibrato::kNumModes; ++m) {
    const auto out = viRenderL(m, in);
    const std::uint32_t d = viDigest(out);
    std::printf("-- [vibrato-golden] mode%d digest: 0x%08X --\n", m, d);
    EXPECT_EQ(d, kPin[m]) << "mode " << Vibrato::modeName(m)
                          << " engine law changed -- re-pin ONLY with an "
                             "explicit rationale";
  }
}

TEST(VibratoModeTest, DigestSurvivesModeChurn) {
  // Cycling every mode on ONE engine, back to the target mode, then reset()
  // leaves the render bit-identical (no cross-mode state leak). Block-aligned
  // length (94 x 512): a ragged tail would fake a state leak (the BBD law).
  const auto in = viNoise(94 * kBlock, 0x5EED1234u, 0.4f);
  auto renderOn = [&](Vibrato& c) {
    std::vector<float> out(in.size(), 0.0f);
    juce::AudioBuffer<float> buf(2, kBlock);
    for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
         off += static_cast<size_t>(kBlock)) {
      buf.clear();
      for (int i = 0; i < kBlock; ++i)
        buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
      c.process(buf);
      for (int i = 0; i < kBlock; ++i)
        out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
    }
    return out;
  };
  for (int target = 0; target < Vibrato::kNumModes; ++target) {
    // Control: the exact production cold sequence + reset.
    Vibrato control;
    control.prepare(kFs);
    control.setParams(viModeParams(target));
    control.reset();
    const auto ref = renderOn(control);
    // Churned: every other mode in turn on the SAME engine, back to target.
    Vibrato churned;
    churned.prepare(kFs);
    for (int m = 1; m < Vibrato::kNumModes; ++m)
      churned.setParams(viModeParams(m));
    churned.setParams(viModeParams(target));
    churned.reset();
    const auto got = renderOn(churned);
    std::printf("  [vibrato-churn] mode %s fresh=0x%08X churned=0x%08X\n",
                Vibrato::modeName(target), viDigest(ref), viDigest(got));
    EXPECT_EQ(viDigest(got), viDigest(ref))
        << "mode churn leaked state into the " << Vibrato::modeName(target)
        << " render";
  }
}

TEST(VibratoModeTest, AllModesPairwiseDistinct) {
  // Every mode pair is measurably different on BOTH the raised-dial probe and
  // the clean-canvas probe, on short bursts AND sustained noise. The metric is
  // the STEREO-CONCATENATED nrmsd (the Spread only moves the right side; an
  // L-only metric would read Modern's quadrature character as identical).
  const int n = 96000;  // 2 s
  const auto noise = viNoise(n, 0xC0FFEEu, 0.4f);
  std::vector<float> bursts(n, 0.0f);
  for (int i = 0; i < n; ++i) {
    const int t = i % 12000;  // 250 ms cadence
    bursts[static_cast<size_t>(i)] = t < 3000 ? noise[static_cast<size_t>(i)] : 0.0f;
  }
  double minRaised = 1e30, minClean = 1e30;
  const std::vector<float>* stims[2] = {&bursts, &noise};
  for (int i = 0; i < Vibrato::kNumModes; ++i) {
    for (int j = i + 1; j < Vibrato::kNumModes; ++j) {
      for (const std::vector<float>* stim : stims) {
        const auto a = viRender(i, *stim, viRaisedDials);
        const auto b = viRender(j, *stim, viRaisedDials);
        const double dRaised = viPairNrmsd(viConcat(a.L, a.R),
                                           viConcat(b.L, b.R));
        minRaised = std::min(minRaised, dRaised);
        EXPECT_GE(dRaised, 0.05)
            << "modes " << Vibrato::modeName(i) << " vs " << Vibrato::modeName(j)
            << " indistinguishable on the raised-dial probe (" << dRaised << ")";
        const auto c = viRender(i, *stim, viCleanDials);
        const auto d = viRender(j, *stim, viCleanDials);
        const double dClean = viPairNrmsd(viConcat(c.L, c.R),
                                          viConcat(d.L, d.R));
        minClean = std::min(minClean, dClean);
        EXPECT_GE(dClean, 0.05)
            << "modes " << Vibrato::modeName(i) << " vs " << Vibrato::modeName(j)
            << " indistinguishable on the clean-canvas probe (" << dClean << ")";
      }
    }
  }
  std::printf("  [vibrato-distinct] min raised=%.4f min clean=%.4f\n", minRaised,
              minClean);
}

TEST(VibratoModeTest, AllModesAreBoundedAndFinite) {
  // Every mode at EVERY param max (feedback max = the kMaxFeedback 0.9 loop
  // cap; NO saturation inside the loop -- the bounded-and-finite gate is the
  // stability proof) stays finite inside the +-10 wet clamp.
  const auto in = viNoise(48000, 0xBEEFu, 0.5f);
  for (int m = 0; m < Vibrato::kNumModes; ++m) {
    const auto r = viRender(m, in, [](Vibrato::Params& p) {
      p.rate = 1.0;
      p.depth = 1.0;
      p.time = 1.0;
      p.spread = 1.0;
      p.tone = 1.0;
      p.feedback = 1.0;  // -> the 0.9 loop-gain cap
    });
    for (float s : viConcat(r.L, r.R)) {
      ASSERT_TRUE(std::isfinite(s)) << "mode " << Vibrato::modeName(m)
                                    << " produced a non-finite sample at fb max";
      EXPECT_LE(std::fabs(s), 10.0f) << "mode " << Vibrato::modeName(m)
                                     << " left the +-10 wet clamp";
    }
  }
}

TEST(VibratoModeTest, ModeClampAndNames) {
  EXPECT_EQ(Vibrato::kNumModes, 4);
  const char* expect[] = {"Classic", "Tape", "Modern", "Random"};
  for (int m = 0; m < Vibrato::kNumModes; ++m)
    EXPECT_STREQ(Vibrato::modeName(m), expect[m])
        << "mode " << m << " display name changed -- the save contract table";
  EXPECT_STREQ(Vibrato::modeName(99), "Random");
  EXPECT_STREQ(Vibrato::modeName(-5), "Classic");
  // The engine clamps the stored mode on EVERY setParams path.
  Vibrato c;
  c.prepare(kFs);
  Vibrato::Params p;
  p.mode = 99;
  c.setParams(p);
  EXPECT_EQ(c.params().mode, Vibrato::kNumModes - 1);
  p.mode = -5;
  c.setParams(p);
  EXPECT_EQ(c.params().mode, 0);
}

TEST(VibratoModeTest, ModeChangeNeverSeedsKnobs) {
  // ZERO entry seeds: NO knob field changes on ANY live mode transition.
  Vibrato c;
  c.prepare(kFs);
  Vibrato::Params custom;  // deliberately OFF-factory dials
  custom.rate = 0.21;
  custom.depth = 0.13;
  custom.time = 0.62;
  custom.spread = 0.29;
  custom.tone = 0.34;
  custom.feedback = 0.44;
  c.setParams(custom);
  for (int m = 1; m < Vibrato::kNumModes; ++m) {
    Vibrato::Params p = custom;
    p.mode = m;
    c.setParams(p);
    const auto& got = c.params();
    EXPECT_EQ(got.mode, m) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.rate, custom.rate) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.depth, custom.depth) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.time, custom.time) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.spread, custom.spread) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.tone, custom.tone) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.feedback, custom.feedback) << "mode " << m;
  }
  // The restore path pre-syncs the latch: no edge fires, every field adopted.
  Vibrato r;
  r.prepare(kFs);
  Vibrato::Params restored = custom;
  restored.mode = 2;
  r.setParamsFromState(restored);
  EXPECT_EQ(r.params().mode, 2);
  EXPECT_DOUBLE_EQ(r.params().depth, custom.depth);
  EXPECT_DOUBLE_EQ(r.params().feedback, custom.feedback);
}

TEST(VibratoModeTest, ModeChangeIsClickFree) {
  // A live mode change mid-render never steps the output past the gate
  // (maxJump < 0.5) across ALL 12 ordered mode pairs. Factory dials on a
  // sustained 440 Hz tone, block-aligned flip at the midpoint; the worst pair
  // is printed for the record.
  const int n = 94 * kBlock;  // block-aligned (no ragged tail)
  const auto in = viSine(n, 440.0, 0.5);
  const int flipBlock = 47;  // ~501 ms, block-aligned
  float worst = 0.0f;
  int worstA = -1, worstB = -1;
  for (int a = 0; a < Vibrato::kNumModes; ++a) {
    for (int b = 0; b < Vibrato::kNumModes; ++b) {
      if (a == b) continue;
      Vibrato c;
      c.prepare(kFs);
      c.setParams(viModeParams(a));
      std::vector<float> out(n, 0.0f);
      juce::AudioBuffer<float> buf(2, kBlock);
      for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
           off += static_cast<size_t>(kBlock)) {
        buf.clear();
        for (int i = 0; i < kBlock; ++i)
          buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
        c.process(buf);
        for (int i = 0; i < kBlock; ++i)
          out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
        if (static_cast<int>(off) == flipBlock * kBlock) {
          Vibrato::Params q = viModeParams(b);
          c.setParams(q);
        }
      }
      float maxJump = 0.0f;
      for (size_t i = 1; i < out.size(); ++i)
        maxJump = std::max(maxJump, std::fabs(out[i] - out[i - 1]));
      if (maxJump > worst) {
        worst = maxJump;
        worstA = a;
        worstB = b;
      }
    }
  }
  std::printf("  [vibrato-click] worst maxJump=%.4f (%s -> %s)\n", worst,
              worstA >= 0 ? Vibrato::modeName(worstA) : "?",
              worstB >= 0 ? Vibrato::modeName(worstB) : "?");
  EXPECT_LT(worst, 0.5f) << "a mode flip produced a click (maxJump " << worst
                         << ")";
}

TEST(VibratoModeTest, RestoreNeverFiresModeEdge) {
  // setParamsFromState pre-syncs the latch, so a restore PRESERVES the
  // mode-gated dynamics instead of clearing them the way a live edge does.
  // Two engines with identical histories through segment A; then E1 restores
  // mode 2 (no edge) and E2 takes the live edge into mode 2. If the restore
  // had (wrongly) cleared the dynamics, both renders would be identical.
  const int segA = 48128, segB = 24064;  // both block-aligned
  const auto inA = viNoise(segA, 0xA11CEu, 0.5f);
  const auto inB = viNoise(segB, 0xB0Bu, 0.5f);
  auto runSeg = [](Vibrato& c, const std::vector<float>& in) {
    std::vector<float> out(in.size(), 0.0f);
    juce::AudioBuffer<float> buf(2, kBlock);
    for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
         off += static_cast<size_t>(kBlock)) {
      buf.clear();
      for (int i = 0; i < kBlock; ++i)
        buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
      c.process(buf);
      for (int i = 0; i < kBlock; ++i)
        out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
    }
    return out;
  };
  Vibrato::Params p2;  // non-factory so the targets genuinely move
  p2.mode = 2;
  p2.rate = 0.63;
  p2.depth = 0.58;
  p2.time = 0.47;
  p2.spread = 0.31;
  p2.tone = 0.44;
  p2.feedback = 0.22;

  Vibrato e1, e2;
  e1.prepare(kFs);
  e2.prepare(kFs);
  e1.setParams(viModeParams(0));
  e2.setParams(viModeParams(0));
  runSeg(e1, inA);
  runSeg(e2, inA);
  e1.setParamsFromState(p2);  // restore: no edge, dynamics preserved
  e2.setParams(p2);           // live edge: dynamics cleared
  EXPECT_EQ(e1.params().mode, 2);
  EXPECT_EQ(e2.params().mode, 2);
  const auto b1 = runSeg(e1, inB);
  const auto b2 = runSeg(e2, inB);
  const std::uint32_t d1 = viDigest(b1), d2 = viDigest(b2);
  std::printf("  [vibrato-restore] preserved=0x%08X edged=0x%08X\n", d1, d2);
  EXPECT_NE(d1, d2)
      << "the restore path rendered exactly like a live-edge path -- the "
         "setParamsFromState pre-sync is not preserving the dynamics";
}

// ===========================================================================
// (4) The real-carrier laws (TONE3000Processor + setBlockParam)
// ===========================================================================
TEST(VibratoChainTest, FreshBlockCarriesDefaultsAndEveryParamAccepted) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kChainFs, kChainBlock);
  proc.prepareToPlay(kChainFs, kChainBlock);
  viDisableGate(proc);
  const auto id = proc.addEffectBlock(EffectKind::Vibrato, "vib", 0);
  ASSERT_FALSE(id.empty()) << "addEffectBlock rejected Vibrato (kind not registered?)";

  auto readBlock = [&proc, &id]() -> const t3k::ui::ChainItem* {
    auto state = t3k::ui::ChainState::parse(proc.getChainState(-1));
    return state.findBlock(id);
  };
  // The fresh block must carry the engine Params DEFAULTS (the triple-consistent
  // defaults law: ChainBlock field == ProcessorChain row == parse default).
  const t3k::ui::ChainItem* block = readBlock();
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->vibratoRate, 0.5);
  EXPECT_DOUBLE_EQ(block->vibratoDepth, 0.5);
  EXPECT_DOUBLE_EQ(block->vibratoTime, 0.4);
  EXPECT_DOUBLE_EQ(block->vibratoSpread, 0.0);
  EXPECT_DOUBLE_EQ(block->vibratoTone, 0.5);
  EXPECT_DOUBLE_EQ(block->vibratoFeedback, 0.0);
  EXPECT_EQ(block->vibratoMode, 0);

  // Every vibrato param must pass the setBlockParam whitelist and land in the
  // stored state (a missing whitelist entry is a SILENT rejection).
  const std::pair<const char*, double> writes[] = {
      {"vibratoRate", 0.8},      {"vibratoDepth", 0.9},
      {"vibratoTime", 0.3},      {"vibratoSpread", 0.7},
      {"vibratoTone", 0.6},      {"vibratoFeedback", 0.25},
      {"vibratoMode", 3.0},
  };
  for (const auto& [param, value] : writes)
    ASSERT_TRUE(proc.setBlockParam(id, param, value))
        << "setBlockParam rejected: " << param;
  block = readBlock();
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->vibratoRate, 0.8);
  EXPECT_DOUBLE_EQ(block->vibratoDepth, 0.9);
  EXPECT_DOUBLE_EQ(block->vibratoTime, 0.3);
  EXPECT_DOUBLE_EQ(block->vibratoSpread, 0.7);
  EXPECT_DOUBLE_EQ(block->vibratoTone, 0.6);
  EXPECT_DOUBLE_EQ(block->vibratoFeedback, 0.25);
  EXPECT_EQ(block->vibratoMode, 3);
  // The mode clamp rides the setter branch (jlimit 0..kNumModes-1).
  ASSERT_TRUE(proc.setBlockParam(id, "vibratoMode", 99.0));
  block = readBlock();
  ASSERT_NE(block, nullptr);
  EXPECT_EQ(block->vibratoMode, Vibrato::kNumModes - 1);
}

TEST(VibratoChainTest, EveryKnobIsLiveThroughCarrier) {
  juce::Logger::setCurrentLogger(nullptr);
  // The off-factory reference every flip compares against; mix 1.0 (100% wet
  // -- the sweep's renderKind law: the default mix dilutes the wet character).
  const std::vector<std::pair<const char*, double>> ref = {
      {"mix", 1.0},          {"vibratoRate", 0.5},   {"vibratoDepth", 0.5},
      {"vibratoTime", 0.4},  {"vibratoSpread", 0.3}, {"vibratoTone", 0.5},
      {"vibratoFeedback", 0.2},
  };
  const auto in = viNoise(48000, 0xC0FFEEu, 0.3f);
  const auto base = viRenderChain(in, ref);
  const auto baseBoth = viConcat(base.L, base.R);
  ASSERT_FALSE(baseBoth.empty());
  for (float s : baseBoth)
    ASSERT_TRUE(std::isfinite(s)) << "non-finite sample in the reference render";
  EXPECT_GT(viRmsOf(baseBoth), 1e-4) << "chain render is silent";

  // Each knob flipped to both ends (everything else held at the reference):
  // the render must move measurably (nrmsd of the stereo-concatenated pair).
  struct KnobCase {
    const char* param;
    double lo, hi;
  };
  static const KnobCase kCases[] = {
      {"vibratoRate", 0.05, 0.95},
      {"vibratoDepth", 0.0, 1.0},
      {"vibratoTime", 0.0, 1.0},
      {"vibratoSpread", 0.0, 1.0},
      {"vibratoTone", 0.0, 1.0},
      {"vibratoFeedback", 0.0, 0.9},
  };
  for (const auto& kc : kCases) {
    for (double v : {kc.lo, kc.hi}) {
      auto tweaks = ref;
      bool found = false;
      for (auto& t : tweaks)
        if (std::strcmp(t.first, kc.param) == 0) {
          t.second = v;
          found = true;
        }
      ASSERT_TRUE(found) << kc.param << " missing from the reference row";
      const auto r = viRenderChain(in, tweaks);
      const double d = viPairNrmsd(viConcat(r.L, r.R), baseBoth);
      std::printf("  [vibrato-live] %s=%.2f nrmsd vs ref = %.4f\n", kc.param, v, d);
      EXPECT_GT(d, 0.02) << kc.param << "=" << v << " did not move the render";
    }
  }
  // The mode must move the render too (each of the three other modes).
  for (int m = 1; m < Vibrato::kNumModes; ++m) {
    auto tweaks = ref;
    tweaks.push_back({"vibratoMode", static_cast<double>(m)});
    const auto r = viRenderChain(in, tweaks);
    const double d = viPairNrmsd(viConcat(r.L, r.R), baseBoth);
    std::printf("  [vibrato-live] mode %s nrmsd vs ref = %.4f\n",
                Vibrato::modeName(m), d);
    EXPECT_GT(d, 0.02) << "mode " << Vibrato::modeName(m)
                       << " did not move the render";
  }
}

TEST(VibratoChainTest, ModeTransitionNeverSeedsKnobsThroughCarrier) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kChainFs, kChainBlock);
  proc.prepareToPlay(kChainFs, kChainBlock);
  viDisableGate(proc);
  const auto id = proc.addEffectBlock(EffectKind::Vibrato, "vib", 0);
  ASSERT_FALSE(id.empty());
  const std::pair<const char*, double> writes[] = {
      {"vibratoRate", 0.37}, {"vibratoDepth", 0.61}, {"vibratoTime", 0.42},
      {"vibratoSpread", 0.18}, {"vibratoTone", 0.53}, {"vibratoFeedback", 0.27},
  };
  for (const auto& [param, value] : writes)
    ASSERT_TRUE(proc.setBlockParam(id, param, value));
  for (int m = 1; m < Vibrato::kNumModes; ++m) {
    ASSERT_TRUE(proc.setBlockParam(id, "vibratoMode", static_cast<double>(m)));
    juce::AudioBuffer<float> buf(2, kChainBlock);
    juce::MidiBuffer midi;
    buf.clear();
    proc.processBlock(buf, midi);
    auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* blk = st.findBlock(id);
    ASSERT_NE(blk, nullptr);
    EXPECT_EQ(blk->vibratoMode, m) << "mode " << m << " lost";
    EXPECT_DOUBLE_EQ(blk->vibratoRate, 0.37) << "mode " << m << " seeded the rate";
    EXPECT_DOUBLE_EQ(blk->vibratoDepth, 0.61) << "mode " << m << " seeded the depth";
    EXPECT_DOUBLE_EQ(blk->vibratoTime, 0.42) << "mode " << m << " seeded the time";
    EXPECT_DOUBLE_EQ(blk->vibratoSpread, 0.18) << "mode " << m << " seeded the spread";
    EXPECT_DOUBLE_EQ(blk->vibratoTone, 0.53) << "mode " << m << " seeded the tone";
    EXPECT_DOUBLE_EQ(blk->vibratoFeedback, 0.27) << "mode " << m << " seeded the feedback";
  }
}

TEST(VibratoChainTest, KnobGridPeakStaysBelowNoClipCeiling) {
  juce::Logger::setCurrentLogger(nullptr);
  // The 6-knob grid x {0, 0.5, 1} at 100% wet must never approach the no-clip
  // ceiling (-1.0 dBFS = 0.891 linear). Two modes carry the grid: Classic (the
  // damping stage) and Random (the S&H walk + feedback interaction). The
  // feedback cell is the interesting one -- the loop has NO saturation, so the
  // bounded resonance is the only thing between the grid and a runaway (the
  // boundedness proof at the carrier level).
  //
  // BED LEVEL (deviation rationale, measured 2026-12-15): the house precedent
  // bed (uni_mod's amp-0.2 chord, peak 0.925) sits ABOVE the -1.0 dBFS ceiling
  // even at feedback 0, because uni_mod's staging measured -1.64 dBFS worst
  // (slightly under unity) while this block is unity-wet by the approved June
  // kWetGain law -- and the user-ruled feedback law (0.9 loop cap, NO clip in
  // the loop) resonates up to ~2x on a chord (measured: amp 0.2 chord -> 1.90
  // peak at fb max; an aligned sine reaches ~9x). The bed is therefore a
  // representative hot performance level (amp 0.07 -> chord peak -6.7 dBFS),
  // leaving the DESIGNED resonance headroom under the ceiling (worst cell
  // measured -3.5 dBFS, ~2.5 dB margin). Runaway detection is NOT weakened:
  // AllModesAreBoundedAndFinite (+-10 at every param max), the
  // SampleRateBlockLaneGrid and the feedback ring guard all still pin it.
  const auto in = viChord(48000, 0.07);
  const double ceiling = juce::Decibels::decibelsToGain(-1.0);
  const struct {
    const char* param;
  } kKnobs[] = {{"vibratoRate"},   {"vibratoDepth"}, {"vibratoTime"},
                {"vibratoSpread"}, {"vibratoTone"},  {"vibratoFeedback"}};
  for (int m : {0, static_cast<int>(Vibrato::kRandom)}) {
    for (const auto& kn : kKnobs) {
      for (double v : {0.0, 0.5, 1.0}) {
        const auto r =
            viRenderChain(in, {{"mix", 1.0}, {"vibratoMode", (double)m},
                               {kn.param, v}});
        const double pk =
            std::max((double)viPeakOf(r.L), (double)viPeakOf(r.R));
        std::printf("  [vibrato-grid] mode %s %s=%.2f peak=%.4f (%.1f dBFS)\n",
                    Vibrato::modeName(m), kn.param, v, pk,
                    20.0 * std::log10(std::max(pk, 1e-9)));
        EXPECT_LT(pk, ceiling) << "grid cell mode " << Vibrato::modeName(m) << " "
                               << kn.param << "=" << v
                               << " exceeded the -1.0 dBFS no-clip ceiling";
      }
    }
  }
}

TEST(VibratoChainTest, FactoryPresetsApplyAndRender) {
  juce::Logger::setCurrentLogger(nullptr);
  // Rows duplicated VERBATIM from NodeView.cpp presetFactoryTable("vibrato")
  // (mode, rate, depth, time, spread, tone, feedback) -- keep both copies in
  // sync. Applied through the REAL setBlockParam path at mix 1.0 (100% wet;
  // at the default mix the nrmsd gate is meaningless). The Default row (the
  // 2026-12-15 default-preset law: the EXACT fresh-insert NSDMI) must
  // apply+render finite+audible like every character row, but it is EXCLUDED
  // from the pairwise matrix below -- a defaults row is legitimately close to
  // gentle character rows (Default vs Shimmer are both gentle mode-0
  // vibratos); the matrix guards the CHARACTER rows against each other.
  struct Row {
    const char* name;
    double mode, rate, depth, time, spread, tone, feedback;
  };
  static const Row kRows[] = {
      {"Default",       0.0, 0.50, 0.50, 0.40, 0.00, 0.50, 0.00},
      {"Shimmer",       0.0, 0.25, 0.30, 0.30, 0.40, 0.50, 0.00},
      {"Classic",       0.0, 0.62, 0.50, 0.40, 0.00, 0.55, 0.00},
      {"Tape Wobble",   1.0, 0.35, 0.55, 0.45, 0.20, 0.30, 0.10},
      {"Spin",          2.0, 0.80, 0.70, 0.40, 0.30, 0.60, 0.00},
      {"Wide Drift",    2.0, 0.45, 0.50, 0.50, 0.90, 0.50, 0.00},
      {"Random Warble", 3.0, 0.55, 0.65, 0.45, 0.50, 0.45, 0.15},
  };
  const auto in = viNoise(48000 * 2, 0xC0FFEEu, 0.3f);
  std::vector<ViChain> renders;
  for (const auto& row : kRows) {
    const auto out = viRenderChain(in, {
        {"mix", 1.0},
        {"vibratoMode", row.mode},
        {"vibratoRate", row.rate},
        {"vibratoDepth", row.depth},
        {"vibratoTime", row.time},
        {"vibratoSpread", row.spread},
        {"vibratoTone", row.tone},
        {"vibratoFeedback", row.feedback},
    });
    for (float s : viConcat(out.L, out.R))
      ASSERT_TRUE(std::isfinite(s)) << row.name;
    const double level = viRmsOf(viConcat(out.L, out.R));
    std::printf("  [vibrato-preset] %-13s rms=%.5f\n", row.name, level);
    EXPECT_GT(level, 1e-3) << "preset " << row.name << " renders silence";
    renders.push_back(out);
  }
  for (int a = 1; a < 7; ++a)  // index 0 = Default: excluded (see above)
    for (int b = a + 1; b < 7; ++b) {
      const double d = viPairNrmsd(viConcat(renders[a].L, renders[a].R),
                                   viConcat(renders[b].L, renders[b].R));
      std::printf("  [vibrato-preset] %-13s vs %-13s nrmsd=%.4f\n", kRows[a].name,
                  kRows[b].name, d);
      EXPECT_GE(d, 0.10) << "factory presets " << kRows[a].name << "/"
                         << kRows[b].name << " are too similar";
    }
}

TEST(VibratoChainTest, PresetStoreRoundTrip) {
  // The factory rows survive a REAL t3k::presets::Store save/load cycle. The
  // Store resolves through t3k::appdata::root() with NO test override, so this
  // uses a throwaway kind name and deletes the file (the cleanup law -- never
  // leave test artifacts in the user's appdata).
  struct Row {
    const char* name;
    double mode, rate, depth, time, spread, tone, feedback;
  };
  static const Row kRows[] = {
      {"Default",       0.0, 0.50, 0.50, 0.40, 0.00, 0.50, 0.00},
      {"Shimmer",       0.0, 0.25, 0.30, 0.30, 0.40, 0.50, 0.00},
      {"Classic",       0.0, 0.62, 0.50, 0.40, 0.00, 0.55, 0.00},
      {"Tape Wobble",   1.0, 0.35, 0.55, 0.45, 0.20, 0.30, 0.10},
      {"Spin",          2.0, 0.80, 0.70, 0.40, 0.30, 0.60, 0.00},
      {"Wide Drift",    2.0, 0.45, 0.50, 0.50, 0.90, 0.50, 0.00},
      {"Random Warble", 3.0, 0.55, 0.65, 0.45, 0.50, 0.45, 0.15},
  };
  const juce::String kind = "vibratoTestRoundTrip";
  const juce::File f = t3k::presets::Store::fileFor(kind);
  std::vector<t3k::presets::Preset> save;
  for (const auto& row : kRows) {
    t3k::presets::Preset pr;
    pr.name = row.name;
    pr.values = {
        {"vibratoMode", row.mode},       {"vibratoRate", row.rate},
        {"vibratoDepth", row.depth},     {"vibratoTime", row.time},
        {"vibratoSpread", row.spread},   {"vibratoTone", row.tone},
        {"vibratoFeedback", row.feedback},
    };
    save.push_back(std::move(pr));
  }
  t3k::presets::Store::save(kind, save);
  ASSERT_TRUE(f.existsAsFile())
      << "Store::save did not write " << f.getFullPathName()
      << " (appdata root unwritable in this env?)";
  const auto loaded = t3k::presets::Store::load(kind);
  f.deleteFile();  // cleanup FIRST (even if the asserts below fail)
  ASSERT_EQ(loaded.size(), 7u);
  for (size_t i = 0; i < loaded.size(); ++i) {
    EXPECT_EQ(loaded[i].name, kRows[i].name);
    ASSERT_EQ(loaded[i].values.size(), 7u);
    const double expect[7] = {kRows[i].mode,  kRows[i].rate, kRows[i].depth,
                              kRows[i].time, kRows[i].spread, kRows[i].tone,
                              kRows[i].feedback};
    const char* names[7] = {"vibratoMode",    "vibratoRate",  "vibratoDepth",
                            "vibratoTime",    "vibratoSpread", "vibratoTone",
                            "vibratoFeedback"};
    for (size_t k = 0; k < 7; ++k) {
      EXPECT_EQ(loaded[i].values[k].param, names[k]) << kRows[i].name;
      EXPECT_DOUBLE_EQ(loaded[i].values[k].value, expect[k]) << kRows[i].name;
    }
  }
}

TEST(VibratoChainTest, ParamsAndModePersistThroughARealSaveRestoreCycle) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kChainFs, kChainBlock);
  src.prepareToPlay(kChainFs, kChainBlock);
  viDisableGate(src);
  const auto id = src.addEffectBlock(EffectKind::Vibrato, "vib", 0);
  ASSERT_FALSE(id.empty());
  const std::pair<const char*, double> writes[] = {
      {"vibratoMode", 2.0},      {"vibratoRate", 0.73},
      {"vibratoDepth", 0.41},    {"vibratoTime", 0.59},
      {"vibratoSpread", 0.66},   {"vibratoTone", 0.28},
      {"vibratoFeedback", 0.34},
  };
  for (const auto& [param, value] : writes)
    ASSERT_TRUE(src.setBlockParam(id, param, value));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor dst;
  dst.setPlayConfigDetails(2, 2, kChainFs, kChainBlock);
  dst.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  dst.prepareToPlay(kChainFs, kChainBlock);
  viDisableGate(dst);
  auto st = t3k::ui::ChainState::parse(dst.getChainState(-1));
  const auto* blk = st.findBlock(id);
  ASSERT_NE(blk, nullptr) << "block lost through the save/restore cycle";
  EXPECT_EQ(blk->vibratoMode, 2);
  EXPECT_DOUBLE_EQ(blk->vibratoRate, 0.73);
  EXPECT_DOUBLE_EQ(blk->vibratoDepth, 0.41);
  EXPECT_DOUBLE_EQ(blk->vibratoTime, 0.59);
  EXPECT_DOUBLE_EQ(blk->vibratoSpread, 0.66);
  EXPECT_DOUBLE_EQ(blk->vibratoTone, 0.28);
  EXPECT_DOUBLE_EQ(blk->vibratoFeedback, 0.34);
}

// ===========================================================================
// (5) Burst-domain perceptual guards -- MEASURED FIRST, pinned with margin,
// each with a NEGATIVE CONTROL (the reference mode must fail the criterion).
// ===========================================================================
TEST(VibratoGuardTest, PitchMotionRateTracksRateDial) {
  // The rate law: the pitch-wobble rate of the cents series tracks the Rate
  // knob (the two-segment log law: 0.9 dial -> ~6.9 Hz, 0.25 dial -> 0.4 Hz).
  // NEGATIVE CONTROL: Random redraws its S&H at rate/4 (~1.7 Hz at the same
  // dial) and therefore FAILS the [3,12] full-rate criterion -- measured over
  // the FULL [0.2,12] band, because a band-restricted autocorr on the S&H
  // staircase's inharmonic content can land on a spurious in-band peak
  // (measured first cut: the [3,12]-restricted search on Random returned a
  // spurious 7.2 Hz while the true /4 period sat at 1.73 Hz).
  const int n = 8 * 48000;  // 8 s (the slow rate needs >= 3 modulation periods)
  const auto in = viSine(n, 440.0, 0.5);
  const double frameRate = kFs / 256.0;
  const auto fast = viRenderL(0, in, [](Vibrato::Params& p) { p.rate = 0.9; });
  const auto slow = viRenderL(0, in, [](Vibrato::Params& p) { p.rate = 0.25; });
  const auto ctrlIn = viSine(n, 110.0, 0.5);  // 110 Hz: the delay-domain
  // metric's NCC search range cannot wrap on a 436-sample period.
  const auto ctrl =
      viRenderL(3, ctrlIn, [](Vibrato::Params& p) { p.rate = 0.9; });
  const double fFast =
      viDominantRateHz(viCentsSeries(fast), frameRate, 3.0, 12.0);
  const double fSlow =
      viDominantRateHz(viCentsSeries(slow), frameRate, 0.25, 0.7);
  const double fCtrl = viDelayStepRateHz(ctrlIn, ctrl);
  std::printf("  [vibrato-guard] rate law: dial0.9 -> %.2f Hz (band 3-12), "
              "dial0.25 -> %.2f Hz (band .25-.7), Random control step rate -> "
              "%.2f Hz (full band; /4 law expects ~1.7)\n",
              fFast, fSlow, fCtrl);
  EXPECT_GE(fFast, 4.0) << "Classic at rate 0.9 did not wobble fast enough";
  EXPECT_LE(fFast, 10.0);
  EXPECT_GE(fSlow, 0.25) << "Classic at rate 0.25 wobbled too fast";
  EXPECT_LE(fSlow, 0.7);
  EXPECT_LT(fCtrl, 3.0)
      << "NEGATIVE CONTROL FAILED: Random at rate 0.9 ran at the full carrier "
         "rate -- the S&H rate/4 law is not engaged and the guard is vacuous";
  EXPECT_GT(fCtrl, 1.0)
      << "Random's warble vanished -- the rate/4 law should sit near 1.7 Hz";
}

TEST(VibratoGuardTest, TapeIsDarkerThanClassic) {
  // The Tape tone CEILING (0.35 of the high=brighter law -> ~3 kHz at the
  // 0.5 dial vs Classic's ~6.3 kHz) must show up as a measurably lower
  // spectral centroid. NEGATIVE CONTROL: Modern (no ceiling, same 0.5 dial)
  // must NOT be darker than Classic -- otherwise the criterion would pass for
  // any pair of modes and prove nothing about the Tape ceiling.
  const auto in = viNoise(3 * 48000, 0xBADC0DEu, 0.5f);
  const auto classic = viRenderL(0, in);
  const auto tape = viRenderL(1, in);
  const auto modern = viRenderL(2, in);
  const double cC = viCentroidHz(classic), cT = viCentroidHz(tape),
               cM = viCentroidHz(modern);
  std::printf("  [vibrato-guard] centroid classic=%.0f Hz tape=%.0f Hz "
              "modern=%.0f Hz\n",
              cC, cT, cM);
  EXPECT_LT(cT, 0.85 * cC) << "Tape is not darker than Classic at tone 0.5";
  EXPECT_GE(cM, 0.95 * cC)
      << "NEGATIVE CONTROL FAILED: Modern came out darker than Classic -- the "
         "darkness criterion would pass without the Tape ceiling";
}

TEST(VibratoGuardTest, ModernQuadratureSpreadsLag) {
  // The Modern spread floor (0.5 face -> 90 deg) makes the L/R best-lag
  // wander; Classic at spread 0 renders the two sides IDENTICALLY (shared
  // phase, zero offset) so its lag series sits at 0. Tonal stimulus required
  // (noise decorrelates at every nonzero lag).
  const int n = 2 * 48000;
  const auto in = viSine(n, 440.0, 0.5);
  const auto modern = viRender(2, in);
  const auto classic = viRender(0, in);
  const double stdM = viStdOf(viLagSpreadSeries(modern.L, modern.R, 9600,
                                                n - 9600, 256, 1024, 96));
  const double stdC = viStdOf(viLagSpreadSeries(classic.L, classic.R, 9600,
                                                n - 9600, 256, 1024, 96));
  std::printf("  [vibrato-guard] lag-spread std: modern=%.2f classic=%.2f\n",
              stdM, stdC);
  EXPECT_GE(stdM, 3.0) << "Modern at spread 0 showed no quadrature lag spread";
  EXPECT_LE(stdC, 1.0)
      << "NEGATIVE CONTROL FAILED: Classic (spread 0) should render the sides "
         "identically";
}

TEST(VibratoGuardTest, RandomWarbleRedrawsAtQuarterRate) {
  // The Random S&H redraws at rate/4 Hz (the kRandomRedrawDiv law): at the
  // 0.5 dial (1.6 Hz carrier) the warble rate is ~0.4 Hz. NEGATIVE CONTROL:
  // Classic at the same dial runs the FULL 1.6 Hz and fails the /4 band.
  const int n = 8 * 48000;
  const double frameRate = kFs / 256.0;
  // 110 Hz for the delay-domain metric (NCC search range cannot wrap on a
  // 436-sample period); Classic keeps the 440 Hz cents autocorr probe.
  const auto randIn = viSine(n, 110.0, 0.5);
  const auto rand_ = viRenderL(3, randIn);
  const auto classic = viRenderL(0, viSine(n, 440.0, 0.5));
  const double fR = viDelayStepRateHz(randIn, rand_);
  const double fC = viDominantRateHz(viCentsSeries(classic), frameRate, 1.0, 2.5);
  std::printf("  [vibrato-guard] warble rate: random step rate=%.2f Hz (band "
              ".25-.7), classic signed=%.2f Hz (band 1-2.5)\n",
              fR, fC);
  EXPECT_GE(fR, 0.25) << "Random did not warble in the /4 band";
  EXPECT_LE(fR, 0.7);
  EXPECT_GE(fC, 1.2)
      << "NEGATIVE CONTROL FAILED: Classic did not run at the full carrier "
         "rate -- the /4 criterion would pass without the S&H divisor";
  EXPECT_LE(fC, 2.5);
}

TEST(VibratoGuardTest, FeedbackHighRingsLonger) {
  // The feedback knob is audible on the FIRST output (the perceptual-
  // placement law): after a burst ends, the fb-0.9 render still RINGS while
  // the fb-0.05 render is silent (loop gain 0.05 dies within ~2 loops).
  const int n = 2 * 48000;
  std::vector<float> burst(n, 0.0f);
  const auto noise = viNoise(24000, 0xF00DBAu, 0.5f);
  for (int i = 0; i < 24000; ++i)
    burst[static_cast<size_t>(i)] = noise[static_cast<size_t>(i)];
  const auto hi = viRenderL(0, burst, [](Vibrato::Params& p) { p.feedback = 0.9; });
  const auto lo = viRenderL(0, burst, [](Vibrato::Params& p) { p.feedback = 0.05; });
  // Ring window: 200 ms after the burst end, well past the 5 ms smoothing.
  const double ringHi = viMeanRect(hi, 33600, 43200);
  const double ringLo = viMeanRect(lo, 33600, 43200);
  std::printf("  [vibrato-guard] ring meanRect: fb0.9=%.6f fb0.05=%.6f\n", ringHi,
              ringLo);
  EXPECT_GT(ringHi, ringLo + 1e-5)
      << "the fb-0.9 render did not ring past the burst";
  EXPECT_GT(ringHi, 3.0 * ringLo) << "the feedback ring ratio is too small";
}

// ===========================================================================
// (6) Stability: the sample-rate x block-size x lane grid, the silence law,
// and cold-start determinism.
// ===========================================================================
TEST(VibratoStabilityTest, SampleRateBlockLaneGrid) {
  // 3 rates x 4 block sizes x 3 lanes (1ch lane0, 1ch lane1, 2ch mono-chain
  // lane), Random mode at fb max (the worst state): finite + inside the clamp.
  const double rates[] = {44100.0, 48000.0, 96000.0};
  const int blocks[] = {32, 128, 512, 2048};
  for (double sr : rates) {
    for (int blk : blocks) {
      for (int lane = 0; lane < 3; ++lane) {
        Vibrato c;
        c.prepare(sr);
        c.setLane(lane == 2 ? 0 : lane);  // 2ch buffers ignore the lane hint
        Vibrato::Params p;
        p.mode = Vibrato::kRandom;
        p.feedback = 1.0;
        c.setParams(p);
        const int numCh = (lane == 2) ? 2 : 1;
        juce::AudioBuffer<float> buf(numCh, blk);
        std::uint32_t seed = 0x1234u + static_cast<std::uint32_t>(sr) +
                           static_cast<std::uint32_t>(blk) * 7u +
                           static_cast<std::uint32_t>(lane) * 131u;
        float peak = 0.0f;
        bool finite = true;
        const int nBlocks = static_cast<int>(sr / 1000.0);  // ~1 s
        for (int b = 0; b < nBlocks; ++b) {
          buf.clear();
          for (int i = 0; i < blk; ++i) {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            const float s =
                0.5f * static_cast<float>((static_cast<double>(seed) / 4294967295.0) *
                                          2.0 - 1.0);
            for (int ch = 0; ch < numCh; ++ch)
              buf.setSample(ch, i, s);
          }
          c.process(buf);
          for (int ch = 0; ch < numCh; ++ch)
            for (int i = 0; i < blk; ++i) {
              const float y = buf.getSample(ch, i);
              if (!std::isfinite(y)) finite = false;
              peak = std::max(peak, std::fabs(y));
            }
        }
        EXPECT_TRUE(finite) << "sr=" << sr << " blk=" << blk << " lane=" << lane
                            << " produced a non-finite sample";
        EXPECT_LE(peak, 10.0f) << "sr=" << sr << " blk=" << blk << " lane="
                               << lane << " left the +-10 clamp (peak " << peak
                               << ")";
      }
    }
  }
}

TEST(VibratoStabilityTest, SilenceInSilenceOut) {
  // Zero input -> the line, the feedback tap and every state stay zero: the
  // wet must be (near-)exactly silent on both lane shapes.
  for (int numCh : {1, 2}) {
    Vibrato c;
    c.prepare(kFs);
    c.setParams(viModeParams(0));
    juce::AudioBuffer<float> buf(numCh, kBlock);
    float peak = 0.0f;
    for (int b = 0; b < 96; ++b) {  // ~1 s
      buf.clear();
      c.process(buf);
      for (int ch = 0; ch < numCh; ++ch)
        for (int i = 0; i < kBlock; ++i)
          peak = std::max(peak, std::fabs(buf.getSample(ch, i)));
    }
    EXPECT_LT(peak, 1e-6f) << numCh << "ch silence leaked (" << peak << ")";
  }
}

TEST(VibratoStabilityTest, ColdStartDeterminism) {
  // The cold-start law (UniMod renderEngine): setParams BEFORE prepare() must
  // produce the bit-identical render on two fresh engines (the prepare-time
  // reset() recomputes the targets from the pushed params -- no glide from
  // stale or default state).
  const auto in = viNoise(48000, 0x5EED1234u, 0.4f);
  auto render = [&]() {
    Vibrato c;
    Vibrato::Params p;
    p.mode = 1;
    p.rate = 0.62;
    p.feedback = 0.3;
    c.setParams(p);
    c.prepare(kFs);  // AFTER setParams (the cold-start law)
    std::vector<float> out(in.size(), 0.0f);
    juce::AudioBuffer<float> buf(2, kBlock);
    for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
         off += static_cast<size_t>(kBlock)) {
      buf.clear();
      for (int i = 0; i < kBlock; ++i)
        buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
      c.process(buf);
      for (int i = 0; i < kBlock; ++i)
        out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
    }
    return out;
  };
  const auto a = render(), b = render();
  EXPECT_EQ(viDigest(a), viDigest(b)) << "cold-start renders are not deterministic";
}

// ===========================================================================
// (7) The level law across all four modes.
// ===========================================================================
TEST(VibratoLevelTest, LevelLawAcrossAllFourModes) {
  // Engine-level RMS at factory dials on the house CONTINUOUS reference
  // (sine + pluck train), wet-only through the REAL processor at mix 1.0.
  // Measured 2026-12-15: spread <= 3 dB -> NO trim table ships (the StudioComp
  // / UniMod precedent). If a future retune pushes a mode outside +-3 dB, the
  // fix path is a wrapper-side surgical trim table (kVibratoModeTrimDb[4] in
  // ChainBlock.h; entries exactly 0.0f or <= -3.0 dB; kVibratoTrimTauSec 0.05
  // smoothed applier post-engine/pre-mix, snapped in prepareChainBlock) --
  // never a positive trim; a quiet mode is fixed engine-side by makeup first.
  const auto in = viRefStim(4 * 48000);
  double dbs[4];
  for (int m = 0; m < Vibrato::kNumModes; ++m) {
    const auto r = viRenderChain(in, {{"mix", 1.0}, {"vibratoMode", (double)m}});
    const double rms = viRmsOf(viConcat(r.L, r.R));
    dbs[m] = 20.0 * std::log10(std::max(rms, 1e-9));
    std::printf("  [vibrato-level] mode %s rms=%.5f dBFS\n",
                Vibrato::modeName(m), dbs[m]);
  }
  double mean = 0.0;
  for (double d : dbs) mean += d;
  mean /= 4.0;
  for (int m = 0; m < Vibrato::kNumModes; ++m) {
    EXPECT_GE(dbs[m], mean - 3.0)
        << "mode " << Vibrato::modeName(m) << " is more than 3 dB under the "
           "4-mode mean";
    EXPECT_LE(dbs[m], mean + 3.0)
        << "mode " << Vibrato::modeName(m) << " is more than 3 dB over the "
           "4-mode mean";
  }
  std::printf("  [vibrato-level] mean=%.2f dBFS spread=%.2f dB\n", mean,
              dbs[0] - mean);
}