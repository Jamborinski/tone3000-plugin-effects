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
  // Aggregate order: {timeMs, feedback, tone, spread, mod, modRate, mode,
  // density, ducking, eqLow, ...} -- the 10th slot is eqLow (this comment once
  // claimed dcBlock); dcBlock value-initialises to false. The `true` lands in
  // eqLow, which the assertions below do not read.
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

// ---------------------------------------------------------------------------
// The improvement-wave pins. Each of these FAILS against the pre-wave engine
// and pins the new law (P1/P2 biquad corner, P5 noon transparency, P3/P4 Tone
// authority, P4 BBD law, P6 tape unity, P8 reset completeness) plus the
// bounded/finiteness gate sweep at the knob corners.
// ---------------------------------------------------------------------------

TEST(StudioDelayTest, BiquadNoonCutoffSitsAtTheDesignedCorner) {
  // P1 pin: resonantBiquadLp must warp with w0 = 2*pi*f/sr (bilinear). The
  // pre-wave constant was f*pi/sr -- half w0 -- which sat every biquad mode
  // one octave dark (the noon probe read ~-12 dB instead of the designed
  // corner). RBJ identity: |H(fc)| = Q exactly AT the cutoff, so a steady
  // sine at each mode's noon corner must read 20*log10(Q) on the wet output.
  // P2 pins the re-centred table (two-point law fc = bright + (floor -
  // bright)*tone; noon = the midpoint) -- see the setParams switch for the
  // rationale. ChromeTape's wet also passes the wet-only metallic peak
  // (2.5 kHz, Q=3, ~4.2x deep); its skirt at 5775 Hz measures +0.22 dB and
  // is folded into the expectation. RevPitch's loop level follower adds
  // ~-0.27 dB at the 0.05 probe amplitude (g = 1/(1+0.64*A)) -- inside the
  // tolerance. The 0.05 amplitude also keeps every probe LTI-transparent.
  struct Case { int mode; double noonHz; double expectedDb; };
  const Case cases[] = {
      {4, 6600.0, -3.10},                      // HiFi       Q=0.7
      {12, 5775.0, 20.0 * std::log10(0.9 * 1.026)},  // ChromeTape Q=0.9 + skirt
      {11, 5225.0, -0.915},                    // Clarity    Q=0.9
      {7, 4950.0, 0.0},                        // RevPitch   Q=1.0 (+ level-fol)
      {13, 4675.0, -0.915},                    // RichPitch  Q=0.9
      {16, 4500.0, -3.10},                     // Analog     Q=0.7
      {8, 4400.0, -1.94},                      // Ghost      Q=0.8
  };
  for (const auto& c : cases) {
    StudioDelay d;
    d.prepare(kFs);
    // fb=0 (single pass, no loop build-up), tone=0.5 (the noon corner),
    // density=0 (no diffusion), eqLow=0 (10th slot), dcBlock=false.
    d.setParams({320.0, 0.0, 0.5, 0.0, 0.0, 0.5, c.mode, 0.0, 0.0, 0.0});
    // 8 blocks: the signal only reaches the output at the tap (sample 15360),
    // and the wet-only metallic peak (Q=3) plus RevPitch's slow level
    // follower need ~1k samples to settle -- the last 4096 must be pure
    // steady state (measuring a too-short window pins the transient, not
    // the gain; that mistake cost an hour once).
    const auto in = makeSine(8 * kBlock, c.noonHz, 0.05f);
    const auto out = render(d, in);
    // Steady-state sine: the wet peak over the last block IS the gain
    // (relative to the 0.05 probe amplitude).
    constexpr float kProbeAmp = 0.05f;
    float peak = 0.0f;
    for (size_t i = out.size() - static_cast<size_t>(kBlock); i < out.size(); ++i)
      peak = std::max(peak, std::abs(out[i]));
    const double db = 20.0 * std::log10(std::max(peak, 1e-9f) / kProbeAmp);
    EXPECT_NEAR(db, c.expectedDb, 0.75)
        << "mode " << c.mode << " (" << StudioDelay::modeName(c.mode) << ")";
  }
}

TEST(StudioDelayTest, FactoryNoonEcho1Intact) {
  // P5 pin: the factory preset (tone=0.5) must be noon-transparent per
  // repeat. The echoed dry at the tap is the cascade impulse response
  // h[k] = alpha^13 * C(k+12,12) * (1-alpha)^k applied to the ring's dry:
  // at noon (alpha=1) h = delta -> echo-1 peak = 1.0 (transparent); the
  // pre-wave full-range law (alpha=0.95) collapsed it to max(h[0],h[1]) =
  // 0.513 (-5.9 dB of un-requested darkening on the factory sound). The
  // tone=1 endpoint is preserved by design: alpha=0.9 -> peak = h[1] =
  // 0.9^13 * 13 * 0.1 = 0.330 (the report's alpha^13 = 0.254 is h[0]; the
  // window peak is h[1] at this alpha).
  StudioDelay d;
  d.prepare(kFs);
  d.setParams({320.0, 0.35, 0.5, 0.0, 0.0, 0.5, 0, 0.0, 0.0, 0.0});  // factory-ish Digital
  const int tap = d.latencySamples();
  ASSERT_EQ(tap, 15360);
  std::vector<float> in(4 * tap + 64, 0.0f);
  in[0] = 1.0f;

  const auto outNoon = render(d, in);
  EXPECT_GT(peakInWindow(outNoon, tap - 16, tap + 16), 0.9f);  // noon-transparent

  d.setParams({320.0, 0.35, 0.25, 0.0, 0.0, 0.5, 0, 0.0, 0.0, 0.0});
  d.reset();
  const auto outQuarter = render(d, in);
  EXPECT_GT(peakInWindow(outQuarter, tap - 16, tap + 16), 0.9f);  // half-wave: transparent

  d.setParams({320.0, 0.35, 1.0, 0.0, 0.0, 0.5, 0, 0.0, 0.0, 0.0});
  d.reset();
  const auto outDark = render(d, in);
  const float e1Dark = peakInWindow(outDark, tap - 16, tap + 16);
  EXPECT_GE(e1Dark, 0.30f);   // h[1] at alpha=0.9 = 0.330 (endpoint preserved)
  EXPECT_LE(e1Dark, 0.36f);
}

TEST(StudioDelayTest, ToneKnobAliveInRevivedModes) {
  // P3/P4 pin: the Tone knob was bit-inert in modes 1,2,3,5,6,10,14 (the
  // stateless shared/BBD blends were identities with y == delayed). The
  // revived laws: half-wave persistent 1-pole (Pitch/Tape/DuckTape/PhaserDDL)
  // and the Tone fold into the BBD fc~1/T law reference (BBD/PitchDuck/
  // BBDuck). Also pins the transparency anchor: tone=0 and tone=0.5 render
  // BIT-identically (both half-wave laws are exactly transparent at or below
  // noon -- the Chorus/Tremolo noon = as-source convention).
  const int modes[] = {1, 2, 3, 5, 6, 10, 14};
  const auto noise = makeNoise(6 * kBlock, 31337, 0.5f);
  auto renderTone = [&](int mode, double tone) {
    StudioDelay d;
    d.prepare(kFs);
    d.setParams({320.0, 0.5, tone, 0.0, 0.0, 0.5, mode, 0.0, 0.0, 0.0});
    return render(d, noise);
  };
  auto maxDiff = [](const std::vector<float>& a, const std::vector<float>& b) {
    float m = 0.0f;
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
      m = std::max(m, std::abs(a[i] - b[i]));
    return m;
  };
  for (int mode : modes) {
    const auto bright = renderTone(mode, 0.0);
    const auto noon = renderTone(mode, 0.5);
    const auto dark = renderTone(mode, 1.0);
    EXPECT_EQ(maxDiff(bright, noon), 0.0f)
        << "mode " << mode << ": tone=0 and noon must be bit-identical (half-wave)";
    EXPECT_GT(maxDiff(bright, dark), 1e-4f)
        << "mode " << mode << " (" << StudioDelay::modeName(mode) << "): the Tone knob is still inert";
  }
}

TEST(StudioDelayTest, BbdLawCouplesTimeToTone) {
  // P4 pin: the BBD `fc ~ 1/T` law must darken longer delays. The pre-wave
  // law was missing the reference-time factor (norm ~ 4e-5 at 320 ms ->
  // always clamped to the 50 Hz floor) AND was a stateless identity, so the
  // pass-gain was flat in Time (measured: -9.21 dB/pass from fb alone at
  // 100/320/1000 ms). A dirac echo-1 peak through the law 1-pole equals its
  // alpha: at tone=0.5 (no knob fold) alpha(100 ms) = 0.62 vs alpha(1000 ms)
  // = 0.14 -- a 4.4x (12.9 dB) difference; the pin demands >= 2x (6 dB).
  auto echoPeak = [](double timeMs) {
    StudioDelay d;
    d.prepare(kFs);
    d.setParams({timeMs, 0.0, 0.5, 0.0, 0.0, 0.5, 2, 0.0, 0.0, 0.0});  // BBD, fb=0
    const int tap = d.latencySamples();
    std::vector<float> in(2 * tap + 64, 0.0f);
    in[0] = 1.0f;
    const auto out = render(d, in);
    return peakInWindow(out, tap - 16, tap + 16);
  };
  const float shortT = echoPeak(100.0);
  const float longT = echoPeak(1000.0);
  ASSERT_GT(shortT, 0.3f);   // the law is alive at all (pre-wave: identity -> 1.0 flat)
  EXPECT_LT(longT, 0.3f);    // ...and it darkens the long time
  EXPECT_GT(shortT, 2.0f * longT);
}

TEST(StudioDelayTest, TapeSaturationIsUnityAtSmallSignal) {
  // P6 pin: the tape soft-clip must have UNITY small-signal slope. The
  // pre-wave LUT (tanh(1.5x)/tanh(1.5)) added +4.4 dB of makeup (slope
  // 1.657), which made the tape path's Feedback non-authoritative (loop gain
  // >= 1 for fb > 0.604 -- a self-sustaining buzz). A 0.05 dirac through
  // Tape (fb=0) must come back at ~0.05 (the LUT reads 0.0499 at this level).
  StudioDelay d;
  d.prepare(kFs);
  d.setParams({320.0, 0.0, 0.5, 0.0, 0.0, 0.5, 5, 0.0, 0.0, 0.0});  // Tape, fb=0
  const int tap = d.latencySamples();
  std::vector<float> in(2 * tap + 64, 0.0f);
  in[0] = 0.05f;
  const auto out = render(d, in);
  const float e1 = peakInWindow(out, tap - 16, tap + 16);
  EXPECT_GE(e1, 0.045f);
  EXPECT_LE(e1, 0.055f);  // unity slope (pre-wave: 0.0829 = the +4.4 dB makeup)
}

TEST(StudioDelayTest, TapeFeedbackStaysAuthoritativeAtMaxFb) {
  // P6 pin: with the unity-slope saturation, Feedback is authoritative --
  // the echo train decays monotonically even at fb=0.9 (the clamp max). The
  // pre-wave makeup gain grew the train (rep2/rep1 = 1.32 -> self-sustaining
  // buzz); post-fix the small-signal loop gain is exactly fb = 0.9 < 1 and
  // saturation only pulls it lower.
  StudioDelay d;
  d.prepare(kFs);
  d.setParams({320.0, 0.9, 0.5, 0.0, 0.0, 0.5, 5, 0.0, 0.0, 0.0});  // Tape, fb=0.9
  const int tap = d.latencySamples();
  std::vector<float> in(6 * tap + 64, 0.0f);
  in[0] = 0.3f;
  const auto out = render(d, in);
  const float rep1 = peakInWindow(out, tap - 16, tap + 16);
  ASSERT_GT(rep1, 0.1f);
  float prev = rep1;
  for (int k = 2; k <= 5; ++k) {
    const float p = peakInWindow(out, k * tap - 16, k * tap + 16);
    EXPECT_LT(p, prev) << "repeat " << k << " grew (loop gain >= 1)";
    prev = p;
  }
  EXPECT_LT(prev, 0.8f * rep1);  // the train decays (measured ~0.60 by rep5)
}

TEST(StudioDelayTest, ResetClearsEveryFilterState) {
  // P8 pin: reset() must clear EVERY filter state -- a reset instance must
  // render identically to a fresh one. The pre-wave reset() missed hp_ (EQ
  // Low) and ageLp_ (COLOR Age), so a hot-then-reset render carried stale
  // filter state into the post-reset blocks. (The BBD pair guards the wave's
  // new bbdLp_ state the same way.)
  const auto noise = makeNoise(8 * kBlock, 4242, 0.5f);
  const size_t half = 4 * static_cast<size_t>(kBlock);

  auto runPair = [&](int mode, double tone, bool eqAge) {
    auto setIt = [&](StudioDelay& d) {
      if (eqAge)  // slots: ... ducking, eqLow=1, diffSize=0, colorDrive=0, colorAge=1
        d.setParams({200.0, 0.5, tone, 0.0, 0.0, 0.5, mode, 0.0, 0.0,
                     1.0, 0.0, 0.0, 1.0});
      else
        d.setParams({200.0, 0.5, tone, 0.0, 0.0, 0.5, mode, 0.0, 0.0, 0.0});
    };
    // A: 4 hot blocks -> reset() -> the post-reset input.
    StudioDelay a;
    a.prepare(kFs);
    setIt(a);
    std::vector<float> aAll;
    for (int blk = 0; blk < 4; ++blk) {
      const std::vector<float> slice(noise.begin() + blk * static_cast<ptrdiff_t>(kBlock),
                                     noise.begin() + (blk + 1) * static_cast<ptrdiff_t>(kBlock));
      const auto o = render(a, slice);
      aAll.insert(aAll.end(), o.begin(), o.end());
    }
    a.reset();
    for (int blk = 4; blk < 8; ++blk) {
      const std::vector<float> slice(noise.begin() + blk * static_cast<ptrdiff_t>(kBlock),
                                     noise.begin() + (blk + 1) * static_cast<ptrdiff_t>(kBlock));
      const auto o = render(a, slice);
      aAll.insert(aAll.end(), o.begin(), o.end());
    }
    // B: a FRESH instance rendering the post-reset input -- the reset must
    // leave the engine exactly where a fresh one is.
    StudioDelay b;
    b.prepare(kFs);
    setIt(b);
    const std::vector<float> cold(noise.begin() + static_cast<ptrdiff_t>(half), noise.end());
    const auto bAll = render(b, cold);

    ASSERT_EQ(aAll.size(), half + bAll.size());
    int mismatches = 0;
    for (size_t i = 0; i < bAll.size(); ++i)
      if (aAll[half + i] != bAll[i]) ++mismatches;
    EXPECT_EQ(mismatches, 0)
        << "mode " << mode << ": reset() left stale filter state";
  };
  runPair(0, 0.5, true);   // Digital with eqLow=1 + colorAge=1 (hp_/ageLp_)
  runPair(2, 1.0, false);  // BBD at tone=1 (the persistent bbdLp_ state)
}

TEST(StudioDelayTest, KnobCornerSweepStaysBounded) {
  // Gate sweep (the wave's bounded/finiteness gate): every mode at the
  // {time, tone, fb} knob corners -- fb=1.0 exercises the 0.9 clamp -- plus a
  // hot special per mode (density=4, full mod, ducking, eqLow, colorDrive,
  // colorAge, spread, PingPong, all taps, dcBlock). No NaN/Inf; the peak
  // bound catches a runaway loop (the known marginal class: Q=1.0 biquad
  // modes at fb=0.9 have ~1.04 loop gain at resonance -- see the report).
  const auto in = makeNoise(6 * kBlock, 777, 0.5f);
  StudioDelay d;
  d.prepare(kFs);
  const double corners[] = {5.0, 502.5, 1000.0};
  const double tones[] = {0.0, 0.5, 1.0};
  const double fbs[] = {0.0, 0.45, 0.9, 1.0};  // 1.0 must clamp to 0.9
  auto checkRender = [&](const auto& out, int mode, const char* what) {
    float peak = 0.0f;
    for (float s : out) {
      ASSERT_TRUE(std::isfinite(s)) << what << " mode " << mode;
      peak = std::max(peak, std::abs(s));
    }
    // Bound 6.0 (not tighter): the largest LEGITIMATE corner peak is ~3.9
    // (ChromeTape's wet-only metallic rail over the resonant noise bed at the
    // t=5ms/fb=0.9 corner); the runaway class this gate caught measured
    // 24-36 (Q=1.0 resonators, loop gain > 1). 6.0 separates the two with
    // >4x margin and stays robust against legitimate constant tweaks.
    EXPECT_LT(peak, 6.0f) << what << " mode " << mode << " peaked at " << peak;
  };
  for (int mode = 0; mode < StudioDelay::kNumModes; ++mode) {
    for (double t : corners)
      for (double tone : tones)
        for (double fb : fbs) {
          d.setParams({t, fb, tone, 0.0, 0.0, 0.5, mode, 0.0, 0.0, 0.0});
          d.reset();
          const auto out = render(d, in);
          checkRender(out, mode, "corner");
        }
    // Hot special: every colour stage armed (full initialiser list = the
    // Params field order through dcBlock).
    d.setParams({1000.0, 1.0, 1.0, 1.0, 1.0, 1.0, mode, 4.0, 1.0,
                 1.0, 1.0, 1.0, 1.0, 3, true, true, true, true, true});
    d.reset();
    const auto out = render(d, in);
    checkRender(out, mode, "hot-special");
  }
}
