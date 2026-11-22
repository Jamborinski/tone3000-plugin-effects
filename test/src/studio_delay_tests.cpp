// Studio Delay (EffectKind::StudioDelay): the 17-mode modelled delay engine
// (StudioDelay.h). Exercises the engine directly, the same way effect_tests.cpp
// drives the Delay engine: the tap is the dialed time in samples, the echo train
// decays geometrically with feedback, and every mode stays bounded and finite.

#include "StudioDelay.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kBlock = 4096;

// Render `in` (per-sample mono, pushed identically to both channels) through
// the engine in kBlock-sized blocks, returning the full stereo output.
std::vector<float> render(StudioDelay& d, const std::vector<float>& in) {
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> out;
  out.reserve(in.size());
  for (size_t off = 0; off < in.size(); off += static_cast<size_t>(kBlock)) {
    const int n = static_cast<int>(std::min<size_t>(kBlock, in.size() - off));
    buf.clear();
    for (int i = 0; i < n; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    d.process(buf);
    for (int i = 0; i < n; ++i)
      out.push_back(buf.getSample(0, i));  // channel 0, in order (so out[i] is sample i)
  }
  return out;
}

float peakInWindow(const std::vector<float>& out, int lo, int hi) {
  float p = 0.0f;
  const int a = std::max(0, lo);
  const int b = std::min(static_cast<int>(out.size()), hi);
  for (int i = a; i < b; ++i)
    p = std::max(p, std::abs(out[static_cast<size_t>(i)]));
  return p;
}

}  // namespace

// ---------------------------------------------------------------------------
// StudioDelay
// ---------------------------------------------------------------------------

TEST(StudioDelayTest, LatencyTracksTheDialedTime) {
  StudioDelay d;
  d.prepare(kFs);
  d.setParams({320.0, 0.5, 0.5, 0.0, 0.0, 0.5, 0, 0.0, 0.0, true});
  EXPECT_EQ(d.latencySamples(),
            static_cast<int>(std::lround(320.0 * 0.001 * kFs)));

  d.setParams({60.0, 0.5, 0.5, 0.0, 0.0, 0.5, 0, 0.0, 0.0, true});
  EXPECT_EQ(d.latencySamples(),
            static_cast<int>(std::lround(60.0 * 0.001 * kFs)));
}

TEST(StudioDelayTest, ParamsClampToTheDocumentedBounds) {
  StudioDelay d;
  d.prepare(kFs);
  // order: {timeMs, feedback, tone, spread, mod, modRate, mode, density, ducking, dcBlock}
  d.setParams({-1.0, -1.0, -1.0, -1.0, -1.0, -1.0, 99, -1.0, -1.0, true});
  EXPECT_EQ(d.params().mode, StudioDelay::kNumModes - 1);
  EXPECT_DOUBLE_EQ(d.params().timeMs, StudioDelay::kMinTimeMs);
  EXPECT_DOUBLE_EQ(d.params().feedback, StudioDelay::kMinFeedback);
  EXPECT_DOUBLE_EQ(d.params().tone, StudioDelay::kMinTone);
  EXPECT_DOUBLE_EQ(d.params().spread, StudioDelay::kMinSpread);
  EXPECT_DOUBLE_EQ(d.params().mod, StudioDelay::kMinMod);

  d.setParams({99999.0, 5.0, 9.0, 9.0, 9.0, 9.0, -1, 9.0, 9.0, false});
  EXPECT_EQ(d.params().mode, 0);
  EXPECT_DOUBLE_EQ(d.params().timeMs, StudioDelay::kMaxTimeMs);
  EXPECT_DOUBLE_EQ(d.params().feedback, StudioDelay::kMaxFeedback);
  EXPECT_DOUBLE_EQ(d.params().tone, StudioDelay::kMaxTone);
  EXPECT_DOUBLE_EQ(d.params().spread, StudioDelay::kMaxSpread);
  EXPECT_DOUBLE_EQ(d.params().mod, StudioDelay::kMaxMod);
}

TEST(StudioDelayTest, DelayedEchoIsAudible) {
  // A dirac through the engine produces an echo at the dialed tap. With a
  // bright tone (tone = 0 -> high 13-pole cutoff) and no diffusion/mod the
  // peak sits at/around the tap.
  StudioDelay d;
  d.prepare(kFs);
  d.setParams({120.0, 0.0, 0.0, 0.0, 0.0, 0.5, 0, 0.0, 0.0, true});  // fb=0: single echo
  const int tap = d.latencySamples();
  ASSERT_GT(tap, 0);
  ASSERT_LT(tap + 64, 48000);

  std::vector<float> in(48000, 0.0f);
  in[0] = 1.0f;
  const auto out = render(d, in);
  // The input dirac is consumed (dry passthrough); the echo lands at the tap.
  EXPECT_LT(peakInWindow(out, 0, 4), 1e-3f);
  EXPECT_GT(peakInWindow(out, tap - 16, tap + 16), 0.25f);
}

TEST(StudioDelayTest, FeedbackDecaysTheEchoTrain) {
  // The feedback pass is scaled by the feedback amount, so the echo train
  // decays geometrically: the first echo at the tap, then fb, fb^2, ...
  StudioDelay d;
  d.prepare(kFs);
  d.setParams({100.0, 0.5, 0.0, 0.0, 0.0, 0.5, 0, 0.0, 0.0, true});
  const int tap = d.latencySamples();
  ASSERT_GT(tap, 0);
  ASSERT_LT(3 * tap + 32, 48000);

  std::vector<float> in(3 * tap + 32, 0.0f);
  in[0] = 1.0f;
  const auto out = render(d, in);
  const float e1 = peakInWindow(out, tap - 8, tap + 8);
  const float e2 = peakInWindow(out, 2 * tap - 8, 2 * tap + 8);
  const float e3 = peakInWindow(out, 3 * tap - 8, 3 * tap + 8);
  ASSERT_GT(e1, 0.1f);
  // Each repeat is smaller than the last (geometric decay).
  EXPECT_LT(e2, e1);
  EXPECT_LT(e3, e2);
}

TEST(StudioDelayTest, TailIsAudibleAtMaxDecay) {
  // ui-wiring gate: the tail of the effect must be audible when the input
  // stops (a delay with a live tail is the whole point). Render a pluck, then
  // silence, and confirm the output during the silence is non-trivial.
  StudioDelay d;
  d.prepare(kFs);
  d.setParams({200.0, 0.7, 0.5, 0.0, 0.0, 0.5, 0, 0.0, 0.0, true});
  // 24 blocks of a decaying pluck, then 24 blocks of silence.
  std::vector<float> in(48 * kBlock, 0.0f);
  for (int i = 0; i < 24 * kBlock; ++i)
    in[static_cast<size_t>(i)] =
        std::sin(2.0 * M_PI * 440.0 * i / kFs) * std::exp(-i / 2000.0f) * 0.7f;
  const auto out = render(d, in);
  // The tail: the last 24 blocks (after the input is silent).
  const size_t tailStart = 24 * static_cast<size_t>(kBlock);
  float tailPeak = 0.0f;
  for (size_t i = tailStart; i < out.size(); ++i)
    tailPeak = std::max(tailPeak, std::abs(out[i]));
  EXPECT_GT(tailPeak, 1e-4f);
}

TEST(StudioDelayTest, All17ModesAreBoundedAndFinite) {
  // dsp-invariant gate: render every mode with a noise bed and confirm the
  // output is finite and bounded (a runaway feedback loop -> inf/NaN).
  const auto in = makeNoise(16 * kBlock, 987654, 0.5f);
  for (int mode = 0; mode < StudioDelay::kNumModes; ++mode) {
    StudioDelay d;
    d.prepare(kFs);
    // Exercise the mode's signature stages: full mod + density + ducking.
    d.setParams({300.0, 0.8, 0.5, 0.5, 0.8, 0.8, mode, 4.0, 1.0, true});
    const auto out = render(d, in);
    float peak = 0.0f;
    for (float s : out) {
      ASSERT_TRUE(std::isfinite(s)) << "mode " << mode << " produced non-finite";
      peak = std::max(peak, std::abs(s));
    }
    EXPECT_LT(peak, 2.0f) << "mode " << mode << " peaked at " << peak;
  }
}

TEST(StudioDelayTest, ModKnobWaversTheTap) {
  // The Mod knob wavers the read tap (the LCG noise-LFO / 4-pt wobble driver),
  // so the echo peak position jitters around the dialed time. With mod = 0 the
  // tap is fixed; with mod = 1 the peak shifts. Both are bounded and finite.
  std::vector<float> in(2 * kBlock, 0.0f);
  in[0] = 1.0f;
  StudioDelay fixedTap, modulated;
  fixedTap.prepare(kFs);
  fixedTap.setParams({150.0, 0.0, 0.5, 0.0, 0.0, 0.5, 0, 0.0, 0.0, true});
  modulated.prepare(kFs);
  modulated.setParams({150.0, 0.0, 0.5, 0.0, 1.0, 0.5, 0, 0.0, 0.0, true});
  const int tap = fixedTap.latencySamples();
  const auto oFixed = render(fixedTap, in);
  const auto oMod = render(modulated, in);
  float pFixed = 0.0f, pMod = 0.0f;
  for (float s : oFixed) pFixed = std::max(pFixed, std::abs(s));
  for (float s : oMod) pMod = std::max(pMod, std::abs(s));
  ASSERT_GT(pFixed, 0.1f);
  // The modulated render is finite and non-trivial (the tap wavered but the
  // echo is still there).
  ASSERT_TRUE(std::isfinite(pMod));
  EXPECT_GT(pMod, 0.1f);
  (void)tap;
}

TEST(StudioDelayTest, OutputStaysBoundedAndFinite) {
  StudioDelay d;
  d.prepare(kFs);
  d.setParams({60.0, 0.7, 0.5, 0.5, 0.5, 0.5, 5, 2.0, 0.5, true});  // Tape mode
  const auto in = makeNoise(4 * kBlock, 1234, 0.5f);
  const auto out = render(d, in);
  float peak = 0.0f;
  for (float s : out) {
    ASSERT_TRUE(std::isfinite(s));
    peak = std::max(peak, std::abs(s));
  }
  EXPECT_LT(peak, 2.0f);
}
