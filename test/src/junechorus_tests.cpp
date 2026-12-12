// JuneChorus (EffectKind::JuneChorus): the dual-voice studio chorus. Split
// out of rack_delay_tests.cpp (audit wave 3, W3-5d): that file had outgrown
// its name when these families landed in it. Suite and test names are
// UNCHANGED by the split (script/test-dsp.sh's name-keyed shard plan keys on
// them). Exercises the engine directly: the wet is NON-silent when voice 1
// is on, EXACTLY silent when both voices are gated off, and the LFO rate is
// audible (a different rate shifts the read position -> a measurably
// different wet). The engine runs at 48 kHz (the house chain domain); a
// 2-channel buffer is the mono-chain lane (both channels carry the same
// signal).

#include "JuneChorus.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace {

constexpr int kBlock = 512;

}  // namespace

// ---------------------------------------------------------------------------
// June Chorus (EffectKind::JuneChorus): the dual-voice studio chorus. Exercises
// the engine directly: the wet is NON-silent when voice 1 is on, EXACTLY
// silent when both voices are gated off, and the LFO rate is audible (a
// different rate shifts the read position -> a measurably different wet).
// The engine runs at 48 kHz (the house chain domain); a 2-channel buffer is
// the mono-chain lane (both channels carry the same signal).
namespace {

// 440 Hz sine at 0.5 amplitude, `ms` milliseconds long.
std::vector<float> tlSine(int ms) {
  std::vector<float> v(48000 * ms / 1000, 0.0f);
  for (size_t i = 0; i < v.size(); ++i)
    v[static_cast<size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
  return v;
}

// Push `in` through the engine in 512-sample blocks the way the chain does:
// a 2-channel buffer is the mono-chain lane, so both channels carry the same
// signal (the engine averages them; at the default width the two channels are
// the anti-phase voice-pair renders).
std::vector<float> tlPipe(JuneChorus& c, const std::vector<float>& in) {
  std::vector<float> out(in.size(), 0.0f);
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
    for (int i = 0; i < kBlock; ++i)
      out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  return out;
}

float tlPeak(const std::vector<float>& v) {
  float pk = 0.0f;
  for (size_t i = 0; i < v.size(); ++i)
    pk = std::max(pk, std::abs(v[static_cast<size_t>(i)]));
  return pk;
}

// Voice 1 on/off + its rate; voice 2 stays off (the default).
JuneChorus::Params tlParams(double c1Enable, double c1Rate) {
  JuneChorus::Params p;
  p.chorus1Enable = c1Enable;
  p.chorus2Enable = 0.0;
  p.chorus1Rate = c1Rate;
  p.chorus2Rate = 0.83;
  return p;
}

}  // namespace

// (1) prepare() + process() run without crash and the wet is NON-silent with
// voice 1 on: the 7 ms delay line fills after ~336 samples, so the steady
// state of a 0.5-amplitude 440 Hz input is a ~0.7-amplitude modulated wet.
TEST(JuneChorusTest, WetIsNonSilentWhenChorus1On) {
  JuneChorus c;
  c.prepare(kFs);
  c.setParams(tlParams(1.0, 0.5));
  const auto out = tlPipe(c, tlSine(200));
  ASSERT_EQ(out.size(), 48000u / 5);  // 200 ms
  for (float x : out)
    EXPECT_TRUE(std::isfinite(x)) << "wet sample blew up (NaN/Inf)";
  EXPECT_GT(tlPeak(out), 0.05f) << "chorus1 wet output is silent";
}

// (2) Both voices gated off -> the side sum is exactly 0 (the DC block is only
// ticked on enabled voices), so the wet must be (near-)silent.
TEST(JuneChorusTest, WetIsSilentWhenBothVoicesOff) {
  JuneChorus c;
  c.prepare(kFs);
  c.setParams(tlParams(0.0, 0.5));  // voice 1 off; voice 2 off by default
  const auto out = tlPipe(c, tlSine(200));
  EXPECT_LT(tlPeak(out), 1e-6f) << "wet is not silent with both voices off";
}

// (3) Changing chorus1Rate moves the LFO step -> the read pointer walks at a
// different rate -> the wet is measurably different. 0.5 Hz vs 0.83 Hz diverge
// the read pointer by ~26 samples over 200 ms (a 440 Hz period is ~109
// samples), so the two runs' outputs are a phase-shifted pair.
TEST(JuneChorusTest, RateChangesTheWet) {
  const auto in = tlSine(200);
  JuneChorus a, b;
  a.prepare(kFs);
  b.prepare(kFs);
  a.setParams(tlParams(1.0, 0.5));
  b.setParams(tlParams(1.0, 0.83));
  const auto oa = tlPipe(a, in);
  const auto ob = tlPipe(b, in);
  ASSERT_EQ(oa.size(), ob.size());
  float diff = 0.0f;
  for (size_t i = 0; i < oa.size(); ++i)
    diff = std::max(diff, std::abs(oa[static_cast<size_t>(i)] - ob[static_cast<size_t>(i)]));
  EXPECT_GT(diff, 1e-3f) << "changing chorus1Rate did not change the wet output";
}

// --- Per-knob sweep tests: simulate a knob drag (0→1 in 24 steps) and verify
// no clicks (max |y[n]-y[n-1]| < 0.4), no instability (output in [-1,1], no
// NaN/Inf), and the effect is active (RMS > 0.01 for wet-affecting params).
namespace {

struct SweepResult {
  float maxDelta = 0.0f;
  float maxAbs = 0.0f;
  bool allFinite = true;
  float rms = 0.0f;
};

// Sweep a single param from 0→1 in 24 steps, feeding a continuous 440 Hz sine
// (amp 0.5). Returns aggregate stats for the whole sweep.
SweepResult sweepParam(JuneChorus::Params baseParams,
                       std::function<void(JuneChorus::Params&, double)> setter) {
  JuneChorus c;
  c.prepare(kFs);

  // Warm-up: 50 ms of continuous sine at default params to fill the delay line.
  const int warmupSamples = kFs / 20;  // 50 ms
  const int stepSamples = kBlock;      // 512 samples per step
  const int numSteps = 24;

  // Generate enough sine for warmup + all steps.
  const int totalSamples = warmupSamples + numSteps * stepSamples;
  std::vector<float> sine(totalSamples);
  for (int i = 0; i < totalSamples; ++i)
    sine[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));

  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> out;
  out.reserve(totalSamples);

  auto processBlock = [&](int sampleOffset) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = sine[static_cast<size_t>(sampleOffset + i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
  };

  // Warm-up at default params.
  c.setParams(baseParams);
  for (int i = 0; i < warmupSamples; i += kBlock)
    processBlock(i);

  // Sweep: 24 steps from 0→1.
  for (int step = 0; step < numSteps; ++step) {
    JuneChorus::Params p = baseParams;
    setter(p, static_cast<double>(step) / static_cast<double>(numSteps - 1));
    c.setParams(p);
    processBlock(warmupSamples + step * stepSamples);
  }

  // Compute stats over the entire output (warmup + sweep).
  SweepResult r;
  double sumSq = 0.0;
  for (size_t i = 0; i < out.size(); ++i) {
    const float y = out[static_cast<size_t>(i)];
    if (!std::isfinite(y)) {
      r.allFinite = false;
      break;
    }
    r.maxAbs = std::max(r.maxAbs, std::abs(y));
    sumSq += static_cast<double>(y) * static_cast<double>(y);
    if (i > 0) {
      const float d = std::abs(y - out[static_cast<size_t>(i - 1)]);
      r.maxDelta = std::max(r.maxDelta, d);
    }
  }
  r.rms = std::sqrt(static_cast<float>(sumSq / static_cast<double>(out.size())));
  return r;
}

}  // namespace

// Helper: set a specific param field in the sweep.
#define SWEEP_C1_ENABLE(p, v) (p).chorus1Enable = (v)
#define SWEEP_C2_ENABLE(p, v) (p).chorus2Enable = (v)
#define SWEEP_C1_RATE(p, v) (p).chorus1Rate = (v)
#define SWEEP_C2_RATE(p, v) (p).chorus2Rate = (v)
#define SWEEP_DEPTH(p, v) (p).depth = (v)
#define SWEEP_C1_TIME(p, v) (p).c1Time = (v)
#define SWEEP_C2_TIME(p, v) (p).c2Time = (v)
#define SWEEP_C1_TONE(p, v) (p).c1Tone = (v)
#define SWEEP_C2_TONE(p, v) (p).c2Tone = (v)
#define SWEEP_FEEDBACK(p, v) (p).feedback = (v)
#define SWEEP_WIDTH(p, v) (p).width = (v)

TEST(JuneChorusSweepTest, C1Enable) {
  JuneChorus::Params base;
  base.chorus1Enable = 0.0;  // start off
  base.chorus2Enable = 0.0;

  // At the end of the sweep (param=1) the wet must be non-silent.
  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) { SWEEP_C1_ENABLE(p, v); });
  EXPECT_TRUE(r.allFinite) << "c1Enable sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 1.0f) << "c1Enable sweep exceeded [-1,1]";
  EXPECT_GT(r.rms, 0.01f) << "c1Enable sweep: wet is silent (effect not active)";

  // Both disabled → silent.
  JuneChorus c;
  c.prepare(kFs);
  JuneChorus::Params off;
  off.chorus1Enable = 0.0;
  off.chorus2Enable = 0.0;
  c.setParams(off);
  const auto silent = tlPipe(c, tlSine(100));
  EXPECT_LT(tlPeak(silent), 1e-6f) << "both voices off: wet should be silent";
}

TEST(JuneChorusSweepTest, C2Enable) {
  JuneChorus::Params base;
  base.chorus1Enable = 0.0;
  base.chorus2Enable = 0.0;

  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) { SWEEP_C2_ENABLE(p, v); });
  EXPECT_TRUE(r.allFinite) << "c2Enable sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 1.0f) << "c2Enable sweep exceeded [-1,1]";
  EXPECT_GT(r.rms, 0.01f) << "c2Enable sweep: wet is silent (effect not active)";
}

TEST(JuneChorusSweepTest, C1Rate) {
  JuneChorus::Params base;
  base.chorus1Enable = 1.0;
  base.chorus2Enable = 0.0;

  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) { SWEEP_C1_RATE(p, v); });
  EXPECT_TRUE(r.allFinite) << "c1Rate sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 1.0f) << "c1Rate sweep exceeded [-1,1]";
  EXPECT_LT(r.maxDelta, 0.4f) << "c1Rate sweep: click detected (maxDelta=" << r.maxDelta << ")";
  EXPECT_GT(r.rms, 0.01f) << "c1Rate sweep: wet is silent";
  std::cout << "  [sweep c1Rate] maxDelta=" << r.maxDelta << " rms=" << r.rms << std::endl;
}

TEST(JuneChorusSweepTest, C2Rate) {
  JuneChorus::Params base;
  base.chorus1Enable = 1.0;
  base.chorus2Enable = 1.0;  // voice 2 on so its rate matters

  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) { SWEEP_C2_RATE(p, v); });
  EXPECT_TRUE(r.allFinite) << "c2Rate sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 4.0f) << "c2Rate sweep exceeded sanity bound (runaway)";
  EXPECT_LT(r.maxDelta, 0.4f) << "c2Rate sweep: click detected (maxDelta=" << r.maxDelta << ")";
  EXPECT_GT(r.rms, 0.01f) << "c2Rate sweep: wet is silent";
  std::cout << "  [sweep c2Rate] maxDelta=" << r.maxDelta << " rms=" << r.rms << " maxAbs=" << r.maxAbs << std::endl;
}

TEST(JuneChorusSweepTest, Depth) {
  JuneChorus::Params base;
  base.chorus1Enable = 1.0;
  base.chorus2Enable = 0.0;

  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) { SWEEP_DEPTH(p, v); });
  EXPECT_TRUE(r.allFinite) << "depth sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 1.0f) << "depth sweep exceeded [-1,1]";
  EXPECT_LT(r.maxDelta, 0.4f) << "depth sweep: click detected (maxDelta=" << r.maxDelta << ")";
  EXPECT_GT(r.rms, 0.01f) << "depth sweep: wet is silent";
  std::cout << "  [sweep depth] maxDelta=" << r.maxDelta << " rms=" << r.rms << std::endl;
}

TEST(JuneChorusSweepTest, Time) {
  JuneChorus::Params base;
  base.chorus1Enable = 1.0;
  base.chorus2Enable = 0.0;

  // The old shared Time knob now drives both per-voice times.
  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) {
    SWEEP_C1_TIME(p, v);
    SWEEP_C2_TIME(p, v);
  });
  EXPECT_TRUE(r.allFinite) << "time sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 1.0f) << "time sweep exceeded [-1,1]";
  EXPECT_LT(r.maxDelta, 0.4f) << "time sweep: click detected (maxDelta=" << r.maxDelta << ")";
  EXPECT_GT(r.rms, 0.01f) << "time sweep: wet is silent";
  std::cout << "  [sweep time] maxDelta=" << r.maxDelta << " rms=" << r.rms << std::endl;
}

TEST(JuneChorusSweepTest, Tone) {
  JuneChorus::Params base;
  base.chorus1Enable = 1.0;
  base.chorus2Enable = 0.0;

  // The old shared Tone knob now drives both per-voice tones.
  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) {
    SWEEP_C1_TONE(p, v);
    SWEEP_C2_TONE(p, v);
  });
  EXPECT_TRUE(r.allFinite) << "tone sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 1.0f) << "tone sweep exceeded [-1,1]";
  EXPECT_LT(r.maxDelta, 0.4f) << "tone sweep: click detected (maxDelta=" << r.maxDelta << ")";
  EXPECT_GT(r.rms, 0.01f) << "tone sweep: wet is silent";
  std::cout << "  [sweep tone] maxDelta=" << r.maxDelta << " rms=" << r.rms << std::endl;
}

TEST(JuneChorusSweepTest, Feedback) {
  JuneChorus::Params base;
  base.chorus1Enable = 1.0;
  base.chorus2Enable = 0.0;

  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) { SWEEP_FEEDBACK(p, v); });
  EXPECT_TRUE(r.allFinite) << "feedback sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 4.0f) << "feedback sweep exceeded sanity bound (runaway)";
  EXPECT_LT(r.maxDelta, 0.4f) << "feedback sweep: click detected (maxDelta=" << r.maxDelta << ")";
  EXPECT_GT(r.rms, 0.01f) << "feedback sweep: wet is silent";
  std::cout << "  [sweep feedback] maxDelta=" << r.maxDelta << " rms=" << r.rms << " maxAbs=" << r.maxAbs << std::endl;
}

TEST(JuneChorusSweepTest, Width) {
  JuneChorus::Params base;
  base.chorus1Enable = 1.0;
  base.chorus2Enable = 1.0;  // both voices on; width drives the house M/S side-gain on the 2ch wet (see JuneChorus.h) — the sweep proves the live knob stays click-free and bounded while it widens the render

  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) { SWEEP_WIDTH(p, v); });
  EXPECT_TRUE(r.allFinite) << "width sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 4.0f) << "width sweep exceeded sanity bound (runaway)";
  EXPECT_LT(r.maxDelta, 0.4f) << "width sweep: click detected (maxDelta=" << r.maxDelta << ")";
  EXPECT_GT(r.rms, 0.01f) << "width sweep: wet is silent";
  std::cout << "  [sweep width] maxDelta=" << r.maxDelta << " rms=" << r.rms << " maxAbs=" << r.maxAbs << std::endl;
}

// --- Stability: the modular-wrap regression ---------------------------------

// At depth=1.0 and time=1.0 the LFO can drive the read offset negative
// (modAmt = 0.6, pairCoef = -0.2, lfo * 0.6 + (-0.2) < 0 when lfo < 1/3).
// The old `while (readPos < 0) readPos += v.length;` only bounded the
// NEGATIVE direction; the POSITIVE overflow (readPos > v.length) was
// unbounded -> out-of-bounds vector read -> NaN -> permanent state corruption
// -> silence. This test feeds 300000 samples (enough for writePos to cycle
// through the full buffer many times) and asserts the output stays finite
// AND audible (the block is still producing audio, not dead).
TEST(JuneChorusStabilityTest, DoesNotDieAtExtremeDepthAndTime) {
  JuneChorus c;
  c.prepare(kFs);

  JuneChorus::Params p;
  p.chorus1Enable = 1.0;
  p.chorus2Enable = 0.0;
  p.depth = 1.0;  // worst case: modAmt = 0.6, pairCoef = -0.2
  p.c1Time = 1.0; // worst case: 18.14 ms base delay (max offset magnitude)
  p.c2Time = 1.0;
  c.setParams(p);

  const int totalSamples = 300000;
  const int finalWindow = 100000;

  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> out;
  out.reserve(totalSamples);

  int sampleCount = 0;
  while (sampleCount + kBlock <= totalSamples) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * (sampleCount + i) / kFs));
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
    sampleCount += kBlock;
  }

  // (a) Every output sample must be finite (no NaN/Inf).
  for (size_t i = 0; i < out.size(); ++i)
    EXPECT_TRUE(std::isfinite(out[i]))
        << "non-finite output at sample " << i;

  // (b) RMS over the final 100k samples must exceed 0.005 (the block is
  //     still producing audio; it did not go silent / die).
  double sumSq = 0.0;
  for (int i = static_cast<int>(out.size()) - finalWindow; i < static_cast<int>(out.size()); ++i)
    sumSq += static_cast<double>(out[static_cast<size_t>(i)]) *
             static_cast<double>(out[static_cast<size_t>(i)]);
  const float rms = static_cast<float>(std::sqrt(sumSq / finalWindow));
  std::cout << "  [stability extreme] final-100k RMS=" << rms << std::endl;
  EXPECT_GT(rms, 0.005f)
      << "output is silent at the final 100k samples -- the block died";
}

// --- Width knob / house M/S law ------------------------------------------------
//
// Lane law (JuneChorus.h + openwiki/systems/june-chorus.md, mirrors
// TapeEcho): a 2-channel buffer is the mono-chain mode -- the input is
// never routed or split; the channels' AVERAGE drives BOTH side voice
// pairs (the anti-phase LFO phase law) and the two WET outputs are
// combined with the house M/S law BbdChorus owns (M = (w0+w1)/2,
// S = (w0-w1)/2, out = M +- g*S, g = 2*width: 0 = mono, 0.5 =
// stock/unity, 1 = extended). Width decorrelates the wet only. On the 1ch
// lanes width is never read (the stereo-chain width is the two lanes' LFO
// phase offset). These tests pin that law.

namespace {

// Push a stereo signal through the JuneChorus engine in 512-sample blocks and
// return BOTH output channels (the width tests compare L and R separation).
std::pair<std::vector<float>, std::vector<float>>
tlPipeStereo(JuneChorus& c, const std::vector<float>& inL, const std::vector<float>& inR) {
  std::vector<float> outL, outR;
  outL.reserve(inL.size());
  outR.reserve(inR.size());
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= inL.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      buf.setSample(0, i, inL[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, inR[off + static_cast<size_t>(i)]);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      outL.push_back(buf.getSample(0, i));
      outR.push_back(buf.getSample(1, i));
    }
  }
  return {outL, outR};
}

// Render `in` through the engine as a ONE-channel buffer (a stereo-chain
// lane): the lane hint picks the L/R voice pair and the width knob is never
// read there. Returns the single output channel -- the per-side reference
// render the stock-width equivalence checks against.
std::vector<float> tlPipeMonoLane(JuneChorus& c, const std::vector<float>& in) {
  std::vector<float> out(in.size(), 0.0f);
  juce::AudioBuffer<float> buf(1, kBlock);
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
}

// Compute the RMS of |L - R| over a sample range (the stereo separation).
float sideRms(const std::vector<float>& L, const std::vector<float>& R, int start, int end) {
  double sumSq = 0.0;
  int n = 0;
  for (int i = start; i <= end && i < static_cast<int>(L.size()); ++i) {
    const float d = L[static_cast<size_t>(i)] - R[static_cast<size_t>(i)];
    sumSq += static_cast<double>(d) * static_cast<double>(d);
    ++n;
  }
  return n > 0 ? static_cast<float>(std::sqrt(sumSq / n)) : 0.0f;
}

}  // namespace

// width=0: the M/S side gain is g=0, so outL and outR are both the mid and
// are the SAME float -- an exact mono collapse (the side is scaled to zero,
// not removed upstream: the two voice pairs still run).
TEST(JuneChorusWidthTest, MonoAtZero) {
  JuneChorus c;
  c.prepare(kFs);
  JuneChorus::Params p;
  p.chorus1Enable = 1.0;
  p.chorus2Enable = 1.0;
  p.width = 0.0;
  c.setParams(p);

  const auto in = tlSine(300);
  auto [outL, outR] = tlPipeStereo(c, in, in);
  ASSERT_EQ(outL.size(), outR.size());
  ASSERT_GT(outL.size(), 4000u);

  const int start = 12 * kFs / 100;  // 120 ms (skip warm-up)
  const int end = static_cast<int>(outL.size()) - 1;
  const float sep = sideRms(outL, outR, start, end);
  std::cout << "  [width-mono] |L-R| RMS=" << sep << std::endl;
  EXPECT_LT(sep, 1e-6f) << "width=0 should produce mono (L==R)";
}

// width=0.5 (the default): g=1 -- the M/S combine is unity, so outL IS the
// side-0 (+1.0 phase law) render of the input and outR IS the side-1
// (-1.0 phase law) render (derived from 1ch lane passes; the width knob is
// never read there). Only the M/S combine's float rounding separates them
// (<= 1e-5). The stock image is real: the anti-phase voice pair
// decorrelates, so the side energy is positive. (This test pinned the
// Wave-1 mono render from when the width was inert.)
TEST(JuneChorusWidthTest, StockAtNoon) {
  JuneChorus c;
  c.prepare(kFs);
  JuneChorus::Params p;  // default width = 0.5 (stock)
  p.chorus1Enable = 1.0;
  p.chorus2Enable = 1.0;
  c.setParams(p);

  const auto in = tlSine(300);
  auto [outL, outR] = tlPipeStereo(c, in, in);
  ASSERT_EQ(outL.size(), outR.size());

  const int start = 12 * kFs / 100;  // 120 ms (skip warm-up)
  const int end = static_cast<int>(outL.size()) - 1;
  const float sep = sideRms(outL, outR, start, end);
  std::cout << "  [width-stock] |L-R| RMS=" << sep << std::endl;
  EXPECT_GT(sep, 1e-3f) << "the stock width produced a mono-ish wet";

  // outL === the side-0 render, outR === the side-1 render of the same
  // input (the 2ch wet is the two 1ch lane renders M/S-combined at unity).
  JuneChorus lane0;
  lane0.prepare(kFs);
  lane0.setParams(p);
  lane0.setLane(0);
  JuneChorus lane1;
  lane1.prepare(kFs);
  lane1.setParams(p);
  lane1.setLane(1);
  const auto side0 = tlPipeMonoLane(lane0, in);
  const auto side1 = tlPipeMonoLane(lane1, in);
  float dL = 0.0f, dR = 0.0f;
  for (size_t i = 0; i < outL.size(); ++i) {
    dL = std::max(dL, std::abs(outL[i] - side0[i]));
    dR = std::max(dR, std::abs(outR[i] - side1[i]));
  }
  std::cout << "  [width-stock] side-render dL=" << dL << " dR=" << dR << std::endl;
  EXPECT_LT(dL, 1e-5f)
      << "at stock, outL is not the side-0 (+1.0 phase) render of the input";
  EXPECT_LT(dR, 1e-5f)
      << "at stock, outR is not the side-1 (-1.0 phase) render of the input";
}

// The Width knob is LIVE on the 2ch wet: sweep 0..1 in 11 steps, fresh engine
// per step. The input is never split and width feeds no voice state, so the
// two side wets w0/w1 are IDENTICAL across renders -- outL-outR = 2*g*S is
// pointwise linear in g = 2*width. Hence: width 0 is an exact mono collapse
// (outL === outR bit-identical), the side energy is monotone non-decreasing
// in width, and width 1 carries exactly twice the L-R spread of width 0.5
// (the unity landmark of the house curve -- the same linearity pin
// BbdChorusTest.WidthCurve uses).
TEST(JuneChorusWidthTest, WidthKnobIsLive) {
  const auto in = tlSine(300);
  constexpr int kSteps = 11;
  std::vector<float> spread(static_cast<size_t>(kSteps), 0.0f);
  float prevSide = -1.0f;
  for (int step = 0; step < kSteps; ++step) {
    const double width =
        static_cast<double>(step) / static_cast<double>(kSteps - 1);
    JuneChorus c;
    c.prepare(kFs);
    JuneChorus::Params p;
    p.chorus1Enable = 1.0;
    p.chorus2Enable = 1.0;
    p.width = width;
    c.setParams(p);
    auto [outL, outR] = tlPipeStereo(c, in, in);
    ASSERT_EQ(outL.size(), outR.size());

    const int start = 12 * kFs / 100;  // 120 ms (skip warm-up)
    const int end = static_cast<int>(outL.size()) - 1;
    if (step == 0) {
      // width 0: exact mono collapse -- bit-identical channels. Checked
      // from the steady-state window: the width knob is smoothed (the
      // house 5 ms per-sample lag), so a fresh engine's first samples are
      // the deliberate knob-move transient, not a split.
      for (int i = start; i <= end; ++i)
        ASSERT_TRUE(outL[static_cast<size_t>(i)] == outR[static_cast<size_t>(i)])
            << "width 0 is not a mono collapse at i=" << i;
    }

    // Side energy: the RMS of (L-R)/2 over the steady-state window.
    double sumSq = 0.0;
    int n = 0;
    float sp = 0.0f;
    for (int i = start; i <= end; ++i) {
      const float d = outL[static_cast<size_t>(i)] - outR[static_cast<size_t>(i)];
      const float half = 0.5f * d;
      sumSq += static_cast<double>(half) * static_cast<double>(half);
      sp = std::max(sp, std::abs(d));
      ++n;
    }
    const float side = n > 0 ? static_cast<float>(std::sqrt(sumSq / n)) : 0.0f;
    spread[static_cast<size_t>(step)] = sp;
    std::cout << "  [width-live] width=" << width << " side=" << side
              << " spread=" << sp << std::endl;
    EXPECT_GE(side, prevSide - 1e-6f)
        << "side energy is not monotone non-decreasing at width " << width;
    prevSide = side;
  }

  // Landmarks (house law, BbdChorusTest.WidthCurve style): the stock width
  // (step 5 = 0.5) is a real image, extended (width 1) is wider, and the
  // spread is exactly linear through the unity point (2x spread at width 1
  // vs 0.5).
  EXPECT_GT(spread[5], 1e-3f) << "the stock width produced a mono-ish wet";
  EXPECT_GT(spread[10], spread[5]) << "width 1 is not wider than the 0.5 stock";
  std::cout << "  [width-live] stock-linearity spread05=" << spread[5]
            << " spread1=" << spread[10] << " 2x-diff="
            << std::abs(2.0 * spread[5] - spread[10]) << std::endl;
  EXPECT_LT(std::abs(2.0 * spread[5] - spread[10]), 1e-4)
      << "width 0.5 is not the exact unity (stock) point of the M/S curve";
}

// A long run at width=1: the output stays finite and bounded (no runaway).
TEST(JuneChorusWidthTest, NoInstability) {
  JuneChorus c;
  c.prepare(kFs);
  JuneChorus::Params p;
  p.chorus1Enable = 1.0;
  p.chorus2Enable = 1.0;
  p.width = 1.0;
  c.setParams(p);

  const int totalSamples = 100000;
  juce::AudioBuffer<float> buf(2, kBlock);
  float maxAbs = 0.0f;
  bool allFinite = true;

  for (int off = 0; off + kBlock <= totalSamples; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * (off + i) / kFs));
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      const float l = buf.getSample(0, i);
      const float r = buf.getSample(1, i);
      if (!std::isfinite(l) || !std::isfinite(r)) {
        allFinite = false;
        break;
      }
      maxAbs = std::max(maxAbs, std::max(std::abs(l), std::abs(r)));
    }
    if (!allFinite) break;
  }

  std::cout << "  [width-instability] maxAbs=" << maxAbs << " finite=" << allFinite << std::endl;
  EXPECT_TRUE(allFinite) << "width=1 produced NaN/Inf";
  EXPECT_LT(maxAbs, 10.0f) << "width=1 output is unbounded (runaway)";
}

// Input-average law on DIFFERING channel content (the P1 regression guard):
// the 2ch input is never routed or split.
// (a) at width=0 (g=0) an L!=R input renders mono AND bit-identically to the
//     (avg, avg) render -- the engine follows the channels' average;
// (b) an L-only vs an R-only input with the SAME average render
//     bit-identically at width>0 -- a per-channel engine would give two
//     different images (the pre-fix engine ran L and R through the
//     opposite-phase voice pairs and split the input);
// (c) at width>0 the render carries positive side energy -- the anti-phase
//     voice pair decorrelates the averaged input;
// (d) changing one channel changes the output (the average moved).
TEST(JuneChorusTest, StereoBufferFollowsTheAverageAndNeverSplits) {
  // 300 ms of two DIFFERENT tones (440 Hz on L, 583 Hz on R) -- a stereo
  // spread a split-input engine would have kept as an image.
  const int n = 48000 * 300 / 1000;
  std::vector<float> inL(n), inR(n), avg(n);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    inL[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * t));
    inR[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 583.0 * t));
    avg[static_cast<size_t>(i)] = 0.5f * (inL[static_cast<size_t>(i)] + inR[static_cast<size_t>(i)]);
  }

  auto renderSplit = [](const std::vector<float>& a, const std::vector<float>& b,
                        double width) {
    JuneChorus c;
    c.prepare(kFs);
    JuneChorus::Params p;
    p.chorus1Enable = 1.0;
    p.chorus2Enable = 1.0;
    p.width = width;
    c.setParams(p);
    return tlPipeStereo(c, a, b);
  };

  // (a): at width=0 the split render is mono AND equals the (avg, avg)
  // render -- the input-average law. The mono check runs from the
  // steady-state window: the width knob is smoothed (the house 5 ms
  // per-sample lag), so a fresh engine's first samples are the deliberate
  // knob-move transient. The (avg, avg) equality is exact over the whole
  // render (both engines share the identical width transient).
  auto [zeroL, zeroR] = renderSplit(inL, inR, 0.0);
  auto [avgL, avgR] = renderSplit(avg, avg, 0.0);
  ASSERT_EQ(zeroL.size(), zeroR.size());
  ASSERT_EQ(zeroL.size(), avgL.size());
  ASSERT_GT(zeroL.size(), 4000u);
  const int warmEnd = 12 * kFs / 100;  // 120 ms (skip the width transient)
  for (size_t i = 0; i < zeroL.size(); ++i) {
    if (static_cast<int>(i) >= warmEnd)
      ASSERT_TRUE(zeroL[i] == zeroR[i])
          << "the 2ch buffer split into a stereo image at i=" << i;
    ASSERT_TRUE(zeroL[i] == avgL[i] && zeroR[i] == avgR[i])
        << "the engine does not follow the channels' average at i=" << i;
  }

  // (b): L-only vs R-only with the same average (x/2) render identically at
  // width>0 -- whatever the width, the input is never split.
  const std::vector<float> x = tlSine(300);
  const std::vector<float> silence(static_cast<size_t>(n), 0.0f);
  auto [lonL, lonR] = renderSplit(x, silence, 0.8);
  auto [ronL, ronR] = renderSplit(silence, x, 0.8);
  ASSERT_EQ(lonL.size(), ronL.size());
  for (size_t i = 0; i < lonL.size(); ++i) {
    ASSERT_TRUE(lonL[i] == ronL[i] && lonR[i] == ronR[i])
        << "L-only vs R-only diverged at i=" << i << " -- the input was split";
  }

  // (c): at width>0 the render carries positive side energy (the anti-phase
  // voices decorrelate on the averaged input).
  auto [wideL, wideR] = renderSplit(inL, inR, 0.8);
  const int start = 12 * kFs / 100;  // 120 ms (skip warm-up)
  const float sep =
      sideRms(wideL, wideR, start, static_cast<int>(wideL.size()) - 1);
  std::cout << "  [lane-law] width 0.8 side RMS=" << sep << std::endl;
  EXPECT_GT(sep, 1e-4f) << "the width>0 render has no side energy";

  // (d): changing one channel changes the output (the average moved).
  auto [halfL, halfR] = renderSplit(inL, silence, 0.0);
  float maxDelta = 0.0f;
  for (size_t i = 0; i < zeroL.size(); ++i)
    maxDelta = std::max(maxDelta, std::abs(zeroL[i] - halfL[i]));
  std::cout << "  [lane-law] avg-response maxDelta=" << maxDelta << std::endl;
  EXPECT_GT(maxDelta, 1e-3f)
      << "the output ignored the changed channel -- not the average";
}

// JuneChorusLevelTest: per-voice level controls (c1Level/c2Level).
// Default 0.5 -> gain 1.0 (0 dB) = no behavior change.
// 0 -> mute; 1 -> +6 dB (gain 2.0).
namespace {

JuneChorus::Params tlLevelParams(double c1Level, double c2Level) {
  JuneChorus::Params p;
  p.chorus1Enable = 1.0;
  p.chorus2Enable = 1.0;
  p.chorus1Rate = 0.5;
  p.chorus2Rate = 0.83;
  p.c1Level = c1Level;
  p.c2Level = c2Level;
  return p;
}

}  // namespace

TEST(JuneChorusLevelTest, M1Muted) {
  // c1Level=0, c2Level=0.5, both voices enabled -> M1 contributes nothing.
  // Assert: c1Level=0 gives a finite non-NaN result, and changing c1Level
  // 0->1 changes the output (M1 is audible at level 1).
  JuneChorus a, b;
  a.prepare(kFs);
  b.prepare(kFs);
  a.setParams(tlLevelParams(0.0, 0.5));  // M1 muted
  b.setParams(tlLevelParams(1.0, 0.5));  // M1 at +6 dB
  const auto in = tlSine(200);
  const auto outMuted = tlPipe(a, in);
  const auto outAudible = tlPipe(b, in);
  // Finite + non-NaN at c1Level=0
  for (float x : outMuted)
    EXPECT_TRUE(std::isfinite(x)) << "c1Level=0 produced NaN/Inf";
  // Changing c1Level 0->1 must change the output
  float diff = 0.0f;
  for (size_t i = 0; i < outMuted.size(); ++i)
    diff = std::max(diff, std::abs(outMuted[static_cast<size_t>(i)] - outAudible[static_cast<size_t>(i)]));
  EXPECT_GT(diff, 1e-3f) << "c1Level 0->1 did not change the output (M1 not audible)";
}

TEST(JuneChorusLevelTest, BothMuted) {
  // c1Level=0, c2Level=0 -> both voices muted -> output is (near) silent.
  JuneChorus c;
  c.prepare(kFs);
  c.setParams(tlLevelParams(0.0, 0.0));
  c.reset();  // snap smoothed gains to targets (0) + clear delay lines
  const auto out = tlPipe(c, tlSine(200));
  // RMS ~ 0
  double sumSq = 0.0;
  for (float x : out) sumSq += static_cast<double>(x) * x;
  const double rms = std::sqrt(sumSq / static_cast<double>(out.size()));
  EXPECT_LT(rms, 1e-6) << "both voices muted but output RMS=" << rms;
}

TEST(JuneChorusLevelTest, NoInstabilityAtMax) {
  // c1Level=1, c2Level=1 (gain 2.0 each) -> process a long run, assert
  // output finite + bounded.
  JuneChorus c;
  c.prepare(kFs);
  c.setParams(tlLevelParams(1.0, 1.0));
  const int totalSamples = 100000;
  juce::AudioBuffer<float> buf(2, kBlock);
  float maxAbs = 0.0f;
  bool allFinite = true;
  for (int off = 0; off + kBlock <= totalSamples; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * (off + i) / kFs));
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      const float l = buf.getSample(0, i);
      const float r = buf.getSample(1, i);
      if (!std::isfinite(l) || !std::isfinite(r)) {
        allFinite = false;
        break;
      }
      maxAbs = std::max(maxAbs, std::max(std::abs(l), std::abs(r)));
    }
    if (!allFinite) break;
  }
  std::cout << "  [level-max] maxAbs=" << maxAbs << " finite=" << allFinite << std::endl;
  EXPECT_TRUE(allFinite) << "level=1 (gain 2.0) produced NaN/Inf";
  EXPECT_LT(maxAbs, 10.0f) << "level=1 (gain 2.0) output is unbounded (runaway)";
}

// --- Per-voice Time/Tone: M1 and M2 carry independent delay + cutoff ------
namespace {

// Both voices on (so the c2 params are live), with explicit per-voice
// time/tone. Rates at the stock 0.5 / 0.83 Hz.
JuneChorus::Params tlPerVoiceParams(double c1Time, double c2Time,
                                    double c1Tone, double c2Tone) {
  JuneChorus::Params p;
  p.chorus1Enable = 1.0;
  p.chorus2Enable = 1.0;
  p.chorus1Rate = 0.5;
  p.chorus2Rate = 0.83;
  p.c1Time = c1Time;
  p.c2Time = c2Time;
  p.c1Tone = c1Tone;
  p.c2Tone = c2Tone;
  return p;
}

}  // namespace

TEST(JuneChorusPerVoiceTest, IndependentTime) {
  // Only M1 enabled: the output depends on c1Time alone. Changing c1Time
  // must change the wet; changing c2Time (the disabled M2's delay) must not.
  const auto in = tlSine(200);
  JuneChorus a, b, c2a, c2b;
  a.prepare(kFs);
  b.prepare(kFs);
  c2a.prepare(kFs);
  c2b.prepare(kFs);
  JuneChorus::Params pA, pB, pCA, pCB;
  pA = tlPerVoiceParams(0.1, 0.5, 0.87, 0.87);
  pB = tlPerVoiceParams(0.9, 0.5, 0.87, 0.87);
  pCA = pA; pCA.chorus2Enable = 0.0;
  pCB = pB; pCB.chorus2Enable = 0.0;
  pCA.c2Time = 0.0;
  pCB.c2Time = 1.0;
  a.setParams(pCA);
  b.setParams(pCB);
  c2a.setParams(pCA);
  c2b.setParams(pCB);
  (void)c2a;
  (void)c2b;
  const auto oa = tlPipe(a, in);
  const auto ob = tlPipe(b, in);
  float diff = 0.0f;
  for (size_t i = 0; i < oa.size(); ++i)
    diff = std::max(diff, std::abs(oa[static_cast<size_t>(i)] - ob[static_cast<size_t>(i)]));
  EXPECT_GT(diff, 1e-3f) << "changing only c1Time did not change the output";

  // Independence: with M1 on / M2 off, c2Time 0 vs 1 leaves the output
  // untouched (the M2 voice is gated, so its delay target is inert).
  JuneChorus m1, m2;
  m1.prepare(kFs);
  m2.prepare(kFs);
  JuneChorus::Params q1, q2;
  q1 = tlPerVoiceParams(0.35, 0.0, 0.87, 0.87);
  q2 = tlPerVoiceParams(0.35, 1.0, 0.87, 0.87);
  q1.chorus2Enable = 0.0;
  q2.chorus2Enable = 0.0;
  m1.setParams(q1);
  m2.setParams(q2);
  const auto o1 = tlPipe(m1, in);
  const auto o2 = tlPipe(m2, in);
  float c2diff = 0.0f;
  for (size_t i = 0; i < o1.size(); ++i)
    c2diff = std::max(c2diff, std::abs(o1[static_cast<size_t>(i)] - o2[static_cast<size_t>(i)]));
  EXPECT_LT(c2diff, 1e-6f) << "changing only c2Time (M2 gated) changed the output";
}

TEST(JuneChorusPerVoiceTest, IndependentTone) {
  // Only M1 enabled: the output depends on c1Tone alone. Changing c1Tone
  // must change the wet; changing c2Tone (the disabled M2's cutoff) must not.
  const auto in = tlSine(200);
  JuneChorus a, b;
  a.prepare(kFs);
  b.prepare(kFs);
  JuneChorus::Params pA, pB;
  pA = tlPerVoiceParams(0.35, 0.35, 0.0, 0.87);
  pB = tlPerVoiceParams(0.35, 0.35, 1.0, 0.87);
  pA.chorus2Enable = 0.0;
  pB.chorus2Enable = 0.0;
  a.setParams(pA);
  b.setParams(pB);
  const auto oa = tlPipe(a, in);
  const auto ob = tlPipe(b, in);
  float diff = 0.0f;
  for (size_t i = 0; i < oa.size(); ++i)
    diff = std::max(diff, std::abs(oa[static_cast<size_t>(i)] - ob[static_cast<size_t>(i)]));
  EXPECT_GT(diff, 1e-3f) << "changing only c1Tone did not change the output";

  // Independence: with M1 on / M2 off, c2Tone 0 vs 1 leaves the output
  // untouched (the M2 voice is gated, so its cutoff target is inert).
  JuneChorus m1, m2;
  m1.prepare(kFs);
  m2.prepare(kFs);
  JuneChorus::Params q1, q2;
  q1 = tlPerVoiceParams(0.35, 0.35, 0.87, 0.0);
  q2 = tlPerVoiceParams(0.35, 0.35, 0.87, 1.0);
  q1.chorus2Enable = 0.0;
  q2.chorus2Enable = 0.0;
  m1.setParams(q1);
  m2.setParams(q2);
  const auto o1 = tlPipe(m1, in);
  const auto o2 = tlPipe(m2, in);
  float c2diff = 0.0f;
  for (size_t i = 0; i < o1.size(); ++i)
    c2diff = std::max(c2diff, std::abs(o1[static_cast<size_t>(i)] - o2[static_cast<size_t>(i)]));
  EXPECT_LT(c2diff, 1e-6f) << "changing only c2Tone (M2 gated) changed the output";
}

TEST(JuneChorusPerVoiceTest, NoInstability) {
  // c1Time = c2Time = 1.0 (max per-voice delay, 18.14 ms) with the tone
  // knobs at the 0/1 extremes: a long run must stay finite and bounded.
  JuneChorus c;
  c.prepare(kFs);
  JuneChorus::Params p;
  p.chorus1Enable = 1.0;
  p.chorus2Enable = 1.0;
  p.c1Time = 1.0;
  p.c2Time = 1.0;
  p.c1Tone = 0.0;
  p.c2Tone = 1.0;
  p.depth = 1.0;  // worst-case modulation depth on top
  c.setParams(p);

  const int totalSamples = 100000;
  juce::AudioBuffer<float> buf(2, kBlock);
  float maxAbs = 0.0f;
  bool allFinite = true;
  for (int off = 0; off + kBlock <= totalSamples; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * (off + i) / kFs));
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      const float l = buf.getSample(0, i);
      const float r = buf.getSample(1, i);
      if (!std::isfinite(l) || !std::isfinite(r)) {
        allFinite = false;
        break;
      }
      maxAbs = std::max(maxAbs, std::max(std::abs(l), std::abs(r)));
    }
    if (!allFinite) break;
  }
  std::cout << "  [per-voice-extremes] maxAbs=" << maxAbs << " finite=" << allFinite << std::endl;
  EXPECT_TRUE(allFinite) << "per-voice time/tone extremes produced NaN/Inf";
  EXPECT_LT(maxAbs, 10.0f) << "per-voice time/tone extremes output is unbounded (runaway)";
}
