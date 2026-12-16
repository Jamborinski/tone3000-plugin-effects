// AutoWah (EffectKind::AutoWah): the dedicated envelope filter (auto-wah) --
// a Zavalishin TPT state-variable filter per channel whose cutoff is swept by
// a direction-selective one-pole envelope follower on the channel-AVERAGE
// magnitude. The mode battery + engine laws are pinned here (the Phaser
// mode-wave pattern).
//
//   AutoWahTest        engine basics + the envelope-filter family metric
//                     substitution (the engine is DELIBERATELY
//                     amplitude-VARIANT -- the amplitude-invariance law is
//                     substituted by the amplitude-RESPONSE law; see below).
//   AutoWahSweepTest   the six-knob 0->1 sweep liveness gates.
//   AutoWahModeTest    golden digests, churn isolation, pairwise distinctness,
//                     boundedness at the +- extremes, mode clamp/names,
//                     zero-seed, click-free flips, restore-never-fires-an-edge.
//   AutoWahChainTest   the real-carrier laws: fresh-block defaults, per-knob
//                     liveness through setBlockParam, the knob-grid no-clip
//                     ceiling, the factory preset rows, the preset Store
//                     round trip, and the real save/restore cycle.
//   AutoWahStabilityTest  sample-rate x block-size x lane grid, the
//                     energy-growth slope harness, the sustained-train ceiling,
//                     the non-finite-input guard, the silence law, cold-start
//                     determinism, and the control-glide coverage (the Phaser
//                     CoefSlewStep analogue).
//   AutoWahGuardTest   the perceptual guards (Vowel formant body, Throat
//                     darkness, Quack static body, Swell bloom, Direction
//                     liveness) -- each with a NEGATIVE CONTROL.
//   AutoWahLevelTest   the level law across all four modes.
// (script/test-dsp.sh's shard plan keys on these names.)
//
// METRIC SUBSTITUTION (the family law, recorded): click-index / 6-sigma click
// counts do NOT apply -- the envelope's own attack/release IS the signal's
// motion (the Phaser substitution, retuned: an envelope filter is
// time-varying BY DESIGN). The Phaser amplitude-INVARIANCE law also does not
// apply: the SVF is linear, but the envelope->cutoff path is deliberately
// amplitude-DEPENDENT (that is the wah). It is substituted here by the
// amplitude-RESPONSE law: the wet's output level must MOVE measurably (> 3 dB
// span) across the {0.25, 0.5, 0.75, 1.0} input ladder -- a polarity-blind or
// dead-envelope engine fails it. The no-impulse (max|delta| < 8x jump-RMS) +
// interior==full jump-RMS (within 10%) gates and the knob-grid no-clip ceiling
// carry over unchanged; the 6-sigma count is INFO-only.

#include "AutoWah.h"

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
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr int kBlock = 512;
constexpr double kChainFs = 48000.0;
constexpr int kChainBlock = 512;
// The control smoothing is a 5 ms one-pole (6 ms on the engagement ramps):
// 16 prime blocks (~170 ms) settles every live scalar (the Phaser prime-law).
constexpr int kPrimeBlocks = 16;

// The golden-digest stimulus seed: DISTINCT from every taken seed (the house
// 0x5EED1234 / 0xC0FFEE / 0xBEEF probes, the Phaser wave's 0x13579BDF, and
// the engine-side golden seeds 0x7A11DE0 / 0x4B0B17AE / 0x1234ABCD /
// 0x9E3779B9 / 0xA5A3F00D / 0x3C17E9B5) -- grep-verified free at authoring
// time (2026-12-15). A stimulus collision can never masquerade as an engine
// law.
constexpr std::uint32_t kAwGoldenSeed = 0x2C1D5A7Bu;

// --- digest / distinctness helpers (the FNV-1a + nrmsd laws) -----------------
std::uint32_t awDigest(const std::vector<float>& v) {
  std::uint32_t h = 2166136261u;
  for (const float s : v) {
    std::uint32_t w;
    std::memcpy(&w, &s, sizeof(w));
    h ^= w;
    h *= 16777619u;
  }
  return h;
}

double awPairNrmsd(const std::vector<float>& a, const std::vector<float>& b) {
  double num = 0.0, den = 0.0;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
    num += d * d;
    den += static_cast<double>(b[i]) * static_cast<double>(b[i]);
  }
  return den > 0.0 ? std::sqrt(num / den) : 0.0;
}

std::vector<float> awConcat(const std::vector<float>& l,
                            const std::vector<float>& r) {
  std::vector<float> v;
  v.reserve(l.size() + r.size());
  v.insert(v.end(), l.begin(), l.end());
  v.insert(v.end(), r.begin(), r.end());
  return v;
}

// Deterministic noise-like stimulus (xorshift32, fixed seed -- identical bytes
// on every run; the BBD golden-test seed law).
std::vector<float> awNoise(int n, std::uint32_t seed, float amp) {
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

std::vector<float> awSine(int n, double freq, double amp) {
  std::vector<float> v(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
    v[static_cast<size_t>(i)] = static_cast<float>(
        amp * std::sin(2.0 * kPi * freq * static_cast<double>(i) / kFs));
  return v;
}

// The house CONTINUOUS reference (the level-law stimulus): a 440 Hz sine bed
// plus an exponentially-decaying 5-partial pluck every 250 ms.
std::vector<float> awRefStim(int n) {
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

// The house deterministic chord stimulus (open-E partials, 30 ms attack,
// held, amp scales the sum). The knob-grid probe uses it.
std::vector<float> awChord(int frames, double amp = 0.2) {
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

// The burst-train stimulus (the Swell/Direction guards): repeating
// [burstLen noise @ amp][gapLen silence] windows -- the amplitude dynamics an
// envelope filter actually responds to.
std::vector<float> awBurstTrain(int bursts, int burstLen, int gapLen,
                                float amp, std::uint32_t seed) {
  std::vector<float> v;
  const auto noise = awNoise(burstLen, seed, amp);
  for (int b = 0; b < bursts; ++b) {
    v.insert(v.end(), noise.begin(), noise.end());
    v.insert(v.end(), static_cast<size_t>(gapLen), 0.0f);
  }
  return v;
}

// The amplitude-modulated noise stimulus (the Direction guard): alternating
// LOUD/QUIET windows -- louder windows must shift the cutoff FURTHER in the
// selected direction.
std::vector<float> awAmNoise(int windows, int winLen, float loud, float quiet,
                             std::uint32_t seed) {
  std::vector<float> v;
  const auto hot = awNoise(winLen, seed, loud);
  const auto cold = awNoise(winLen, seed ^ 0x9E3779B9u, quiet);
  for (int w = 0; w < windows; ++w) {
    const auto& src = (w % 2 == 0) ? hot : cold;
    v.insert(v.end(), src.begin(), src.end());
  }
  return v;
}

// The QUIET guitar pluck train (the 2026-12-15 dead-zone fix guard): 5
// partials with per-partial decay + a 2 ms pick-noise transient, retriggered
// every 250 ms -- the staccato playing level the diagnosis measured the old
// 3.0 linear drive law dead at (-20 dBFS peak = amp 0.1). Deterministic
// xorshift (no juce::Random -- the house ban); amp scales the sum.
std::vector<float> awQuietPluck(int frames, double amp, std::uint32_t seed) {
  std::vector<float> v(static_cast<size_t>(frames), 0.0f);
  static const double kDec[] = {0.9, 1.4, 2.2, 3.5, 5.0};  // decay rates (1/s)
  std::uint32_t s = seed;
  const auto rn = [&s]() {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return static_cast<double>(s) / 4294967295.0 * 2.0 - 1.0;
  };
  const int period = 12000;  // 250 ms at 48 kHz
  const int pickN = static_cast<int>(0.002 * kFs);
  for (int i = 0; i < frames; ++i) {
    const int ph = i % period;
    const double tp = static_cast<double>(ph) / kFs;
    double sum = 0.0;
    for (int h = 1; h <= 5; ++h)
      sum += (1.0 / h) * std::exp(-kDec[h - 1] * tp) *
             std::sin(2.0 * kPi * 220.0 * h * tp);
    if (ph < pickN)
      sum += 1.5 * rn() * (1.0 - static_cast<double>(ph) / pickN);
    v[static_cast<size_t>(i)] = static_cast<float>(amp * 0.4 * sum);
  }
  return v;
}


double awRmsOf(const std::vector<float>& v) {
  double acc = 0.0;
  for (const float s : v)
    acc += static_cast<double>(s) * static_cast<double>(s);
  return v.empty() ? 0.0 : std::sqrt(acc / static_cast<double>(v.size()));
}

float awPeakOf(const std::vector<float>& v) {
  float pk = 0.0f;
  for (float s : v)
    pk = std::max(pk, std::fabs(s));
  return pk;
}

// Mean of |v| over [from, to) -- the ring/loudness probe.
double awMeanRect(const std::vector<float>& v, size_t from = 0,
                  size_t to = static_cast<size_t>(-1)) {
  double acc = 0.0;
  size_t n = 0;
  for (size_t i = from; i < std::min(to, v.size()); ++i) {
    acc += std::fabs(static_cast<double>(v[i]));
    ++n;
  }
  return n > 0 ? acc / static_cast<double>(n) : 0.0;
}

// Spectral centroid over a goertzel grid (the darkness/brightness probe).
double awCentroid(const std::vector<float>& v, double loHz, double hiHz,
                  int nPts = 90) {
  double num = 0.0, den = 0.0;
  for (int i = 0; i < nPts; ++i) {
    const double f = loHz + (hiHz - loHz) * i / static_cast<double>(nPts - 1);
    const double p = goertzelPower(v, f);
    num += f * p;
    den += p;
  }
  return den > 0.0 ? num / den : 0.0;
}

AutoWah::Params awModeParams(int mode) {
  AutoWah::Params p;
  p.mode = mode;
  return p;
}

struct AwRender {
  std::vector<float> L, R;
};

// One engine render at the given mode with optional mutations. Stage 1 is the
// live mode entry (mode != 0 latches the live edge), stage 2 dials the
// mutations on top (same mode: no re-edge). 2-channel buffer = the house
// mono-chain lane (the channel-AVERAGE magnitude drives ONE envelope + ONE
// cutoff; each channel's own signal runs its OWN SVF; the two wet renders come
// out on L/R), BOTH channels captured.
AwRender awRender(int mode, const std::vector<float>& in,
                  const std::function<void(AutoWah::Params&)>& mut = nullptr) {
  AutoWah c;
  // RE-CUT (2026-12-15, the Quack-default wave): seed params BEFORE prepare.
  // prepare()->reset() computes the control targets from the params_ MEMBER
  // (the Params NSDMI), so a prepare-first harness rode the NSDMI default
  // face -- which moved to kQuack -- and every explicit-mode render picked up
  // a 5 ms glide from the wrong mode's snapped targets. Seeding first makes
  // each mode's digest ride ONLY its explicit mode (the harness's stated
  // contract); mode 0's pin then still proves the bit-identical law.
  c.setParams(awModeParams(mode));
  c.prepare(kFs);
  AutoWah::Params p = c.params();
  if (mut) mut(p);
  c.setParams(p);
  AwRender r{std::vector<float>(in.size(), 0.0f),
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

std::vector<float> awRenderL(int mode, const std::vector<float>& in,
                             const std::function<void(AutoWah::Params&)>& mut =
                                 nullptr) {
  return awRender(mode, in, mut).L;
}

// Raised-dial probe: the audition regime with the character knobs pushed
// (sensitivity HIGH -> the cutoff slams across the full range; the wide
// freq range + high Q -> the resonant end).
void awRaisedDials(AutoWah::Params& p) {
  p.sensitivity = 0.9;
  p.attack = 0.3;
  p.release = 0.4;
  p.minFreq = 0.2;
  p.maxFreq = 0.9;
  p.resonance = 0.8;
}

// Clean-canvas probe: the character knobs at/below their defaults (a gentle,
// mid-range wah -- the canvas the mode characters paint on).
void awCleanDials(AutoWah::Params& p) {
  p.sensitivity = 0.5;
  p.attack = 0.6;
  p.release = 0.6;
  p.minFreq = 0.4;
  p.maxFreq = 0.6;
  p.resonance = 0.5;
}

// --- the real-carrier harness (the Phaser renderInChain law) ----------------
void awDisableGate(TONE3000Processor& proc) {
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;  // the input gate must not mask the probe
}

struct AwChain {
  std::vector<float> L, R;
};

AwChain awRenderChain(const std::vector<float>& input,
                      const std::vector<std::pair<const char*, double>>& tweak) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kChainFs, kChainBlock);
  proc.prepareToPlay(kChainFs, kChainBlock);
  awDisableGate(proc);
  const auto id = proc.addEffectBlock(EffectKind::AutoWah, "awa", 0);
  if (id.empty())
    throw std::runtime_error("addEffectBlock rejected: AutoWah");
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
  AwChain out{std::vector<float>(), std::vector<float>()};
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

// The friend probe (AutoWah.h friends ::AutoWahControlProbe; AutoWah is in
// the GLOBAL namespace, so this must be too). It exposes the smoothed controls
// + targets + the envelope state so the glide-coverage test never has to name
// a private (the PhaserCoefSlewProbe precedent).
struct AutoWahControlProbe {
  static float smoothSens(const AutoWah& c) { return c.smoothSens_; }
  static float sensT(const AutoWah& c) { return c.sensT_; }
  static float smoothAtkC(const AutoWah& c) { return c.smoothAtkC_; }
  static float atkCT(const AutoWah& c) { return c.atkCT_; }
  static float smoothRelC(const AutoWah& c) { return c.smoothRelC_; }
  static float relCT(const AutoWah& c) { return c.relCT_; }
  static float smoothLogMin(const AutoWah& c) { return c.smoothLogMin_; }
  static float logMinT(const AutoWah& c) { return c.logMinT_; }
  static float smoothLogMax(const AutoWah& c) { return c.smoothLogMax_; }
  static float logMaxT(const AutoWah& c) { return c.logMaxT_; }
  static float smoothQ(const AutoWah& c) { return c.smoothQ_; }
  static float qT(const AutoWah& c) { return c.qT_; }
  static float smoothDirMix(const AutoWah& c) { return c.smoothDirMix_; }
  static float dirMixT(const AutoWah& c) { return c.dirMixT_; }
  static float smoothBpMix(const AutoWah& c) { return c.smoothBpMix_; }
  static float bpMixT(const AutoWah& c) { return c.bpMixT_; }
  static float smoothLpMix(const AutoWah& c) { return c.smoothLpMix_; }
  static float lpMixT(const AutoWah& c) { return c.lpMixT_; }
  static float smoothMakeup(const AutoWah& c) { return c.smoothMakeup_; }
  static float makeupT(const AutoWah& c) { return c.makeupT_; }
  static float env(const AutoWah& c) { return c.env_; }
  static float sensDrive(const AutoWah& c) { return c.kAwSensDrive; }
  static float sensLogGain(const AutoWah& c) { return c.kAwSensLogGain; }
};

// Reconstruct the engine's log2 cutoff from the probe state, mirroring
// advanceCutoff's law EXACTLY (pos = clamp01(logGain*ln(1+env*drive*sens));
// posEff = pos + dirMix*(1-2pos); log2fc = logMin + posEff*span). THE LOG
// DRIVE LAW is the 2026-12-15 dead-zone fix (old law: pos =
// clamp01(env*drive*sens) with drive 3.0 -- a fixed ~330-370 Hz bandpass at
// guitar level; see the kAwSensDrive comment). The 20 Hz floor and the
// 0.45*fs ceiling are never active inside the test ranges, so the
// reconstruction matches the engine's own fc bit-for-bit at the smoothed-
// control level (kAwEpsilonSnap lands the smoothers on their targets exactly).
float awLog2Fc(const AutoWah& c) {
  const float pos =
      juce::jlimit(0.0f, 1.0f,
                   AutoWahControlProbe::sensLogGain(c) *
                       std::log1p(AutoWahControlProbe::env(c) *
                                  (AutoWahControlProbe::sensDrive(c) *
                                   AutoWahControlProbe::smoothSens(c))));
  const float posEff = pos + AutoWahControlProbe::smoothDirMix(c) *
                                (1.0f - 2.0f * pos);
  const float lmin = AutoWahControlProbe::smoothLogMin(c);
  return lmin + posEff * (AutoWahControlProbe::smoothLogMax(c) - lmin);
}

// The fc span in octaves over one render (the quiet-audibility gate's
// metric): awLog2Fc tracked per 128-sample block through the LIVE engine
// (the friend probe), returned as log2(fcMax/fcMin). WHY not an output-domain
// metric: the per-frame centroid span was measured to carry a 0.25-octave
// floor even at sens 0 (the pluck's OWN spectral evolution -- upper partials
// decay faster), which cannot tell "the filter moved" from "the note decayed"
// and so could not pass a sens-0 static-at-minFreq negative control. The
// engine fc trace IS the swept quantity; at sens 0 it is static at minFreq by
// the drive law's zero, exactly the control the gate demands.
double awFcSpanOct(int mode, const std::vector<float>& in, float sens) {
  AutoWah c;
  c.prepare(kFs);
  AutoWah::Params p = awModeParams(mode);
  p.sensitivity = sens;
  // setParamsFromState (the restore-path snap, not the live edge): the
  // measurement must start SETTLED -- the 5 ms sens glide from the NSDMI
  // would otherwise add a ~0.07-oct parameter transient to every span,
  // including the sens-0 negative control (measured 0.074 oct with the live
  // edge; ~0 with the snap). The gate measures the SIGNAL-driven sweep.
  c.setParamsFromState(p);
  double l2Min = 1e18, l2Max = -1e18;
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
    const float l2 = awLog2Fc(c);
    l2Min = std::min(l2Min, (double)l2);
    l2Max = std::max(l2Max, (double)l2);
  }
  return l2Max - l2Min;
}

// ===========================================================================
// (1) Engine basics
// ===========================================================================
TEST(AutoWahTest, WetIsNonSilentAndFinite) {
  const auto in = awSine(9600, 440.0, 0.5);  // 200 ms
  const auto r = awRender(0, in);
  ASSERT_FALSE(r.L.empty());
  for (float s : awConcat(r.L, r.R))
    ASSERT_TRUE(std::isfinite(s)) << "wet sample blew up (NaN/Inf)";
  EXPECT_GT(awPeakOf(r.L), 0.05f) << "auto-wah wet output is silent";
  EXPECT_EQ(AutoWah{}.latencySamples(), 0) << "zero-latency law";
}

TEST(AutoWahTest, SensitivityFloorSweepStaysAlive) {
  // Sensitivity 0 does NOT mean silent: pos = clamp01(env * drive * 0) = 0,
  // so the cutoff parks at the effective min and the filter is a STATIC
  // resonant voice. The wet must stay finite + non-silent + inside the clamp.
  const auto in = awNoise(48000, 0x5EEDC0DEu, 0.4f);
  const auto r =
      awRender(0, in, [](AutoWah::Params& p) { p.sensitivity = 0.0; });
  for (float s : awConcat(r.L, r.R)) {
    ASSERT_TRUE(std::isfinite(s));
    EXPECT_LE(std::fabs(s), 10.0f);
  }
  EXPECT_GT(awPeakOf(awConcat(r.L, r.R)), 0.01f)
      << "sens-0 auto-wah rendered silence (the static voice is dead)";
}

TEST(AutoWahTest, SensitivityChangesTheWet) {
  // The envelope drive is the soul of the effect: sens 0.9 vs 0.1 on a
  // dynamics-rich stimulus must measurably move the wet.
  const auto in = awBurstTrain(8, 4800, 7200, 0.5f, 0xC0FFEEu);
  const auto hi =
      awRenderL(0, in, [](AutoWah::Params& p) { p.sensitivity = 0.9; });
  const auto lo =
      awRenderL(0, in, [](AutoWah::Params& p) { p.sensitivity = 0.1; });
  const double d = awPairNrmsd(hi, lo);
  std::printf("  [autowah-sens] nrmsd(sens 0.9 vs 0.1) = %f\n", d);
  EXPECT_GT(d, 0.05) << "the sensitivity knob did not measurably move the wet";
}

// The envelope-filter family metric substitution (RECORDED in the file header):
// the engine is deliberately amplitude-VARIANT, so the Phaser
// amplitude-invariance law is substituted by the amplitude-RESPONSE law -- the
// wet level must MOVE across the input ladder (a dead envelope fails). The
// no-impulse + interior==full gates carry over but are measured over the
// STEADY-STATE window: the startup envelope bloom is the effect's intentional
// motion, gated separately as BOUNDED motion and measured as cutoff travel
// (with a sens-0 negative control). click-index/6-sigma is INFO-only (the
// envelope's own slope IS the signal).
TEST(AutoWahTest, FamilyMetricSubstitution) {
  const int n = 94 * kBlock;  // block-aligned (no ragged tail)
  // The cutoff-travel measurement: run the engine on the factory-dial 0.5-amp
  // sine and read log2-fc from the probe BEFORE the first sample (env=0,
  // pos=0 -> logMin; reset() snapped the smoothers onto these targets) and
  // after the last block. The travel IS the envelope-driven cutoff sweep the
  // bloom consists of.
  const auto cutoffTravel = [](int mode, float sens) {
    AutoWah c;
    c.prepare(kFs);
    AutoWah::Params p = awModeParams(mode);
    p.sensitivity = sens;
    c.setParams(p);
    c.reset();  // the cold-SNAP law: smoothers land on THESE targets, env=0
    const float first = awLog2Fc(c);
    const auto in = awSine(94 * kBlock, 440.0, 0.5);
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
    }
    return std::fabs(awLog2Fc(c) - first);
  };
  for (int m = 0; m < AutoWah::kNumModes; ++m) {
    // (a) The amplitude-RESPONSE law: the output level across the
    // {0.25, 0.5, 0.75, 1.0} ladder must span > 3 dB -- the envelope couples
    // amplitude to the cutoff, so the wet level moves (the BP modes move it
    // DOWN as the cutoff travels past the tone, the LP modes UP; either
    // direction proves the coupling -- silence or a fixed filter fails).
    double peaks[4];
    for (int a = 0; a < 4; ++a) {
      const double amps[4] = {0.25, 0.5, 0.75, 1.0};
      const auto in = awSine(n, 440.0, amps[a]);
      const auto r = awRender(m, in);
      peaks[a] = static_cast<double>(awPeakOf(r.L));
      ASSERT_GT(peaks[a], 1e-6) << "mode " << AutoWah::modeName(m)
                                << " silent at amp " << amps[a];
    }
    const double spanDb =
        20.0 * std::log10(*std::max_element(peaks, peaks + 4) /
                          *std::min_element(peaks, peaks + 4));
    std::printf("  [autowah-family] mode %s amp-response peaks:", 
                AutoWah::modeName(m));
    for (double p : peaks)
      std::printf(" %.5f", p);
    std::printf("  span=%.2f dB\n", spanDb);
    EXPECT_GT(spanDb, 3.0) << "mode " << AutoWah::modeName(m)
                           << " does not respond to amplitude (the envelope "
                              "coupling is dead)";

    // (b) No-impulse + interior==full + 6-sigma INFO on the factory-dial
    // render (the 0.5-amp rung), measured over the STEADY-STATE window. The
    // envelope starts at zero and CHARGES with the attack law: the first
    // ~200 ms are the INTENTIONAL bloom (the cutoff travelling from the rest
    // position while the envelope rises) -- the effect's own motion, not a
    // click, so the jump gate excludes it (skip 9600 = 200 ms > 12x the
    // 10 ms factory attack tau AND > 1x the 160 ms factory release tau). The
    // bloom window is gated SEPARATELY below as bounded motion + measured
    // cutoff travel.
    const auto in = awSine(n, 440.0, 0.5);
    const auto r1 = awRender(m, in);
    const size_t kBloomSkip = 9600;
    std::vector<double> delta;
    delta.reserve(r1.L.size() - kBloomSkip);
    for (size_t i = kBloomSkip + 1; i < r1.L.size(); ++i)
      delta.push_back(std::fabs(static_cast<double>(r1.L[i]) - r1.L[i - 1]));
    double sq = 0.0;
    for (double d : delta) sq += d * d;
    const double jumpRms = std::sqrt(sq / static_cast<double>(delta.size()));
    double maxD = 0.0;
    int sixSigma = 0;
    for (double d : delta) {
      maxD = std::max(maxD, d);
      if (d > 6.0 * jumpRms) ++sixSigma;
    }
    EXPECT_LT(maxD, 8.0 * jumpRms) << "mode " << AutoWah::modeName(m)
                                   << " has an impulse-like jump (steady state)";
    double isq = 0.0;
    size_t in_ = 0;
    for (size_t i = 512; i + 1 < delta.size() - 512; ++i) {
      isq += delta[i] * delta[i];
      ++in_;
    }
    const double intRms = std::sqrt(isq / static_cast<double>(in_));
    EXPECT_LT(std::fabs(intRms - jumpRms), 0.1 * jumpRms)
        << "mode " << AutoWah::modeName(m)
        << " interior/full jump-RMS diverge";
    std::printf("  [autowah-family] mode %s steady jumpRms=%.5f maxDelta=%.5f "
                "6sigma=%d (INFO)\n",
                AutoWah::modeName(m), jumpRms, maxD, sixSigma);

    // (c) The bloom window must be BOUNDED MOTION, not a click: the worst
    // per-sample delta inside the first 200 ms stays under 0.1 (a full-scale
    // click is ~1.0; the measured Vowel bloom peaks ~0.026 -- the envelope-
    // driven cutoff sweep; > 3x margin). An unstable SVF or a step change
    // fails this gate AND the (b) gates.
    double bloomMax = 0.0;
    for (size_t i = 1; i < r1.L.size() && i <= kBloomSkip; ++i)
      bloomMax = std::max(
          bloomMax, std::fabs(static_cast<double>(r1.L[i]) - r1.L[i - 1]));
    std::printf("  [autowah-family] mode %s bloom maxDelta=%.5f (bounded)\n",
                AutoWah::modeName(m), bloomMax);
    EXPECT_LT(bloomMax, 0.1)
        << "mode " << AutoWah::modeName(m)
        << " startup bloom contains a click-like jump";

    // (d) The bloom must be the cutoff ACTUALLY TRAVELLING (envelope-driven):
    // > 1.0 log2 of travel on the factory dials (the envelope settles at
    // pos ~ 0.57 of a ~2.8-3.2 log2 span -> ~1.6-1.8 measured). A frozen
    // envelope (dead drive) fails this gate.
    const double travel = cutoffTravel(m, 0.6f);
    std::printf("  [autowah-family] mode %s bloom cutoff travel = %.3f log2\n",
                AutoWah::modeName(m), travel);
    EXPECT_GT(travel, 1.0)
        << "mode " << AutoWah::modeName(m)
        << " cutoff did not travel during the bloom (the envelope drive is "
           "dead)";
  }
  // NEGATIVE CONTROL for (d): the SAME measurement path with the envelope
  // drive disconnected (sens 0 -> pos identically 0) must read ~zero travel
  // -- proving the measured motion is envelope-driven, not an always-on leak.
  const double deadTravel = cutoffTravel(0, 0.0f);
  std::printf("  [autowah-family] negative control (sens 0): travel = %.6f "
              "log2\n",
              deadTravel);
  EXPECT_LT(deadTravel, 1e-3)
      << "cutoff travel measured with the envelope drive disconnected (an "
         "always-on leak, not envelope-driven motion)";
}

// ===========================================================================
// (2) The six-knob sweep liveness (24 steps 0->1 over a noise bed; stats over
// BOTH channels). NOISE is the honest stimulus here (an envelope filter is
// dynamics-driven; a steady sine freezes the envelope).
// ===========================================================================
namespace {

struct AwSweepResult {
  float maxDelta = 0.0f;
  float maxAbs = 0.0f;
  bool allFinite = true;
  float rms = 0.0f;
};

AwSweepResult awSweepParam(
    const std::function<void(AutoWah::Params&, double)>& setter) {
  AutoWah c;
  c.prepare(kFs);
  AutoWah::Params base;  // factory dials
  setter(base, 0.5);
  c.setParams(base);

  const int warmup = kFs / 20;  // 50 ms
  const int stepSamples = kBlock;
  const int numSteps = 24;
  const int total = warmup + numSteps * stepSamples;
  const auto noise = awNoise(total, 0xDA9Au, 0.4f);

  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> outL, outR;
  outL.reserve(total);
  outR.reserve(total);
  auto processBlock = [&](int off) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = noise[static_cast<size_t>(off + i)];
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
    AutoWah::Params p;  // factory dials + the swept knob at this step
    setter(p, static_cast<double>(step) / static_cast<double>(numSteps - 1));
    c.setParams(p);
    processBlock(warmup + step * stepSamples);
  }
  AwSweepResult r;
  const auto both = awConcat(outL, outR);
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

void awExpectSweepAlive(const AwSweepResult& r, const char* knob) {
  EXPECT_TRUE(r.allFinite) << knob << " sweep produced a non-finite sample";
  EXPECT_LE(r.maxAbs, 10.0f) << knob << " sweep left the +-10 guard band";
  EXPECT_GT(r.rms, 0.01f) << knob << " sweep rendered silence";
  EXPECT_LT(r.maxDelta, 0.4f) << knob << " sweep stepped the output";
  std::printf("  [autowah-sweep] %-12s maxDelta=%.4f maxAbs=%.4f rms=%.4f\n",
              knob, r.maxDelta, r.maxAbs, r.rms);
}

}  // namespace

TEST(AutoWahSweepTest, Sensitivity) {
  awExpectSweepAlive(
      awSweepParam([](AutoWah::Params& p, double v) { p.sensitivity = v; }),
      "sensitivity");
}
TEST(AutoWahSweepTest, Attack) {
  awExpectSweepAlive(
      awSweepParam([](AutoWah::Params& p, double v) { p.attack = v; }),
      "attack");
}
TEST(AutoWahSweepTest, Release) {
  awExpectSweepAlive(
      awSweepParam([](AutoWah::Params& p, double v) { p.release = v; }),
      "release");
}
TEST(AutoWahSweepTest, MinFreq) {
  awExpectSweepAlive(
      awSweepParam([](AutoWah::Params& p, double v) { p.minFreq = v; }),
      "minFreq");
}
TEST(AutoWahSweepTest, MaxFreq) {
  awExpectSweepAlive(
      awSweepParam([](AutoWah::Params& p, double v) { p.maxFreq = v; }),
      "maxFreq");
}
TEST(AutoWahSweepTest, Resonance) {
  awExpectSweepAlive(
      awSweepParam([](AutoWah::Params& p, double v) { p.resonance = v; }),
      "resonance");
}

// ===========================================================================
// (3) The mode battery (the Phaser mode-wave laws) + the direction axis
// ===========================================================================
TEST(AutoWahModeTest, ModeClampAndNames) {
  EXPECT_EQ(AutoWah::kNumModes, 4);
  EXPECT_EQ(AutoWah::kNumDirections, 2);
  const char* expect[] = {"Vowel", "Throat", "Quack", "Swell"};
  for (int m = 0; m < AutoWah::kNumModes; ++m)
    EXPECT_STREQ(AutoWah::modeName(m), expect[m])
        << "mode " << m << " display name changed -- the save contract table";
  EXPECT_STREQ(AutoWah::modeName(99), "Swell");
  EXPECT_STREQ(AutoWah::modeName(-5), "Vowel");
  const char* dirExpect[] = {"Up", "Down"};
  for (int d = 0; d < AutoWah::kNumDirections; ++d)
    EXPECT_STREQ(AutoWah::directionName(d), dirExpect[d]);
  EXPECT_STREQ(AutoWah::directionName(99), "Down");
  EXPECT_STREQ(AutoWah::directionName(-5), "Up");
  AutoWah c;
  c.prepare(kFs);
  AutoWah::Params p;
  p.mode = 99;
  p.direction = 99;
  c.setParams(p);
  EXPECT_EQ(c.params().mode, AutoWah::kNumModes - 1);
  EXPECT_EQ(c.params().direction, AutoWah::kNumDirections - 1);
  p.mode = -5;
  p.direction = -5;
  c.setParams(p);
  EXPECT_EQ(c.params().mode, 0);
  EXPECT_EQ(c.params().direction, 0);
}

TEST(AutoWahModeTest, ModeChangeNeverSeedsKnobs) {
  // ZERO entry seeds: NO knob field changes on ANY live mode transition --
  // and none on the direction flip either (the second discrete axis).
  AutoWah c;
  c.prepare(kFs);
  AutoWah::Params custom;  // deliberately OFF-factory dials
  custom.sensitivity = 0.21;
  custom.attack = 0.13;
  custom.release = 0.44;
  custom.minFreq = 0.34;
  custom.maxFreq = 0.77;
  custom.resonance = 0.52;
  c.setParams(custom);
  for (int m = 1; m < AutoWah::kNumModes; ++m) {
    AutoWah::Params p = custom;
    p.mode = m;
    c.setParams(p);
    const auto& got = c.params();
    EXPECT_EQ(got.mode, m) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.sensitivity, custom.sensitivity) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.attack, custom.attack) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.release, custom.release) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.minFreq, custom.minFreq) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.maxFreq, custom.maxFreq) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.resonance, custom.resonance) << "mode " << m;
  }
  for (int d = 0; d < AutoWah::kNumDirections; ++d) {
    AutoWah::Params p = custom;
    p.direction = d;
    c.setParams(p);
    const auto& got = c.params();
    EXPECT_EQ(got.direction, d) << "direction " << d;
    EXPECT_DOUBLE_EQ(got.sensitivity, custom.sensitivity) << "dir " << d;
    EXPECT_DOUBLE_EQ(got.resonance, custom.resonance) << "dir " << d;
  }
  // The restore path pre-syncs the latch: no edge fires, every field adopted.
  AutoWah r;
  r.prepare(kFs);
  AutoWah::Params restored = custom;
  restored.mode = 2;
  restored.direction = 1;
  r.setParamsFromState(restored);
  EXPECT_EQ(r.params().mode, 2);
  EXPECT_EQ(r.params().direction, 1);
  EXPECT_DOUBLE_EQ(r.params().release, custom.release);
  EXPECT_DOUBLE_EQ(r.params().maxFreq, custom.maxFreq);
}

TEST(AutoWahModeTest, GoldenDigestPinnedAllFourModes) {
  // Pinned from the first green run of the 2026-12-15 autowah wave (all four
  // modes are NEW -- there is no pre-wave contract to preserve; re-pin ONLY
  // with an explicit rationale). Stimulus seed kAwGoldenSeed is distinct from
  // every taken seed (see its declaration comment).
  // PINNED from the first green run, 2026-12-15, POST kAwEpsilonSnap-1e-3:
  // the snap makes settled controls land bit-exact on their targets, so
  // these are the first pinnable digests (kPin was the 0u placeholder --
  // pre-snap digests were never recorded). Stimulus: awNoise(48000,
  // kAwGoldenSeed = 0x2C1D5A7B, 0.4), factory dials, L channel.
  // RE-PIN (same day, rationale recorded): the first-audition level law
  // (Quack 3.30 dB under the 4-mode mean) moved kModeWetMakeup[Quack] to
  // +2.0 dB -- only mode 2's render changes (the factory Q is 4.56, so the
  // lpN min(1,k) flattening is a no-op at these dials and modes 0/1/3
  // stayed bit-identical across the change, verified).
  // RE-PIN 2 (same day, the 2026-12-15 tuning wave): EVERY mode moves --
  // the engine law changed globally: the 150 Hz detector high-pass (raw
  // mono -> HP -> rectify), the tanh(1.6*tap) output stage (makeup driven
  // INTO the clipper -- the literal tanh-then-x1.6 order broke the -1 dBFS
  // grid ceiling structurally, supervisor-ruled), the Quack 0.7/0.3
  // BP-dominant tap blend, and the new first-audition defaults (Q 6.0,
  // release 110 ms, min 320 / max 2600 Hz). Seed kAwGoldenSeed and the
  // stimulus law are UNCHANGED (awNoise(48000, 0x2C1D5A7B, 0.4), factory
  // dials, L channel); kModeWetMakeup[Quack] landed at +4.0 dB (balanced
  // 4-mode mean, see AutoWahLevelTest).
  // RE-PIN 3 (same day, the LOG DRIVE LAW + makeup re-derivation): every
  // mode moves again -- pos = clamp01(0.40*ln(1+env*52*sens)) replaced the
  // linear 3.0 law (the dead-zone fix), and kModeWetMakeup went to
  // {2.4, 1.0, 1.9, 1.0} (the BP-skirt level law). Seed kAwGoldenSeed and
  // the stimulus law UNCHANGED (awNoise(48000, 0x2C1D5A7B, 0.4), factory
  // dials, L channel). Old tuning-wave pins: 0x1AA33423 / 0x197B66A9 /
  // 0x9F1357A0 / 0x37059CD2.
  // RE-PIN 4 (same day, the QUACK-DEFAULT wave): the harness now seeds params
  // BEFORE prepare (see awRender) so each mode's render rides ONLY its
  // explicit mode, not the Params-NSDMI default face (which moved to kQuack).
  // MODE 0 IS UNCHANGED (0x15922F0F) -- the bit-identical law PROVEN by this
  // pin holding across the default-face move. Modes 1/2/3 move because the
  // old renders carried a 5 ms glide from the Vowel cold-snap targets into
  // the mode's targets (prepare-first order); each mode now snaps straight to
  // its own settled targets. Seed kAwGoldenSeed + stimulus law UNCHANGED.
  // Old RE-PIN-3 values: 0x15922F0F / 0xF80006FF / 0x60C5443F / 0x12D1DC5A.
  constexpr std::uint32_t kPin[4] = {0x15922F0Fu,  // Vowel (UNCHANGED -- bit-identical proof)
                                     0x17785AC7u,  // Throat (harness seed-before-prepare)
                                     0x4F3E3C10u,  // Quack (harness seed-before-prepare)
                                     0x4857C7B9u}; // Swell (harness seed-before-prepare)
  const auto in = awNoise(48000, kAwGoldenSeed, 0.4f);
  for (int m = 0; m < AutoWah::kNumModes; ++m) {
    const auto out = awRenderL(m, in);
    const std::uint32_t d = awDigest(out);
    std::printf("-- [autowah-golden] mode%d digest: 0x%08X --\n", m, d);
    EXPECT_EQ(d, kPin[m]) << "mode " << AutoWah::modeName(m)
                          << " engine law changed -- re-pin ONLY with an "
                             "explicit rationale";
  }
}

TEST(AutoWahModeTest, DigestSurvivesModeChurn) {
  // Cycling every mode on ONE engine, back to the target mode, then reset()
  // leaves the render bit-identical to the production cold sequence + reset
  // (no cross-mode state leak). Block-aligned length (94 x 512): a ragged tail
  // would fake a state leak (the BBD law).
  const auto in = awNoise(94 * kBlock, kAwGoldenSeed, 0.4f);
  auto renderOn = [&](AutoWah& c) {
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
  for (int target = 0; target < AutoWah::kNumModes; ++target) {
    // Control: the exact production cold sequence + reset. The TRAILING reset
    // is load-bearing: it SNAPS the smoothed controls + engagement ramps to the
    // target's own values, so the reference does not render mid-glide from the
    // prepare-mode's targets (the churn law, mirrored from Phaser).
    AutoWah control;
    control.prepare(kFs);
    control.setParams(awModeParams(target));
    control.reset();
    const auto ref = renderOn(control);
    // Churned: every other mode in turn on the SAME engine, back to target.
    AutoWah churned;
    churned.prepare(kFs);
    for (int m = 1; m < AutoWah::kNumModes; ++m)
      churned.setParams(awModeParams(m));
    churned.setParams(awModeParams(target));
    churned.reset();
    const auto got = renderOn(churned);
    std::printf("  [autowah-churn] mode %s control=0x%08X churned=0x%08X\n",
                AutoWah::modeName(target), awDigest(ref), awDigest(got));
    EXPECT_EQ(awDigest(got), awDigest(ref))
        << "mode churn leaked state into the " << AutoWah::modeName(target)
        << " render";
  }
}

TEST(AutoWahModeTest, AllModesPairwiseDistinct) {
  // Every ordered mode pair must be AUDIBLY different (nrmsd >= 0.05) on both
  // the raised-dial and the clean-canvas probe, stereo-concatenated, on the
  // sustained (full) window AND a post-prime burst window. The stimulus is the
  // BURST TRAIN (not steady noise): the Swell release floor -- and every
  // envelope-driven character -- only shows up when the amplitude dynamics
  // move the cutoff (steady noise would collapse Swell onto Throat).
  const auto in = awBurstTrain(10, 4800, 12000, 0.5f, kAwGoldenSeed);
  struct Probe {
    const char* name;
    void (*dials)(AutoWah::Params&);
  };
  static const Probe kProbes[] = {{"raised", awRaisedDials},
                                  {"clean", awCleanDials}};
  for (const auto& probe : kProbes) {
    std::vector<std::vector<float>> renders;
    for (int m = 0; m < AutoWah::kNumModes; ++m) {
      auto r = awRender(m, in, probe.dials);
      renders.push_back(awConcat(r.L, r.R));
    }
    for (int a = 0; a < AutoWah::kNumModes; ++a)
      for (int b = a + 1; b < AutoWah::kNumModes; ++b) {
        const double nrmsd = awPairNrmsd(renders[a], renders[b]);
        // Burst window: skip the engage ramp, take 0.5 s.
        const size_t burstStart = 8192, burstLen = 24000;
        std::vector<float> ba(renders[a].begin() + burstStart,
                              renders[a].begin() + burstStart + burstLen);
        std::vector<float> bb(renders[b].begin() + burstStart,
                              renders[b].begin() + burstStart + burstLen);
        const double burstNrmsd = awPairNrmsd(ba, bb);
        std::printf("  [autowah-distinct] %s %s-vs-%s sustained=%.4f burst=%.4f\n",
                    probe.name, AutoWah::modeName(a), AutoWah::modeName(b),
                    nrmsd, burstNrmsd);
        EXPECT_GE(nrmsd, 0.05)
            << probe.name << " " << AutoWah::modeName(a) << " vs "
            << AutoWah::modeName(b) << " modes are too similar (sustained)";
        EXPECT_GE(burstNrmsd, 0.05)
            << probe.name << " " << AutoWah::modeName(a) << " vs "
            << AutoWah::modeName(b) << " modes are too similar (burst)";
      }
  }
}

TEST(AutoWahModeTest, AllModesAreBoundedAndFinite) {
  // Every mode at the raised dials with every knob at BOTH extremes (incl. Q
  // max and the INVERTED min/max pair, which the runtime clamps) must stay
  // finite and bounded well under the +-10 output clamp (the stability-bound
  // proof at the engine level: |wet| <= kWetGain * makeup * |x|max).
  const auto in = awNoise(48000, kAwGoldenSeed, 0.4f);
  for (int m = 0; m < AutoWah::kNumModes; ++m)
    for (int flip = 0; flip < 2; ++flip) {
      auto r = awRender(m, in, [&](AutoWah::Params& p) {
        awRaisedDials(p);
        if (flip == 0) {
          // Every knob at MIN + the inverted pair (max face < min face).
          p.sensitivity = 0.0;
          p.attack = 0.0;
          p.release = 0.0;
          p.minFreq = 1.0;
          p.maxFreq = 0.0;  // inverted -> the runtime clamp (max >= min)
          p.resonance = 0.0;
        } else {
          // Every knob at MAX (Q -> 12, the resonance peak at its worst).
          p.sensitivity = 1.0;
          p.attack = 1.0;
          p.release = 1.0;
          p.minFreq = 1.0;
          p.maxFreq = 1.0;
          p.resonance = 1.0;
        }
      });
      const auto all = awConcat(r.L, r.R);
      for (float s : all)
        ASSERT_TRUE(std::isfinite(s))
            << "mode " << AutoWah::modeName(m) << " flip " << flip
            << " blew up";
      EXPECT_LT(awPeakOf(all), 10.0f)
          << "mode " << AutoWah::modeName(m) << " flip " << flip
          << " exceeded the output clamp";
    }
}

TEST(AutoWahModeTest, ModeChangeIsClickFree) {
  // Flipping the mode mid-render must not produce a click: the engagement
  // crossfade (6 ms) + the control glide (5 ms) carry the output across the
  // edge, so the max sample-to-sample jump stays bounded. All 12 ordered
  // pairs. Factory dials on a sustained 440 Hz tone (the Phaser precedent --
  // raised dials + noise would measure the engine's inherent motion, not the
  // flip itself).
  const auto in = awSine(94 * kBlock, 440.0, 0.5);
  double worst = 0.0;
  int worstA = -1, worstB = -1;
  const size_t totalBlocks = in.size() / static_cast<size_t>(kBlock);
  for (int a = 0; a < AutoWah::kNumModes; ++a)
    for (int b = 0; b < AutoWah::kNumModes; ++b) {
      if (a == b)
        continue;
      AutoWah c;
      c.prepare(kFs);
      AutoWah::Params pa = awModeParams(a);
      c.setParams(pa);
      std::vector<float> out;
      out.reserve(in.size());
      juce::AudioBuffer<float> buf(2, kBlock);
      auto runBlocks = [&](size_t count) {
        for (size_t blk = 0; blk < count; ++blk) {
          const size_t off = out.size();
          buf.clear();
          for (int i = 0; i < kBlock; ++i) {
            const size_t idx = off + static_cast<size_t>(i);
            buf.setSample(0, i, idx < in.size() ? in[idx] : 0.0f);
          }
          c.process(buf);
          for (int i = 0; i < kBlock; ++i)
            out.push_back(buf.getSample(0, i));
        }
      };
      runBlocks(47);  // ~0.5 s pre-roll in mode a
      AutoWah::Params pb = awModeParams(b);
      c.setParams(pb);  // live edge
      runBlocks(totalBlocks - 47);
      for (size_t i = 1; i < out.size(); ++i) {
        const double j = std::fabs(static_cast<double>(out[i]) -
                                   static_cast<double>(out[i - 1]));
        if (j > worst) {
          worst = j;
          worstA = a;
          worstB = b;
        }
      }
    }
  std::printf("  [autowah-clickfree] worst maxJump=%.4f (%s->%s)\n", worst,
              worstA >= 0 ? AutoWah::modeName(worstA) : "?",
              worstB >= 0 ? AutoWah::modeName(worstB) : "?");
  EXPECT_LT(worst, 0.5) << "a mode flip produced a click";
}

TEST(AutoWahModeTest, RestoreNeverFiresModeEdge) {
  // setParamsFromState SNAPS the smoothed controls + engagement ramps to the
  // restored targets; a live setParams GLIDES them over ~5-30 ms. Over a SHORT
  // post-switch window (2048 samples ~ 43 ms -- inside the glide) the restore
  // render must therefore differ from the live-edge render. RECORDED
  // LIMITATION (the PRNG-free design): a regression that only dropped the
  // lastMode_ pre-sync (while keeping the snap) would be UNDETECTABLE here --
  // AutoWah has no PRNG/section state for the pre-sync to protect; the snap
  // vs glide difference is the whole observable contract.
  const auto inA = awNoise(24000, kAwGoldenSeed, 0.4f);
  const auto inB = awNoise(2048, 0x7A31C0DEu, 0.4f);
  auto runSeg = [](AutoWah& c, const std::vector<float>& in) {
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
  AutoWah::Params p2;  // non-factory so the targets genuinely move
  p2.mode = 2;
  p2.direction = 1;
  p2.sensitivity = 0.9;
  p2.attack = 0.2;
  p2.release = 0.3;
  p2.minFreq = 0.3;
  p2.maxFreq = 0.8;
  p2.resonance = 0.8;

  AutoWah e1, e2;
  e1.prepare(kFs);
  e2.prepare(kFs);
  e1.setParams(awModeParams(0));
  e2.setParams(awModeParams(0));
  runSeg(e1, inA);
  runSeg(e2, inA);
  e1.setParamsFromState(p2);  // restore: snap, no edge
  e2.setParams(p2);           // live edge: glide from the mode-0 values
  EXPECT_EQ(e1.params().mode, 2);
  EXPECT_EQ(e2.params().mode, 2);
  const auto b1 = runSeg(e1, inB);
  const auto b2 = runSeg(e2, inB);
  const std::uint32_t d1 = awDigest(b1), d2 = awDigest(b2);
  std::printf("  [autowah-restore] snapped=0x%08X glided=0x%08X\n", d1, d2);
  EXPECT_NE(d1, d2)
      << "the restore path rendered exactly like a live-edge path -- the "
         "setParamsFromState snap is not distinguishable from the glide";
}

// ===========================================================================
// (7) The level law across all four modes.
// ===========================================================================
TEST(AutoWahLevelTest, LevelLawAcrossAllFourModes) {
  // Engine-level RMS at factory dials on the house CONTINUOUS reference
  // (sine + pluck train), wet-only through the REAL processor at mix 1.0.
  // If the spread is <= 3 dB, NO trim table ships (the Phaser precedent). If
  // a future re-measure pushes the spread beyond +-3 dB, normalize
  // ENGINE-side first (kModeWetMakeup in AutoWah.h, smoothed on the engage
  // ramp) -- never a positive wrapper trim; the LP modes' DC is the June-law
  // DC block's job (already in renderSide).
  // FIRST AUDITION 2026-12-15: the raw spread measured 6.13 dB (Vowel
  // -29.07, Throat -24.45, Quack -30.58, Swell -25.02 dBFS) -- Quack 3.30 dB
  // under the mean, over the law. The engine-side kModeWetMakeup[Quack]
  // +2.0 dB correction shipped in AutoWah.h; the gates below are the
  // re-measure proving it (expected margins >= 0.6 dB, min spread 4.62 dB:
  // Vowel -29.07 .. Throat -24.45 after Quack moved to -28.58).
  // RE-MEASURE 2 (2026-12-15 tuning wave -- tanh(1.6*tap) output stage,
  // 150 Hz detector HP, Q 6.0 / release 110 ms / 320-2600 Hz defaults, Quack
  // 0.7/0.3 BP-dominant tap): Quack pre-makeup measures -29.87 dBFS (the
  // BP-dominant blend still loses the most level), so the old +2.0 dB was
  // NOT obsolete -- it was re-derived to +4.0 dB (1.5848932), the balanced
  // point: Vowel -26.61, Throat -22.41, Quack -25.87, Swell -23.15 dBFS
  // around mean -24.51, max deviation 2.10 dB (min spread 4.20 dB). The
  // gates below are the live law; the knob-grid -1 dBFS ceiling was
  // re-verified at the new makeup (worst corner Throat Resonance=0 peak
  // 0.8457 < 0.891; Quack's worst corner 0.6080).
  // RE-MEASURE 3 (same day, the LOG DRIVE LAW): the law moved the operating
  // point up at every level; pre-makeup measured Vowel -37.70, Throat
  // -25.73, Quack -35.06, Swell -25.81 dBFS (spread 11.97 -- over the law),
  // so kModeWetMakeup went to {2.4, 1.0, 1.9, 1.0} (Vowel +7.60 dB BP-skirt
  // loss; Quack +5.58; Throat/Swell 1.0 -- their Resonance=0 grid corner
  // already sits at 0.8435 of the 0.891 ceiling, NO makeup headroom).
  // Post-trim: Vowel -30.10, Throat -25.73, Quack -29.49, Swell -25.81
  // around mean -27.78, max deviation 2.32 dB (spread 4.37).
  const auto in = awRefStim(4 * 48000);
  double dbs[4];
  for (int m = 0; m < AutoWah::kNumModes; ++m) {
    const auto r = awRenderChain(in, {{"mix", 1.0}, {"autowahMode", (double)m}});
    const double rms = awRmsOf(awConcat(r.L, r.R));
    dbs[m] = 20.0 * std::log10(std::max(rms, 1e-9));
    std::printf("  [autowah-level] mode %s rms=%.5f dBFS\n",
                AutoWah::modeName(m), dbs[m]);
  }
  double mean = 0.0;
  for (double d : dbs)
    mean += d;
  mean /= 4.0;
  for (int m = 0; m < AutoWah::kNumModes; ++m) {
    EXPECT_GE(dbs[m], mean - 3.0)
        << "mode " << AutoWah::modeName(m) << " is more than 3 dB under the "
           "4-mode mean";
    EXPECT_LE(dbs[m], mean + 3.0)
        << "mode " << AutoWah::modeName(m) << " is more than 3 dB over the "
           "4-mode mean";
  }
  const double spread =
      *std::max_element(std::begin(dbs), std::end(dbs)) -
      *std::min_element(std::begin(dbs), std::end(dbs));
  std::printf("  [autowah-level] mean=%.2f dBFS spread=%.2f dB\n", mean,
              spread);
}

// ===========================================================================
// (4) The real-carrier laws (TONE3000Processor + setBlockParam)
// ===========================================================================
TEST(AutoWahChainTest, FreshBlockCarriesDefaultsAndEveryParamAccepted) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kChainFs, kChainBlock);
  proc.prepareToPlay(kChainFs, kChainBlock);
  awDisableGate(proc);
  const auto id = proc.addEffectBlock(EffectKind::AutoWah, "awa", 0);
  ASSERT_FALSE(id.empty())
      << "addEffectBlock rejected AutoWah (kind not registered?)";

  auto readBlock = [&proc, &id]() -> const t3k::ui::ChainItem* {
    auto state = t3k::ui::ChainState::parse(proc.getChainState(-1));
    return state.findBlock(id);
  };

  // The fresh block must carry the engine Params DEFAULTS (the
  // triple-consistent defaults law: ChainBlock field == ProcessorChain row ==
  // parse default == AutoWah.h NSDMI).
  const t3k::ui::ChainItem* block = readBlock();
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->autoWahSensitivity, 0.60);
  EXPECT_DOUBLE_EQ(block->autoWahAttack, 0.5);
  EXPECT_DOUBLE_EQ(block->autoWahRelease, 0.4621316888892222);
  EXPECT_DOUBLE_EQ(block->autoWahMinFreq, 0.4259687322722811);
  EXPECT_DOUBLE_EQ(block->autoWahMaxFreq, 0.6431664947275296);
  EXPECT_DOUBLE_EQ(block->autoWahResonance, 0.7560699358096267);
  // RE-CUT 2026-12-15 (audition ruling): 0 -> 2 -- Quack is the fresh-insert
  // DEFAULT mode now (the mode INTS never move; Vowel stays 0).
  EXPECT_EQ(block->autoWahMode, 2);
  EXPECT_EQ(block->autoWahDirection, 0);
  // The fresh-insert Mix law: AutoWah IS in addEffectBlock's fully-wet kinds
  // list again -- the user's 2026-12-15 AUDITION ruling ("mix should default
  // to 100%") SUPERSEDES the earlier same-day first-audition 0.85 ruling (old
  // pin was 0.85f). The engine stays wet-only (Mix is the block's surrounding
  // machinery, never an engine param). The pin is load-bearing: change the
  // fresh-insert ternary (ProcessorChain.cpp) and this reads the new value.
  // (mix is a float field -- FLOAT_EQ.)
  EXPECT_FLOAT_EQ(block->params.mix, 1.0f);

  // Every autowah param must pass the setBlockParam whitelist and land in the
  // stored state (a missing whitelist entry is a SILENT rejection).
  const std::pair<const char*, double> writes[] = {
      {"autowahSensitivity", 0.8},
      {"autowahAttack", 0.9},
      {"autowahRelease", 0.2},
      {"autowahMinFreq", 0.6},
      {"autowahMaxFreq", 0.6},
      {"autowahResonance", 0.3},
      {"autowahMode", 3.0},
      {"autowahDirection", 1.0},
  };
  for (const auto& [param, value] : writes)
    ASSERT_TRUE(proc.setBlockParam(id, param, value))
        << "setBlockParam rejected: " << param;
  block = readBlock();
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->autoWahSensitivity, 0.8);
  EXPECT_DOUBLE_EQ(block->autoWahAttack, 0.9);
  EXPECT_DOUBLE_EQ(block->autoWahRelease, 0.2);
  EXPECT_DOUBLE_EQ(block->autoWahMinFreq, 0.6);
  EXPECT_DOUBLE_EQ(block->autoWahMaxFreq, 0.6);
  EXPECT_DOUBLE_EQ(block->autoWahResonance, 0.3);
  EXPECT_EQ(block->autoWahMode, 3);
  EXPECT_EQ(block->autoWahDirection, 1);
  // The mode + direction clamps ride the setter branches (symbolic jlimits).
  ASSERT_TRUE(proc.setBlockParam(id, "autowahMode", 99.0));
  ASSERT_TRUE(proc.setBlockParam(id, "autowahDirection", 99.0));
  block = readBlock();
  ASSERT_NE(block, nullptr);
  EXPECT_EQ(block->autoWahMode, AutoWah::kNumModes - 1);
  EXPECT_EQ(block->autoWahDirection, AutoWah::kNumDirections - 1);
}

TEST(AutoWahChainTest, EveryKnobIsLiveThroughCarrier) {
  juce::Logger::setCurrentLogger(nullptr);
  // The off-factory reference every flip compares against; mix 1.0 (100% wet
  // -- the sweep's renderKind law: the default mix dilutes the wet character).
  // NOISE is the stimulus (the envelope filter needs dynamics).
  // autowahMode pinned EXPLICITLY to Vowel (RE-CUT 2026-12-15): the fresh
  // default is now Quack, and on the Quack face autowahMode=2 is a no-op flip
  // AND autowahMinFreq=0 rides the mode's 400 Hz resting-cutoff floor (an
  // inert flip -- the documented mode-floor law, not a carrier gap); Vowel has
  // neither floor, so every knob stays live against this reference.
  const std::vector<std::pair<const char*, double>> ref = {
      {"mix", 1.0},
      {"autowahMode", 0.0},
      {"autowahSensitivity", 0.60},
      {"autowahAttack", 0.5},
      {"autowahRelease", 0.4621316888892222},
      {"autowahMinFreq", 0.4259687322722811},
      {"autowahMaxFreq", 0.6431664947275296},
      {"autowahResonance", 0.7560699358096267},
  };
  const auto in = awBurstTrain(10, 4800, 12000, 0.5f, 0xC0FFEEu);
  const auto base = awRenderChain(in, ref);
  const auto baseBoth = awConcat(base.L, base.R);
  ASSERT_FALSE(baseBoth.empty());
  for (float s : baseBoth)
    ASSERT_TRUE(std::isfinite(s)) << "non-finite sample in the reference render";
  EXPECT_GT(awRmsOf(baseBoth), 1e-4) << "chain render is silent";

  // Each knob flipped to both ends (everything else held at the reference):
  // the render must move measurably (nrmsd of the stereo-concatenated pair).
  struct KnobCase {
    const char* param;
    double lo, hi;
  };
  static const KnobCase kCases[] = {
      {"autowahSensitivity", 0.0, 1.0},
      {"autowahAttack", 0.0, 1.0},
      {"autowahRelease", 0.0, 1.0},
      {"autowahMinFreq", 0.0, 1.0},
      {"autowahMaxFreq", 0.0, 1.0},
      {"autowahResonance", 0.0, 1.0},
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
      const auto r = awRenderChain(in, tweaks);
      const double d = awPairNrmsd(awConcat(r.L, r.R), baseBoth);
      std::printf("  [autowah-live] %s=%.2f nrmsd vs ref = %.4f\n", kc.param, v, d);
      EXPECT_GT(d, 0.02) << kc.param << "=" << v << " did not move the render";
    }
  }
  // The mode must move the render too (each of the three other modes), and so
  // must the direction (the polarity flip on a dynamics-rich stimulus).
  for (int m = 1; m < AutoWah::kNumModes; ++m) {
    auto tweaks = ref;
    tweaks.push_back({"autowahMode", static_cast<double>(m)});
    const auto r = awRenderChain(in, tweaks);
    const double d = awPairNrmsd(awConcat(r.L, r.R), baseBoth);
    std::printf("  [autowah-live] mode %s nrmsd vs ref = %.4f\n",
                AutoWah::modeName(m), d);
    EXPECT_GT(d, 0.02) << "mode " << AutoWah::modeName(m)
                       << " did not move the render";
  }
  {
    auto tweaks = ref;
    tweaks.push_back({"autowahDirection", 1.0});
    const auto r = awRenderChain(in, tweaks);
    const double d = awPairNrmsd(awConcat(r.L, r.R), baseBoth);
    std::printf("  [autowah-live] direction Down nrmsd vs ref = %.4f\n", d);
    EXPECT_GT(d, 0.02) << "direction Down did not move the render";
  }
}

TEST(AutoWahChainTest, ModeTransitionNeverSeedsKnobsThroughCarrier) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kChainFs, kChainBlock);
  proc.prepareToPlay(kChainFs, kChainBlock);
  awDisableGate(proc);
  const auto id = proc.addEffectBlock(EffectKind::AutoWah, "awa", 0);
  ASSERT_FALSE(id.empty());
  const std::pair<const char*, double> writes[] = {
      {"autowahSensitivity", 0.37},
      {"autowahAttack", 0.61},
      {"autowahRelease", 0.27},
      {"autowahMinFreq", 0.53},
      {"autowahMaxFreq", 0.44},
      {"autowahResonance", 0.71},
  };
  for (const auto& [param, value] : writes)
    ASSERT_TRUE(proc.setBlockParam(id, param, value));
  for (int m = 1; m < AutoWah::kNumModes; ++m) {
    ASSERT_TRUE(proc.setBlockParam(id, "autowahMode", static_cast<double>(m)));
    juce::AudioBuffer<float> buf(2, kChainBlock);
    juce::MidiBuffer midi;
    buf.clear();
    proc.processBlock(buf, midi);
    auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* blk = st.findBlock(id);
    ASSERT_NE(blk, nullptr);
    EXPECT_EQ(blk->autoWahMode, m) << "mode " << m << " lost";
    EXPECT_DOUBLE_EQ(blk->autoWahSensitivity, 0.37)
        << "mode " << m << " seeded the sensitivity";
    EXPECT_DOUBLE_EQ(blk->autoWahAttack, 0.61) << "mode " << m << " seeded the attack";
    EXPECT_DOUBLE_EQ(blk->autoWahRelease, 0.27)
        << "mode " << m << " seeded the release";
    EXPECT_DOUBLE_EQ(blk->autoWahMinFreq, 0.53) << "mode " << m << " seeded the min";
    EXPECT_DOUBLE_EQ(blk->autoWahMaxFreq, 0.44) << "mode " << m << " seeded the max";
    EXPECT_DOUBLE_EQ(blk->autoWahResonance, 0.71)
        << "mode " << m << " seeded the resonance";
  }
  // The direction axis likewise seeds nothing.
  ASSERT_TRUE(proc.setBlockParam(id, "autowahDirection", 1.0));
  auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
  const auto* blk = st.findBlock(id);
  ASSERT_NE(blk, nullptr);
  EXPECT_EQ(blk->autoWahDirection, 1);
  EXPECT_DOUBLE_EQ(blk->autoWahSensitivity, 0.37);
  EXPECT_DOUBLE_EQ(blk->autoWahResonance, 0.71);
}

TEST(AutoWahChainTest, KnobGridPeakStaysBelowNoClipCeiling) {
  juce::Logger::setCurrentLogger(nullptr);
  // The 6-knob grid x {0, 0.5, 1} at 100% wet must never approach the no-clip
  // ceiling (-1.0 dBFS = 0.891 linear). All four modes carry the grid; the
  // resonance cell is the interesting one -- the SVF has NO feedback loop
  // beyond the bounded TPT termination, both taps are 1/Q-normalized, and the
  // tanh(1.6*tap) output stage caps |tap| <= 1, so the bound is structural:
  // |wet| <= kWetGain * maxModeMakeup * 1.0 = 2.4 (the 2026-12-15 tuning
  // wave; the makeup INTO the clipper keeps the grid well under the ceiling
  // -- measured worst corner Throat Resonance=0 peak 0.8435 < 0.891 at the
  // log-law makeup table {2.4, 1.0, 1.9, 1.0}), and the grid proves it at
  // the carrier level. BED LEVEL: the chord amp leaves the
  // input peak under the ceiling (runaway detection is NOT weakened --
  // AllModesAreBoundedAndFinite + SampleRateBlockLaneGrid still pin it).
  const auto in = awChord(48000, 0.15);
  const double ceiling = juce::Decibels::decibelsToGain(-1.0);
  const struct {
    const char* param;
  } kKnobs[] = {{"autowahSensitivity"}, {"autowahAttack"},   {"autowahRelease"},
                {"autowahMinFreq"},     {"autowahMaxFreq"},  {"autowahResonance"}};
  for (int m = 0; m < AutoWah::kNumModes; ++m)
    for (const auto& kn : kKnobs)
      for (double v : {0.0, 0.5, 1.0}) {
        const auto r = awRenderChain(in, {{"mix", 1.0}, {"autowahMode", (double)m},
                                          {kn.param, v}});
        const double pk = std::max((double)awPeakOf(r.L), (double)awPeakOf(r.R));
        std::printf("  [autowah-grid] mode %s %s=%.2f peak=%.4f (%.1f dBFS)\n",
                    AutoWah::modeName(m), kn.param, v, pk,
                    20.0 * std::log10(std::max(pk, 1e-9)));
        EXPECT_LT(pk, ceiling)
            << "grid cell mode " << AutoWah::modeName(m) << " " << kn.param
            << "=" << v << " exceeded the -1.0 dBFS no-clip ceiling";
      }
}

TEST(AutoWahChainTest, FactoryPresetsApplyAndRender) {
  juce::Logger::setCurrentLogger(nullptr);
  // Rows duplicated VERBATIM from NodeView.cpp presetFactoryTable("autowah")
  // (mode, direction, sensitivity, attack, release, minFreq, maxFreq,
  // resonance) -- keep both copies in sync. Applied through the REAL
  // setBlockParam path at mix 1.0 (100% wet; at the default mix the nrmsd
  // gate is meaningless). The Default row (the 2026-12-15 default-preset law:
  // the EXACT fresh-insert NSDMI) must apply+render finite+audible like every
  // character row, but it is EXCLUDED from the pairwise matrix below -- a
  // defaults row is legitimately close to gentle character rows; the matrix
  // guards the CHARACTER rows against each other.
  struct Row {
    const char* name;
    double mode, direction, sensitivity, attack, release, minFreq, maxFreq,
        resonance;
  };
  static const Row kRows[] = {
      {"Default", 2.0, 0.0, 0.60, 0.5, 0.4621316888892222, 0.4259687322722811,
       0.6431664947275296, 0.7560699358096267},  // Quack default -- the 2026-12-15 ruling (row stays VERBATIM vs NodeView.cpp)
      {"Funk Swell", 0.0, 0.0, 0.55, 0.50, 0.625, 0.35, 0.65, 0.62},
      {"Talker", 0.0, 0.0, 0.85, 0.35, 0.25, 0.40, 0.60, 0.68},
      {"Deep Dive", 1.0, 1.0, 0.50, 0.60, 0.85, 0.25, 0.35, 0.45},
      {"Static Quack", 2.0, 0.0, 0.60, 0.40, 0.30, 0.30, 0.55, 0.72},
      {"Cathedral Bloom", 3.0, 0.0, 0.65, 0.65, 0.90, 0.45, 0.85, 0.50},
  };
  // BURST TRAIN (not steady noise): the preset characters live in the
  // envelope motion -- steady noise freezes the envelope and would collapse
  // the sensitivity/release pairs onto each other.
  const auto in = awBurstTrain(8, 4800, 12000, 0.5f, 0xC0FFEEu);
  std::vector<AwChain> renders;
  for (const auto& row : kRows) {
    const auto out = awRenderChain(in, {
        {"mix", 1.0},
        {"autowahMode", row.mode},
        {"autowahDirection", row.direction},
        {"autowahSensitivity", row.sensitivity},
        {"autowahAttack", row.attack},
        {"autowahRelease", row.release},
        {"autowahMinFreq", row.minFreq},
        {"autowahMaxFreq", row.maxFreq},
        {"autowahResonance", row.resonance},
    });
    for (float s : awConcat(out.L, out.R))
      ASSERT_TRUE(std::isfinite(s)) << row.name;
    const double level = awRmsOf(awConcat(out.L, out.R));
    std::printf("  [autowah-preset] %-16s rms=%.5f\n", row.name, level);
    EXPECT_GT(level, 1e-3) << "preset " << row.name << " renders silence";
    renders.push_back(out);
  }
  for (int a = 1; a < 6; ++a)  // index 0 = Default: excluded (see above)
    for (int b = a + 1; b < 6; ++b) {
      const double d = awPairNrmsd(awConcat(renders[a].L, renders[a].R),
                                   awConcat(renders[b].L, renders[b].R));
      std::printf("  [autowah-preset] %-16s vs %-16s nrmsd=%.4f\n", kRows[a].name,
                  kRows[b].name, d);
      EXPECT_GE(d, 0.10) << "factory presets " << kRows[a].name << "/"
                         << kRows[b].name << " are too similar";
    }
}

TEST(AutoWahChainTest, PresetStoreRoundTrip) {
  // The factory rows survive a REAL t3k::presets::Store save/load cycle. The
  // Store resolves through t3k::appdata::root() with NO test override, so this
  // uses a throwaway kind name and deletes the file (the cleanup law -- never
  // leave test artifacts in the user's appdata).
  struct Row {
    const char* name;
    double mode, direction, sensitivity, attack, release, minFreq, maxFreq,
        resonance;
  };
  static const Row kRows[] = {
      {"Default", 2.0, 0.0, 0.60, 0.5, 0.4621316888892222, 0.4259687322722811,
       0.6431664947275296, 0.7560699358096267},  // Quack default -- the 2026-12-15 ruling (row stays VERBATIM vs NodeView.cpp)
      {"Funk Swell", 0.0, 0.0, 0.55, 0.50, 0.625, 0.35, 0.65, 0.62},
      {"Talker", 0.0, 0.0, 0.85, 0.35, 0.25, 0.40, 0.60, 0.68},
      {"Deep Dive", 1.0, 1.0, 0.50, 0.60, 0.85, 0.25, 0.35, 0.45},
      {"Static Quack", 2.0, 0.0, 0.60, 0.40, 0.30, 0.30, 0.55, 0.72},
      {"Cathedral Bloom", 3.0, 0.0, 0.65, 0.65, 0.90, 0.45, 0.85, 0.50},
  };
  const juce::String kind = "autowahTestRoundTrip";
  const juce::File f = t3k::presets::Store::fileFor(kind);
  std::vector<t3k::presets::Preset> save;
  for (const auto& row : kRows) {
    t3k::presets::Preset pr;
    pr.name = row.name;
    pr.values = {
        {"autowahMode", row.mode},
        {"autowahDirection", row.direction},
        {"autowahSensitivity", row.sensitivity},
        {"autowahAttack", row.attack},
        {"autowahRelease", row.release},
        {"autowahMinFreq", row.minFreq},
        {"autowahMaxFreq", row.maxFreq},
        {"autowahResonance", row.resonance},
    };
    save.push_back(std::move(pr));
  }
  t3k::presets::Store::save(kind, save);
  ASSERT_TRUE(f.existsAsFile())
      << "Store::save did not write " << f.getFullPathName()
      << " (appdata root unwritable in this env?)";
  const auto loaded = t3k::presets::Store::load(kind);
  f.deleteFile();  // cleanup FIRST (even if the asserts below fail)
  ASSERT_EQ(loaded.size(), 6u);
  for (size_t i = 0; i < loaded.size(); ++i) {
    EXPECT_EQ(loaded[i].name, kRows[i].name);
    ASSERT_EQ(loaded[i].values.size(), 8u);
    const double expect[8] = {kRows[i].mode,        kRows[i].direction,
                              kRows[i].sensitivity, kRows[i].attack,
                              kRows[i].release,     kRows[i].minFreq,
                              kRows[i].maxFreq,     kRows[i].resonance};
    const char* names[8] = {"autowahMode",       "autowahDirection",
                            "autowahSensitivity", "autowahAttack",
                            "autowahRelease",    "autowahMinFreq",
                            "autowahMaxFreq",    "autowahResonance"};
    for (size_t k = 0; k < 8; ++k) {
      EXPECT_EQ(loaded[i].values[k].param, names[k]) << kRows[i].name;
      // Tolerance, not EXPECT_DOUBLE_EQ: the JSON serializer emits ~16
      // significant digits, so a full-double default like 0.4259687322722811
      // returns 1 ULP off (0.39794000867203799) — a serializer artifact, not
      // data loss. 1e-12 still catches any real semantic error (a swapped
      // knob or wrong default is orders of magnitude larger).
      EXPECT_NEAR(loaded[i].values[k].value, expect[k], 1e-12) << kRows[i].name;
    }
  }
}

TEST(AutoWahChainTest, ParamsAndModePersistThroughARealSaveRestoreCycle) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kChainFs, kChainBlock);
  src.prepareToPlay(kChainFs, kChainBlock);
  awDisableGate(src);
  const auto id = src.addEffectBlock(EffectKind::AutoWah, "awa", 0);
  ASSERT_FALSE(id.empty());
  const std::pair<const char*, double> writes[] = {
      {"autowahMode", 2.0},
      {"autowahDirection", 1.0},
      {"autowahSensitivity", 0.73},
      {"autowahAttack", 0.41},
      {"autowahRelease", 0.34},
      {"autowahMinFreq", 0.28},
      {"autowahMaxFreq", 0.81},
      {"autowahResonance", 0.55},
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
  awDisableGate(dst);
  auto st = t3k::ui::ChainState::parse(dst.getChainState(-1));
  const auto* blk = st.findBlock(id);
  ASSERT_NE(blk, nullptr) << "block lost through the save/restore cycle";
  EXPECT_EQ(blk->autoWahMode, 2);
  EXPECT_EQ(blk->autoWahDirection, 1);
  EXPECT_DOUBLE_EQ(blk->autoWahSensitivity, 0.73);
  EXPECT_DOUBLE_EQ(blk->autoWahAttack, 0.41);
  EXPECT_DOUBLE_EQ(blk->autoWahRelease, 0.34);
  EXPECT_DOUBLE_EQ(blk->autoWahMinFreq, 0.28);
  EXPECT_DOUBLE_EQ(blk->autoWahMaxFreq, 0.81);
  EXPECT_DOUBLE_EQ(blk->autoWahResonance, 0.55);
}

// ===========================================================================
// (6) Stability: the sample-rate x block-size x lane grid, the energy-growth
// slope harness, the sustained-train ceiling, the non-finite guard, the
// silence law, cold-start determinism, and the control-glide coverage.
// ===========================================================================
TEST(AutoWahStabilityTest, SampleRateBlockLaneGrid) {
  // 3 rates x 4 block sizes x 3 lanes (1ch lane0, 1ch lane1, 2ch mono-chain),
  // at the WORST settings (Quack, Q max, sens max, the inverted freq pair,
  // direction Down) AND the mildest (Q min): finite + inside the +-10 clamp.
  const double rates[] = {44100.0, 48000.0, 96000.0};
  const int blocks[] = {32, 128, 512, 2048};
  for (double sr : rates)
    for (int blk : blocks)
      for (int lane = 0; lane < 3; ++lane)
        for (int worst = 0; worst < 2; ++worst) {
          AutoWah c;
          c.prepare(sr);
          c.setLane(lane == 2 ? 0 : lane);  // 2ch buffers ignore the lane hint
          AutoWah::Params p;
          p.mode = 2;  // Quack
          p.direction = 1;
          if (worst == 0) {
            p.sensitivity = 1.0;
            p.attack = 0.0;
            p.release = 0.0;
            p.minFreq = 1.0;
            p.maxFreq = 0.0;  // inverted -> the runtime clamp
            p.resonance = 1.0;  // Q 12
          } else {
            p.sensitivity = 0.0;
            p.attack = 1.0;
            p.release = 1.0;
            p.minFreq = 0.0;
            p.maxFreq = 1.0;
            p.resonance = 0.0;  // Q 0.7
          }
          c.setParams(p);
          const int numCh = (lane == 2) ? 2 : 1;
          juce::AudioBuffer<float> buf(numCh, blk);
          std::uint32_t seed = 0x1234u + static_cast<std::uint32_t>(sr) +
                             static_cast<std::uint32_t>(blk) * 7u +
                             static_cast<std::uint32_t>(lane) * 131u +
                             static_cast<std::uint32_t>(worst) * 977u;
          float peak = 0.0f;
          bool finite = true;
          const int nBlocks = static_cast<int>(sr / 1000.0);  // ~1 s
          for (int b = 0; b < nBlocks; ++b) {
            buf.clear();
            for (int i = 0; i < blk; ++i) {
              seed ^= seed << 13;
              seed ^= seed >> 17;
              seed ^= seed << 5;
              const float s = 0.5f *
                              static_cast<float>((static_cast<double>(seed) /
                                                  4294967295.0) *
                                                 2.0 - 1.0);
              for (int ch = 0; ch < numCh; ++ch)
                buf.setSample(ch, i, s);
            }
            c.process(buf);
            for (int ch = 0; ch < numCh; ++ch)
              for (int i = 0; i < blk; ++i) {
                const float y = buf.getSample(ch, i);
                if (!std::isfinite(y))
                  finite = false;
                peak = std::max(peak, std::fabs(y));
              }
          }
          EXPECT_TRUE(finite)
              << "sr=" << sr << " blk=" << blk << " lane=" << lane
              << " worst=" << worst << " produced a non-finite sample";
          EXPECT_LE(peak, 10.0f)
              << "sr=" << sr << " blk=" << blk << " lane=" << lane
              << " worst=" << worst << " left the +-10 clamp (peak " << peak
              << ")";
        }
}

TEST(AutoWahStabilityTest, EnergyGrowthSlopeHarness) {
  // The engine is FEEDFORWARD (no loop anywhere): after the burst STOPS the
  // envelope decays (release <= 800 ms), the cutoff parks at the min and the
  // SVF ring dies -- the output must fall to silence, never grow. Measure the
  // per-second RMS over the post-burst tail and pin the least-squares slope
  // < 0. EVERY probe buffer is clear()ed right after allocation (the 1e37-
  // garbage bug class: an un-cleared AudioBuffer hands the filter garbage
  // that can latch).
  const int burstSec = 1, tailSec = 8;
  AutoWah c;
  c.prepare(kFs);
  AutoWah::Params p;
  p.mode = 2;         // Quack
  p.sensitivity = 1.0;
  p.attack = 0.0;     // the fastest envelope motion
  p.release = 1.0;    // the SLOWEST decay (800 ms) -- the longest tail
  p.resonance = 1.0;  // Q 12 -- the longest ring
  c.setParams(p);
  const int total = (burstSec + tailSec) * 48000;
  std::vector<float> in(static_cast<size_t>(total), 0.0f);
  std::uint32_t seed = 0x5EED1234u;
  for (int i = 0; i < burstSec * 48000; ++i) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    in[static_cast<size_t>(i)] =
        0.4f * static_cast<float>((static_cast<double>(seed) / 4294967295.0) *
                                  2.0 - 1.0);
  }
  std::vector<float> out(static_cast<size_t>(total), 0.0f);
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, in[off + static_cast<size_t>(i)]);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  std::vector<double> perSec;
  for (int s = 0; s < tailSec; ++s) {
    const size_t start = static_cast<size_t>((burstSec + s) * 48000);
    perSec.push_back(awRmsOf(
        std::vector<float>(out.begin() + start, out.begin() + start + 48000)));
  }
  // Least-squares slope of the per-second RMS over the tail.
  double sx = 0, sy = 0, sxx = 0, sxy = 0;
  const int N = static_cast<int>(perSec.size());
  for (int i = 0; i < N; ++i) {
    sx += i;
    sy += perSec[static_cast<size_t>(i)];
    sxx += i * i;
    sxy += i * perSec[static_cast<size_t>(i)];
  }
  const double slope = (N * sxy - sx * sy) / (N * sxx - sx * sx);
  std::printf("  [autowah-energy] tail rms/s:");
  for (double r : perSec)
    std::printf(" %.6f", r);
  std::printf(" | slope=%.8f /s\n", slope);
  EXPECT_LT(slope, 0.0)
      << "the energy is GROWING over the tail -- the feedforward bound is "
         "violated somewhere";
}

TEST(AutoWahStabilityTest, SustainedTrainPeak) {
  // A CONTINUOUS input at the worst-case settings (Quack, Q max, sens max,
  // inverted freq pair, direction Down) must stay under the structural bound
  // |wet| <= kWetGain * maxMakeup * 1.0 = 1 * 2.4 * 1.0 = 2.4 -- the
  // tanh(1.6*tap) output stage caps |tap| at 1.0 (2026-12-15 tuning wave),
  // and kModeWetMakeup now peaks at 2.4 (Vowel, re-derived for the LOG drive
  // law: the BP skirt loss on the house reference is +7.60 dB) -- the makeup
  // scales the tanh asymptote. Pinned conservatively above the bound (3.0,
  // 1.25x it) with the measured value printed (measured 0.2214 -- the
  // sustained train never approaches the bound; the house clamp is 10; the
  // bound is the real contract).
  const int n = 8 * 48000;  // 8 s sustained
  AutoWah c;
  c.prepare(kFs);
  AutoWah::Params p;
  p.mode = 2;
  p.direction = 1;
  p.sensitivity = 1.0;
  p.attack = 0.0;
  p.release = 0.0;
  p.minFreq = 1.0;
  p.maxFreq = 0.0;  // inverted
  p.resonance = 1.0;
  c.setParams(p);
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  std::uint32_t seed = 0xC0FFEEu;
  for (int i = 0; i < n; ++i) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    in[static_cast<size_t>(i)] =
        0.5f * static_cast<float>((static_cast<double>(seed) / 4294967295.0) *
                                  2.0 - 1.0);
  }
  std::vector<float> out(static_cast<size_t>(n), 0.0f);
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, in[off + static_cast<size_t>(i)]);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  const float peak = awPeakOf(out);
  std::printf("  [autowah-train] sustained worst-case peak=%.4f "
              "(bound ~2.4, pin 3.0, clamp 10)\n",
              peak);
  EXPECT_LT(peak, 3.0f)
      << "the sustained worst-case train exceeded the 3.0 pin (~1.25x the "
         "tanh-bounded structural bound 2.4)";
}

TEST(AutoWahStabilityTest, NonFiniteInputGuarded) {
  // NaN / +-Inf input samples must be guarded at the front door (-> 0) and
  // must NOT latch the engine: every output stays finite + bounded, and the
  // clean input AFTER the garbage still renders a live (non-silent) wet.
  AutoWah c;
  c.prepare(kFs);
  AutoWah::Params p;
  p.mode = 1;
  p.resonance = 1.0;  // Q 12 -- the longest memory
  c.setParams(p);
  std::uint32_t seed = 0xBADDu;
  auto nextClean = [&]() {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return 0.4f *
           static_cast<float>((static_cast<double>(seed) / 4294967295.0) * 2.0 -
                              1.0);
  };
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> cleanOut;
  for (int b = 0; b < 24; ++b) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      float s;
      if (b < 8) {
        const int kind = i % 3;
        s = kind == 0     ? std::numeric_limits<float>::quiet_NaN()
            : kind == 1   ? std::numeric_limits<float>::infinity()
                          : -std::numeric_limits<float>::infinity();
      } else {
        s = nextClean();
      }
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int ch = 0; ch < 2; ++ch)
      for (int i = 0; i < kBlock; ++i) {
        const float y = buf.getSample(ch, i);
        ASSERT_TRUE(std::isfinite(y))
            << "garbage block " << b << " ch " << ch
            << " produced non-finite output (the guard latched)";
        EXPECT_LE(std::fabs(y), 10.0f) << "block " << b << " exceeded the clamp";
      }
    if (b >= 8)
      for (int i = 0; i < kBlock; ++i)
        cleanOut.push_back(buf.getSample(0, i));
  }
  EXPECT_GT(awRmsOf(cleanOut), 1e-4)
      << "the engine latched silent after the non-finite input";
}

TEST(AutoWahStabilityTest, SilenceInSilenceOut) {
  // Zero input -> the envelope, the SVF memories and the DC blockers stay
  // zero: the wet must be (near-)exactly silent on both lane shapes.
  for (int numCh : {1, 2}) {
    AutoWah c;
    c.prepare(kFs);
    c.setParams(awModeParams(0));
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

TEST(AutoWahStabilityTest, ColdStartDeterminism) {
  // The cold-start law: setParams BEFORE prepare() must produce the
  // bit-identical render on two fresh engines (the prepare-time reset()
  // recomputes the targets from the pushed params -- no glide from stale
  // state).
  const auto in = awNoise(48000, 0x5EED1234u, 0.4f);
  auto render = [&]() {
    AutoWah c;
    AutoWah::Params p;
    p.mode = 2;
    p.direction = 1;
    p.sensitivity = 0.82;
    p.resonance = 0.7;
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
  EXPECT_EQ(awDigest(a), awDigest(b))
      << "cold-start renders are not deterministic";
}

TEST(AutoWahStabilityTest, CutoffGlideCoverage) {
  // The Phaser CoefSlewStep analogue. AutoWah has NO coefficient slew cap by
  // design (the SVF coefficients are recomputed per sample from the smoothed
  // cutoff -- unconditionally stable, Zavalishin; the envelope IS the rate
  // limiter). What must be pinned instead:
  // (a) CONVERGENCE: after a big setParams jump, every smoothed control
  //     reaches its target within 5 tau (25 ms = 1200 samples; the 6 ms
  //     engagement ramps converge faster) -- the 5 ms lerp is not stalled.
  // (b) ENVELOPE-DRIVEN CUTOFF MOTION: at the fastest designed envelope
  //     (attack 1 ms, sens max, full freq range) a plucked-burst stimulus
  //     (REAL envelope motion -- the old +-0.5 alternating-DC stimulus froze
  //     the envelope and read ~0) keeps the per-sample log2-cutoff motion
  //     inside the derived envelope-law bound, with a sens-0 negative
  //     control. Process ONE sample at a time through the friend probe.
  AutoWah c;
  c.prepare(kFs);
  AutoWah::Params jump;
  jump.sensitivity = 1.0;
  jump.attack = 0.0;
  jump.release = 1.0;
  jump.minFreq = 0.0;
  jump.maxFreq = 1.0;
  jump.resonance = 1.0;
  jump.mode = 2;
  jump.direction = 1;
  c.setParams(jump);
  juce::AudioBuffer<float> buf(2, 1);
  // (a) Convergence: feed silence (the controls glide independent of the
  // signal), then read every smoother. 3600 samples = 75 ms = 15 tau of the
  // 5 ms lerp. With kAwEpsilonSnap = 1e-3 the residual crosses the snap
  // threshold and SNAPS to the target EXACTLY: the worst jump here (Q 6.0 ->
  // 12, gap 6.0) reaches |T-S| < 1e-3 after ln(6000)/rate ~ 1850 samples <
  // 3600, so every control lands bit-exact and the gates below are EXPECT_EQ
  // (the settled-bit-identical law, pinned). Without the snap the lerp stalls
  // at the float floor ULP/(2*rate) ~ 1.1e-4 and exact equality could never
  // hold -- the snap is what makes the law true.
  for (int i = 0; i < 3600; ++i) {
    buf.setSample(0, 0, 0.0f);
    buf.setSample(1, 0, 0.0f);
    c.process(buf);
  }
  EXPECT_EQ(AutoWahControlProbe::smoothSens(c),
            AutoWahControlProbe::sensT(c));
  EXPECT_EQ(AutoWahControlProbe::smoothAtkC(c),
            AutoWahControlProbe::atkCT(c));
  EXPECT_EQ(AutoWahControlProbe::smoothRelC(c),
            AutoWahControlProbe::relCT(c));
  EXPECT_EQ(AutoWahControlProbe::smoothLogMin(c),
            AutoWahControlProbe::logMinT(c));
  EXPECT_EQ(AutoWahControlProbe::smoothLogMax(c),
            AutoWahControlProbe::logMaxT(c));
  EXPECT_EQ(AutoWahControlProbe::smoothQ(c), AutoWahControlProbe::qT(c));
  EXPECT_EQ(AutoWahControlProbe::smoothDirMix(c),
            AutoWahControlProbe::dirMixT(c));
  EXPECT_EQ(AutoWahControlProbe::smoothBpMix(c),
            AutoWahControlProbe::bpMixT(c));
  EXPECT_EQ(AutoWahControlProbe::smoothLpMix(c),
            AutoWahControlProbe::lpMixT(c));
  EXPECT_EQ(AutoWahControlProbe::smoothMakeup(c),
            AutoWahControlProbe::makeupT(c));

  // (b) ENVELOPE-DRIVEN CUTOFF MOTION, worst per-sample |d log2 fc|. The
  // stimulus: SILENT warmup (the control lerps are signal-independent and
  // kAwEpsilonSnap lands them bit-exact on target: 4800 samples = 100 ms =
  // 16 tau of the 6 ms engage ramp, the slowest control -- the control side
  // contributes ZERO slew), then a plucked-burst stimulus (240-sample 0.9-amp
  // cos bursts, tau-60 decay, every 960 samples) driving the envelope through
  // its full dynamic range at the fastest designed attack (1 ms). The FIRST
  // burst onset from env=0 IS the derived worst case:
  //   dEnv    <= atkC*(0.9-0) = 0.0206188*0.9        = 0.018557 / sample
  //   dPos     = gain*drive*sens*dEnv/(1+x) <= 0.40*52*1*0.018557
  //            = 0.386001  (the LOG drive law's small-signal slope; the old
  //            linear law read 3*1*0.018557 = 0.055670 -- the law change is
  //            why this pin moved 6.9x, see kAwSensDrive)
  //   |dPosEff| <= |dPos|        (|1-2*dirMix| <= 1 for dirMix in [0,1])
  //   dLog2Fc <= 0.386001*log2(5000/120) = 0.386001*5.3808 = 2.0770
  // Pin 2.4 = the bound + 15% margin (measured worst 1.433137 -- the x>0
  // slope rolloff keeps the real trace under the small-signal bound). NEGATIVE CONTROL: the same
  // measurement path with sensitivity=0 (the envelope drive disconnected)
  // must read ~zero -- proving the motion is envelope-driven, not an
  // always-on leak. A dead/frozen envelope reads ~0 and fails the positive
  // gate (a criterion that passes on a dead engine is not a gate).
  const auto burst = [](size_t i) -> float {
    const size_t phase = i % 960;
    if (phase >= 240) return 0.0f;  // the gap
    return 0.9f * std::exp(-static_cast<float>(phase) / 60.0f) *
           std::cos(2.0f * 3.14159265358979f * 440.0f *
                    static_cast<float>(i) / static_cast<float>(kFs));
  };
  struct GlideStat {
    float worstStep = 0.0f;
    float atkC = 0.0f;
  };
  const auto worstGlideStep = [&](float sens) {
    AutoWah w;
    w.prepare(kFs);
    AutoWah::Params fast;
    fast.sensitivity = sens;
    fast.attack = 0.0;   // 1 ms
    fast.release = 0.0;  // 20 ms
    fast.minFreq = 0.0;  // 120 Hz
    fast.maxFreq = 1.0;  // 5000 Hz
    fast.resonance = 0.5;
    w.setParams(fast);
    juce::AudioBuffer<float> wb(2, 1);
    for (size_t i = 0; i < 4800; ++i) {  // silent warmup: controls snap exact
      wb.setSample(0, 0, 0.0f);
      wb.setSample(1, 0, 0.0f);
      w.process(wb);
    }
    GlideStat st;
    float prev = awLog2Fc(w);
    for (size_t i = 4800; i < 4800 + 24000; ++i) {
      const float s = burst(i);
      wb.setSample(0, 0, s);
      wb.setSample(1, 0, s);
      w.process(wb);
      const float l2 = awLog2Fc(w);
      st.worstStep = std::max(st.worstStep, std::fabs(l2 - prev));
      prev = l2;
    }
    st.atkC = AutoWahControlProbe::atkCT(w);
    return st;
  };
  const auto live = worstGlideStep(1.0f);
  std::printf("  [autowah-glide] worst per-sample |d log2 fc| = %.6f "
              "(envelope-driven, sens 1) | atkC(target)=%.6f\n",
              live.worstStep, live.atkC);
  // POSITIVE: the envelope IS moving the cutoff (a stuck/frozen envelope --
  // the dead-engine case -- reads ~0 and fails here).
  EXPECT_GT(live.worstStep, 0.05f)
      << "the cutoff did not glide under a plucked-burst stimulus (the "
         "envelope drive is dead or the metric is not measuring it)";
  // BOUND: the envelope law rate-limits the coefficient modulation.
  EXPECT_LT(live.worstStep, 2.4f)
      << "per-sample cutoff motion exceeds the derived envelope-law bound "
         "(2.0770 + 15% margin; the LOG drive law's small-signal slope)";
  const auto dead = worstGlideStep(0.0f);
  std::printf("  [autowah-glide] negative control (sens 0): worst step = "
              "%.8f\n",
              dead.worstStep);
  EXPECT_LT(dead.worstStep, 1e-3f)
      << "the glide metric reads motion with the envelope drive "
         "disconnected (an always-on leak, not envelope-driven motion)";
  EXPECT_LT(live.atkC, 0.021f)
      << "the 1 ms attack coefficient exceeds the design law";
}

// ===========================================================================
// (7) Perceptual guards -- MEASURED FIRST, pinned with margin, each with a
// NEGATIVE CONTROL (the reference must fail the criterion through the SAME
// measurement path, so the guard is not vacuous).
// ===========================================================================
TEST(AutoWahGuardTest, VowelFormantBody) {
  // The Vowel BP with the Q floor active must show a FORMANT BODY against the
  // bypass (dry) reference: the spectrum concentrates around the (static,
  // sens-0) cutoff instead of staying flat like the dry input. NEGATIVE
  // CONTROL: the dry passthrough reads ratio ~1 through the SAME metric and
  // FAILS the gate -- proving the gate measures a real resonant body, not
  // "any loud signal".
  const auto in = awNoise(9600, 0xBEEDu, 0.5f);  // 200 ms
  const auto mut = [](AutoWah::Params& p) {
    p.sensitivity = 0.0;  // static cutoff from sample 1
    p.minFreq = 0.5;      // fc ~ 120*10^0.5 ~ 379 Hz
    p.resonance = 0.0;    // user Q 0.7 -> the Vowel floor lifts it to 2
  };
  const auto wet = awRenderL(0, in, mut);
  const double fcHz = 120.0 * std::pow(10.0, 0.5);  // ~379 Hz
  const double pFc = goertzelPower(wet, fcHz);
  const double pHi = goertzelPower(wet, 2500.0);
  const double ratio = pFc / std::max(pHi, 1e-30);
  const double pFcDry = goertzelPower(in, fcHz);
  const double pHiDry = goertzelPower(in, 2500.0);
  const double ratioDry = pFcDry / std::max(pHiDry, 1e-30);
  std::printf("  [autowah-guard] vowel body: wet P(fc)/P(2.5k)=%.2f | dry "
              "ratio=%.2f (negative control must FAIL the gate)\n",
              ratio, ratioDry);
  EXPECT_GT(ratio, 4.0)
      << "the Vowel BP shows no formant body at the static cutoff";
  EXPECT_LT(ratioDry, 4.0)
      << "negative control broken: a dry passthrough would pass the body gate";
}

TEST(AutoWahGuardTest, ThroatDarkerThanVowel) {
  // Same static-cutoff setup, same measurement path: the Throat LP centroid
  // must sit BELOW the Vowel BP centroid (LP passes below fc; BP centres ON
  // fc), and both must sit below the dry-noise centroid. NEGATIVE CONTROL:
  // the reversed expectation (Vowel below Throat) fails by construction --
  // asserted as the ordering margin both ways.
  const auto in = awNoise(9600, 0xC0DEC0Du, 0.5f);
  const auto mut = [](AutoWah::Params& p) {
    p.sensitivity = 0.0;  // static cutoff
    p.minFreq = 0.5;      // fc ~ 379 Hz
    p.maxFreq = 0.8;
    p.resonance = 0.5;    // Q ~ 2.9 (Vowel keeps it; Throat caps at 6)
  };
  const auto vowel = awRenderL(0, in, mut);
  const auto throat = awRenderL(1, in, mut);
  const double cDry = awCentroid(in, 100.0, 8000.0);
  const double cV = awCentroid(vowel, 100.0, 8000.0);
  const double cT = awCentroid(throat, 100.0, 8000.0);
  std::printf("  [autowah-guard] centroid: dry=%.1f Hz vowel=%.1f Hz "
              "throat=%.1f Hz\n",
              cDry, cV, cT);
  EXPECT_LT(cT, cV)
      << "the Throat LP was not darker than the Vowel BP (same fc)";
  EXPECT_LT(cV, cDry)
      << "the Vowel BP was not darker than the dry noise (the filter did "
         "nothing)";
  EXPECT_GT(cT, 60.0)
      << "the Throat render is silent/degenerate (the centroid is vacuous)";
}

TEST(AutoWahGuardTest, QuackStaticBodyBurstGuard) {
  // The Quack resting-cutoff floor (max(userMin, 400 Hz)) must be MEASURABLE
  // FROM SAMPLE 1: with sens 0 (static) and the user min at its floor (120
  // Hz), the Quack body sits at the 400 Hz floor -- the first-block spectrum
  // must be concentrated NEAR/ABOVE 400 Hz, not down at the user min.
  // NEGATIVE CONTROL: the Vowel mode at the SAME dials (no min floor -> fc =
  // 120 Hz) must show the OPPOSITE ratio through the same metric -- the
  // discriminator is the floor, not "some body".
  const auto in = awNoise(4800, 0xDA9Du, 0.5f);  // 100 ms
  const auto mut = [](AutoWah::Params& p) {
    p.sensitivity = 0.0;  // static from sample 1
    p.minFreq = 0.0;      // user min = 120 Hz (the floor lifts Quack to 400)
    p.resonance = 0.5;
  };
  const auto quack = awRender(2, in, mut);
  const auto vowel = awRender(0, in, mut);
  const double firstRms =
      awRmsOf(std::vector<float>(quack.L.begin(), quack.L.begin() + 512));
  const double ratioQ =
      goertzelPower(quack.L, 400.0) / std::max(goertzelPower(quack.L, 150.0), 1e-30);
  const double ratioV =
      goertzelPower(vowel.L, 400.0) / std::max(goertzelPower(vowel.L, 150.0), 1e-30);
  std::printf("  [autowah-guard] quack static body: first-block rms=%.5f | "
              "P(400)/P(150): quack=%.2f vowel=%.2f (control must be < 1)\n",
              firstRms, ratioQ, ratioV);
  EXPECT_GT(firstRms, 0.01)
      << "the Quack wet was silent at the burst start (no static body)";
  EXPECT_GT(ratioQ, 1.0)
      << "the Quack body is not at the 400 Hz resting floor -- the floor is "
         "not active from sample 1";
  EXPECT_LT(ratioV, 1.0)
      << "negative control broken: the Vowel (fc=120, no floor) shows the "
         "same 400 Hz concentration -- the metric does not discriminate the "
         "floor";
}

TEST(AutoWahGuardTest, SwellSlowBloom) {
  // The Swell release floor (max(userRelease, 400 ms)) is BURST-DOMAIN: on a
  // burst train the slow release holds the cutoff open BETWEEN bursts (the
  // auto-bloom), so the LP stays brighter across the train than the same
  // dials in Throat (release 20 ms, no floor -- the ONLY difference is the
  // floor: same LP tap, same Q at this dial). Metric: the spectral centroid
  // of the whole train. NEGATIVE CONTROL: the reversed ordering (Throat
  // brighter) fails; both centroids are printed with the margin.
  // Stimulus RE-CUT with the LOG drive law (amp 0.5 -> 0.15): at amp 0.5 the
  // bursts PIN both modes' cutoffs (pos ~0.97) and the Q~2.9 ring dies in
  // ~1 ms -- the gap output became the SAME ring in both modes (measured:
  // gap rms 0.00295 equal, whole-train ratio 0.999, gap ratio 1.000). At
  // amp 0.15 the bursts sweep without pinning, so the 400 ms floor's hold-
  // open vs the 20 ms release's collapse is visible in the gap domain.
  const auto in = awBurstTrain(8, 4800, 9600, 0.15f, 0xF00DBAu);
  const auto mut = [](AutoWah::Params& p) {
    p.sensitivity = 0.8;
    p.attack = 0.5;    // 10 ms
    p.release = 0.0;   // user 20 ms -> Swell floors it to 400 ms
    p.minFreq = 0.3;
    p.maxFreq = 0.8;
    p.resonance = 0.5;  // Q ~ 2.9 in BOTH modes (Throat cap 6 not active)
  };
  const auto swell = awRenderL(3, in, mut);
  const auto throat = awRenderL(1, in, mut);
  // THE BLOOM LIVES IN THE GAPS: the whole-train centroid saturated under the
  // LOG drive law (measured ratio 0.999 -- burst amp 0.5 pins BOTH modes open
  // during the bursts, and the train centroid is dominated by burst frames).
  // The 400 ms release floor's job is to hold the cutoff open BETWEEN bursts,
  // so the metric is the centroid of the GAP windows only (the auto-bloom
  // domain); the whole-train numbers stay printed for the record.
  const auto gapWindows = [](const std::vector<float>& v) {
    std::vector<float> g;
    for (int k = 0; k < 8; ++k) {
      const size_t start = static_cast<size_t>(k) * 14400u + 4800u;
      g.insert(g.end(), v.begin() + static_cast<long>(start),
               v.begin() + static_cast<long>(start + 9600));
    }
    return g;
  };
  const std::vector<float> sg = gapWindows(swell), tg = gapWindows(throat);
  const double cS = awCentroid(sg, 200.0, 6000.0);
  const double cT = awCentroid(tg, 200.0, 6000.0);
  const double cSAll = awCentroid(swell, 200.0, 6000.0);
  const double cTAll = awCentroid(throat, 200.0, 6000.0);
  std::printf("  [autowah-guard] swell bloom: GAP centroid swell=%.1f Hz "
              "throat=%.1f Hz (ratio %.3f) | whole-train %.1f/%.1f\n",
              cS, cT, cS / std::max(cT, 1e-9), cSAll, cTAll);
  // Measured margin at the re-cut amp: GAP ratio 2.343 (swell 1907.4 Hz vs
  // throat 814.1 Hz) -- the floor's hold-open is unmistakable in the bloom
  // domain; the whole-train pair (1332.8/1018.1) is printed for the record.
  EXPECT_GT(cS, cT)
      << "the Swell (400 ms release floor) was not brighter across the burst "
         "train than the Throat (20 ms release) -- the bloom is not active";
  EXPECT_GT(awRmsOf(swell), 1e-3) << "the Swell render is silent (vacuous)";
}

TEST(AutoWahGuardTest, DirectionLiveness) {
  // Louder windows must shift the cutoff FURTHER in the SELECTED direction:
  // Up (louder = brighter) -> the loud-window centroid exceeds the quiet
  // window's; Down (louder = darker) -> the reversed ordering. Same stimulus,
  // same metric, both engines. NEGATIVE CONTROL: a polarity-blind engine
  // (direction stuck at Up) fails the Down ordering -- asserted by requiring
  // BOTH orderings with margin; one gate alone would pass a dead axis.
  // Stimulus RE-CUT with the LOG drive law (0.6/0.06 -> 0.45/0.04): the old
  // quiet window (0.06) now sweeps too much for the loud/quiet contrast to
  // keep the 1.1x reversal margin (measured Down 354.9 vs 371.8/1.1 = 338.0 --
  // FAILED); the quieter quiet-window drops its drive and restores the
  // reversal margin at BOTH orderings without pinning the loud window.
  const auto in = awAmNoise(10, 9600, 0.45f, 0.04f, 0x2C1D5A7Bu);
  const auto mut = [](AutoWah::Params& p) {
    p.sensitivity = 0.9;
    p.attack = 0.3;
    p.release = 0.4;
    p.minFreq = 0.2;
    p.maxFreq = 0.8;
    p.resonance = 0.6;
  };
  const auto up = awRenderL(0, in, mut);
  const auto down = awRenderL(0, in, [&](AutoWah::Params& p) {
    mut(p);
    p.direction = AutoWah::kDirectionDown;
  });
  auto windowCentroids = [&](const std::vector<float>& v) {
    double loud = 0.0, quiet = 0.0;
    int nLoud = 0, nQuiet = 0;
    for (int w = 0; w < 10; ++w) {
      const size_t s = static_cast<size_t>(w) * 9600;
      const std::vector<float> win(v.begin() + s, v.begin() + s + 9600);
      const double c = awCentroid(win, 200.0, 6000.0, 60);
      if (w % 2 == 0) { loud += c; ++nLoud; } else { quiet += c; ++nQuiet; }
    }
    return std::pair<double, double>{loud / nLoud, quiet / nQuiet};
  };
  const auto [upLoud, upQuiet] = windowCentroids(up);
  const auto [downLoud, downQuiet] = windowCentroids(down);
  std::printf("  [autowah-guard] direction: Up loud=%.1f quiet=%.1f | "
              "Down loud=%.1f quiet=%.1f Hz\n",
              upLoud, upQuiet, downLoud, downQuiet);
  EXPECT_GT(upLoud, 1.1 * upQuiet)
      << "Up: the loud windows did not open the filter (brighter) -- the "
         "envelope->cutoff coupling is dead or polarity-blind";
  EXPECT_LT(downLoud, downQuiet / 1.1)
      << "Down: the loud windows did not CLOSE the filter (darker) -- the "
         "direction axis is dead (a stuck-Up engine fails HERE)";
}

// The quiet-audibility gate (QuietLevelAudibility): the per-frame fc span in
// octaves a mode MUST show at amp 0.1 (-20 dBFS) factory dials under the log
// drive law. MEASURED per mode at the house 512-sample block granularity:
// Vowel 0.48, Throat 0.48, Quack 0.43, Swell 0.62 oct -- pinned 21% under
// the quietest (Quack 0.43). The fcMin leg is sampling-phase sensitive (the
// block grid lands at different points of the between-pluck release decay;
// the /tmp/awdiag harness at 128-granularity reads 0.83 for Vowel amp 0.1 --
// same stimulus, same engine, finer trace), so the gate pins the IN-TEST
// number, not the harness ladder.
constexpr double kQuietGateOct = 0.34;

TEST(AutoWahGuardTest, QuietLevelAudibility) {
  // (kQuietGateOct is the file-scope pin above the test.)
  // THE DEAD-ZONE GUARD (the 2026-12-15 "just make it work" fix): the old
  // linear drive 3.0 law measured 0.10-0.39 octaves of sweep at real guitar
  // levels (amp 0.05-0.2, -26..-14 dBFS peaks) -- a fixed ~330-370 Hz
  // bandpass, the user's "sounds like a fixed filter, Sens does nothing".
  // Every pre-fix gate stimuli were HOT (amp 0.5 burst trains, gate
  // disabled), so the battery proved liveness, not audibility, at playing
  // level. This gate closes that regime gap: a QUIET pluck train (amp 0.1 =
  // -20 dBFS peaks; the house -80 dB input gate is open there, so NO gate
  // bypass is used or needed) at FACTORY dials must produce a real spectral
  // sweep in every mode, and the Sens knob must scale it (sens 1.0 > sens
  // 0.2 span). NEGATIVE CONTROL: sens 0 must read ~static (span under half
  // the gate) -- proving the metric measures sensitivity-driven motion, not
  // a constant. Thresholds are the measured margins of the log drive law
  // (kAwSensDrive 52 / kAwSensLogGain 0.40): the harness fc-span ladder was
  // 0.83/1.20/1.74 oct at amp 0.1/0.2/0.5 sens 0.6; the centroid metric
  // in-test fc trace (awFcSpanOct) reproduces it per mode -- pinned with
  // >= 20% margin under the quietest mode. An OUTPUT-domain metric was tried
  // first and rejected: the per-frame centroid carries a 0.25-octave floor at
  // sens 0 (the pluck's own spectral evolution), which cannot pass the
  // static-at-minFreq control (measured 0.25 oct -- cited in awFcSpanOct).
  const auto in = awQuietPluck(4 * 48000, 0.1, 0x2C1D5A7Bu);
  double spans[AutoWah::kNumModes];
  for (int m = 0; m < AutoWah::kNumModes; ++m) {
    spans[m] = awFcSpanOct(m, in, 0.6f);
    std::printf("  [autowah-quiet] mode %-8s amp0.1 sens0.6 span=%.2f oct\n",
                AutoWah::modeName(m), spans[m]);
  }
  // The gate: every mode sweeps at least kQuietGateOct at playing level.
  for (int m = 0; m < AutoWah::kNumModes; ++m)
    EXPECT_GE(spans[m], kQuietGateOct)
        << "mode " << AutoWah::modeName(m)
        << " is a fixed filter at -20 dBFS playing level -- the dead zone "
           "is back";
  // NEGATIVE CONTROL: sens 0 = fully static (the drive law's zero).
  for (int m = 0; m < AutoWah::kNumModes; ++m) {
    const double s = awFcSpanOct(m, in, 0.0f);
    std::printf("  [autowah-quiet] mode %-8s sens0.0 span=%.3f oct (control)\n",
                AutoWah::modeName(m), s);
    EXPECT_LT(s, 0.05)
        << "mode " << AutoWah::modeName(m)
        << " moved the cutoff at sens 0 -- not static at minFreq, so the "
           "metric is not measuring sensitivity-driven motion";
  }
  // The Sens knob scales the sweep at quiet level (Vowel + Quack: the two
  // bandpass-dominant modes where the knob IS the character).
  for (int m : {0, 2}) {
    const double sLo = awFcSpanOct(m, in, 0.2f);
    const double sHi = awFcSpanOct(m, in, 1.0f);
    std::printf("  [autowah-quiet] mode %-8s sens ladder 0.2->%.2f 1.0->%.2f oct\n",
                AutoWah::modeName(m), sLo, sHi);
    EXPECT_GT(sHi, sLo)
        << "mode " << AutoWah::modeName(m)
        << ": Sens 1.0 did not sweep wider than Sens 0.2 at quiet level -- "
           "the knob is dead where it matters";
  }
}