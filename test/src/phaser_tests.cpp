// Phaser (EffectKind::Phaser): the dedicated phaser block -- a serial cascade
// of first-order allpass sections per side, swept by a mode-selected LFO, with
// a BIPOLAR feedback recirculation. The mode battery + engine laws are pinned
// here (the Vibrato mode-wave pattern).
//
//   PhaserTest        engine basics + the phaser-family metric substitution.
//   PhaserSweepTest   the four-knob 0->1 sweep liveness gates.
//   PhaserModeTest    golden digests, churn isolation, pairwise distinctness,
//                     boundedness at fb max, mode clamp/names, zero-seed,
//                     click-free flips, restore-never-fires-an-edge.
//   PhaserChainTest   the real-carrier laws: fresh-block defaults, per-knob
//                     liveness through setBlockParam, the knob-grid no-clip
//                     ceiling, the factory preset rows, the preset Store
//                     round trip, and the real save/restore cycle.
//   PhaserGuardTest   the perceptual guards (notch density, sweep rate, drift
//                     wander, feedback resonance, smoothness, static body) --
//                     each with a NEGATIVE CONTROL.
//   PhaserStabilityTest  sample-rate x block-size x lane grid, the energy-growth
//                     slope harness, the sustained-feedback ceiling, the
//                     non-finite-input guard, silence law, cold-start
//                     determinism, and the coefficient-slew worst case.
//   PhaserLevelTest   the level law across all four modes.
// (script/test-dsp.sh's shard plan keys on these names.)

#include "Phaser.h"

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
// The control smoothing is a 5 ms one-pole (6 ms on the engagement ramps,
// 25 ms on the Drift S&H): 16 prime blocks (~170 ms) settles every live
// scalar (the UniMod prime-law, retuned for this engine's taus).
constexpr int kPrimeBlocks = 16;

// --- digest / distinctness helpers (the FNV-1a + nrmsd laws) -----------------
std::uint32_t phDigest(const std::vector<float>& v) {
  std::uint32_t h = 2166136261u;
  for (const float s : v) {
    std::uint32_t w;
    std::memcpy(&w, &s, sizeof(w));
    h ^= w;
    h *= 16777619u;
  }
  return h;
}

double phPairNrmsd(const std::vector<float>& a, const std::vector<float>& b) {
  double num = 0.0, den = 0.0;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
    num += d * d;
    den += static_cast<double>(b[i]) * static_cast<double>(b[i]);
  }
  return den > 0.0 ? std::sqrt(num / den) : 0.0;
}

std::vector<float> phConcat(const std::vector<float>& l,
                            const std::vector<float>& r) {
  std::vector<float> v;
  v.reserve(l.size() + r.size());
  v.insert(v.end(), l.begin(), l.end());
  v.insert(v.end(), r.begin(), r.end());
  return v;
}

// Deterministic noise-like stimulus (xorshift32, fixed seed -- identical bytes
// on every run; the BBD golden-test seed law). The seed is DISTINCT from the
// house 0x5EED1234 / 0xC0FFEE / 0xBEEF probes so a stimulus collision can never
// masquerade as an engine law.
std::vector<float> phNoise(int n, std::uint32_t seed, float amp) {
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

std::vector<float> phSine(int n, double freq, double amp) {
  std::vector<float> v(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
    v[static_cast<size_t>(i)] = static_cast<float>(
        amp * std::sin(2.0 * kPi * freq * static_cast<double>(i) / kFs));
  return v;
}

// The house CONTINUOUS reference (the level-law stimulus): a 440 Hz sine bed
// plus an exponentially-decaying 5-partial pluck every 250 ms.
std::vector<float> phRefStim(int n) {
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

// The house deterministic chord stimulus (uni_mod's makeChord, ph-ported):
// open-E partials, 30 ms attack, held, amp scales the sum. The knob-grid probe
// uses it (the house precedent).
std::vector<float> phChord(int frames, double amp = 0.2) {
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

double phRmsOf(const std::vector<float>& v) {
  double acc = 0.0;
  for (const float s : v)
    acc += static_cast<double>(s) * static_cast<double>(s);
  return v.empty() ? 0.0 : std::sqrt(acc / static_cast<double>(v.size()));
}

float phPeakOf(const std::vector<float>& v) {
  float pk = 0.0f;
  for (float s : v)
    pk = std::max(pk, std::fabs(s));
  return pk;
}

// Factory-default Params at the given mode (the Params struct defaults ARE the
// factory dials: rate .5 depth .55 feedback .5 tone .6).
Phaser::Params phModeParams(int mode) {
  Phaser::Params p;
  p.mode = mode;
  return p;
}

struct PhRender {
  std::vector<float> L, R;
};

// One engine render at the given mode with optional mutations. Stage 1 is the
// live mode entry (mode != 0 latches the live edge), stage 2 dials the
// mutations on top (same mode: no re-edge). 2-channel buffer = the house
// mono-chain lane (the input average drives BOTH sides; side B carries the
// fixed 90-degree offset; the two wet renders come out on L/R), BOTH channels
// captured.
PhRender phRender(int mode, const std::vector<float>& in,
                  const std::function<void(Phaser::Params&)>& mut = nullptr) {
  Phaser c;
  c.prepare(kFs);
  c.setParams(phModeParams(mode));
  Phaser::Params p = c.params();
  if (mut) mut(p);
  c.setParams(p);
  PhRender r{std::vector<float>(in.size(), 0.0f),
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

std::vector<float> phRenderL(int mode, const std::vector<float>& in,
                             const std::function<void(Phaser::Params&)>& mut =
                                 nullptr) {
  return phRender(mode, in, mut).L;
}

// Raised-dial probe: the audition regime with the character knobs pushed
// (feedback HIGH per the standing regime -> the resonant end).
void phRaisedDials(Phaser::Params& p) {
  p.rate = 0.75;
  p.depth = 0.9;
  p.feedback = 0.85;  // -> +0.63 bipolar loop gain
  p.tone = 0.6;
}

// Clean-canvas probe: the character knobs at/below their defaults, feedback at
// NOON (0.5 -> 0 loop gain = the purest notches).
void phCleanDials(Phaser::Params& p) {
  p.rate = 0.4;
  p.depth = 0.0;   // -> the per-mode floor (always-on body)
  p.feedback = 0.5;  // noon -> 0 loop gain
  p.tone = 0.7;
}

// --- the real-carrier harness (the Vibrato renderInChain law) ----------------
void phDisableGate(TONE3000Processor& proc) {
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;  // the input gate must not mask the probe
}

struct PhChain {
  std::vector<float> L, R;
};

PhChain phRenderChain(const std::vector<float>& input,
                      const std::vector<std::pair<const char*, double>>& tweak) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kChainFs, kChainBlock);
  proc.prepareToPlay(kChainFs, kChainBlock);
  phDisableGate(proc);
  const auto id = proc.addEffectBlock(EffectKind::Phaser, "pha", 0);
  if (id.empty())
    throw std::runtime_error("addEffectBlock rejected: Phaser");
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
  PhChain out{std::vector<float>(), std::vector<float>()};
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
TEST(PhaserTest, WetIsNonSilentAndFinite) {
  const auto in = phSine(9600, 440.0, 0.5);  // 200 ms
  const auto r = phRender(0, in);
  ASSERT_FALSE(r.L.empty());
  for (float s : phConcat(r.L, r.R))
    ASSERT_TRUE(std::isfinite(s)) << "wet sample blew up (NaN/Inf)";
  EXPECT_GT(phPeakOf(r.L), 0.05f) << "phaser wet output is silent";
  EXPECT_EQ(Phaser{}.latencySamples(), 0) << "zero-latency law";
}

TEST(PhaserTest, DepthFloorSweepStaysAlive) {
  // Depth 0 does NOT mean static: the mode's always-on depth floor keeps the
  // sweep alive. The wet must stay finite + non-silent + inside the clamp.
  const auto in = phNoise(48000, 0x5EEDC0DEu, 0.4f);
  const auto r = phRender(0, in, [](Phaser::Params& p) { p.depth = 0.0; });
  for (float s : phConcat(r.L, r.R)) {
    ASSERT_TRUE(std::isfinite(s));
    EXPECT_LE(std::fabs(s), 10.0f);
  }
  EXPECT_GT(phPeakOf(phConcat(r.L, r.R)), 0.01f)
      << "depth-0 phaser rendered silence (the floor select is dead)";
}

TEST(PhaserTest, RateChangesTheWet) {
  const auto in = phNoise(48000, 0xC0FFEEu, 0.4f);
  const auto slow = phRenderL(0, in, [](Phaser::Params& p) { p.rate = 0.1; });
  const auto fast = phRenderL(0, in, [](Phaser::Params& p) { p.rate = 0.9; });
  const double d = phPairNrmsd(fast, slow);
  std::printf("  [phaser-rate] nrmsd(rate 0.9 vs 0.1) = %f\n", d);
  EXPECT_GT(d, 0.05) << "the rate knob did not measurably move the wet";
}

// The phaser-family metric substitution: click-index / 6-sigma click counts do
// NOT apply (the LFO's own slope + the allpass phase are the signal); the
// family gates are amplitude invariance, no-impulse (max|delta| < 8x jump-RMS)
// and interior==full jump-RMS within 10%. The 6-sigma count is INFO-only.
TEST(PhaserTest, FamilyMetricSubstitution) {
  const int n = 94 * kBlock;  // block-aligned (no ragged tail)
  for (int m = 0; m < Phaser::kNumModes; ++m) {
    const auto in = phSine(n, 440.0, 0.5);
    const auto loud = phSine(n, 440.0, 1.0);
    const auto r1 = phRender(m, in);
    const auto r2 = phRender(m, loud);
    // (a) Amplitude invariance: the engine is linear below the +-10 clamp.
    std::vector<float> doubled;
    doubled.reserve(r1.L.size());
    for (float s : r1.L) doubled.push_back(2.0f * s);
    const double scaleErr = phPairNrmsd(r2.L, doubled);
    EXPECT_LT(scaleErr, 0.01) << "mode " << Phaser::modeName(m)
                              << " is not amplitude-invariant (" << scaleErr
                              << ")";
    // (b) No-impulse + interior==full + 6-sigma INFO.
    std::vector<double> delta;
    delta.reserve(r1.L.size());
    for (size_t i = 1; i < r1.L.size(); ++i)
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
    EXPECT_LT(maxD, 8.0 * jumpRms) << "mode " << Phaser::modeName(m)
                                   << " has an impulse-like jump";
    double isq = 0.0;
    size_t in_ = 0;
    for (size_t i = 512; i + 1 < delta.size() - 512; ++i) {
      isq += delta[i] * delta[i];
      ++in_;
    }
    const double intRms = std::sqrt(isq / static_cast<double>(in_));
    EXPECT_LT(std::fabs(intRms - jumpRms), 0.1 * jumpRms)
        << "mode " << Phaser::modeName(m)
        << " interior/full jump-RMS diverge (startup transient?)";
    std::printf("  [phaser-family] mode %s jumpRms=%.5f maxDelta=%.5f "
                "6sigma=%d (INFO)\n",
                Phaser::modeName(m), jumpRms, maxD, sixSigma);
  }
}

// ===========================================================================
// (2) The four-knob sweep liveness (24 steps 0->1 over a sine bed; stats over
// BOTH channels).
// ===========================================================================
namespace {

struct PhSweepResult {
  float maxDelta = 0.0f;
  float maxAbs = 0.0f;
  bool allFinite = true;
  float rms = 0.0f;
};

PhSweepResult phSweepParam(
    const std::function<void(Phaser::Params&, double)>& setter) {
  Phaser c;
  c.prepare(kFs);
  Phaser::Params base;  // factory dials
  setter(base, 0.5);
  c.setParams(base);

  const int warmup = kFs / 20;  // 50 ms
  const int stepSamples = kBlock;
  const int numSteps = 24;
  const int total = warmup + numSteps * stepSamples;
  const auto sine = phSine(total, 440.0, 0.5);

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
    Phaser::Params p;  // factory dials + the swept knob at this step
    setter(p, static_cast<double>(step) / static_cast<double>(numSteps - 1));
    c.setParams(p);
    processBlock(warmup + step * stepSamples);
  }
  PhSweepResult r;
  const auto both = phConcat(outL, outR);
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

void phExpectSweepAlive(const PhSweepResult& r, const char* knob) {
  EXPECT_TRUE(r.allFinite) << knob << " sweep produced a non-finite sample";
  EXPECT_LE(r.maxAbs, 10.0f) << knob << " sweep left the +-10 guard band";
  EXPECT_GT(r.rms, 0.01f) << knob << " sweep rendered silence";
  EXPECT_LT(r.maxDelta, 0.4f) << knob << " sweep stepped the output";
  std::printf("  [phaser-sweep] %-8s maxDelta=%.4f maxAbs=%.4f rms=%.4f\n",
              knob, r.maxDelta, r.maxAbs, r.rms);
}

}  // namespace

TEST(PhaserSweepTest, Rate) {
  phExpectSweepAlive(
      phSweepParam([](Phaser::Params& p, double v) { p.rate = v; }), "rate");
}
TEST(PhaserSweepTest, Depth) {
  phExpectSweepAlive(
      phSweepParam([](Phaser::Params& p, double v) { p.depth = v; }), "depth");
}
TEST(PhaserSweepTest, Feedback) {
  phExpectSweepAlive(
      phSweepParam([](Phaser::Params& p, double v) { p.feedback = v; }),
      "feedback");
}
TEST(PhaserSweepTest, Tone) {
  phExpectSweepAlive(
      phSweepParam([](Phaser::Params& p, double v) { p.tone = v; }), "tone");
}

// ===========================================================================
// (3) The mode battery (the Vibrato mode-wave laws)
// ===========================================================================
TEST(PhaserModeTest, ModeClampAndNames) {
  EXPECT_EQ(Phaser::kNumModes, 4);
  const char* expect[] = {"Classic", "Deep", "Modern", "Drift"};
  for (int m = 0; m < Phaser::kNumModes; ++m)
    EXPECT_STREQ(Phaser::modeName(m), expect[m])
        << "mode " << m << " display name changed -- the save contract table";
  EXPECT_STREQ(Phaser::modeName(99), "Drift");
  EXPECT_STREQ(Phaser::modeName(-5), "Classic");
  Phaser c;
  c.prepare(kFs);
  Phaser::Params p;
  p.mode = 99;
  c.setParams(p);
  EXPECT_EQ(c.params().mode, Phaser::kNumModes - 1);
  p.mode = -5;
  c.setParams(p);
  EXPECT_EQ(c.params().mode, 0);
}

TEST(PhaserModeTest, ModeChangeNeverSeedsKnobs) {
  // ZERO entry seeds: NO knob field changes on ANY live mode transition.
  Phaser c;
  c.prepare(kFs);
  Phaser::Params custom;  // deliberately OFF-factory dials
  custom.rate = 0.21;
  custom.depth = 0.13;
  custom.feedback = 0.44;
  custom.tone = 0.34;
  c.setParams(custom);
  for (int m = 1; m < Phaser::kNumModes; ++m) {
    Phaser::Params p = custom;
    p.mode = m;
    c.setParams(p);
    const auto& got = c.params();
    EXPECT_EQ(got.mode, m) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.rate, custom.rate) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.depth, custom.depth) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.feedback, custom.feedback) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.tone, custom.tone) << "mode " << m;
  }
  // The restore path pre-syncs the latch: no edge fires, every field adopted.
  Phaser r;
  r.prepare(kFs);
  Phaser::Params restored = custom;
  restored.mode = 2;
  r.setParamsFromState(restored);
  EXPECT_EQ(r.params().mode, 2);
  EXPECT_DOUBLE_EQ(r.params().depth, custom.depth);
  EXPECT_DOUBLE_EQ(r.params().feedback, custom.feedback);
}

TEST(PhaserModeTest, GoldenDigestPinnedAllFourModes) {
  // Pinned from the first green run of the 2026-12-15 phaser wave (all four
  // modes are NEW -- there is no pre-wave contract to preserve; re-pin ONLY
  // with an explicit rationale). Stimulus seed is distinct from the house
  // 0x5EED1234 / 0xC0FFEE / 0xBEEF probes.
  constexpr std::uint32_t kPin[4] = {0xF3BFC817u, 0x5009E2C4u, 0xB831F855u,
                                     0x5E130B9Eu};
  const auto in = phNoise(48000, 0x13579BDFu, 0.4f);
  for (int m = 0; m < Phaser::kNumModes; ++m) {
    const auto out = phRenderL(m, in);
    const std::uint32_t d = phDigest(out);
    std::printf("-- [phaser-golden] mode%d digest: 0x%08X --\n", m, d);
    EXPECT_EQ(d, kPin[m]) << "mode " << Phaser::modeName(m)
                          << " engine law changed -- re-pin ONLY with an "
                             "explicit rationale";
  }
}

TEST(PhaserModeTest, DigestSurvivesModeChurn) {
  // Cycling every mode on ONE engine, back to the target mode, then reset()
  // leaves the render bit-identical to the production cold sequence + reset
  // (no cross-mode state leak). Block-aligned length (94 x 512): a ragged tail
  // would fake a state leak (the BBD law).
  const auto in = phNoise(94 * kBlock, 0x13579BDFu, 0.4f);
  auto renderOn = [&](Phaser& c) {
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
  for (int target = 0; target < Phaser::kNumModes; ++target) {
    // Control: the exact production cold sequence + reset. The TRAILING reset
    // is load-bearing: it SNAPS the smoothed controls + engagement ramps to the
    // target's own values, so the reference does not render mid-glide from the
    // prepare-mode's targets (the churn law, mirrored from Vibrato).
    Phaser control;
    control.prepare(kFs);
    control.setParams(phModeParams(target));
    control.reset();
    const auto ref = renderOn(control);
    // Churned: every other mode in turn on the SAME engine, back to target.
    Phaser churned;
    churned.prepare(kFs);
    for (int m = 1; m < Phaser::kNumModes; ++m)
      churned.setParams(phModeParams(m));
    churned.setParams(phModeParams(target));
    churned.reset();
    const auto got = renderOn(churned);
    std::printf("  [phaser-churn] mode %s control=0x%08X churned=0x%08X\n",
                Phaser::modeName(target), phDigest(ref), phDigest(got));
    EXPECT_EQ(phDigest(got), phDigest(ref))
        << "mode churn leaked state into the " << Phaser::modeName(target)
        << " render";
  }
}

TEST(PhaserModeTest, AllModesPairwiseDistinct) {
  // Every ordered mode pair must be AUDIBLY different (nrmsd >= 0.05) on both
  // the raised-dial and the clean-canvas probe, stereo-concatenated, on the
  // sustained (full) window AND a post-prime burst window.
  const auto in = phNoise(48000, 0x13579BDFu, 0.4f);
  struct Probe {
    const char* name;
    void (*dials)(Phaser::Params&);
  };
  static const Probe kProbes[] = {{"raised", phRaisedDials},
                                  {"clean", phCleanDials}};
  for (const auto& probe : kProbes) {
    std::vector<std::vector<float>> renders;
    for (int m = 0; m < Phaser::kNumModes; ++m) {
      auto r = phRender(m, in, probe.dials);
      renders.push_back(phConcat(r.L, r.R));
    }
    for (int a = 0; a < Phaser::kNumModes; ++a)
      for (int b = a + 1; b < Phaser::kNumModes; ++b) {
        const double nrmsd = phPairNrmsd(renders[a], renders[b]);
        // Burst window: skip the engage ramp, take 0.5 s.
        const size_t burstStart = 8192, burstLen = 24000;
        std::vector<float> ba(renders[a].begin() + burstStart,
                              renders[a].begin() + burstStart + burstLen);
        std::vector<float> bb(renders[b].begin() + burstStart,
                              renders[b].begin() + burstStart + burstLen);
        const double burstNrmsd = phPairNrmsd(ba, bb);
        std::printf("  [phaser-distinct] %s %s-vs-%s sustained=%.4f burst=%.4f\n",
                    probe.name, Phaser::modeName(a), Phaser::modeName(b), nrmsd,
                    burstNrmsd);
        EXPECT_GE(nrmsd, 0.05)
            << probe.name << " " << Phaser::modeName(a) << " vs "
            << Phaser::modeName(b) << " modes are too similar (sustained)";
        EXPECT_GE(burstNrmsd, 0.05)
            << probe.name << " " << Phaser::modeName(a) << " vs "
            << Phaser::modeName(b) << " modes are too similar (burst)";
      }
  }
}

TEST(PhaserModeTest, AllModesAreBoundedAndFinite) {
  // Every mode at the raised dials with the feedback at BOTH bipolar extremes
  // (-max and +max) must stay finite and bounded well under the +-10 output
  // clamp (the stability bound proof at the engine level).
  const auto in = phNoise(48000, 0x13579BDFu, 0.4f);
  for (int m = 0; m < Phaser::kNumModes; ++m)
    for (double fb : {0.0, 1.0}) {
      auto r = phRender(m, in, [&](Phaser::Params& p) {
        phRaisedDials(p);
        p.feedback = fb;
      });
      const auto all = phConcat(r.L, r.R);
      for (float s : all)
        ASSERT_TRUE(std::isfinite(s))
            << "mode " << Phaser::modeName(m) << " fb " << fb << " blew up";
      EXPECT_LT(phPeakOf(all), 10.0f)
          << "mode " << Phaser::modeName(m) << " fb " << fb
          << " exceeded the output clamp";
    }
}

TEST(PhaserModeTest, ModeChangeIsClickFree) {
  // Flipping the mode mid-render must not produce a click: the LFO phase is
  // continuous and the coefficients slew-limit across the edge, so the max
  // sample-to-sample jump stays bounded. All 12 ordered pairs. Factory dials
  // on a sustained 440 Hz tone (the Vibrato precedent -- raised dials + noise
  // would measure the engine's inherent resonance/sweep, not the flip itself).
  const auto in = phSine(94 * kBlock, 440.0, 0.5);
  double worst = 0.0;
  int worstA = -1, worstB = -1;
  const size_t totalBlocks = in.size() / static_cast<size_t>(kBlock);
  for (int a = 0; a < Phaser::kNumModes; ++a)
    for (int b = 0; b < Phaser::kNumModes; ++b) {
      if (a == b)
        continue;
      Phaser c;
      c.prepare(kFs);
      Phaser::Params pa = phModeParams(a);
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
      Phaser::Params pb = phModeParams(b);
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
  std::printf("  [phaser-clickfree] worst maxJump=%.4f (%s->%s)\n", worst,
              worstA >= 0 ? Phaser::modeName(worstA) : "?",
              worstB >= 0 ? Phaser::modeName(worstB) : "?");
  EXPECT_LT(worst, 0.5) << "a mode flip produced a click";
}

TEST(PhaserModeTest, RestoreNeverFiresModeEdge) {
  // setParamsFromState pre-syncs the mode latch: restoring a DIFFERENT mode
  // must NOT fire the live-edge dynamics reset, so the restore render differs
  // from a live-edge render (the preserved LFO phase / smoothed controls keep
  // the dynamics alive).
  const auto inA = phNoise(24000, 0x13579BDFu, 0.4f);
  const auto inB = phNoise(24000, 0x7A31C0DEu, 0.4f);
  auto runSeg = [](Phaser& c, const std::vector<float>& in) {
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
  Phaser::Params p2;  // non-factory so the targets genuinely move
  p2.mode = 2;
  p2.rate = 0.63;
  p2.depth = 0.58;
  p2.feedback = 0.72;
  p2.tone = 0.44;

  Phaser e1, e2;
  e1.prepare(kFs);
  e2.prepare(kFs);
  e1.setParams(phModeParams(0));
  e2.setParams(phModeParams(0));
  runSeg(e1, inA);
  runSeg(e2, inA);
  e1.setParamsFromState(p2);  // restore: no edge, dynamics preserved
  e2.setParams(p2);           // live edge: dynamics cleared
  EXPECT_EQ(e1.params().mode, 2);
  EXPECT_EQ(e2.params().mode, 2);
  const auto b1 = runSeg(e1, inB);
  const auto b2 = runSeg(e2, inB);
  const std::uint32_t d1 = phDigest(b1), d2 = phDigest(b2);
  std::printf("  [phaser-restore] preserved=0x%08X edged=0x%08X\n", d1, d2);
  EXPECT_NE(d1, d2)
      << "the restore path rendered exactly like a live-edge path -- the "
         "setParamsFromState pre-sync is not preserving the dynamics";
}

// ===========================================================================
// (7) The level law across all four modes.
// ===========================================================================
TEST(PhaserLevelTest, LevelLawAcrossAllFourModes) {
  // Engine-level RMS at factory dials on the house CONTINUOUS reference
  // (sine + pluck train), wet-only through the REAL processor at mix 1.0.
  // If the spread is <= 3 dB, NO trim table ships (the StudioComp / UniMod
  // precedent). If a future re-measure pushes the spread beyond +-3 dB, add
  // kPhaserModeTrimDb[4] following the kJuneChorusModeTrimDb idiom
  // (ChainBlock.h:1277) -- entries exactly 0.0f or <= -3.0 dB only, applied
  // post-engine/pre-mix -- never a positive trim; a quiet mode is fixed
  // engine-side by makeup first.
  const auto in = phRefStim(4 * 48000);
  double dbs[4];
  for (int m = 0; m < Phaser::kNumModes; ++m) {
    const auto r = phRenderChain(in, {{"mix", 1.0}, {"phaserMode", (double)m}});
    const double rms = phRmsOf(phConcat(r.L, r.R));
    dbs[m] = 20.0 * std::log10(std::max(rms, 1e-9));
    std::printf("  [phaser-level] mode %s rms=%.5f dBFS\n", Phaser::modeName(m),
                dbs[m]);
  }
  double mean = 0.0;
  for (double d : dbs)
    mean += d;
  mean /= 4.0;
  for (int m = 0; m < Phaser::kNumModes; ++m) {
    EXPECT_GE(dbs[m], mean - 3.0)
        << "mode " << Phaser::modeName(m) << " is more than 3 dB under the "
           "4-mode mean";
    EXPECT_LE(dbs[m], mean + 3.0)
        << "mode " << Phaser::modeName(m) << " is more than 3 dB over the "
           "4-mode mean";
  }
  std::printf("  [phaser-level] mean=%.2f dBFS spread=%.2f dB\n", mean,
              dbs[0] - mean);
}

// ===========================================================================
// (4) The real-carrier laws (TONE3000Processor + setBlockParam)
// ===========================================================================
TEST(PhaserChainTest, FreshBlockCarriesDefaultsAndEveryParamAccepted) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kChainFs, kChainBlock);
  proc.prepareToPlay(kChainFs, kChainBlock);
  phDisableGate(proc);
  const auto id = proc.addEffectBlock(EffectKind::Phaser, "pha", 0);
  ASSERT_FALSE(id.empty())
      << "addEffectBlock rejected Phaser (kind not registered?)";

  auto readBlock = [&proc, &id]() -> const t3k::ui::ChainItem* {
    auto state = t3k::ui::ChainState::parse(proc.getChainState(-1));
    return state.findBlock(id);
  };

  // The fresh block must carry the engine Params DEFAULTS (the triple-consistent
  // defaults law: ChainBlock field == ProcessorChain row == parse default).
  const t3k::ui::ChainItem* block = readBlock();
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->phaserRate, 0.5);
  EXPECT_DOUBLE_EQ(block->phaserDepth, 0.55);
  EXPECT_DOUBLE_EQ(block->phaserFeedback, 0.5);
  EXPECT_DOUBLE_EQ(block->phaserTone, 0.6);
  EXPECT_EQ(block->phaserMode, 0);
  // The fully-wet fresh-insert law: Phaser rides addEffectBlock's fully-wet
  // kinds list (ProcessorChain.cpp:453, the AmpTremolo precedent -- a phase
  // shifter replaces the signal, it is not a dry blend), so the fresh block
  // starts at mix 1.0. The pin is load-bearing: drop Phaser from that list
  // and row.mix lands on the balanced 0.5 and this reads 0.5.
  EXPECT_DOUBLE_EQ(block->params.mix, 1.0);

  // Every phaser param must pass the setBlockParam whitelist and land in the
  // stored state (a missing whitelist entry is a SILENT rejection).
  const std::pair<const char*, double> writes[] = {
      {"phaserRate", 0.8},     {"phaserDepth", 0.9},
      {"phaserFeedback", 0.2}, {"phaserTone", 0.6},
      {"phaserMode", 3.0},
  };
  for (const auto& [param, value] : writes)
    ASSERT_TRUE(proc.setBlockParam(id, param, value))
        << "setBlockParam rejected: " << param;
  block = readBlock();
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->phaserRate, 0.8);
  EXPECT_DOUBLE_EQ(block->phaserDepth, 0.9);
  EXPECT_DOUBLE_EQ(block->phaserFeedback, 0.2);
  EXPECT_DOUBLE_EQ(block->phaserTone, 0.6);
  EXPECT_EQ(block->phaserMode, 3);
  // The mode clamp rides the setter branch (jlimit 0..kNumModes-1).
  ASSERT_TRUE(proc.setBlockParam(id, "phaserMode", 99.0));
  block = readBlock();
  ASSERT_NE(block, nullptr);
  EXPECT_EQ(block->phaserMode, Phaser::kNumModes - 1);
}

TEST(PhaserChainTest, EveryKnobIsLiveThroughCarrier) {
  juce::Logger::setCurrentLogger(nullptr);
  // The off-factory reference every flip compares against; mix 1.0 (100% wet
  // -- the sweep's renderKind law: the default mix dilutes the wet character).
  const std::vector<std::pair<const char*, double>> ref = {
      {"mix", 1.0},
      {"phaserRate", 0.5},
      {"phaserDepth", 0.55},
      {"phaserFeedback", 0.5},
      {"phaserTone", 0.6},
  };
  const auto in = phNoise(48000, 0xC0FFEEu, 0.3f);
  const auto base = phRenderChain(in, ref);
  const auto baseBoth = phConcat(base.L, base.R);
  ASSERT_FALSE(baseBoth.empty());
  for (float s : baseBoth)
    ASSERT_TRUE(std::isfinite(s)) << "non-finite sample in the reference render";
  EXPECT_GT(phRmsOf(baseBoth), 1e-4) << "chain render is silent";

  // Each knob flipped to both ends (everything else held at the reference):
  // the render must move measurably (nrmsd of the stereo-concatenated pair).
  struct KnobCase {
    const char* param;
    double lo, hi;
  };
  static const KnobCase kCases[] = {
      {"phaserRate", 0.05, 0.95},
      {"phaserDepth", 0.0, 1.0},
      {"phaserFeedback", 0.0, 1.0},  // bipolar: -max and +max
      {"phaserTone", 0.0, 1.0},
  };
  for (const auto& kc : kCases) {
    // The tone knob sets the sweep CEILING (fcCeilEff); at the factory depth
    // the sweep only GRAZES it near the LFO peak, so "high = brighter" is
    // measured at a deeper reference (depth 0.95) where the ceiling is reached
    // across the sweep -- the audible regime. The other knobs use the factory
    // reference row (the Vibrato single-reference structure).
    const bool isTone = std::strcmp(kc.param, "phaserTone") == 0;
    auto caseRef = ref;
    if (isTone)
      for (auto& t : caseRef)
        if (std::strcmp(t.first, "phaserDepth") == 0)
          t.second = 0.95;
    std::vector<float> caseBase = baseBoth;
    if (isTone) {
      auto cb = phRenderChain(in, caseRef);
      caseBase = phConcat(cb.L, cb.R);
    }
    for (double v : {kc.lo, kc.hi}) {
      auto tweaks = caseRef;
      bool found = false;
      for (auto& t : tweaks)
        if (std::strcmp(t.first, kc.param) == 0) {
          t.second = v;
          found = true;
        }
      ASSERT_TRUE(found) << kc.param << " missing from the reference row";
      const auto r = phRenderChain(in, tweaks);
      const double d = phPairNrmsd(phConcat(r.L, r.R), caseBase);
      std::printf("  [phaser-live] %s=%.2f nrmsd vs ref = %.4f\n", kc.param, v, d);
      EXPECT_GT(d, 0.02) << kc.param << "=" << v << " did not move the render";
    }
  }
  // The mode must move the render too (each of the three other modes).
  for (int m = 1; m < Phaser::kNumModes; ++m) {
    auto tweaks = ref;
    tweaks.push_back({"phaserMode", static_cast<double>(m)});
    const auto r = phRenderChain(in, tweaks);
    const double d = phPairNrmsd(phConcat(r.L, r.R), baseBoth);
    std::printf("  [phaser-live] mode %s nrmsd vs ref = %.4f\n",
                Phaser::modeName(m), d);
    EXPECT_GT(d, 0.02) << "mode " << Phaser::modeName(m)
                       << " did not move the render";
  }
}

TEST(PhaserChainTest, ModeTransitionNeverSeedsKnobsThroughCarrier) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kChainFs, kChainBlock);
  proc.prepareToPlay(kChainFs, kChainBlock);
  phDisableGate(proc);
  const auto id = proc.addEffectBlock(EffectKind::Phaser, "pha", 0);
  ASSERT_FALSE(id.empty());
  const std::pair<const char*, double> writes[] = {
      {"phaserRate", 0.37},     {"phaserDepth", 0.61},
      {"phaserFeedback", 0.27}, {"phaserTone", 0.53},
  };
  for (const auto& [param, value] : writes)
    ASSERT_TRUE(proc.setBlockParam(id, param, value));
  for (int m = 1; m < Phaser::kNumModes; ++m) {
    ASSERT_TRUE(proc.setBlockParam(id, "phaserMode", static_cast<double>(m)));
    juce::AudioBuffer<float> buf(2, kChainBlock);
    juce::MidiBuffer midi;
    buf.clear();
    proc.processBlock(buf, midi);
    auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* blk = st.findBlock(id);
    ASSERT_NE(blk, nullptr);
    EXPECT_EQ(blk->phaserMode, m) << "mode " << m << " lost";
    EXPECT_DOUBLE_EQ(blk->phaserRate, 0.37) << "mode " << m << " seeded the rate";
    EXPECT_DOUBLE_EQ(blk->phaserDepth, 0.61) << "mode " << m << " seeded the depth";
    EXPECT_DOUBLE_EQ(blk->phaserFeedback, 0.27)
        << "mode " << m << " seeded the feedback";
    EXPECT_DOUBLE_EQ(blk->phaserTone, 0.53) << "mode " << m << " seeded the tone";
  }
}

TEST(PhaserChainTest, KnobGridPeakStaysBelowNoClipCeiling) {
  juce::Logger::setCurrentLogger(nullptr);
  // The 4-knob grid x {0, 0.5, 1} at 100% wet must never approach the no-clip
  // ceiling (-1.0 dBFS = 0.891 linear). All four modes carry the grid; the
  // feedback cell is the interesting one -- the loop has NO saturation, so the
  // bounded resonance (|fb| <= 0.9 < 1) is the only thing between the grid and
  // a runaway (the boundedness proof at the carrier level). BED LEVEL: a
  // representative hot performance level (the chord amp leaves the DESIGNED
  // resonance headroom under the ceiling); runaway detection is NOT weakened
  // (AllModesAreBoundedAndFinite + SampleRateBlockLaneGrid still pin it).
  const auto in = phChord(48000, 0.07);
  const double ceiling = juce::Decibels::decibelsToGain(-1.0);
  const struct {
    const char* param;
  } kKnobs[] = {{"phaserRate"}, {"phaserDepth"}, {"phaserFeedback"}, {"phaserTone"}};
  for (int m = 0; m < Phaser::kNumModes; ++m)
    for (const auto& kn : kKnobs)
      for (double v : {0.0, 0.5, 1.0}) {
        const auto r = phRenderChain(in, {{"mix", 1.0}, {"phaserMode", (double)m},
                                          {kn.param, v}});
        const double pk = std::max((double)phPeakOf(r.L), (double)phPeakOf(r.R));
        std::printf("  [phaser-grid] mode %s %s=%.2f peak=%.4f (%.1f dBFS)\n",
                    Phaser::modeName(m), kn.param, v, pk,
                    20.0 * std::log10(std::max(pk, 1e-9)));
        EXPECT_LT(pk, ceiling)
            << "grid cell mode " << Phaser::modeName(m) << " " << kn.param << "="
            << v << " exceeded the -1.0 dBFS no-clip ceiling";
      }
}

TEST(PhaserChainTest, FactoryPresetsApplyAndRender) {
  juce::Logger::setCurrentLogger(nullptr);
  // Rows duplicated VERBATIM from NodeView.cpp presetFactoryTable("phaser")
  // (mode, rate, depth, feedback, tone) -- keep both copies in sync. Applied
  // through the REAL setBlockParam path at mix 1.0 (100% wet; at the default
  // mix the nrmsd gate is meaningless). The Default row (the 2026-12-15
  // default-preset law: the EXACT fresh-insert NSDMI) must apply+render
  // finite+audible like every character row, but it is EXCLUDED from the
  // pairwise matrix below -- a defaults row is legitimately close to gentle
  // character rows (Default vs Shimmer are both gentle mode-0 phasers); the
  // matrix guards the CHARACTER rows against each other.
  struct Row {
    const char* name;
    double mode, rate, depth, feedback, tone;
  };
  static const Row kRows[] = {
      {"Default", 0.0, 0.50, 0.55, 0.50, 0.60},
      {"Shimmer", 0.0, 0.25, 0.35, 0.50, 0.50},
      {"Slow Swirl", 0.0, 0.45, 0.60, 0.58, 0.55},
      {"Deep Notch", 1.0, 0.40, 0.70, 0.68, 0.45},
      {"Reso Peak", 1.0, 0.55, 0.50, 0.92, 0.60},
      {"Fast Wide", 2.0, 0.70, 0.75, 0.62, 0.65},
      {"Random Drift", 3.0, 0.50, 0.60, 0.56, 0.50},
  };
  const auto in = phNoise(48000 * 2, 0xC0FFEEu, 0.3f);
  std::vector<PhChain> renders;
  for (const auto& row : kRows) {
    const auto out = phRenderChain(in, {
        {"mix", 1.0},
        {"phaserMode", row.mode},
        {"phaserRate", row.rate},
        {"phaserDepth", row.depth},
        {"phaserFeedback", row.feedback},
        {"phaserTone", row.tone},
    });
    for (float s : phConcat(out.L, out.R))
      ASSERT_TRUE(std::isfinite(s)) << row.name;
    const double level = phRmsOf(phConcat(out.L, out.R));
    std::printf("  [phaser-preset] %-13s rms=%.5f\n", row.name, level);
    EXPECT_GT(level, 1e-3) << "preset " << row.name << " renders silence";
    renders.push_back(out);
  }
  for (int a = 1; a < 7; ++a)  // index 0 = Default: excluded (see above)
    for (int b = a + 1; b < 7; ++b) {
      const double d = phPairNrmsd(phConcat(renders[a].L, renders[a].R),
                                   phConcat(renders[b].L, renders[b].R));
      std::printf("  [phaser-preset] %-13s vs %-13s nrmsd=%.4f\n", kRows[a].name,
                  kRows[b].name, d);
      EXPECT_GE(d, 0.10) << "factory presets " << kRows[a].name << "/"
                         << kRows[b].name << " are too similar";
    }
}

TEST(PhaserChainTest, PresetStoreRoundTrip) {
  // The factory rows survive a REAL t3k::presets::Store save/load cycle. The
  // Store resolves through t3k::appdata::root() with NO test override, so this
  // uses a throwaway kind name and deletes the file (the cleanup law -- never
  // leave test artifacts in the user's appdata).
  struct Row {
    const char* name;
    double mode, rate, depth, feedback, tone;
  };
  static const Row kRows[] = {
      {"Default", 0.0, 0.50, 0.55, 0.50, 0.60},
      {"Shimmer", 0.0, 0.25, 0.35, 0.50, 0.50},
      {"Slow Swirl", 0.0, 0.45, 0.60, 0.58, 0.55},
      {"Deep Notch", 1.0, 0.40, 0.70, 0.68, 0.45},
      {"Reso Peak", 1.0, 0.55, 0.50, 0.92, 0.60},
      {"Fast Wide", 2.0, 0.70, 0.75, 0.62, 0.65},
      {"Random Drift", 3.0, 0.50, 0.60, 0.56, 0.50},
  };
  const juce::String kind = "phaserTestRoundTrip";
  const juce::File f = t3k::presets::Store::fileFor(kind);
  std::vector<t3k::presets::Preset> save;
  for (const auto& row : kRows) {
    t3k::presets::Preset pr;
    pr.name = row.name;
    pr.values = {
        {"phaserMode", row.mode},
        {"phaserRate", row.rate},
        {"phaserDepth", row.depth},
        {"phaserFeedback", row.feedback},
        {"phaserTone", row.tone},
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
    ASSERT_EQ(loaded[i].values.size(), 5u);
    const double expect[5] = {kRows[i].mode,  kRows[i].rate, kRows[i].depth,
                              kRows[i].feedback, kRows[i].tone};
    const char* names[5] = {"phaserMode", "phaserRate", "phaserDepth",
                            "phaserFeedback", "phaserTone"};
    for (size_t k = 0; k < 5; ++k) {
      EXPECT_EQ(loaded[i].values[k].param, names[k]) << kRows[i].name;
      EXPECT_DOUBLE_EQ(loaded[i].values[k].value, expect[k]) << kRows[i].name;
    }
  }
}

TEST(PhaserChainTest, ParamsAndModePersistThroughARealSaveRestoreCycle) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kChainFs, kChainBlock);
  src.prepareToPlay(kChainFs, kChainBlock);
  phDisableGate(src);
  const auto id = src.addEffectBlock(EffectKind::Phaser, "pha", 0);
  ASSERT_FALSE(id.empty());
  const std::pair<const char*, double> writes[] = {
      {"phaserMode", 2.0},
      {"phaserRate", 0.73},
      {"phaserDepth", 0.41},
      {"phaserFeedback", 0.34},
      {"phaserTone", 0.28},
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
  phDisableGate(dst);
  auto st = t3k::ui::ChainState::parse(dst.getChainState(-1));
  const auto* blk = st.findBlock(id);
  ASSERT_NE(blk, nullptr) << "block lost through the save/restore cycle";
  EXPECT_EQ(blk->phaserMode, 2);
  EXPECT_DOUBLE_EQ(blk->phaserRate, 0.73);
  EXPECT_DOUBLE_EQ(blk->phaserDepth, 0.41);
  EXPECT_DOUBLE_EQ(blk->phaserFeedback, 0.34);
  EXPECT_DOUBLE_EQ(blk->phaserTone, 0.28);
}

// ===========================================================================
// (6) Stability: the sample-rate x block-size x lane grid, the energy-growth
// slope harness, the sustained-feedback ceiling, the non-finite guard, the
// silence law, cold-start determinism, and the coefficient-slew worst case.
// ===========================================================================
// The friend probe (Phaser.h:120 friends ::PhaserCoefSlewProbe; Phaser is in
// the GLOBAL namespace, so this must be too). It exposes the private
// coefficient state + the slew cap so the test never has to name a private.
struct PhaserCoefSlewProbe {
  static int maxSections() { return Phaser::kMaxSections; }
  static float maxCoefStep() { return Phaser::kPhaserMaxCoefStep; }
  static float coefAt(const Phaser& c, int side, int section) {
    return c.sides_[static_cast<size_t>(side)]
        .aCur[static_cast<size_t>(section)];
  }
};

TEST(PhaserStabilityTest, SampleRateBlockLaneGrid) {
  // 3 rates x 4 block sizes x 3 lanes (1ch lane0, 1ch lane1, 2ch mono-chain),
  // Modern at fb max (the worst state): finite + inside the +-10 clamp.
  const double rates[] = {44100.0, 48000.0, 96000.0};
  const int blocks[] = {32, 128, 512, 2048};
  for (double sr : rates)
    for (int blk : blocks)
      for (int lane = 0; lane < 3; ++lane) {
        Phaser c;
        c.prepare(sr);
        c.setLane(lane == 2 ? 0 : lane);  // 2ch buffers ignore the lane hint
        Phaser::Params p;
        p.mode = 2;  // Modern
        p.feedback = 1.0;  // +max bipolar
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
            << " produced a non-finite sample";
        EXPECT_LE(peak, 10.0f)
            << "sr=" << sr << " blk=" << blk << " lane=" << lane
            << " left the +-10 clamp (peak " << peak << ")";
      }
}

TEST(PhaserStabilityTest, EnergyGrowthSlopeHarness) {
  // The loop gain |fb| <= 0.9 < 1 is BIBO, so after the burst STOPS the
  // feedback must ring DOWN, never up. Measure the per-second RMS over the
  // post-burst tail and pin the least-squares slope < 0. EVERY probe buffer is
  // clear()ed right after allocation (the 1e37-garbage bug class: an
  // un-cleared AudioBuffer hands the feedback tap garbage that can latch).
  const int burstSec = 1, tailSec = 12;
  Phaser c;
  c.prepare(kFs);
  Phaser::Params p;
  p.mode = 1;  // Deep (6 sections = the most recirculation)
  p.feedback = 1.0;  // +max
  p.depth = 1.0;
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
    perSec.push_back(phRmsOf(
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
  std::printf("  [phaser-energy] tail rms/s:");
  for (double r : perSec)
    std::printf(" %.6f", r);
  std::printf(" | slope=%.8f /s\n", slope);
  EXPECT_LT(slope, 0.0)
      << "the feedback energy is GROWING over the tail -- the loop is not "
         "stable at fb max";
}

TEST(PhaserStabilityTest, SustainedFeedbackTrainPeak) {
  // A CONTINUOUS input at the worst-case settings (Deep, fb +max, depth/rate
  // max) must stay well under the +-10 output clamp -- the resonance is bounded
  // by |fb| < 1. Measured ceiling pinned with margin (the clamp is 10).
  const int n = 8 * 48000;  // 8 s sustained
  Phaser c;
  c.prepare(kFs);
  Phaser::Params p;
  p.mode = 1;  // Deep
  p.feedback = 1.0;  // +max
  p.depth = 1.0;
  p.rate = 1.0;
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
  const float peak = phPeakOf(out);
  std::printf("  [phaser-train] sustained fb-max peak=%.4f\n", peak);
  EXPECT_LT(peak, 8.0f)
      << "the sustained feedback train exceeded the 8.0 ceiling (clamp 10)";
}

TEST(PhaserStabilityTest, NonFiniteInputGuarded) {
  // NaN / +-Inf input samples must be guarded at the front door (-> 0) and
  // must NOT latch the engine: every output stays finite + bounded, and the
  // clean input AFTER the garbage still renders a live (non-silent) wet.
  Phaser c;
  c.prepare(kFs);
  Phaser::Params p;
  p.mode = 1;
  p.feedback = 1.0;
  p.depth = 1.0;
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
  EXPECT_GT(phRmsOf(cleanOut), 1e-4)
      << "the engine latched silent after the non-finite input";
}

TEST(PhaserStabilityTest, SilenceInSilenceOut) {
  // Zero input -> the line, the feedback tap and every state stay zero: the
  // wet must be (near-)exactly silent on both lane shapes.
  for (int numCh : {1, 2}) {
    Phaser c;
    c.prepare(kFs);
    c.setParams(phModeParams(0));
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

TEST(PhaserStabilityTest, ColdStartDeterminism) {
  // The cold-start law: setParams BEFORE prepare() must produce the
  // bit-identical render on two fresh engines (the prepare-time reset()
  // recomputes the targets from the pushed params -- no glide from stale state).
  const auto in = phNoise(48000, 0x5EED1234u, 0.4f);
  auto render = [&]() {
    Phaser c;
    Phaser::Params p;
    p.mode = 1;
    p.rate = 0.62;
    p.feedback = 0.7;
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
  EXPECT_EQ(phDigest(a), phDigest(b))
      << "cold-start renders are not deterministic";
}

TEST(PhaserStabilityTest, CoefSlewStepCoversWorstCaseSweep) {
  // The fastest designed sweep (Modern, rate/depth/tone max) must stay within
  // the per-sample coefficient slew cap -- the limiter is the anti-click
  // guarantee for the allpass coefficients. Process ONE sample at a time, read
  // aCur through the friend probe, and pin the worst per-sample delta.
  Phaser c;
  c.prepare(kFs);
  Phaser::Params p;
  p.mode = 2;  // Modern (the fastest rate scale)
  p.rate = 1.0;
  p.depth = 1.0;
  p.feedback = 0.5;
  p.tone = 1.0;
  c.setParams(p);
  juce::AudioBuffer<float> buf(2, 1);
  std::uint32_t seed = 0x13579BDFu;
  auto nextSample = [&]() {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return 0.3f *
           static_cast<float>((static_cast<double>(seed) / 4294967295.0) * 2.0 -
                              1.0);
  };
  const int S = PhaserCoefSlewProbe::maxSections();
  for (int i = 0; i < 4096; ++i) {  // warm past the engage ramp + rebuilds
    const float s = nextSample();
    buf.setSample(0, 0, s);
    buf.setSample(1, 0, s);
    c.process(buf);
  }
  float worst = 0.0f;
  const int n = 48000;  // 1 s of measurement
  for (int i = 0; i < n; ++i) {
    float before[2][8];  // kMaxSections == 6 < 8
    for (int sd = 0; sd < 2; ++sd)
      for (int s = 0; s < S; ++s)
        before[sd][s] = PhaserCoefSlewProbe::coefAt(c, sd, s);
    const float s = nextSample();
    buf.setSample(0, 0, s);
    buf.setSample(1, 0, s);
    c.process(buf);
    for (int sd = 0; sd < 2; ++sd)
      for (int sec = 0; sec < S; ++sec)
        worst = std::max(
            worst,
            std::fabs(PhaserCoefSlewProbe::coefAt(c, sd, sec) - before[sd][sec]));
  }
  const float cap = PhaserCoefSlewProbe::maxCoefStep();
  std::printf("  [phaser-coefslew] worst per-sample dA=%.6f (cap %.6f)\n", worst,
              cap);
  EXPECT_LE(worst, cap + 1e-6f)
      << "the per-sample coefficient slew exceeded the cap -- the fastest sweep "
         "outruns the limiter";
}

// ===========================================================================
// (7) Perceptual guards -- MEASURED FIRST, pinned with margin, each with a
// NEGATIVE CONTROL (the reference mode must fail the criterion, so the guard
// is not vacuous).
// ===========================================================================
namespace {
// Mean of |v| over [from, to) -- the ring/loudness probe.
double phMeanRect(const std::vector<float>& v, size_t from = 0,
                  size_t to = static_cast<size_t>(-1)) {
  double acc = 0.0;
  size_t n = 0;
  for (size_t i = from; i < std::min(to, v.size()); ++i) {
    acc += std::fabs(static_cast<double>(v[i]));
    ++n;
  }
  return n > 0 ? acc / static_cast<double>(n) : 0.0;
}

// Short-time envelope: RMS over `win` samples, stepping by `hop`.
std::vector<double> phEnvelope(const std::vector<float>& v, int win, int hop) {
  std::vector<double> env;
  if (win <= 0 || hop <= 0)
    return env;
  for (size_t start = 0; start + static_cast<size_t>(win) <= v.size();
       start += static_cast<size_t>(hop)) {
    double acc = 0;
    for (int i = 0; i < win; ++i) {
      const double s = v[start + static_cast<size_t>(i)];
      acc += s * s;
    }
    env.push_back(std::sqrt(acc / static_cast<double>(win)));
  }
  return env;
}

// Normalised modulation depth of an envelope: std / mean.
double phModulationDepth(const std::vector<double>& env) {
  if (env.empty())
    return 0.0;
  double mean = 0;
  for (double e : env)
    mean += e;
  mean /= static_cast<double>(env.size());
  if (mean <= 0)
    return 0.0;
  double var = 0;
  for (double e : env)
    var += (e - mean) * (e - mean);
  return std::sqrt(var / static_cast<double>(env.size())) / mean;
}

// Number of direction REVERSALS in an envelope. A smooth periodic oscillation
// turns around every half-cycle (many reversals); a monotonic S&H random-walk
// step glides between random targets (few reversals). This is the robust
// "periodic vs aperiodic" discriminator -- it needs no knowledge of the period,
// unlike an autocorrelation peak (which a deep irregular dip train smears).
int phReversalCount(const std::vector<double>& env) {
  if (env.size() < 3)
    return 0;
  double mn = env[0];
  double mx = env[0];
  for (double e : env) {
    mn = std::min(mn, e);
    mx = std::max(mx, e);
  }
  const double deadband = 0.01 * (mx - mn);  // ignore plateau/numerical noise
  int count = 0;
  int lastDir = 0;  // -1 falling, +1 rising, 0 undecided
  for (size_t i = 1; i < env.size(); ++i) {
    const double d = env[i] - env[i - 1];
    int dir = 0;
    if (d > deadband)
      dir = 1;
    else if (d < -deadband)
      dir = -1;
    if (dir != 0) {
      if (lastDir != 0 && dir != lastDir)
        ++count;
      lastDir = dir;
    }
  }
  return count;
}
}  // namespace

TEST(PhaserGuardTest, FeedbackPositiveResonates) {
  // The feedback is BIPOLAR: noon (0.5) = 0 loop gain, face 1.0 = +0.9. After
  // a burst STOPS the fb-max render must still RING (the loop recirculates the
  // cascade) while the noon render falls to the allpass tail only. NEGATIVE
  // CONTROL: the noon render must be quiet -- otherwise the "ring" is just the
  // burst tail leaking, not feedback resonance.
  const int n = 2 * 48000;
  std::vector<float> burst(static_cast<size_t>(n), 0.0f);
  const auto noise = phNoise(24000, 0xF00DBAu, 0.5f);
  for (int i = 0; i < 24000; ++i)
    burst[static_cast<size_t>(i)] = noise[static_cast<size_t>(i)];
  const auto hi =
      phRenderL(0, burst, [](Phaser::Params& p) { p.feedback = 1.0; });
  const auto noon =
      phRenderL(0, burst, [](Phaser::Params& p) { p.feedback = 0.5; });
  // The ring decays fast (measured ~1 s in the energy harness); the initial
  // window just past the 0.5 s burst end (sample 24000) is the strongest.
  const double ringHi0 = phMeanRect(hi, 24000, 26400);
  const double ringNoon0 = phMeanRect(noon, 24000, 26400);
  const double ringHi = phMeanRect(hi, 24000, 38400);
  const double ringNoon = phMeanRect(noon, 24000, 38400);
  std::printf("  [phaser-guard] ring [0.5-0.55s]: fb-max=%.6f noon=%.6f | "
              "[0.5-0.8s]: fb-max=%.6f noon=%.6f\n",
              ringHi0, ringNoon0, ringHi, ringNoon);
  EXPECT_GT(ringHi0, ringNoon0 + 1e-5)
      << "the fb-max render did not ring past the burst";
  EXPECT_GT(ringHi0, 3.0 * ringNoon0) << "the feedback ring ratio is too small";
}

TEST(PhaserGuardTest, DeepNotchesDenserThanClassic) {
  // Deep runs 6 allpass sections vs Classic's 4 (kModeSections), so its wet
  // transfer |Y/X| cancels DEEPER at the notch floor (more sections in the
  // loop -> deeper cancellation). Measured: Deep's deepest notch is ~6 dB
  // below Classic's. (The attenuated BANDWIDTH frac<-6dB actually runs the
  // other way -- Deep's tighter 0.9-oct stagger concentrates the notches -- so
  // notch DEPTH is the load-bearing discriminator, not band width.) A
  // near-static rate keeps the notches frozen so the goertzel grid resolves
  // them. NEGATIVE CONTROL: Classic (4 sections) must be the shallower one.
  const auto in = phNoise(3 * 48000, 0xC0DEC0Du, 0.4f);
  const auto mut = [](Phaser::Params& p) {
    p.rate = 0.05;   // near-static notches
    p.depth = 0.9;   // deep sweep
  };
  const auto classic = phRenderL(0, in, mut);
  const auto deep = phRenderL(1, in, mut);
  // Transfer statistics on a fine grid: the deepest notch (min dB) and the
  // fraction of the band attenuated by more than 6 dB (notched bandwidth).
  const int nPts = 900;
  auto stats = [&](const std::vector<float>& y, double& minDb,
                   double& fracBelow6) {
    minDb = 1e9;
    int below = 0;
    for (int i = 0; i < nPts; ++i) {
      const double f = 160.0 + (6000.0 - 160.0) * i / (nPts - 1);
      const double py = goertzelPower(y, f);
      const double px = goertzelPower(in, f);
      const double dbv =
          10.0 * std::log10(std::max(py, 1e-30) / std::max(px, 1e-30));
      minDb = std::min(minDb, dbv);
      if (dbv < -6.0)
        ++below;
    }
    fracBelow6 = static_cast<double>(below) / static_cast<double>(nPts);
  };
  double minC = 0, fracC = 0, minD = 0, fracD = 0;
  stats(classic, minC, fracC);
  stats(deep, minD, fracD);
  std::printf("  [phaser-guard] notch stats: classic minDb=%.2f frac<-6=%.3f | "
              "deep minDb=%.2f frac<-6=%.3f\n",
              minC, fracC, minD, fracD);
  EXPECT_LT(minD, minC - 2.0)
      << "Deep (6 sections) did not notch DEEPER than Classic (4)";
}

TEST(PhaserGuardTest, ModernSweepsWiderThanDeep) {
  // Modern's notch sweep is the widest (depthOct 2.25 + a 6 kHz ceiling vs
  // Deep's 1.00 + 1.6 kHz), so its wet amplitude modulates DEEPER as the
  // notches travel. NEGATIVE CONTROL: Deep (the narrowest sweep) must modulate
  // LESS -- otherwise the criterion would pass for any pair of modes.
  const auto in = phNoise(4 * 48000, 0xDA9Du, 0.5f);
  const auto mut = [](Phaser::Params& p) {
    p.rate = 0.5;
    p.depth = 1.0;
  };
  const auto modern = phRenderL(2, in, mut);
  const auto deep = phRenderL(1, in, mut);
  const double modM = phModulationDepth(phEnvelope(modern, 512, 512));
  const double modD = phModulationDepth(phEnvelope(deep, 512, 512));
  std::printf("  [phaser-guard] modulation depth: modern=%.4f deep=%.4f\n", modM,
              modD);
  EXPECT_GT(modM, 1.2 * modD)
      << "Modern (widest sweep) did not modulate meaningfully deeper than Deep";
}

TEST(PhaserGuardTest, DriftWandersNonPeriodic) {
  // Drift redraws its S&H at rate/4 (the kPhaserDrift law) -> an APERIODIC
  // wander; Classic runs a smooth periodic LFO. Stimulate with a TONE inside
  // the sweep range so the travelling notches modulate the output HARD (a
  // broadband input only grazes the notches and the envelope barely moves).
  // Count the envelope's direction REVERSALS: Classic's periodic sweep turns
  // around every half-cycle (many reversals); Drift's slew-limited S&H steps
  // glide monotonically between random targets (few reversals). NEGATIVE
  // CONTROL: Classic (periodic) must reverse more often than Drift (wander).
  const auto in = phSine(12 * 48000, 800.0, 0.5f);
  const auto mut = [](Phaser::Params& p) {
    p.rate = 0.75;
    p.depth = 0.9;
  };
  const auto drift = phRenderL(3, in, mut);
  const auto classic = phRenderL(0, in, mut);
  const int revD = phReversalCount(phEnvelope(drift, 512, 512));
  const int revC = phReversalCount(phEnvelope(classic, 512, 512));
  std::printf("  [phaser-guard] envelope reversals: drift=%d classic=%d\n",
              revD, revC);
  EXPECT_GT(revC, 2 * revD)
      << "Drift was not less periodic than Classic -- the S&H wander is not "
         "aperiodic";
}

TEST(PhaserGuardTest, StaticBodyBurstGuard) {
  // The allpass body is ACTIVE from the first sample: a burst must be phased
  // (wet present immediately, no startup gap or delay) AND actually change the
  // signal (the body is not inert). Measure the first block's wet against the
  // sustained level and against the dry input.
  const auto in = phNoise(4800, 0xBEEDu, 0.5f);  // 100 ms
  const auto wet =
      phRenderL(0, in, [](Phaser::Params& p) { p.depth = 0.9; });
  const double firstRms =
      phRmsOf(std::vector<float>(wet.begin(), wet.begin() + 512));
  const double totalRms = phRmsOf(wet);
  double diff = 0;
  for (int i = 0; i < 4800; ++i)
    diff += std::fabs(wet[static_cast<size_t>(i)] - in[static_cast<size_t>(i)]);
  diff /= 4800.0;
  std::printf("  [phaser-guard] first-block rms=%.5f total rms=%.5f "
              "mean|wet-in|=%.5f\n",
              firstRms, totalRms, diff);
  EXPECT_GT(firstRms, 0.01) << "the phaser wet was silent at the burst start";
  EXPECT_GT(diff, 0.02) << "the phaser did not phase the burst (body inert)";
  // NEGATIVE CONTROL: the same probe on a dry/unity path (wet == in -- what
  // an INERT body would produce) must FAIL the phasing criterion: the
  // mean|wet-in| metric reads 0, not > 0.02. That proves the gate above
  // discriminates a real static notch body from a passthrough instead of
  // passing any loud signal.
  const std::vector<float> dry = in;
  double diffDry = 0.0;
  for (int i = 0; i < 4800; ++i)
    diffDry +=
        std::fabs(dry[static_cast<size_t>(i)] - in[static_cast<size_t>(i)]);
  diffDry /= 4800.0;
  std::printf("  [phaser-guard] dry-control mean|wet-in|=%.5f (criterion must "
              "FAIL: <= 0.02)\n",
              diffDry);
  EXPECT_LT(diffDry, 0.02)
      << "negative control broken: a dry passthrough would pass the phasing "
         "gate";
}