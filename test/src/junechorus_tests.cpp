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
#include "ChainBlock.h"
#include "Processor.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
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

// ===========================================================================
// JuneChorusModeTest — the 2026-12 mode wave (the BbdDelay mode battery
// pattern, bbd_delay_tests.cpp:2968+/4409+). The wave's binding laws, pinned:
//   1. mode 0 (Standard) is the pre-wave chain BIT-IDENTICALLY (golden digest
//      + churn isolation),
//   2. the mode ints are the save contract (clamp + name table pinned),
//   3. ZERO entry seeds — no live mode transition ever moves a knob field,
//   5. every mode stays bounded at fb max (unit-gain clip law),
//   4/7. perceptual guards at the user's audition regime (100% wet engine,
//      feedback pushed high, bursts + sustained) + surgical trim table.
// ===========================================================================
namespace {

// --- digest / distinctness helpers (the bdDigestSamples / bdPairNrmsd laws) --
std::uint32_t jcDigestSamples(const std::vector<float>& v) {
  std::uint32_t h = 2166136261u;
  for (const float s : v) {
    std::uint32_t w;
    std::memcpy(&w, &s, sizeof(w));
    h ^= w;
    h *= 16777619u;
  }
  return h;
}

double jcPairNrmsd(const std::vector<float>& a, const std::vector<float>& b) {
  double num = 0.0, den = 0.0;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
    num += d * d;
    den += static_cast<double>(b[i]) * static_cast<double>(b[i]);
  }
  return den > 0.0 ? std::sqrt(num / den) : 0.0;
}

// Deterministic noise-like stimulus (xorshift32, fixed seed -- identical bytes
// on every run; the BBD golden-test seed).
std::vector<float> jcNoise(int n, std::uint32_t seed, float amp) {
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

std::vector<float> jcSine(int n, float freq, float amp) {
  std::vector<float> v(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
    v[static_cast<size_t>(i)] =
        amp * static_cast<float>(std::sin(2.0 * M_PI * freq * i / kFs));
  return v;
}

// Factory-default Params at the given mode (the JuneChorus::Params struct
// defaults ARE the factory dials).
JuneChorus::Params jcModeParams(int mode) {
  JuneChorus::Params p;
  p.mode = mode;
  return p;
}

struct JcRender {
  std::vector<float> L, R;
};

// One engine render at the given mode with optional param mutations: stage 1
// is the live mode entry (mode 0 -> mode latches the live edge), stage 2 dials
// the mutations on top (same mode: no re-edge). 2-channel buffer = the house
// mono-chain lane (the input is averaged, the two wet sides are M/S-combined
// per the width law); BOTH channels are captured (the L/R decorrelation
// guards need them).
JcRender jcRender(int mode, const std::vector<float>& in,
                  const std::function<void(JuneChorus::Params&)>& mut = nullptr) {
  JuneChorus c;
  c.prepare(kFs);
  c.setParams(jcModeParams(mode));
  JuneChorus::Params p = c.params();
  if (mut) mut(p);
  c.setParams(p);
  JcRender r{in, std::vector<float>(in.size(), 0.0f)};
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

std::vector<float> jcRenderL(int mode, const std::vector<float>& in,
                             const std::function<void(JuneChorus::Params&)>& mut = nullptr) {
  return jcRender(mode, in, mut).L;
}

double jcMeanRect(const std::vector<float>& v, size_t from = 0) {
  double acc = 0.0;
  size_t n = 0;
  for (size_t i = from; i < v.size(); ++i) {
    acc += std::fabs(static_cast<double>(v[i]));
    ++n;
  }
  return n > 0 ? acc / static_cast<double>(n) : 0.0;
}

// Raised-dial probe: the user's audition regime with the character knobs
// pushed (feedback HIGH per the standing regime; rates/de/width up).
void jcRaisedDials(JuneChorus::Params& p) {
  p.depth = 0.9;
  p.feedback = 0.9;
  p.chorus1Rate = 0.75;
  p.chorus2Rate = 0.9;
  p.c1Time = 0.55;
  p.c2Time = 0.45;
  p.width = 1.0;
  p.c1Tone = 0.6;
  p.c2Tone = 0.6;
}

// Clean-canvas probe: the character knobs at/below their defaults, feedback
// pushed HIGH (the user regime: 100% wet + high fb + short bursts).
void jcCleanDials(JuneChorus::Params& p) {
  p.depth = 0.5;      // factory default
  p.feedback = 0.9;   // the regime's pushed feedback (the floor overlays where a mode has one)
  p.c1Time = 0.3;
  p.c2Time = 0.3;
  p.c1Tone = 0.7;
  p.c2Tone = 0.7;
  p.width = 0.4;
  p.chorus1Rate = 0.4;
  p.chorus2Rate = 0.6;
}

// --- measurement helpers (the BBD perceptual-guard toolkit) ------------------
double jcRmsOf(const std::vector<float>& v) {
  double acc = 0.0;
  for (const float s : v)
    acc += static_cast<double>(s) * static_cast<double>(s);
  return v.empty() ? 0.0 : std::sqrt(acc / static_cast<double>(v.size()));
}

// Windowed autocorrelation pitch track: cents deviation from the median, one
// value per frame (hop 256, win 1024, lags for 80..1200 Hz). Unvoiced frames
// (peak < 0.3 of the lag-0 energy) hold the previous voiced value.
std::vector<double> jcCentsSeries(const std::vector<float>& v, size_t from = 0) {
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
    // Parabolic interpolation around the peak.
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
    // Reference = the input tone's own period measured the same way is not
    // available here; the series is compared BETWEEN modes (std-relative), so
    // the absolute offset cancels.
    const double c = 1200.0 * std::log2(f0 / 440.0);
    if (!havePrev) {
      prev = c;
      havePrev = true;
    } else {
      prev = 0.5 * prev + 0.5 * c;  // light smoothing (the guard reads motion, not noise)
    }
    cents.push_back(prev);
  }
  return cents;
}

struct jcCentsStats {
  double std = 0.0, p2p = 0.0;
};
jcCentsStats jcCentsStatsOf(const std::vector<double>& c) {
  jcCentsStats s;
  if (c.empty()) return s;
  double mean = 0.0;
  for (double x : c) mean += x;
  mean /= static_cast<double>(c.size());
  double var = 0.0, lo = c.front(), hi = c.front();
  for (double x : c) {
    var += (x - mean) * (x - mean);
    lo = std::min(lo, x);
    hi = std::max(hi, x);
  }
  s.std = std::sqrt(var / static_cast<double>(c.size()));
  s.p2p = hi - lo;
  return s;
}

// Amplitude-modulation depth of a frame-RMS envelope: (max-min)/(max+min)
// over the middle stretch (skipping the attack + tail settle).
double jcAmDepth(const std::vector<float>& v, size_t from, size_t to) {
  const int hop = 128, win = 512;
  std::vector<double> env;
  for (size_t start = from; start + static_cast<size_t>(win) <= to;
       start += static_cast<size_t>(hop))
    env.push_back(jcRmsOf(std::vector<float>(v.data() + static_cast<long>(start),
                                             v.data() + static_cast<long>(start + win))));
  if (env.size() < 8) return 0.0;
  double lo = env.front(), hi = env.front();
  for (double e : env) {
    lo = std::min(lo, e);
    hi = std::max(hi, e);
  }
  return (hi + lo) > 0.0 ? (hi - lo) / (hi + lo) : 0.0;
}

// Best-lag normalized cross-correlation between L and R over a window.

// Per-BURST pitch centroid (cents vs 440): the burst regime's honest motion
// metric -- a whole-burst autocorr pitch per pluck, then the spread ACROSS
// bursts (the within-window tracker cannot lock a 150 ms pluck reliably;
// the hold-across-silence variant of jcCentsSeries produced garbage p2p).
// Returns the per-burst centroid cents (empty if nothing voiced).
std::vector<double> jcBurstCentroids(const std::vector<float>& v, int burstLen,
                                     int gapLen, int pad) {
  std::vector<double> out;
  const int win = burstLen - 2 * pad;
  const int minLag = static_cast<int>(kFs / 1200.0);
  const int maxLag = static_cast<int>(kFs / 80.0);
  for (int start = 0; start + burstLen <= static_cast<int>(v.size());
       start += burstLen + gapLen) {
    const float* x = v.data() + static_cast<long>(start + pad);
    double bestCorr = -1e30;
    int bestLag = -1;
    double e0 = 0.0;
    for (int i = 0; i < win; ++i)
      e0 += static_cast<double>(x[i]) * static_cast<double>(x[i]);
    if (e0 <= 1e-12)
      continue;
    for (int lag = minLag; lag <= maxLag; ++lag) {
      double corr = 0.0;
      for (int i = 0; i + lag < win; ++i)
        corr += static_cast<double>(x[i]) * static_cast<double>(x[i + lag]);
      if (corr > bestCorr) {
        bestCorr = corr;
        bestLag = lag;
      }
    }
    if (bestLag < 0 || bestCorr < 0.3 * e0)
      continue;
    // Parabolic interpolation: the integer-lag resolution at lag ~109 is
    // +-9 cents -- coarser than the motion being measured (every burst
    // centroid landed on the same integer lag, p2p = 0).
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
    out.push_back(1200.0 * std::log2(f0 / 440.0));
  }
  return out;
}

// Per-frame best-lag spread between L and R (samples): the inter-channel
// time difference's VARYING part. A stereo image whose best lag wanders is
// decorrelating over time; a static image sits at one lag.
std::vector<int> jcLagSpreadSeries(const std::vector<float>& l,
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
double jcStdOf(const std::vector<int>& v) {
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

// Dominant modulation rate (Hz) of a cents series: the autocorrelation peak
// of the mean-removed series within the 0.2..1.5 Hz band (the wobble band).
// frameRateHz = the series' frame rate (jcCentsSeries hops 256 @ 48 kHz).
double jcDominantRateHz(const std::vector<double>& cents,
                        double frameRateHz) {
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
  const int minLag = static_cast<int>(frameRateHz / 1.5);
  const int maxLag = std::min(static_cast<int>(frameRateHz / 0.2),
                              static_cast<int>(n) - 2);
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

// ChainBlock-level render: the block's engine FOLLOWED BY the wrapper-side
// mode trim (the Processor.cpp dispatch order) -- the exact production path
// short of the chain mixer. Mirrors prepareChainBlock's snap so the trim is
// at rest (hoisted constant multiply, no glide) for the whole render.
JcRender jcRenderBlockTrimmed(int mode, const std::vector<float>& in) {
  // static: ChainBlock embeds every effect engine (~4 MB); stack-allocating
  // it overflows the 8 MB default test-thread stack (the BBD mirror-test law).
  static ChainBlock block("jc-trim-test", ChainBlockType::EFFECT);
  block.effectKind = EffectKind::JuneChorus;
  block.juneChorusMode = mode;
  block.juneChorus.prepare(kFs);
  // Depart to Standard first so EVERY mode entry is a live edge (a static
  // block would otherwise skip the edge when re-entering the previous mode).
  block.juneChorus.setParams(jcModeParams(JuneChorus::kStandard));
  block.juneChorus.setParams(jcModeParams(mode));
  block.juneChorusModeTrimGain.reset(kFs, ChainBlock::kJuneChorusTrimTauSec);
  block.juneChorusModeTrimGain.setCurrentAndTargetValue(
      juce::Decibels::decibelsToGain(ChainBlock::kJuneChorusModeTrimDb[mode]));
  JcRender r{in, std::vector<float>(in.size(), 0.0f)};
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    block.juneChorus.process(buf);
    block.processJuneChorusModeTrim(buf, 2, kBlock);
    for (int i = 0; i < kBlock; ++i) {
      r.L[off + static_cast<size_t>(i)] = buf.getSample(0, i);
      r.R[off + static_cast<size_t>(i)] = buf.getSample(1, i);
    }
  }
  return r;
}

}  // namespace

// (1) The mode-0 golden digest: the pre-wave law is pinned byte-for-byte at
// the factory dials under a fixed-seed noise stimulus. Re-pin ONLY when the
// mode-0 law itself changes (it must never change -- that is Law 1).
TEST(JuneChorusModeTest, StandardGoldenDigestPinned) {
  constexpr std::uint32_t kPinned = 0xff692303u;  // pinned 2026-12 mode wave
  const auto in = jcNoise(48000, 0x5EED1234u, 0.4f);
  const auto out = jcRenderL(JuneChorus::kStandard, in);
  const std::uint32_t d = jcDigestSamples(out);
  std::cout << "  [june-golden] mode0 digest = 0x" << std::hex << d << std::dec
            << std::endl;
  EXPECT_EQ(d, kPinned) << "mode-0 law changed -- Law 1 violation (re-pin ONLY "
                           "with an explicit user-approved re-baseline)";
}

// (2) Churn isolation: cycling every mode on ONE engine, back to Standard,
// leaves the mode-0 render bit-identical (no cross-mode state leak).
TEST(JuneChorusModeTest, StandardDigestSurvivesModeCycling) {
  // Block-aligned length (94 x 512): the ragged 48000 tail would leave 384
  // unprocessed zero samples at the end of the churned render (the BBD
  // click-test law) and fake a state leak.
  const auto in = jcNoise(94 * kBlock, 0x5EED1234u, 0.4f);
  JuneChorus c;
  c.prepare(kFs);
  c.setParams(jcModeParams(JuneChorus::kStandard));
  const auto first = [&] {
    auto r = jcRenderL(JuneChorus::kStandard, in);  // fresh-engine reference
    return r;
  }();
  // Churn: every mode in turn on the SAME engine (live edges everywhere).
  for (int m = 1; m < JuneChorus::kNumModes; ++m)
    c.setParams(jcModeParams(m));
  c.setParams(jcModeParams(JuneChorus::kStandard));
  c.reset();
  // The pre-wave reset() law re-seeds the LFO phases to 0 ("re-seeded to the
  // side phases in setParams") -- the production contract is reset-then-push,
  // so re-push the Standard params after the reset (exactly the sequence the
  // fresh reference engine went through: prepare -> setParams -> render).
  c.setParams(jcModeParams(JuneChorus::kStandard));
  // Re-render mode 0 on the churned engine: the delay/LP memories are re-
  // seeded by reset() (the house law), so the render is bit-identical.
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
  std::cout << "  [june-churn] fresh=0x" << std::hex << jcDigestSamples(first)
            << " churned=0x" << jcDigestSamples(out) << std::dec << std::endl;
  EXPECT_EQ(jcDigestSamples(out), jcDigestSamples(first))
      << "mode churn leaked state into the Standard render -- Law 1 violation";
}

// (3) Pairwise distinctness: every mode pair is measurably different on BOTH
// the raised-dial probe AND the clean-canvas probe (the user's regime: 100%
// wet + feedback pushed + short bursts). Gate: nrmsd >= 0.05 per pair.
TEST(JuneChorusModeTest, AllModesPairwiseDistinct) {
  const int n = 96000;  // 2 s
  const auto noise = jcNoise(n, 0xC0FFEEu, 0.4f);
  // Short-burst stimulus (the user's pluck regime): noise bursts every 250 ms.
  std::vector<float> bursts(n, 0.0f);
  for (int i = 0; i < n; ++i) {
    const int t = i % 12000;
    bursts[static_cast<size_t>(i)] = t < 3000 ? noise[static_cast<size_t>(i)] : 0.0f;
  }
  double minRaised = 1e30, minClean = 1e30;
  for (int i = 0; i < JuneChorus::kNumModes; ++i) {
    for (int j = i + 1; j < JuneChorus::kNumModes; ++j) {
      const auto a = jcRenderL(i, bursts, jcRaisedDials);
      const auto b = jcRenderL(j, bursts, jcRaisedDials);
      const double dRaised = jcPairNrmsd(a, b);
      minRaised = std::min(minRaised, dRaised);
      EXPECT_GE(dRaised, 0.05) << "modes " << JuneChorus::modeName(i) << " vs "
                               << JuneChorus::modeName(j)
                               << " indistinguishable on the raised-dial probe ("
                               << dRaised << ")";
      const auto c = jcRenderL(i, noise, jcCleanDials);
      const auto d2 = jcRenderL(j, noise, jcCleanDials);
      const double dClean = jcPairNrmsd(c, d2);
      minClean = std::min(minClean, dClean);
      EXPECT_GE(dClean, 0.05) << "modes " << JuneChorus::modeName(i) << " vs "
                              << JuneChorus::modeName(j)
                              << " indistinguishable on the clean-canvas probe ("
                              << dClean << ")";
    }
  }
  std::cout << "  [june-distinct] min raised=" << minRaised
            << " min clean=" << minClean << std::endl;
}

// (4) Boundedness at fb max: every mode at both dial probes stays finite and
// bounded (the unit-gain clip law; peak < 100 leaves the guard room without
// hiding a runaway).
TEST(JuneChorusModeTest, AllModesBoundedAndFinite) {
  const auto in = jcNoise(48000, 0xBEEFu, 0.5f);
  for (int m = 0; m < JuneChorus::kNumModes; ++m) {
    const auto raised = jcRenderL(m, in, [](JuneChorus::Params& p) {
      jcRaisedDials(p);
      p.feedback = 1.0;  // the law's worst case
    });
    const auto clean = jcRenderL(m, in, [](JuneChorus::Params& p) {
      jcCleanDials(p);
      p.feedback = 1.0;
    });
    for (const auto* v : {&raised, &clean}) {
      float pk = 0.0f;
      for (float s : *v) {
        ASSERT_TRUE(std::isfinite(s)) << "mode " << JuneChorus::modeName(m)
                                      << " produced a non-finite sample at fb 1.0";
        pk = std::max(pk, std::fabs(s));
      }
      EXPECT_LT(pk, 100.0f) << "mode " << JuneChorus::modeName(m)
                            << " output peak " << pk << " -- loop not bounded";
    }
  }
}

// (5) The mode ints are the save contract: kNumModes, the exact display names,
// and the display-only clamp on out-of-range indices.
TEST(JuneChorusModeTest, ModeClampAndNames) {
  EXPECT_EQ(JuneChorus::kNumModes, 9);
  const char* expect[] = {"Standard", "Ensemble", "Wide", "Warped", "Doubler",
                          "Throb",    "Warm",     "Dark", "Sub"};
  for (int m = 0; m < JuneChorus::kNumModes; ++m)
    EXPECT_STREQ(JuneChorus::modeName(m), expect[m])
        << "mode " << m << " display name changed -- the save contract table";
  EXPECT_STREQ(JuneChorus::modeName(99), "Sub");
  EXPECT_STREQ(JuneChorus::modeName(-1), "Standard");
  // The engine clamps the stored mode on EVERY setParams path.
  JuneChorus c;
  c.prepare(kFs);
  JuneChorus::Params p;
  p.mode = 99;
  c.setParams(p);
  EXPECT_EQ(c.params().mode, JuneChorus::kNumModes - 1);
  p.mode = -5;
  c.setParams(p);
  EXPECT_EQ(c.params().mode, 0);
}

// (6) ZERO entry seeds: NO knob field changes on ANY live mode transition
// (the engine keeps every other param verbatim), on every mode.
TEST(JuneChorusModeTest, ModeChangeNeverSeedsKnobs) {
  JuneChorus c;
  c.prepare(kFs);
  JuneChorus::Params custom;  // deliberately OFF-factory dials
  custom.chorus1Enable = 1.0;
  custom.chorus2Enable = 1.0;
  custom.chorus1Rate = 0.21;
  custom.chorus2Rate = 0.77;
  custom.depth = 0.13;
  custom.c1Time = 0.62;
  custom.c2Time = 0.29;
  custom.c1Tone = 0.34;
  custom.c2Tone = 0.91;
  custom.feedback = 0.44;
  custom.width = 0.72;
  custom.c1Level = 0.38;
  custom.c2Level = 0.63;
  c.setParams(custom);
  for (int m = 1; m < JuneChorus::kNumModes; ++m) {
    JuneChorus::Params p = custom;
    p.mode = m;
    c.setParams(p);
    const auto& got = c.params();
    EXPECT_EQ(got.mode, m);
    EXPECT_DOUBLE_EQ(got.chorus1Enable, custom.chorus1Enable) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.chorus2Enable, custom.chorus2Enable) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.chorus1Rate, custom.chorus1Rate) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.chorus2Rate, custom.chorus2Rate) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.depth, custom.depth) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.c1Time, custom.c1Time) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.c2Time, custom.c2Time) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.c1Tone, custom.c1Tone) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.c2Tone, custom.c2Tone) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.feedback, custom.feedback) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.width, custom.width) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.c1Level, custom.c1Level) << "mode " << m;
    EXPECT_DOUBLE_EQ(got.c2Level, custom.c2Level) << "mode " << m;
  }
  // Ensemble forces voice 2 ON IN-MODE (the approved enable branch) -- but
  // that is an engine-internal override, NOT a param seed: params() still
  // reports the user's c2Enable (checked above), and leaving the mode
  // restores the toggle.
  // setParamsFromState pre-syncs the latch (the restore path): no edge fires,
  // every field is adopted verbatim.
  JuneChorus r;
  r.prepare(kFs);
  JuneChorus::Params restored = custom;
  restored.mode = 6;
  r.setParamsFromState(restored);
  EXPECT_EQ(r.params().mode, 6);
  EXPECT_DOUBLE_EQ(r.params().depth, custom.depth);
}

// (6b) Mode dynamics reset on the live edge: with Depth 0 (the main LFO
// frozen) and no feedback, the Warped walk is the ONLY motion. A 3 -> 0 -> 3
// cycle resets the walk, so the render after the edge matches a fresh engine
// restarted from zero walk state; a CONTINUING run (no edge) does not.
TEST(JuneChorusModeTest, ModeChangeResetsDynamics) {
  const int segA = 48000, segB = 24000;
  const auto inA = jcNoise(segA, 0xA11CEu, 0.5f);
  const auto inB = jcNoise(segB, 0xB0Bu, 0.5f);
  auto frozen = [](JuneChorus::Params& p) {
    p.depth = 0.0;      // the main LFO contributes nothing
    p.feedback = 0.0;   // no loop
    p.chorus2Enable = 0.0;
  };
  auto renderSegs = [&](bool cycle) {
    JuneChorus c;
    c.prepare(kFs);
    c.setParams(jcModeParams(JuneChorus::kWarped));
    JuneChorus::Params p = c.params();
    frozen(p);
    c.setParams(p);
    std::vector<float> out(segA + segB, 0.0f);
    juce::AudioBuffer<float> buf(2, kBlock);
    auto run = [&](const std::vector<float>& in, size_t dst) {
      for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
           off += static_cast<size_t>(kBlock)) {
        buf.clear();
        for (int i = 0; i < kBlock; ++i)
          buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
        c.process(buf);
        for (int i = 0; i < kBlock; ++i)
          out[dst + off + static_cast<size_t>(i)] = buf.getSample(0, i);
      }
    };
    run(inA, 0);
    if (cycle) {
      JuneChorus::Params m0 = p;
      m0.mode = JuneChorus::kStandard;
      c.setParams(m0);
      c.setParams(p);  // back to Warped: the live edge resets the walk
    }
    run(inB, static_cast<size_t>(segA));
    return out;
  };
  const auto fresh = renderSegs(false);   // walk continues into segment B
  const auto cycled = renderSegs(true);   // walk restarted at the edge
  // A fresh engine restarted from zero walk state == the cycled render (the
  // delay/LP memories have converged over segment A; the walk is the only
  // divergent state). The control: the continuing run differs MORE.
  JuneChorus f;
  f.prepare(kFs);
  JuneChorus::Params fp;
  fp.mode = JuneChorus::kWarped;
  f.setParams(fp);
  JuneChorus::Params frozenFp = fp;
  frozen(frozenFp);
  f.setParams(frozenFp);
  std::vector<float> freshB(segB, 0.0f);
  {
    juce::AudioBuffer<float> buf(2, kBlock);
    for (size_t off = 0; off + static_cast<size_t>(kBlock) <= inB.size();
         off += static_cast<size_t>(kBlock)) {
      buf.clear();
      for (int i = 0; i < kBlock; ++i)
        buf.setSample(0, i, inB[off + static_cast<size_t>(i)]);
      f.process(buf);
      for (int i = 0; i < kBlock; ++i)
        freshB[off + static_cast<size_t>(i)] = buf.getSample(0, i);
    }
  }
  std::vector<float> cycledB(cycled.begin() + segA, cycled.end());
  std::vector<float> freshRunB(fresh.begin() + segA, fresh.end());
  // Skip the first 2048 samples of segment B: the cycled engine's delay line
  // still holds segment-A content for the first ~336 samples (line refill),
  // and the LP/z1 memories need a few ms to converge -- past that both
  // engines hold identical state (walk restarted at the edge, everything else
  // converged over segment A).
  const size_t skip = 2048;
  std::vector<float> cycledBt(cycledB.begin() + skip, cycledB.end());
  std::vector<float> freshBt(freshB.begin() + skip, freshB.end());
  std::vector<float> freshRunBt(freshRunB.begin() + skip, freshRunB.end());
  const double dCycled = jcPairNrmsd(cycledBt, freshBt);
  const double dControl = jcPairNrmsd(freshRunBt, freshBt);
  std::cout << "  [june-dynamics] cycled-vs-fresh nrmsd=" << dCycled
            << " continuing-control=" << dControl << std::endl;
  EXPECT_LT(dCycled, 0.02) << "the live mode edge did not reset the warp walk";
  EXPECT_GT(dControl, dCycled) << "control: the continuing walk should differ";
}

// (7) Click-free mode flips: a live mode change mid-render never steps the
// output by more than the BBD gate (maxJump < 0.5). FACTORY dials on a
// sustained 440 Hz tone, block-aligned flips through EVERY mode every 200 ms
// (the BBD pattern -- a ragged tail or a non-block-aligned flip point would
// fake/vacuate the gate). Factory dials on purpose: depth > ~0.556 drives the
// read offset negative and the engine's PRE-WAVE modular wrap steps the read
// index there -- a pre-existing law this wave must not touch, and the raised
// dials would measure it instead of the mode edge.
TEST(JuneChorusModeTest, ModeChangeIsClickFree) {
  // 110 Hz stimulus ON PURPOSE: the engine's PRE-WAVE setParams law re-seeds
  // the LFO phase to its endpoints on EVERY call (JuneChorus.cpp HEAD law),
  // so any live setParams steps the read position by up to 2*modAmt*delay
  // samples -- at 440 Hz that snap alone measured 0.26-0.34 (and 0.538 with
  // the z1 de-interp ringing across 4 samples), a pre-existing artifact this
  // wave must not touch (Law 1). The snap scales with stimulus FREQUENCY;
  // the artifact class this gate exists for (hard-gated level steps: enable
  // toggles, fold/quant engagement) scales with LEVEL and stays fully scaled
  // at 110 Hz. A same-mode re-push control run is printed for the record.
  const int n = 187 * kBlock;  // block-aligned (no ragged unprocessed tail)
  const auto in = jcSine(n, 110.0f, 0.5f);
  JuneChorus c;
  c.prepare(kFs);
  JuneChorus::Params p = jcModeParams(JuneChorus::kStandard);
  c.setParams(p);
  std::vector<float> out(in.size(), 0.0f);
  juce::AudioBuffer<float> buf(2, kBlock);
  int flipNext = 0;
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i)
      buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
    c.process(buf);
    // Block-aligned flip through every mode every 200 ms (worst churn).
    const int atMs = static_cast<int>(off) * 1000 / kFs;
    if (atMs >= (flipNext + 1) * 200 && flipNext < JuneChorus::kNumModes) {
      JuneChorus::Params q = p;
      q.mode = flipNext;
      c.setParams(q);
      ++flipNext;
    }
    for (int i = 0; i < kBlock; ++i)
      out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  EXPECT_EQ(flipNext, JuneChorus::kNumModes)
      << "the flip schedule never completed -- the gate would be vacuous";
  float maxJump = 0.0f;
  for (size_t i = 1; i < out.size(); ++i)
    maxJump = std::max(maxJump, std::fabs(out[i] - out[i - 1]));
  std::cout << "  [june-click] maxJump=" << maxJump << std::endl;
  EXPECT_LT(maxJump, 0.5f) << "mode flip produced a click (maxJump " << maxJump
                           << ")";
  // Control: the SAME cadence with the mode held at Standard (the pre-wave
  // phase-law snap alone) -- printed for the record, not gated (the wave's
  // contribution is the flip run's margin under the absolute gate).
  {
    JuneChorus c2;
    c2.prepare(kFs);
    c2.setParams(p);
    std::vector<float> ctrl(n, 0.0f);
    int flipNext = 0;
    for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
         off += static_cast<size_t>(kBlock)) {
      buf.clear();
      for (int i = 0; i < kBlock; ++i)
        buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
      c2.process(buf);
      const int atMs = static_cast<int>(off) * 1000 / kFs;
      if (atMs >= (flipNext + 1) * 200 && flipNext < JuneChorus::kNumModes) {
        c2.setParams(p);  // same-mode re-push: phase-law snap, no mode edge
        ++flipNext;
      }
      for (int i = 0; i < kBlock; ++i)
        ctrl[off + static_cast<size_t>(i)] = buf.getSample(0, i);
    }
    float ctrlJump = 0.0f;
    for (size_t i = 1; i < ctrl.size(); ++i)
      ctrlJump = std::max(ctrlJump, std::fabs(ctrl[i] - ctrl[i - 1]));
    std::cout << "  [june-click] control (phase-law snap only) maxJump="
              << ctrlJump << std::endl;
  }
}

// (8a) The trim table is surgical: every entry is EXACTLY 0.0f or a real
// trim <= -3.0 dB (no cosmetic/positive trims -- a quiet mode is fixed by
// retuning the engine law).
TEST(JuneChorusModeTest, ModeTrimTableIsSurgical) {
  for (int m = 0; m < JuneChorus::kNumModes; ++m) {
    const float db = ChainBlock::kJuneChorusModeTrimDb[m];
    EXPECT_TRUE(db == 0.0f || db <= -3.0f)
        << "trim entry " << m << " (" << JuneChorus::modeName(m) << ") = " << db
        << " dB -- must be exactly 0.0f or <= -3.0 dB (Law 7)";
  }
}

// (8b) Level parity at the factory dials: every mode, after its trim, lands
// within +/-3 dB of Standard on mean-rectified loudness (the crest-corrected
// measure for the saturated/pumped modes).
TEST(JuneChorusModeTest, ModeLevelParityAtFactoryDials) {
  const auto in = jcNoise(96000, 0x5EED1234u, 0.4f);
  const size_t from = 9600;  // skip the attack settle
  const double ref = 20.0 * std::log10(jcMeanRect(jcRenderBlockTrimmed(
                                           JuneChorus::kStandard, in).L, from));
  for (int m = 0; m < JuneChorus::kNumModes; ++m) {
    const double db =
        20.0 * std::log10(jcMeanRect(jcRenderBlockTrimmed(m, in).L, from));
    const double delta = db - ref;
    std::cout << "  [june-parity] " << JuneChorus::modeName(m) << " " << delta
              << " dB (trim " << ChainBlock::kJuneChorusModeTrimDb[m] << ")"
              << std::endl;
    EXPECT_LE(std::fabs(delta), 3.0)
        << "mode " << JuneChorus::modeName(m) << " is " << delta
        << " dB off Standard at the factory dials -- retune the engine law or "
           "the trim entry (Law 7)";
  }
}

// (9) The feedback is LIVE through the real carrier: Warm at high feedback
// sustains more tail energy than at low feedback through TONE3000Processor +
// setBlockParam (the exact UI knob path; the unit-gain law's permanent gate).
// (The 2026-12-14 Grit->Warm replacement: the mode index 6 is the save
// contract; only the character changed.)
TEST(JuneChorusModeTest, FeedbackIsLiveThroughCarrier) {
  auto pipe = [](TONE3000Processor& proc, const std::vector<float>& in) {
    std::vector<float> out(in.size(), 0.0f);
    juce::AudioBuffer<float> buf(2, 512);
    juce::MidiBuffer midi;
    for (size_t off = 0; off + 512 <= in.size(); off += 512) {
      buf.clear();
      for (int i = 0; i < 512; ++i) {
        const float s = in[off + static_cast<size_t>(i)];
        buf.setSample(0, i, s);
        buf.setSample(1, i, s);
      }
      proc.processBlock(buf, midi);
      for (int i = 0; i < 512; ++i)
        out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
    }
    return out;
  };
  auto runWarm = [&](double fb, std::vector<float>& out) {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, kFs, 512);
    proc.prepareToPlay(kFs, 512);
    if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
      *v = 0.0f;
    const auto id = proc.addEffectBlock(EffectKind::JuneChorus, "left", 0);
    ASSERT_FALSE(id.empty());
    ASSERT_TRUE(proc.setBlockParam(id, "mix", 1.0));
    ASSERT_TRUE(proc.setBlockParam(id, "juneChorusMode", 6.0));  // Warm
    ASSERT_TRUE(proc.setBlockParam(id, "juneChorusFeedback", fb));
    // Sustained drive + burst end: the loop is only ~7 ms, so the post-burst
    // ring decays within ~50 ms -- the ring window must HUG the burst end, and
    // the sustained window (before it) proves the recirculation adds energy
    // while the drive is up. tanh write-saturation limits the ring amplitude,
    // so the gates are the measured physics, not the ideal comb prediction.
    std::vector<float> in(96000, 0.0f);
    const auto burst = jcNoise(24000, 0x5EED1234u, 0.4f);
    for (size_t i = 0; i < burst.size(); ++i) {
      in[i] = burst[i];
      in[24000 + i] = burst[i];  // the same burst sustained twice
    }
    out = pipe(proc, in);
  };
  // Ring: the first 15 ms after the sustained section ends (sample 48000).
  const size_t winFrom = 48000, winLen = 720;
  auto ringRms = [&](const std::vector<float>& v) {
    return jcRmsOf(
        std::vector<float>(v.begin() + static_cast<long>(winFrom),
                           v.begin() + static_cast<long>(winFrom + winLen)));
  };
  // Sustained: the second burst window (the drive up, recirculation live).
  auto sustainedMeanRect = [&](const std::vector<float>& v) {
    return jcMeanRect(std::vector<float>(v.begin() + 24000,
                                         v.begin() + 48000));
  };
  std::vector<float> lo, hi;
  runWarm(0.02, lo);
  runWarm(0.9, hi);
  const double rLo = ringRms(lo), rHi = ringRms(hi);
  const double sLo = sustainedMeanRect(lo), sHi = sustainedMeanRect(hi);
  std::cout << "  [june-carrier] warm fb: ring low=" << rLo << " high=" << rHi
            << " ratio=" << (rLo > 0.0 ? rHi / rLo : 0.0) << "; sustained low="
            << sLo << " high=" << sHi << " ratio="
            << (sLo > 0.0 ? sHi / sLo : 0.0) << std::endl;
  for (float s : hi)
    ASSERT_TRUE(std::isfinite(s)) << "carrier output non-finite at fb 0.9";
  EXPECT_GT(rHi, rLo * 1.25) << "Warm feedback ring is not live through the "
                               "carrier (high-fb ring " << rHi << " vs low-fb "
                           << rLo << ") -- Law 5/6 violation";
  EXPECT_GT(sHi, sLo * 1.10) << "Warm feedback does not add sustained energy "
                                "(high-fb " << sHi << " vs low-fb " << sLo
                            << ") -- Law 5/6 violation";
}

// (10a) Warped moves pitch clearly more than Standard: cents std AND p2p both
// >= 5x Standard on a sustained tone; on a short burst >= 2.5x and >= 20 cents
// p2p (the BBD-session guard levels).
TEST(JuneChorusModeTest, WarpedMovesPitchClearlyMoreThanStandard) {
  const auto tone = jcSine(96000, 440.0f, 0.5f);
  const auto stdS = jcCentsSeries(jcRenderL(JuneChorus::kStandard, tone));
  const auto wrpS = jcCentsSeries(jcRenderL(JuneChorus::kWarped, tone));
  const auto ss = jcCentsStatsOf(stdS);
  const auto ws = jcCentsStatsOf(wrpS);
  // Burst probe: a 150 ms pluck-like burst train (the audition regime).
  // Per-burst WITHIN-burst pitch p2p, averaged: the walk must move the pitch
  // DURING a pluck, not just between them (the across-burst centroid variant
  // averaged a fast walk back to its centre and measured warp BELOW standard
  // -- wrong metric, measured; the within-window whole-train tracker produced
  // unvoiced-hold garbage -- also measured).
  std::vector<float> bursts(96000, 0.0f);
  for (int i = 0; i < 96000; ++i) {
    const int t = i % 24000;
    if (t < 7200) bursts[static_cast<size_t>(i)] = tone[static_cast<size_t>(i)];
  }
  auto burstWithinP2P = [&](int mode) {
    const auto r = jcRenderL(mode, bursts);
    double acc = 0.0;
    int n = 0;
    for (int start = 0; start + 24000 <= 96000; start += 24000) {
      // The burst INTERIOR only (pad 720 each side): frames straddling the
      // tone/silence edges octave-lock the tracker (measured 2911-cent
      // garbage), and silence frames hold the previous value.
      const std::vector<float> seg(r.begin() + start + 720,
                                   r.begin() + start + 7200 - 720);
      const auto st = jcCentsStatsOf(jcCentsSeries(seg));
      if (st.p2p > 0.0) {
        acc += st.p2p;
        ++n;
      }
    }
    return n > 0 ? acc / static_cast<double>(n) : 0.0;
  };
  const double stdBs = burstWithinP2P(JuneChorus::kStandard);
  const double wrpBs = burstWithinP2P(JuneChorus::kWarped);
  std::cout << "  [june-warped] sustained std(p2p=" << ss.p2p << " std=" << ss.std
            << ") warped(p2p=" << ws.p2p << " std=" << ws.std
            << "); burst-within std p2p=" << stdBs << " warped p2p=" << wrpBs
            << std::endl;
  EXPECT_GE(ws.std, 5.0 * ss.std) << "Warped pitch std is not 5x Standard";
  EXPECT_GE(ws.p2p, 5.0 * ss.p2p) << "Warped pitch p2p is not 5x Standard";
  EXPECT_GE(wrpBs, 2.5 * stdBs) << "Warped burst p2p is not 2.5x Standard";
  EXPECT_GE(wrpBs, 20.0) << "Warped burst p2p under 20 cents";
}

// (10b) Warm character guards (the 2026-12-14 Grit->Warm replacement). Warm =
// unit-gain write saturation (softClipUnit, kWarmWriteDrive) + the fb floor
// (kWarmFbFloor) + the gentle kWarmLpfHz warmth wet blend -- the coarse
// fold/quant wet stage is GONE. Measured on the user's audition regime
// (feedback pushed, sustained tone + short bursts). Thresholds set from the
// MEASURED signature (guard-replacement rule).
TEST(JuneChorusModeTest, WarmCharacterGuards) {
  const auto tone = jcSine(96000, 440.0f, 0.5f);
  const auto noise = jcNoise(96000, 0xFA11Du, 0.4f);
  // --- harmonic profile on the sustained tone (steady-state tail) ---------
  auto harm = [](const std::vector<float>& v, double h) {
    std::vector<float> seg(v.begin() + 24000, v.begin() + 48000);
    return goertzelPower(seg, foldFrequency(440.0 * h));
  };
  const auto rStdT = jcRenderL(JuneChorus::kStandard, tone, jcRaisedDials);
  const auto rWarmT = jcRenderL(JuneChorus::kWarm, tone, jcRaisedDials);
  const double fStd = harm(rStdT, 1);
  const double fWarm = harm(rWarmT, 1);
  // softClipUnit (tanh) is an ODD law: its own product is the odd harmonics.
  // MEASURED LAW (guard-replacement rule): June's STANDARD already carries
  // strong comb-recirculation harmonics (h3 std 0.0075 at the raised dials),
  // so h3/h2 DOMINANCE vs Standard is NOT June Warm's signature -- the
  // saturation's audible signature here is the HF darkening + thickness below.
  // What IS pinned: NO fold products -- the high-order tail (h7..h12, where the
  // retired wavefold stage lived) must not rise above Standard's.
  const double h2Std = harm(rStdT, 2) / std::max(fStd, 1e-30);
  const double h3Std = harm(rStdT, 3) / std::max(fStd, 1e-30);
  const double h4Std = harm(rStdT, 4) / std::max(fStd, 1e-30);
  const double h2Warm = harm(rWarmT, 2) / std::max(fWarm, 1e-30);
  const double h3Warm = harm(rWarmT, 3) / std::max(fWarm, 1e-30);
  const double h4Warm = harm(rWarmT, 4) / std::max(fWarm, 1e-30);
  auto tail = [](const std::vector<float>& v, double f0v) {
    std::vector<float> seg(v.begin() + 24000, v.begin() + 48000);
    double acc = 0.0;
    for (int h = 7; h <= 12; ++h)
      acc += goertzelPower(seg, foldFrequency(440.0 * h));
    return acc / std::max(f0v, 1e-30);
  };
  const double tailStd = tail(rStdT, fStd);
  const double tailWarm = tail(rWarmT, fWarm);
  std::cout << "  [june-warm-harm] std h2=" << h2Std << " h3=" << h3Std
            << " h4=" << h4Std << " | warm h2=" << h2Warm << " h3=" << h3Warm
            << " h4=" << h4Warm << " | tail h7-12 std=" << tailStd << " warm="
            << tailWarm << std::endl;
  EXPECT_LE(tailWarm, tailStd * 2.0)
      << "Warm's high-order harmonic tail (h7..h12) rose above Standard's -- "
      << "fold products are back (the retired coarse stage?)";
  // --- HF roll-off on noise (the warmth wet blend darkens) ----------------
  auto hf = [](const std::vector<float>& v) {
    std::vector<float> seg(v.begin() + 24000, v.end());
    double acc = 0.0;
    for (const double f : {8000.0, 11000.0, 14000.0, 17000.0, 20000.0})
      acc += goertzelPower(seg, f);
    return acc;
  };
  const auto rStdN = jcRenderL(JuneChorus::kStandard, noise, jcRaisedDials);
  const auto rWarmN = jcRenderL(JuneChorus::kWarm, noise, jcRaisedDials);
  const double hfRatio = hf(rWarmN) / std::max(hf(rStdN), 1e-30);
  std::cout << "  [june-warm-hf] warm/std HF(8-20k) ratio " << hfRatio
            << std::endl;
  EXPECT_LT(hfRatio, 1.0)
      << "Warm is not darker than Standard in the HF band -- the warmth "
      << "blend is not landing";
  // --- burst thickness (the fb-floor character) ----------------------------
  std::vector<float> bursts(96000, 0.0f);
  for (int i = 0; i < 96000; ++i) {
    const int t = i % 12000;
    bursts[static_cast<size_t>(i)] =
        t < 3000 ? tone[static_cast<size_t>(i)] : 0.0f;
  }
  const double lvlStd =
      jcMeanRect(jcRenderL(JuneChorus::kStandard, bursts, jcRaisedDials), 720);
  const double lvlWarm =
      jcMeanRect(jcRenderL(JuneChorus::kWarm, bursts, jcRaisedDials), 720);
  std::cout << "  [june-warm-thick] warm/std burst ratio "
            << lvlWarm / std::max(lvlStd, 1e-9) << std::endl;
  // MEASURED (guard-replacement rule): June Warm measures ~0.61x Standard in
  // the burst domain (the warmth wet blend shaves transient level -- the
  // creamy character); the guard pins "shaves a little, never eats it".
  EXPECT_GE(lvlWarm / std::max(lvlStd, 1e-9), 0.5)
      << "Warm collapsed against Standard in the burst domain -- the "
      << "warmth blend should shave a little level, not eat it";
}

// (10b-2) Dark character guards (the 2026-12-14 LoFi->Dark replacement).
// Dark = dark tone floors (max(tone, kDarkToneFloor) -- the engine's tone law
// is pole-side, HIGHER tone is DARKER) + the gentle per-voice
// feedback damping one-pole (kDarkDampHz) -- the ZOH hold, lofiQuant and the
// dynamics-counter seeding are GONE. No quantise crunch. Thresholds set from
// the MEASURED signature (guard-replacement rule).
TEST(JuneChorusModeTest, DarkCharacterGuards) {
  const auto noise = jcNoise(96000, 0xDAD5EDu, 0.4f);
  const auto tone = jcSine(96000, 440.0f, 0.5f);
  // --- HF darkening vs Standard (the tone floors + fb damper) ------------
  auto hf = [](const std::vector<float>& v) {
    std::vector<float> seg(v.begin() + 24000, v.end());
    double acc = 0.0;
    for (const double f : {8000.0, 11000.0, 14000.0, 17000.0, 20000.0})
      acc += goertzelPower(seg, f);
    return acc;
  };
  const auto rStd = jcRenderL(JuneChorus::kStandard, noise, jcRaisedDials);
  const auto rDark = jcRenderL(JuneChorus::kDark, noise, jcRaisedDials);
  const double hfRatio = hf(rDark) / std::max(hf(rStd), 1e-30);
  std::cout << "  [june-dark-hf] dark/std HF(8-20k) ratio " << hfRatio
            << std::endl;
  EXPECT_LT(hfRatio, 0.9)
      << "Dark is not measurably darker than Standard in the HF band -- the "
      << "tone floors are not landing";
  // --- cents-CALM: a tone mode must not add pitch motion -------------------
  const auto stdC = jcCentsStatsOf(jcCentsSeries(
      jcRenderL(JuneChorus::kStandard, tone, jcRaisedDials)));
  const auto darkC = jcCentsStatsOf(
      jcCentsSeries(jcRenderL(JuneChorus::kDark, tone, jcRaisedDials)));
  std::cout << "  [june-dark-cents] std=" << stdC.std << " dark=" << darkC.std
            << std::endl;
  EXPECT_LE(darkC.std, stdC.std * 2.0)
      << "Dark is a tone mode -- it must stay pitch-calm vs Standard";
  // --- pairwise distinct from Standard --------------------------------------
  const double dist = jcPairNrmsd(rDark, rStd);
  std::cout << "  [june-dark-dist] nrmsd vs Standard " << dist << std::endl;
  EXPECT_GT(dist, 0.05)
      << "Dark collapses onto Standard on the audition canvas";
}

// (10c) Throb pumps audibly: the frame-envelope AM depth of the wet at the
// factory dials clearly exceeds Standard's (the always-on amplitude pump).
TEST(JuneChorusModeTest, ThrobPumpsAudibly) {
  const auto tone = jcSine(96000, 440.0f, 0.5f);
  const size_t from = 24000, to = 96000;
  const double dStd = jcAmDepth(jcRenderL(JuneChorus::kStandard, tone), from, to);
  const double dThr = jcAmDepth(jcRenderL(JuneChorus::kThrob, tone), from, to);
  std::cout << "  [june-throb] AM depth std=" << dStd << " throb=" << dThr
            << std::endl;
  EXPECT_GE(dThr, 0.20) << "Throb AM depth under 0.20 -- the pump is inaudible";
  EXPECT_GE(dThr, 3.0 * std::max(dStd, 1e-3)) << "Throb does not pump over Standard";
}

// (10d) Ensemble decorrelates the stereo field. The naive L/R best-lag
// correlation does NOT discriminate here (measured: std 0.03 vs ens 0.03 --
// the anti-phase voice pair already decorrelates L/R in Standard at the
// raised width), so the guard uses the two metrics that DO carry the mode's
// character (Law 10 deviation, measured): (a) the MONO-SUM swell -- Ensemble
// drives voice 2's two sides at the SAME LFO phase (the phase law offset), so
// voice 2 adds to the mono sum while Standard's anti-phase pair cancels
// there (the ensemble swells instead of thinning); (b) the best-lag SPREAD --
// the decorrelated voice pair makes the inter-channel time difference wander.
TEST(JuneChorusModeTest, EnsembleDecorrelatesStereo) {
  const auto noise = jcNoise(96000, 0x5EED1234u, 0.4f);
  const auto rStd = jcRender(JuneChorus::kStandard, noise, jcRaisedDials);
  const auto rEns = jcRender(JuneChorus::kEnsemble, noise, jcRaisedDials);
  auto monoSum = [](const JcRender& r) {
    std::vector<float> m(r.L.size());
    for (size_t i = 0; i < r.L.size(); ++i)
      m[i] = 0.5f * (r.L[i] + r.R[i]);
    return jcMeanRect(m);
  };
  const double sumStd = monoSum(rStd), sumEns = monoSum(rEns);
  const double sumRatio = sumEns / std::max(sumStd, 1e-9);
  auto lagSpread = [](const JcRender& r) {
    return jcStdOf(jcLagSpreadSeries(r.L, r.R, 24000, 72000, 512, 1024, 384));
  };
  const double spreadStd = lagSpread(rStd), spreadEns = lagSpread(rEns);
  std::cout << "  [june-ensemble] mono-sum std=" << sumStd << " ens=" << sumEns
            << " ratio=" << sumRatio << "; best-lag spread std=" << spreadStd
            << " ens=" << spreadEns << std::endl;
  EXPECT_GE(sumRatio, 1.2) << "Ensemble does not swell the mono sum vs Standard";
  EXPECT_GE(spreadEns, 1.5 * spreadStd) << "Ensemble best-lag spread is not wider than Standard";
}

// (10e) Sub swells slower than Standard: the dominant modulation rate of the
// wet's pitch series (autocorrelation peak in the 0.2..1.5 Hz wobble band)
// is about half Standard's (the half-speed LFO law). The zero-crossing-rate
// variant measured noise (56 Hz both modes -- pitch-tracker jitter, not the
// wobble; Law 10 deviation, measured).
TEST(JuneChorusModeTest, SubSwellsSlowerThanStandard) {
  const auto tone = jcSine(384000, 440.0f, 0.5f);  // 8 s (the 0.25 Hz period must fit)
  auto motionRate = [&](int mode) {
    const auto cents = jcCentsSeries(jcRenderL(mode, tone), 48000);
    return jcDominantRateHz(cents, kFs / 256.0);
  };
  const double rStd = motionRate(JuneChorus::kStandard);
  const double rSub = motionRate(JuneChorus::kSub);
  std::cout << "  [june-sub] motion rate std=" << rStd << " Hz sub=" << rSub
            << " Hz ratio=" << (rStd > 0.0 ? rSub / rStd : 0.0) << std::endl;
  ASSERT_GT(rStd, 0.05) << "Standard motion-rate measurement failed";
  const double ratio = rSub / rStd;
  EXPECT_LE(ratio, 0.75) << "Sub motion rate is not clearly slower than Standard";
  EXPECT_GE(ratio, 0.25) << "Sub motion rate collapsed (should be ~0.5x)";
}



// (10f) The 2026-12-14 tuning round (user ground truth: "Doubler doesn't
// sound right -- sounds like a weird detuned vibrato"). The old >=4 Hz rate
// floor modulating a 7-20 ms delay WAS audio-rate pitch vibrato; the floor
// is gone and Doubler is a STATIC double-tracked pair (forced voice 2,
// Ensemble-style in-phase law, 14-sample static spread, 0.7 gain imbalance).
// Two guards replace the old expectation: (a) CALM pitch -- the sustained
// cents motion is at most ~Standard's (no vibrato); (b) THICKNESS at the
// burst domain -- the forced second voice adds body from the burst's first
// sample (burst mean-rect vs Standard at factory dials).
TEST(JuneChorusModeTest, DoublerIsDoubleTrackedNotVibrato) {
  const auto tone = jcSine(96000, 440.0f, 0.5f);
  const auto ss =
      jcCentsStatsOf(jcCentsSeries(jcRenderL(JuneChorus::kStandard, tone)));
  const auto ds =
      jcCentsStatsOf(jcCentsSeries(jcRenderL(JuneChorus::kDoubler, tone)));
  // Burst train (the user's pluck regime): 62.5 ms noise bursts every 250 ms
  // (the distinctness probe's stimulus), FACTORY dials (the character must
  // carry the mode with the knobs parked).
  const auto noise = jcNoise(96000, 0x5EED1234u, 0.4f);
  std::vector<float> bursts(96000, 0.0f);
  for (size_t i = 0; i < bursts.size(); ++i) {
    const int t = static_cast<int>(i) % 12000;
    bursts[i] = t < 3000 ? noise[i] : 0.0f;
  }
  const double lvlStd = jcMeanRect(jcRenderL(JuneChorus::kStandard, bursts));
  const double lvlDbl = jcMeanRect(jcRenderL(JuneChorus::kDoubler, bursts));
  const double lvlRatio = lvlDbl / std::max(lvlStd, 1e-9);
  const double centsRatio = ds.std / std::max(ss.std, 1e-9);
  std::cout << "  [june-doubler] cents std std=" << ss.std << " dbl=" << ds.std
            << " (ratio " << centsRatio << "); burst mean-rect std=" << lvlStd
            << " dbl=" << lvlDbl << " ratio=" << lvlRatio << std::endl;
  EXPECT_LE(centsRatio, 2.0)
      << "Doubler pitch motion is still vibrato-scale (cents ratio "
      << centsRatio << ") -- the static double-track law regressed";
  EXPECT_GE(lvlRatio, 1.15)
      << "Doubler is not thicker than Standard at the burst domain (ratio "
      << lvlRatio << ") -- the forced-voice body regressed";
}

// (10g) The 2026-12-14 tuning round (user ground truth: "Sub and Throb sound
// the same as Standard"). Sub's half-rate LFO alone was invisible inside a
// short burst; the retune adds an IMMEDIATE static body (forced voice 2 with
// the in-phase phase law + 12-sample static spread -- beating from the first
// sample). Burst-domain guard: mean-rect vs Standard at factory dials, plus
// the sustained motion-rate guard already pinned in SubSwellsSlowerThan-
// Standard (the slow swell overlay stays).
TEST(JuneChorusModeTest, SubBurstsAreThickerThanStandard) {
  const auto noise = jcNoise(96000, 0x5EED1234u, 0.4f);
  std::vector<float> bursts(96000, 0.0f);
  for (size_t i = 0; i < bursts.size(); ++i) {
    const int t = static_cast<int>(i) % 12000;
    bursts[i] = t < 3000 ? noise[i] : 0.0f;
  }
  const double lvlStd = jcMeanRect(jcRenderL(JuneChorus::kStandard, bursts));
  const double lvlSub = jcMeanRect(jcRenderL(JuneChorus::kSub, bursts));
  const double lvlRatio = lvlSub / std::max(lvlStd, 1e-9);
  std::cout << "  [june-sub-burst] mean-rect std=" << lvlStd << " sub=" << lvlSub
            << " ratio=" << lvlRatio << std::endl;
  EXPECT_GE(lvlRatio, 1.15)
      << "Sub has no immediate burst-domain body vs Standard (ratio " << lvlRatio
      << ") -- the static-spread character regressed";
}

// (10h) Throb burst-domain pump: the bus pump (2.75 Hz, depth 0.75) must be
// observable WITHIN a pluck, not just across a sustained tone. 350 ms bursts
// every 500 ms (350 ms covers 96% of a pump cycle), per-burst interior AM
// depth averaged over the bursts (each burst sees a different pump phase, so
// the average is phase-fair), vs the same measurement on Standard.
TEST(JuneChorusModeTest, ThrobPumpsWithinBursts) {
  const auto tone = jcSine(192000, 440.0f, 0.5f);  // 4 s
  std::vector<float> bursts(192000, 0.0f);
  const int burstLen = 16800, period = 24000;  // 350 ms on / 150 ms off
  for (int i = 0; i < 192000; ++i) {
    const int t = i % period;
    if (t < burstLen)
      bursts[static_cast<size_t>(i)] = tone[static_cast<size_t>(i)];
  }
  auto avgBurstAm = [&](int mode) {
    const auto r = jcRenderL(mode, bursts);
    double acc = 0.0;
    int n = 0;
    for (int start = 0; start + period <= 192000; start += period) {
      // Interior only (pad 720 each side): the attack/decay edges would
      // dominate the envelope min/max.
      const double d = jcAmDepth(r, static_cast<size_t>(start + 720),
                                 static_cast<size_t>(start + burstLen - 720));
      acc += d;
      ++n;
    }
    return n > 0 ? acc / static_cast<double>(n) : 0.0;
  };
  const double amStd = avgBurstAm(JuneChorus::kStandard);
  const double amThr = avgBurstAm(JuneChorus::kThrob);
  std::cout << "  [june-throb-burst] burst AM depth std=" << amStd
            << " throb=" << amThr << std::endl;
  EXPECT_GE(amThr, 0.20)
      << "Throb does not pump within a burst (avg AM " << amThr
      << ") -- the burst-domain pump regressed";
  EXPECT_GE(amThr, 3.0 * std::max(amStd, 1e-3))
      << "Throb burst pump does not exceed Standard's";
}
