// Studio Delay (EffectKind::StudioDelay): the 20-mode modelled delay engine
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

TEST(StudioDelayTest, AllModesAreBoundedAndFinite) {
  // dsp-invariant gate: render every mode (the loop is kNumModes-driven --
  // the name is deliberately count-agnostic) with a noise bed and confirm
  // the output is finite and bounded (a runaway feedback loop -> inf/NaN).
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

TEST(StudioDelayTest, TapsStayOutOfTheFeedbackLoop) {
  // Regression gate: taps A-D are summed into the WET output AFTER the loop
  // write, not into the recirculating read. The tap fracs (0.50/0.33/1.50/
  // 2.00) all phase-align at f = 100/T Hz, so the old in-loop tap sum
  // multiplied the loop gain by (1 + sum tapMix) -- 1.6x (Single) / 2.2x
  // (Quad) -- and the loop ran away for fb >= 0.625 / 0.455 (kMaxFeedback
  // 0.9 is reachable; there is no output clamp). With the taps out of the
  // loop, every style stays bounded and finite across the full feedback
  // sweep at the phase-aligned frequency (the old engine diverged there):
  //   - peak < 3.0 (the measured post-fix corner peak is 2.31 at style 4 /
  //     fb 0.9 -- the doubled Quad tapMix over the stable loop; the pre-fix
  //     engine grew 1.44x-1.98x PER PASS there and blew far past this).
  // The growth law is pinned on the PLUCK pass below, not on the steady
  // tone: a driven tone converges UP toward its steady state (the mid window
  // is still building at high fb), so a mid-vs-late ratio on the tone would
  // flag honest convergence. With the input stopped, no buildup source
  // remains and the tail must not compound.
  constexpr int kStyleCount = 5;  // 0=Single .. 4=Quad
  constexpr int kFbSteps = 13;    // 0 .. kMaxFeedback in >= 10 steps
  constexpr int kBlocks = 16;     // ~4.5 passes of the 300 ms tap
  auto rms = [](const std::vector<float>& v, int lo, int hi) {
    double sum = 0.0;
    const int a = std::max(0, lo);
    const int b = std::min(static_cast<int>(v.size()), hi);
    for (int i = a; i < b; ++i)
      sum += static_cast<double>(v[static_cast<size_t>(i)]) *
             static_cast<double>(v[static_cast<size_t>(i)]);
    return std::sqrt(sum / static_cast<double>(std::max(1, b - a)));
  };
  for (int style = 0; style < kStyleCount; ++style) {
    for (int step = 0; step < kFbSteps; ++step) {
      const double fb = StudioDelay::kMaxFeedback * step / (kFbSteps - 1);
      StudioDelay d;
      d.prepare(kFs);
      // Phase-aligned steady tone: T = 300 ms -> f = 100/T Hz. All four taps
      // enabled (the worst case for the old in-loop phase alignment).
      d.setParams({300.0, fb, 0.5, 0.0, 0.0, 0.5, 0, 0.0, 0.0, 0.0, 0.5, 0.0,
                   0.0, style, true, true, true, true, false, 0.5, 0.0});
      const auto in = makeSine(kBlocks * kBlock, 100.0 / 0.3, 0.3f);
      const auto out = render(d, in);
      float peak = 0.0f;
      for (float s : out) {
        ASSERT_TRUE(std::isfinite(s))
            << "style " << style << " fb " << fb << " produced non-finite";
        peak = std::max(peak, std::abs(s));
      }
      EXPECT_LT(peak, 3.0f)
          << "style " << style << " fb " << fb << " peaked at " << peak;
    }
  }
  // The bounded-crest growth law on a decaying input (pluck then silence) at
  // the runaway corner fb = kMaxFeedback: the pluck tail must not compound
  // (late-window RMS within 1.5x of the mid window; the pre-fix divergence
  // compounds >2x over that span). A strict per-window monotone decay is NOT
  // asserted: with the taps on, the 1.5T/2T tap echoes re-compose energy
  // across window boundaries, so adjacent windows may trade a few percent.
  for (int style = 0; style < kStyleCount; ++style) {
    StudioDelay d;
    d.prepare(kFs);
    d.setParams({300.0, StudioDelay::kMaxFeedback, 0.5, 0.0, 0.0, 0.5, 0, 0.0,
                 0.0, 0.0, 0.5, 0.0, 0.0, style, true, true, true, true, false,
                 0.5, 0.0});
    std::vector<float> in(kBlocks * static_cast<size_t>(kBlock), 0.0f);
    for (int i = 0; i < 4 * kBlock; ++i)
      in[static_cast<size_t>(i)] =
          std::sin(2.0 * M_PI * 440.0 * i / kFs) * 0.5f;
    const auto out = render(d, in);
    float peak = 0.0f;
    for (float s : out) {
      ASSERT_TRUE(std::isfinite(s))
          << "style " << style << " pluck produced non-finite";
      peak = std::max(peak, std::abs(s));
    }
    EXPECT_LT(peak, 3.0f) << "style " << style << " pluck peaked at " << peak;
    const double mid = rms(out, 4 * kBlock, 8 * kBlock);
    const double late = rms(out, kBlocks * kBlock - 4 * kBlock,
                            kBlocks * kBlock);
    EXPECT_LT(late, 1.5 * mid + 1e-9)
        << "style " << style << " pluck tail compounded: mid " << mid
        << " late " << late;
  }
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
  // rationale. Shiny Tape's wet also passes the wet-only metallic peak
  // (2.5 kHz, Q=3, ~4.2x deep); its skirt at 5775 Hz measures +0.22 dB, and
  // the Wave-4 chrome-gloss shelf (kSigChromeGlossHz 6.8 kHz, +0.32 mix) adds
  // ~+0.65 dB on top -- both folded into the expectation (the reading moved
  // -0.435 -> +0.219, measured; the biquad corner itself is unchanged). The
  // RevPitch loop level follower adds ~-0.27 dB at the 0.05 probe amplitude
  // (g = 1/(1+0.64*A)) -- inside the tolerance. The 0.05 amplitude also keeps
  // every probe LTI-transparent.
  struct Case { int mode; double noonHz; double expectedDb; };
  const Case cases[] = {
      {4, 6600.0, -3.10},                      // FET        Q=0.7 (Wave-6: the in-loop FET detector is gated to exact unity at the 0.05 probe amplitude -- 0.05 < 0.06 threshold -- so the reading is the bare corner; the strength pass's kSigFetColorK 3.25 wet-side tanh edge is unity-slope at zero (cubic term ~k^2*y^2/3), measured -3.120 -- inside the tolerance)
      {12, 5775.0, 0.22},                      // Shiny Tape Q=0.9 + skirt + gloss (Wave-4 retune)
      {11, 5225.0, -0.915},                    // Opto       Q=0.9 (Wave-6 retune: the reading used to fold in Sheen's 3900 Hz/Q1.2 gloss peak -- +3.89 dB at this corner, reading +2.98; the rebuilt optical voice has NO wet-side peak, so the reading is the bare biquad corner 20*log10(0.9) = -0.915, the same Q=0.9 precedent as RichPitch below. The in-loop optical detector is gated to exact unity at the 0.05 probe amplitude (0.05 < 0.12 threshold -> gr = 1); the kSigOptoWarmthK 0.18 warmth whisper adds ~+0.04 dB -- inside the tolerance)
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
  // revived laws: half-wave persistent 1-pole (Pitch/Tape/Worn Tape/Phase)
  // and the Tone fold into the BBD fc~1/T law reference (BBD/Grain Waver/
  // BBD Squash). Also pins the transparency anchor: tone=0 and tone=0.5 render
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
  // Wave 2 floor retune (the integer-wobble law this pin measured): the floor
  // 0.045 assumed the OLD integer-quantised wow -- an exact integer read
  // returned the dirac unsplit, so the peak was the tape core's own ~0.97x.
  // The continuous wow (the click fix; WetDelayBuffer.cpp:211-217 law) splits
  // a dirac read across two samples (worst case 0.5x at frac=0.5; measured
  // 0.0342 at this pin's deterministic 320 ms phase). The pin's SPIRIT is the
  // unity small-signal slope -- no makeup gain -- and lives in the CEILING
  // (unchanged at 0.055: the pre-wave makeup law read 0.0829 and still fails)
  // plus TapeFeedbackStaysAuthoritativeAtMaxFb (loop authority, unchanged).
  EXPECT_GE(e1, 0.030f);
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

// ---------------------------------------------------------------------------
// Wave 0 dead-knob pins. Each of these FAILS against the pre-wave engine
// (the knob was bit-dead or stateless -- see the audit probe's before table)
// and pins the revived law. Stability/identity pins are NOT touched here.
// ---------------------------------------------------------------------------

namespace {

// relRms between two same-length mono renders (the audit probe's metric).
double relRmsOf(const std::vector<float>& a, const std::vector<float>& b) {
  double sq = 0.0, sa = 0.0;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const double d = static_cast<double>(a[i]) - b[i];
    sq += d * d;
    sa += static_cast<double>(a[i]) * a[i];
  }
  return std::sqrt(sq) / (std::sqrt(sa) + 1e-12);
}

float maxDiffOf(const std::vector<float>& a, const std::vector<float>& b) {
  float m = 0.0f;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i)
    m = std::max(m, std::fabs(a[i] - b[i]));
  return m;
}

}  // namespace

TEST(StudioDelayTest, ModIsLiveAtDefaultModRateInEveryMode) {
  // Wave-0 pin: the noise-LFO law ran at 5% of modRateHz (first wrap ~20 s
  // away) and the LFO voices sat at their all-zero seed until the first
  // wrap, so Mod was BIT-DEAD at the default ModRate in the 12 noise-LFO
  // modes. The law now advances at modRateHz directly with a continuous
  // interpolated random walk (seeded, so it moves from sample 0); every
  // mode that offers Mod must move measurably at the DEFAULT ModRate 0.5.
  const auto in = makeNoise(8 * kBlock, 24680, 0.5f);  // > 2x the 300 ms tap
  for (int mode = 0; mode < StudioDelay::kNumModes; ++mode) {
    auto renderMod = [&](double mod) {
      StudioDelay d;
      d.prepare(kFs);
      // slots: time, fb, tone, spread, mod, modRate, mode, density, ducking,
      // eqLow -- modRate stays at its 0.5 DEFAULT (1 Hz).
      d.setParams({300.0, 0.5, 0.5, 0.0, mod, 0.5, mode, 0.0, 0.0, 0.0});
      return render(d, in);
    };
    const auto off = renderMod(0.0);
    const auto on = renderMod(1.0);
    EXPECT_GT(relRmsOf(off, on), 0.01)
        << "mode " << mode << " (" << StudioDelay::modeName(mode)
        << "): Mod is dead at the default ModRate";
  }
}

TEST(StudioDelayTest, ModRateMovesTheResampleModes) {
  // Wave-0 pin: Pitch/RichPitch advanced the resampler's read phase by a
  // FIXED 0.5 per sample and discarded its output, so ModRate was
  // bit-identical even with mod > 0 (the audit probe's only INERT-in-ctx
  // knob). The phase step is now modRateHz/sampleRate and the resampled
  // output is summed into the tap modulation.
  const auto in = makeNoise(8 * kBlock, 13579, 0.5f);  // > 2x the 300 ms tap
  for (int mode : {1, 13}) {
    auto renderRate = [&](double rate) {
      StudioDelay d;
      d.prepare(kFs);
      d.setParams({300.0, 0.5, 0.5, 0.0, 0.5, rate, mode, 0.0, 0.0, 0.0});
      return render(d, in);
    };
    const auto slow = renderRate(0.0);   // 0.05 Hz
    const auto fast = renderRate(1.0);   // 20 Hz
    EXPECT_GT(maxDiffOf(slow, fast), 1e-3)
        << "mode " << mode << " (" << StudioDelay::modeName(mode)
        << "): ModRate is dead with mod > 0";
  }
}

TEST(StudioDelayTest, DiffSizeIsHonoredInRevPitchAndPhaserDDL) {
  // Wave-0 pin: RevPitch hardcoded the 13+4 allpass stack and PhaserDDL a
  // fixed 4-section ladder, so diffSize was bit-identical in both even with
  // diffusion armed. RevPitch now honors the 4-vs-13 law (13+4 only at the
  // big size) and PhaserDDL scales its ladder depth (2 sections below 0.5,
  // 4 at/above it).
  const auto in = makeNoise(8 * kBlock, 2468, 0.5f);  // > 2x the 300 ms tap
  for (int mode : {7, 14}) {
    auto renderSize = [&](double size) {
      StudioDelay d;
      d.prepare(kFs);
      // density=2 arms diffusionOn_; slots ... density, ducking, eqLow,
      // diffSize (the 11th slot).
      d.setParams({300.0, 0.5, 0.5, 0.0, 0.0, 0.5, mode, 2.0, 0.0, 0.0, size});
      return render(d, in);
    };
    const auto small = renderSize(0.0);
    const auto large = renderSize(1.0);
    EXPECT_GT(maxDiffOf(small, large), 1e-4)
        << "mode " << mode << " (" << StudioDelay::modeName(mode)
        << "): diffSize is dead with density > 0";
  }
}

TEST(StudioDelayTest, DcBlockRemovesSteadyStateDc) {
  // Wave-0 pin: the dcBlock "blocker" was a stateless (1-a) scalar gain
  // (~0.99): it removed no DC (the audit probe read WEAK ~0.012 in every
  // mode). The real per-channel one-pole (the Delay.cpp form, kDcBlockHz)
  // must drive a constant-input steady state to ~0 while armed; while
  // unarmed the fb=0.5 loop stands at the 1/(1-fb) = 2.0 train.
  std::vector<float> in(32 * kBlock, 1.0f);  // ~2.7 s of constant +1.0 (the
                                             // fb=0.5 train settles well inside)
  auto renderDc = [&](bool on) {
    StudioDelay d;
    d.prepare(kFs);
    StudioDelay::Params p{300.0, 0.5, 0.5, 0.0, 0.0, 0.5, 0, 0.0, 0.0, 0.0};
    p.dcBlock = on;
    d.setParams(p);
    return render(d, in);
  };
  auto meanAbs = [](const std::vector<float>& v) {
    double s = 0.0;
    for (size_t i = v.size() - static_cast<size_t>(kBlock); i < v.size(); ++i)
      s += std::fabs(v[i]);
    return s / static_cast<double>(kBlock);
  };
  const double offMean = meanAbs(renderDc(false));
  const double onMean = meanAbs(renderDc(true));
  EXPECT_GT(offMean, 1.5);   // unarmed: the 2.0 steady-state train stands
  EXPECT_LT(onMean, 1e-3);   // armed: the DC is gone (blocker tail ~5 ms)
}

TEST(StudioDelayTest, SharedBranchToneDeepensAboveNoon) {
  // Wave-0 pin: the shared-branch (Pitch/Tape/Worn Tape/Phase) tone law
  // was alpha 0.9 above noon -- a ~17.6 kHz pole, barely audible on a
  // repeat. The depth is now 0.3 (pole ~9.2 kHz at tone=1); tone <= 0.5
  // stays bit-transparent (half-wave, pinned by ToneKnobAliveInRevivedModes
  // above). A dirac echo-1 through the 1-pole reads ~alpha, so tone=1 must
  // land near 0.7x the noon peak (the old law read 0.9x).
  for (int mode : {1, 5, 10, 14}) {
    StudioDelay d;
    d.prepare(kFs);
    d.setParams({320.0, 0.0, 0.5, 0.0, 0.0, 0.5, mode, 0.0, 0.0, 0.0});
    const int tap = d.latencySamples();
    ASSERT_GT(tap, 0);
    std::vector<float> in(2 * static_cast<size_t>(tap) + 64, 0.0f);
    in[0] = 0.2f;  // small signal: every shared-branch stage is unity here
    const auto outNoon = render(d, in);
    d.setParams({320.0, 0.0, 1.0, 0.0, 0.0, 0.5, mode, 0.0, 0.0, 0.0});
    d.reset();
    const auto outDark = render(d, in);
    // Wave-4 retune (mode 1): the always-on waver base (kSigWaverBase x on
    // pitchBaseSamp_) displaces the dirac echo ~+39 samples at this pin's
    // deterministic phase (the old base was ±~6 samples -- inside the window;
    // measured eNoon 0.0000 at ±16, 0.1094 at ±40+). The window follows the
    // displacement, and the upper ratio bound relaxes for mode 1 only: a
    // displaced dirac rides a MOVING read point, so the split lobes mix the
    // compander tail into the peak (measured ratio 0.876 vs the clean 0.700).
    // The shared-branch tone LAW itself is still pinned at full strength by
    // modes 5/10/14 -- identical code path, stationary echoes.
    const int win = (mode == 1) ? 128 : 16;
    const float upperRatio = (mode == 1) ? 0.95f : 0.78f;
    const float eNoon = peakInWindow(outNoon, tap - win, tap + win);
    const float eDark = peakInWindow(outDark, tap - win, tap + win);
    // Wave 2 floor retune (the integer-wobble law this pin measured): 0.15
    // assumed the OLD integer-quantised waver's exact dirac read (0.2 input
    // -> >= 0.15 aliveness floor). The continuous wow (the click fix) splits
    // the dirac across two samples -- worst case 0.5x = 0.10 (measured
    // 0.11-0.13 at these pins' deterministic phases). The floor keeps the
    // aliveness detection a dead mode (~0 output) still fails, and the pin's
    // spirit -- the tone knob's above-noon darkening -- is the eDark ratio
    // pair below, which is split-invariant (both renders read the same
    // deterministic wobble phase).
    ASSERT_GT(eNoon, 0.09f) << "mode " << mode;
    EXPECT_LT(eDark, upperRatio * eNoon)
        << "mode " << mode << ": the shared-branch tone is still the old "
        << "0.1-depth law";
    EXPECT_GT(eDark, 0.55f * eNoon) << "mode " << mode << ": over-darkened";
  }
}


// ---------------------------------------------------------------------------
// Wave 1: per-mode signature character (always-on stages; not gated behind
// Mod/Density/Duck -- those knobs modulate depth, they never create the
// character). Every pin below fails pre-Wave-1 by construction: the pairs it
// names were bit-identical or near-identical at defaults before.
// ---------------------------------------------------------------------------

namespace {

// Render an independent L/R pair (for pins that need true stereo input),
// returning the requested output channel in order.
std::vector<float> renderStereoCh(StudioDelay& d,
                                  const std::vector<float>& inL,
                                  const std::vector<float>& inR, int ch) {
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> out;
  out.reserve(inL.size());
  for (size_t off = 0; off < inL.size(); off += static_cast<size_t>(kBlock)) {
    const int n = static_cast<int>(std::min<size_t>(kBlock, inL.size() - off));
    buf.clear();
    for (int i = 0; i < n; ++i) {
      buf.setSample(0, i, inL[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, inR[off + static_cast<size_t>(i)]);
    }
    d.process(buf);
    for (int i = 0; i < n; ++i)
      out.push_back(buf.getSample(ch, i));
  }
  return out;
}

// Normalised RMS difference ||a-b|| / (||a|| + ||b||) -- the probe's
// distinctness metric (ModeDistinctness gate: >= 0.05 for every pair).
double pairNrmsd(const std::vector<float>& a, const std::vector<float>& b) {
  double diff = 0.0, na = 0.0, nb = 0.0;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const double da = static_cast<double>(a[i]);
    const double db = static_cast<double>(b[i]);
    const double dd = da - db;
    diff += dd * dd;
    na += da * da;
    nb += db * db;
  }
  const double den = std::sqrt(na) + std::sqrt(nb);
  return den > 1e-12 ? std::sqrt(diff) / den : 0.0;
}

// Fraction of adjacent sample pairs that are exactly equal -- the
// zero-order-hold staircase detector (Wave 1 LoFi's 24 kHz hold).
float equalNeighborFrac(const std::vector<float>& v, size_t from) {
  int equal = 0, total = 0;
  for (size_t i = std::max<size_t>(1, from); i < v.size(); ++i) {
    ++total;
    if (v[i] == v[i - 1]) ++equal;
  }
  return total > 0 ? static_cast<float>(equal) / static_cast<float>(total)
                   : 0.0f;
}

double rmsOf(const std::vector<float>& v) {
  double e = 0.0;
  for (float s : v) e += static_cast<double>(s) * s;
  return v.empty() ? 0.0 : std::sqrt(e / static_cast<double>(v.size()));
}

float peakOf(const std::vector<float>& v) {
  float p = 0.0f;
  for (float s : v) p = std::max(p, std::abs(s));
  return p;
}

// RMS over [from, to) samples. (Wave 6: moved up from the Wave-3 helper
// block -- the mode-4 FET pin above measures with it.)
double rmsSlice(const std::vector<float>& v, size_t from, size_t to) {
  const size_t end = std::min(to, v.size());
  if (from >= end) return 0.0;
  double e = 0.0;
  for (size_t i = from; i < end; ++i) e += static_cast<double>(v[i]) * v[i];
  return std::sqrt(e / static_cast<double>(end - from));
}

// Render one mode at engine-defaults-ish params with the given feedback,
// returning the mono (ch0) output of `noise` (pushed to both channels).
std::vector<float> renderMode(int mode, double feedback,
                              const std::vector<float>& noise) {
  StudioDelay d;
  d.prepare(kFs);
  d.setParams({300.0, feedback, 0.5, 0.0, 0.0, 0.5, mode, 0.0, 0.0, 0.0});
  return render(d, noise);
}

// Wave-5 helper: the musical/harmonic stimulus the family ear-check collapsed
// on (the documented generator): strummed Am-F-C-G chords, one chord per 2 s,
// notes staggered 35 ms (a real strum), each note a 1/k harmonic stack
// (k<=8 -- the top partial lands at ~3.5 kHz for the 440 Hz chord root) x two
// voices detuned +/-0.15% (a plucked string's chorus), 8 ms attack, 1.6 s
// exponential decay (chords ring INTO the next chord -- sustained harmonic
// content between strums). No clicks/noise: harmonic/sustained material.
// The bright pluck train's transients were MASKING the family collapse; this
// exposes it (the user's ears: "all the digital modes sound very similar").
std::vector<float> makeMusicalChords(double seconds, unsigned seed = 7u) {
  const int n = static_cast<int>(kFs * seconds);
  std::vector<float> x(static_cast<size_t>(n), 0.0f);
  std::mt19937 rng(seed);
  std::uniform_real_distribution<float> u(-1.0f, 1.0f);
  static const double kChords[4][4] = {
      {220.00, 261.63, 329.63, 440.00},  // Am
      {174.61, 220.00, 261.63, 349.23},  // F
      {196.00, 261.63, 329.63, 392.00},  // C
      {196.00, 246.94, 293.66, 392.00}};  // G
  const double chordPeriod = 2.0, strum = 0.035;
  for (double t0 = 0.05; t0 < seconds; t0 += chordPeriod) {
    const int ci = static_cast<int>(std::lround(t0 / chordPeriod)) % 4;
    for (int note = 0; note < 4; ++note) {
      const double f = kChords[ci][note];
      const int start = static_cast<int>((t0 + note * strum) * kFs);
      const int ring = std::min(n - start, static_cast<int>(1.8 * kFs));
      const float det = 0.0015f * u(rng);  // +/-0.15% voice detune
      for (int i = 0; i < ring; ++i) {
        const double t = static_cast<double>(i) / kFs;
        const double env = std::min(1.0, t / 0.008) * std::exp(-t / 1.6);
        double s = 0.0;
        for (int k = 1; k <= 8; ++k) s += std::sin(2.0 * kPi * f * k * t) / k;
        double s2 = 0.0;
        for (int k = 1; k <= 8; ++k)
          s2 += std::sin(2.0 * kPi * f * (1.0 + det) * k * t) / k;
        x[static_cast<size_t>(start) + static_cast<size_t>(i)] +=
            static_cast<float>(0.11 * env * (s + s2));
      }
    }
  }
  return x;
}

// Wave-5 helper: Goertzel single-bin power at f over [start, end) -- the dirt
// ladder's saturation dose metric (same recurrence as the audit probe's).
double goertzelPower(const std::vector<float>& v, int start, double f) {
  const double w = 2.0 * kPi * f / kFs;
  const double c = 2.0 * std::cos(w);
  double q1 = 0.0, q2 = 0.0;
  for (int i = start; i < static_cast<int>(v.size()); ++i) {
    const double q0 = c * q1 - q2 + v[static_cast<size_t>(i)];
    q2 = q1;
    q1 = q0;
  }
  return q1 * q1 + q2 * q2 - c * q1 * q2;
}

}  // namespace

TEST(StudioDelayTest, NoTwoModesAreBitIdenticalAtDefaults) {
  // Wave-1 gate: at engine defaults every pair of the 20 modes must differ
  // bit-wise AND clear the probe's distinctness gate (nrmsd >= 0.05).
  // Pre-Wave-1: 8 pairs were bit-identical (Digital=Pitch=Phase=Crystal,
  // BBD=Grain Waver, Tape=Worn Tape), BBD Squash/BBD sat at 0.0099 and
  // Ghost/Analog at 0.048. (Names as of Wave 4; the pin's history is older.)
  const auto noise = makeNoise(4 * kBlock, 20260101, 0.3f);
  std::vector<std::vector<float>> outs;
  // Wave-6: rendered inline (not via renderMode) so this pin can reset()
  // after setParams -- the audit probe's flow (prepare -> setParams ->
  // reset), the flow that set the 0.05 gate. reset() re-applies the
  // mode-keyed signature seeding (the Wave-1 tapeWowPhase deterministic-
  // transport-start law): without it the wow phases are seeded inside
  // prepare() under the DEFAULT mode 0, and Tape vs Opto Tape (18) share one
  // wow trajectory -- in this 0.4 s window (a single echo) they then collapse
  // to 0.0141. For modes without a mode-keyed offset the seeding is the same
  // constants, so only the Worn/Opto-Tape rows move; ResetClearsEvery-
  // FilterState pins that reset() leaves clean state.
  for (int mode = 0; mode < StudioDelay::kNumModes; ++mode) {
    StudioDelay d;
    d.prepare(kFs);
    d.setParams({300.0, 0.5, 0.5, 0.0, 0.0, 0.5, mode, 0.0, 0.0, 0.0});
    d.reset();
    outs.push_back(render(d, noise));
  }
  ASSERT_EQ(outs.size(), static_cast<size_t>(StudioDelay::kNumModes));

  double minPair = 1.0;
  int minA = -1, minB = -1;
  for (int a = 0; a < StudioDelay::kNumModes; ++a) {
    for (int b = a + 1; b < StudioDelay::kNumModes; ++b) {
      const double nrmsd =
          pairNrmsd(outs[static_cast<size_t>(a)], outs[static_cast<size_t>(b)]);
      EXPECT_GT(nrmsd, 0.0) << StudioDelay::modeName(a) << " and "
                            << StudioDelay::modeName(b)
                            << " are bit-identical at defaults";
      EXPECT_GE(nrmsd, 0.05) << StudioDelay::modeName(a) << " vs "
                             << StudioDelay::modeName(b) << " nrmsd " << nrmsd;
      if (nrmsd < minPair) {
        minPair = nrmsd;
        minA = a;
        minB = b;
      }
    }
  }
  std::printf("-- NoTwoModesAreBitIdenticalAtDefaults: MIN pair %s <-> %s "
              "nrmsd %.4f --\n",
              StudioDelay::modeName(minA), StudioDelay::modeName(minB),
              minPair);
}

TEST(StudioDelayTest, BbdSignatureNoiseFloorAccumulatesOnSilence) {
  // Wave-1 pin: BBD's xorshift write-noise (kBbdNoiseAmp * sqrt(1-fb^2),
  // the BbdDelay law) keeps the loop alive with a silent input at high
  // feedback -- the wet output is never exactly zero. Pre-Wave-1 BBD with
  // silence was bit-silent. Digital stays exactly silent (the contrast:
  // the source is mode-specific, not a global dither).
  const std::vector<float> silence(8 * kBlock, 0.0f);

  const auto bbdOut = renderMode(2, 0.9, silence);
  EXPECT_GT(rmsOf(bbdOut), 1e-6);

  const auto digOut = renderMode(0, 0.9, silence);
  EXPECT_FLOAT_EQ(peakOf(digOut), 0.0f);
}

TEST(StudioDelayTest, TapeNoiseBedIsAlwaysOn) {
  // Wave-1 pin: Tape's analog noise bed (hiss through the 3 kHz LP at
  // kSigTapeBedAmp, the TapeEcho noise law) is always on -- with a silent
  // input the wet output still carries the bed. Pre-Wave-1 Tape with
  // silence was bit-silent; Digital stays exactly silent (contrast).
  const std::vector<float> silence(8 * kBlock, 0.0f);

  const auto tapeOut = renderMode(5, 0.5, silence);
  EXPECT_GT(rmsOf(tapeOut), 1e-6);

  const auto digOut = renderMode(0, 0.5, silence);
  EXPECT_FLOAT_EQ(peakOf(digOut), 0.0f);
}

TEST(StudioDelayTest, WornTapeDiffersFromTapeAtZeroDuck) {
  // Wave-1 pin: with duck=0, Worn Tape (ex "Tape Duck", Wave-4 rename) and
  // Tape were bit-identical (nrmsd 0.0000). Worn Tape now runs the wow-phase
  // offsets {0.31, 0.17, 0.43} (a different wow trajectory decorrelates the
  // noise drive), a 10x bed and the dropout generator -- the pair must be
  // measurably distinct.
  const auto noise = makeNoise(6 * kBlock, 777, 0.4f);
  const auto tape = renderMode(5, 0.5, noise);
  const auto wornTape = renderMode(10, 0.5, noise);
  EXPECT_GE(pairNrmsd(tape, wornTape), 0.05);
}

TEST(StudioDelayTest, GrainWaverDiffersFromBBDAtZeroDuck) {
  // Wave-1 pin: with duck=0, Grain Waver (ex "Pitch Duck", Wave-4 rename) and
  // BBD were bit-identical (nrmsd 0.0000). Grain Waver now carries the
  // always-on resampler-base waver on top of the BBD chain (Wave 4: scaled to
  // kSigWaverBase x -- an audible glide at Mod=0) -- the pair must be
  // measurably distinct.
  const auto noise = makeNoise(6 * kBlock, 4242, 0.4f);
  const auto bbd = renderMode(2, 0.5, noise);
  const auto grainWaver = renderMode(3, 0.5, noise);
  EXPECT_GE(pairNrmsd(bbd, grainWaver), 0.05);
  // Wave-5 (the user ear-check at Mod=0): the nrmsd proxy is SATURATED for
  // this pair (the waver's time-smear dominates the sample-level difference:
  // pre-fix 0.684/0.644/0.732 on noise/musical/sustained -- numerically
  // distinct, perceptually "the same grain bed"), so the tight floor rides
  // the MUSICAL material where the deeper base (kSigGrainWaverBase x10.5)
  // and the mode-3 grain blend (kSigBBDGrainWaverBlend 0.52) moved the pair
  // the most (pre-fix 0.644 fails 0.70; the glide depth itself is pinned by
  // WaverGlideIsAudibleAtModZero's retuned floor).
  const auto chords = makeMusicalChords(4.0);
  EXPECT_GE(pairNrmsd(renderMode(2, 0.5, chords), renderMode(3, 0.5, chords)),
            0.70);
}

TEST(StudioDelayTest, BBDSquashDiffersFromBBDAtZeroDuck) {
  // Wave-1 pin: with duck=0, BBD Squash (ex "BBD Duck", Wave-4 rename) and
  // BBD were near-identical (nrmsd 0.0099). BBD Squash now runs the compander
  // pump stage (the bbdchorus expander law, capped at unity; Wave 4: deeper
  // TCs) and a coarser grain blend -- the pair must be measurably distinct.
  const auto noise = makeNoise(6 * kBlock, 31415, 0.4f);
  const auto bbd = renderMode(2, 0.5, noise);
  const auto bbdSquash = renderMode(6, 0.5, noise);
  EXPECT_GE(pairNrmsd(bbd, bbdSquash), 0.05);
}

TEST(StudioDelayTest, PitchDiffersFromDigitalAtZeroMod) {
  // Wave-1 pin: at mod=0, Pitch and Digital were bit-identical (nrmsd 0.0000).
  // Pitch now carries the always-on resampler-base waver (kSigPitchBaseMs,
  // Wave 4: scaled to kSigWaverBase x -- the old base measured inaudible,
  // ±~6 samples of arrival deviation, and Pitch at Mod=0 read as Digital).
  // Floor retuned 0.05 -> 0.30 (Wave-4 measured 0.7018; pre-Wave-4 0.6754):
  // the always-on glide is now the mode's audible character at Mod=0.
  const auto noise = makeNoise(6 * kBlock, 2718, 0.4f);
  const auto digital = renderMode(0, 0.5, noise);
  const auto pitch = renderMode(1, 0.5, noise);
  EXPECT_GE(pairNrmsd(digital, pitch), 0.30);
}

TEST(StudioDelayTest, LoFiHoldStaircasesTheWet) {
  // Wave-1 pin: LoFi's 24 kHz zero-order hold (kSigLoFiDiv=2, the
  // WetDelayBuffer law) duplicates every other wet sample: on a smooth
  // 100 Hz tone the LoFi output has adjacent samples exactly equal about
  // half the time; Digital's 100 Hz samples never are. Pre-Wave-1 LoFi
  // was bit-identical to Digital.
  std::vector<float> in(6 * kBlock);
  for (size_t i = 0; i < in.size(); ++i)
    in[i] = 0.3f * std::sin(2.0 * M_PI * 100.0 * static_cast<double>(i) / kFs);
  // Measure after the first echo lands: the engine is wet-only, so the
  // output is silent (all-equal zeros) before the tap -- that prefix would
  // dominate the equal-neighbor statistic.
  const size_t from = static_cast<size_t>(300.0 * 0.001 * kFs) + kBlock;
  const auto lofi = renderMode(9, 0.0, in);
  const auto digital = renderMode(0, 0.0, in);
  EXPECT_GT(equalNeighborFrac(lofi, from), 0.25f);
  EXPECT_LT(equalNeighborFrac(digital, from), 0.05f);
}

// (Wave 6: ClarityCrosstalkBleedsIntoSilentChannel RETIRED -- the crosstalk
// bleed left mode 11 with the Sheen -> Opto rebuild (the user decision:
// "Hifi could be replaced with a FET voice" + Sheen was the measured-weakest
// voice). The quantise/crosstalk LAWS stay for their other users (LoFi mode
// 9 keeps the 12-bit + 24 kHz hold; WetDelayBuffer/RackDelay keeps its own
// crosstalk). Mode 11's replacement pin is
// OptoVoiceCompressesHotSignalProgramDependently below.)

TEST(StudioDelayTest, ChromeTapeFeedthroughTicksOnSilence) {
  // Wave-1 pin: ChromeTape's clock feedthrough (kSigClockFeedthrough=1.0e-4
  // per grain tick at kSigChromeClockDiv=8, the bbd.cpp law; Wave 2 reduced
  // it from 3.16e-4 -- the 6 kHz tick rate read as HF background fizz) ticks
  // even on silence -- pre-Wave-1 ChromeTape with silence was bit-silent.
  // Digital stays exactly silent (contrast).
  const std::vector<float> silence(8 * kBlock, 0.0f);

  const auto chromeOut = renderMode(12, 0.5, silence);
  EXPECT_GT(rmsOf(chromeOut), 1e-6);

  const auto digOut = renderMode(0, 0.5, silence);
  EXPECT_FLOAT_EQ(peakOf(digOut), 0.0f);
}

TEST(StudioDelayTest, GhostHalfTimeGhostTapAnswersTheClick) {
  // Wave-1 pin: Ghost's always-on ghost tap (kSigGhostTapLevel=0.045, the
  // dub lattice -- a low copy of the line read at half the tap) answers a
  // click with a small second echo at tap/2 that Digital does not have.
  // Pre-Wave-1 the half-tap window was empty for Ghost.
  std::vector<float> in(4 * kBlock, 0.0f);
  in[0] = 1.0f;  // click

  StudioDelay ghost;
  ghost.prepare(kFs);
  ghost.setParams({300.0, 0.0, 0.5, 0.0, 0.0, 0.5, 8, 0.0, 0.0, 0.0});
  const int tap = ghost.latencySamples();
  ASSERT_GT(tap, 0);
  const auto ghostOut = render(ghost, in);
  // The ghost echo lands at tap/2 +/- the organic drift (±~7 samples);
  // level ~0.045 of the click.
  EXPECT_GT(peakInWindow(ghostOut, tap / 2 - 16, tap / 2 + 16), 0.02f);

  StudioDelay digital;
  digital.prepare(kFs);
  digital.setParams({300.0, 0.0, 0.5, 0.0, 0.0, 0.5, 0, 0.0, 0.0, 0.0});
  const auto digOut = render(digital, in);
  EXPECT_LT(peakInWindow(digOut, tap / 2 - 16, tap / 2 + 16), 0.005f);
}

TEST(StudioDelayTest, RichPitchCompanderCompressesAboveReference) {
  // Wave-1 pin: Lush's normalised compander (kSigRichCompRef -- Wave 4 deep
  // 0.05 -> 0.09, gain (1+ref)/(1+thr), the bbdchorus expander law capped at
  // unity) pulls a hot signal down: a loud 100 Hz tone comes out of Lush
  // quieter relative to its input than Digital's near-unity pass. Pre-Wave-1
  // the ratio was ~1.0 (the pair differed only by the dead resampler). Wave-4
  // bound retune 0.8 -> 0.65 (measured 0.5765 at the deepened reference --
  // the breathing is now strong enough to pin, not just present).
  std::vector<float> in(6 * kBlock);
  for (size_t i = 0; i < in.size(); ++i)
    in[i] = 0.9f * std::sin(2.0 * M_PI * 100.0 * static_cast<double>(i) / kFs);
  const size_t from = kBlock;  // skip the compander's initial attack

  auto peakAfter = [&](const std::vector<float>& v) {
    float p = 0.0f;
    for (size_t i = from; i < v.size(); ++i)
      p = std::max(p, std::abs(v[i]));
    return p;
  };

  const auto rich = renderMode(13, 0.0, in);
  const auto digital = renderMode(0, 0.0, in);
  const float richPeak = peakAfter(rich);
  const float digPeak = peakAfter(digital);
  EXPECT_GT(richPeak, 0.05f);  // compressed, not muted
  EXPECT_LT(richPeak, 0.65f * digPeak);
}

TEST(StudioDelayTest, AnalogSaturationCompressesHotPeaks) {
  // Wave-1 pin: Analog's tanh core (kSigAnalogSatGain=1.2, tanh(1.2x)/1.2,
  // the Delay tapeCore law) compresses hot peaks: a 0.9-amplitude tone
  // peaks below 0.85x its input through Analog (the law predicts ~0.73x)
  // while Digital passes it near unity. Pre-Wave-1 the pair was
  // bit-identical.
  std::vector<float> in(4 * kBlock);
  for (size_t i = 0; i < in.size(); ++i)
    in[i] = 0.9f * std::sin(2.0 * M_PI * 1000.0 * static_cast<double>(i) / kFs);

  const auto analog = renderMode(16, 0.0, in);
  const auto digital = renderMode(0, 0.0, in);
  EXPECT_LT(peakOf(analog), 0.85f * 0.9f);
  EXPECT_GT(peakOf(digital), 0.9f * 0.9f);
}

TEST(StudioDelayTest, FetSqueezesHotSignalProgramDependently) {
  // Wave-6 pin (REPLACES HiFiHaasOffsetsTheSides -- the Haas widening
  // identity that pin measured is retired with the mode-4 rebuild:
  // HiFi -> FET, the user decision "Hifi could be replaced with a FET
  // voice"; the thinnest remaining concept). Mode 4 runs the GENERIC FET
  // compressor's four-amp sum IN the loop (the Compressor_Fet detectorFet
  // shape at fixed emulation times: fast peak pair + slow energy pair off
  // the feedback tap, the JFET parabolic GR law re-anchored deeper, the
  // 50/50 blend, the slow leg's +3 dB program-dependent swell; the
  // StudioDelay.cpp mode-4 block). Measured at these levels: hot/quiet
  // output ratio 3.54 (vs the 18x input ratio), the quiet pass at EXACT
  // unity below the knee, the hot gain 0.196 (downward only), and the burst
  // tail early/late 0.570. The FET release (120 ms + the feedback tap) makes
  // the program tail SHORT -- the early window rides right behind the burst
  // echo (the 100 ms tap puts the burst end at out-time 0.40 s), unlike the
  // mode-18 optical pin's [0.5,0.8) (450 ms cell). Pre-change (HiFi: no
  // detector at all) every ratio reads ~1.0 and every assertion fails.
  // Strength pass (the ear-check "could be stronger"): threshold 0.09 -> 0.06
  // and release 60 -> 120 ms deepened the squeeze (hot gain 0.269 -> 0.196,
  // ratio 4.84 -> 3.54, early/late 0.668 -> 0.570); the bounds below are
  // unchanged -- the deeper law moves the measurements AWAY from every one.
  // Wave-7 (the ear-check on the strength build: "the repeats volume wise are
  // getting squashed a bit so it needs a slight volume compensation"): the
  // wet-side program-dependent makeup (kSigFetMakeupK 0.6 keyed to the
  // engagement-memory envelope fetMkEnv_, 2000 ms release, OUT of the loop --
  // the StudioDelay.cpp case-4 wet line). Re-measured at these levels: hot
  // gain 0.196 -> 0.288, ratio 3.54 -> 5.22 (bounds unchanged -- the makeup
  // moves both AWAY from them), early/late 0.570 -> 0.668 (CLOSER to the 0.8
  // bound by design: the memory lifts the burst tail's early window harder
  // than the late one; the 2000 ms release was chosen over 1200 to keep 16%
  // margin), and quietGain UNCHANGED at 0.993 -- the envelope is exactly 0
  // while the detector is gated, so this band now also guards the makeup's
  // quiet transparency (CompressorMakeupLiftsHotWithoutTouchingQuiet pins the
  // hot-side lift floor).
  auto renderFet = [](const std::vector<float>& in) {
    StudioDelay d;
    d.prepare(kFs);
    // fb=0 isolates the wet transfer from the feedback path (the mode-18
    // pin's harness).
    d.setParams({100.0, 0.0, 0.5, 0.0, 0.0, 0.5, 4, 0.0, 0.0, 0.0});
    return render(d, in);
  };
  const auto hotIn = makeSine(2 * kFs, 440.0, 0.9f);
  const auto quietIn = makeSine(2 * kFs, 440.0, 0.05f);
  const auto hotOut = renderFet(hotIn);
  const auto quietOut = renderFet(quietIn);
  // (1) Compression: the 18x input ratio must come out well under 18x (the
  //     fast pair clamps; the slow body + swell push the held level down).
  const double ratio = rmsSlice(hotOut, kFs, 2 * kFs) /
                       (rmsSlice(quietOut, kFs, 2 * kFs) + 1e-12);
  EXPECT_LT(ratio, 8.0) << "FET does not compress the hot pass (ratio "
                        << ratio << ")";
  // (2) Unity at small signal (the hot-signal gating, the mode-18
  //     precedent): below the knee the blend is EXACTLY 1 (the LUT early-
  //     return); the band leaves room for the biquad's 440 Hz pass at the
  //     6.6 kHz noon corner (~unity) but fails any makeup/attenuation.
  const double quietGain = rmsSlice(quietOut, kFs, 2 * kFs) /
                           (rmsSlice(quietIn, kFs, 2 * kFs) + 1e-12);
  EXPECT_GE(quietGain, 0.98)
      << "FET is not transparent at small signal (gain " << quietGain << ")";
  EXPECT_LE(quietGain, 1.02);
  // (3) Downward overall: the hot pass never gains to unity -- the Wave-7
  //     program-dependent makeup lifts it (0.196 -> 0.288) but the squeeze
  //     dominates; the bound catches any static or unscaled makeup.
  const double hotGain = rmsSlice(hotOut, kFs, 2 * kFs) /
                         (rmsSlice(hotIn, kFs, 2 * kFs) + 1e-12);
  EXPECT_LT(hotGain, 0.9)
      << "FET adds makeup gain (not downward-only): " << hotGain;
  // (4) Program dependence (the release memory): a 300 ms hot burst then
  //     quiet -- the residual squeeze rides the quiet tail right behind the
  //     burst echo, then recovers (measured 0.570; the 120 ms slow-pair
  //     release keeps the residual squeeze in the early window).
  std::vector<float> burstIn(2 * kFs);
  for (size_t i = 0; i < burstIn.size(); ++i) {
    const double t = static_cast<double>(i) / kFs;
    const double amp = (t < 0.3) ? 0.9 : 0.05;
    burstIn[i] = static_cast<float>(amp * std::sin(2.0 * M_PI * 440.0 * t));
  }
  const auto burstOut = renderFet(burstIn);
  const double early = rmsSlice(burstOut, static_cast<size_t>(0.40 * kFs),
                                static_cast<size_t>(0.46 * kFs));
  const double late = rmsSlice(burstOut, static_cast<size_t>(1.6 * kFs),
                               static_cast<size_t>(1.9 * kFs));
  EXPECT_LT(early / (late + 1e-12), 0.8)
      << "FET shows no program-dependent release (early/late "
      << early / (late + 1e-12) << ")";
}

TEST(StudioDelayTest, QuartzCrystalPeakSparklesAtTenK) {
  // Wave-1 pin: Quartz's crystal resonance (metallicPeak at
  // kSigQuartzPeakHz=10k, Q=1.2, +2 dB) lifts a 10 kHz tone above
  // Digital's transparent noon pass. Pre-Wave-1 the pair was
  // bit-identical.
  std::vector<float> in(6 * kBlock);
  for (size_t i = 0; i < in.size(); ++i)
    in[i] = 0.05f * std::sin(2.0 * M_PI * 10000.0 * static_cast<double>(i) / kFs);

  const auto quartz = renderMode(15, 0.0, in);
  const auto digital = renderMode(0, 0.0, in);
  const int tap = static_cast<int>(300.0 * 0.001 * kFs);
  const float quartzPeak = peakInWindow(quartz, tap - 64, tap + 64);
  const float digPeak = peakInWindow(digital, tap - 64, tap + 64);
  EXPECT_GT(quartzPeak, 1.1f * digPeak);
}

TEST(StudioDelayTest, PhaserDDLCombSweepsAtDefaults) {
  // Wave-1 pin: PhaserDDL's parallel all-pass ladder (kSigPhaserHz=0.31,
  // kSigPhaserDepth=0.18, centre 0.72 -- the SRFilters first-order all-pass
  // law) modulates a moving comb on the wet even at defaults. Pre-Wave-1
  // PhaserDDL was bit-identical to Digital (nrmsd 0.0000).
  const auto noise = makeNoise(6 * kBlock, 1618, 0.4f);
  const auto phaser = renderMode(14, 0.5, noise);
  const auto digital = renderMode(0, 0.5, noise);
  EXPECT_GE(pairNrmsd(phaser, digital), 0.05);
}

// ---------------------------------------------------------------------------
// Wave 2B: Width (M/S fold of the wet, scheme (a) -- the RackDelay law).
// The fold runs post-stereo-sum in process() (StudioDelay.cpp): w = 2*width,
// the w != 1 guard skips it exactly at width=0.5 (native, bit-identical),
// width=0 collapses to the mono mid on both channels, width=1 doubles the
// side. The pins drive a Dual style with a Spread offset so the wet carries
// real side material (a mono-mirrored input would make every width render
// identical -- the AllParamsSweep exemption shape).
// ---------------------------------------------------------------------------

namespace {

// Decorrelated stereo burst for the width pins.
void widthPinInput(std::vector<float>& inL, std::vector<float>& inR) {
  inL.resize(4 * kBlock);
  inR.resize(4 * kBlock);
  for (size_t i = 0; i < inL.size(); ++i) {
    const double t = static_cast<double>(i) / kFs;
    inL[i] = 0.3f * std::sin(2.0 * M_PI * 1000.0 * t);
    inR[i] = 0.3f * std::sin(2.0 * M_PI * 700.0 * t);
  }
}

// Render ONE stereo pass (both channels out of a single process() call -- the
// fold is post-stereo-sum, so the pin must see both channels of the same
// pass; renderStereoCh's per-channel calls would run the engine twice).
void renderStereoPair(StudioDelay& d, const std::vector<float>& inL,
                      const std::vector<float>& inR, std::vector<float>& outL,
                      std::vector<float>& outR) {
  juce::AudioBuffer<float> buf(2, kBlock);
  outL.clear();
  outR.clear();
  outL.reserve(inL.size());
  outR.reserve(inL.size());
  for (size_t off = 0; off < inL.size(); off += static_cast<size_t>(kBlock)) {
    const int n = static_cast<int>(std::min<size_t>(kBlock, inL.size() - off));
    buf.clear();
    for (int i = 0; i < n; ++i) {
      buf.setSample(0, i, inL[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, inR[off + static_cast<size_t>(i)]);
    }
    d.process(buf);
    for (int i = 0; i < n; ++i) {
      outL.push_back(buf.getSample(0, i));
      outR.push_back(buf.getSample(1, i));
    }
  }
}

// The pins' engine params: Dual style + Spread offset (side material),
// everything else at engine defaults (width untouched = 0.5 native).
StudioDelay::Params widthPinParams() {
  StudioDelay::Params p;
  p.style = 1;
  p.spread = 0.5;
  p.mod = 0.5;
  return p;
}

}  // namespace

TEST(StudioDelayTest, WidthMonoFoldsSidesAtZero) {
  std::vector<float> inL, inR;
  widthPinInput(inL, inR);

  StudioDelay native;
  native.prepare(kFs);
  native.setParams(widthPinParams());  // same base params, width = 0.5
  std::vector<float> nL, nR;
  renderStereoPair(native, inL, inR, nL, nR);

  StudioDelay mono;
  mono.prepare(kFs);
  StudioDelay::Params mp = widthPinParams();
  mp.width = 0.0;
  mono.setParams(mp);
  std::vector<float> mL, mR;
  renderStereoPair(mono, inL, inR, mL, mR);

  // Non-vacuity: the native image really carries side material.
  float sidePeak = 0.0f;
  for (size_t i = 0; i < nL.size(); ++i)
    sidePeak = std::max(sidePeak, std::abs(nL[i] - nR[i]));
  ASSERT_GT(sidePeak, 1e-3);

  // width=0 folds the wet to the mono mid on BOTH channels: L == R exactly
  // (the fold computes m + 0*s and m - 0*s -- the same float), and that mid
  // is the mid of the native (width=0.5) image, bit-exact (same expression).
  ASSERT_GT(peakOf(mL), 1e-4);
  for (size_t i = 0; i < mL.size(); ++i) {
    EXPECT_FLOAT_EQ(mL[i], mR[i]) << "sample " << i;
    EXPECT_FLOAT_EQ(mL[i], 0.5f * (nL[i] + nR[i])) << "sample " << i;
  }
}

TEST(StudioDelayTest, WidthDefaultIsTransparent) {
  std::vector<float> inL, inR;
  widthPinInput(inL, inR);

  // The default render (width untouched = 0.5) is bit-identical to an
  // explicit width=0.5 render, and the w != 1 guard skips the fold entirely:
  // the native L/R image passes through untouched. True pre-width
  // bit-identity is covered by the suite itself -- every pre-width pin
  // renders at the default, so any fold change at 0.5 would break the
  // exact-float pins (TapeSaturationIsUnityAtSmallSignal & co).
  StudioDelay def;
  def.prepare(kFs);
  def.setParams(widthPinParams());  // width untouched = 0.5
  std::vector<float> dL, dR;
  renderStereoPair(def, inL, inR, dL, dR);
  StudioDelay explicitHalf;
  explicitHalf.prepare(kFs);
  StudioDelay::Params hp = widthPinParams();
  hp.width = 0.5;
  explicitHalf.setParams(hp);
  std::vector<float> hL, hR;
  renderStereoPair(explicitHalf, inL, inR, hL, hR);
  for (size_t i = 0; i < dL.size(); ++i) {
    EXPECT_FLOAT_EQ(dL[i], hL[i]) << "sample " << i;
    EXPECT_FLOAT_EQ(dR[i], hR[i]) << "sample " << i;
  }
  // The image survives: no accidental fold at the default (L != R).
  float diffPeak = 0.0f;
  for (size_t i = 0; i < dL.size(); ++i)
    diffPeak = std::max(diffPeak, std::abs(dL[i] - dR[i]));
  EXPECT_GT(diffPeak, 1e-3);
}

TEST(StudioDelayTest, WidthExtendedDoublesSideAtOne) {
  std::vector<float> inL, inR;
  widthPinInput(inL, inR);

  StudioDelay native;
  native.prepare(kFs);
  native.setParams(widthPinParams());  // same base params, width = 0.5
  std::vector<float> nL, nR;
  renderStereoPair(native, inL, inR, nL, nR);

  StudioDelay ext;
  ext.prepare(kFs);
  StudioDelay::Params ep = widthPinParams();
  ep.width = 1.0;
  ext.setParams(ep);
  std::vector<float> eL, eR;
  renderStereoPair(ext, inL, inR, eL, eR);

  // w = 2*width: against the native (w=1) image the side gain doubles while
  // the mid is untouched -- side(width=1) = 2 * side(width=0.5), mid equal.
  float sidePeak = 0.0f;
  for (size_t i = 0; i < nL.size(); ++i) {
    sidePeak = std::max(sidePeak, std::abs(nL[i] - nR[i]));
    const float sideN = nL[i] - nR[i];
    const float sideE = eL[i] - eR[i];
    EXPECT_NEAR(sideE, 2.0f * sideN, 1e-6f) << "sample " << i;
    EXPECT_NEAR(eL[i] + eR[i], nL[i] + nR[i], 1e-6f) << "sample " << i;
  }
  ASSERT_GT(sidePeak, 1e-3) << "pin vacuous without side material";
}

// ---------------------------------------------------------------------------
// Wave 3 pins: the three new modes (17 Tremolo / 18 Opto / 19 Trance Gate).
// Each FAILS against the pre-Wave-3 engine, where the mode int clamped to 16
// (Analog) -- the clamped render carries none of the signature below.
// ---------------------------------------------------------------------------

namespace {

// Short-window RMS envelope ratio (max/min) -- the AMPLITUDE modulation
// depth of a render. `win`-sample windows over the render, skipping the
// first `skip` samples (the tap fill-in must not mask the gate). A render
// whose quietest window is silent returns a large sentinel (the gate closed
// completely -- the deepest chop possible).
float windowRmsRatio(const std::vector<float>& v, int win, size_t skip) {
  float mx = 0.0f, mn = 1e30f;
  bool any = false;
  for (size_t i = skip; i + static_cast<size_t>(win) <= v.size();
       i += static_cast<size_t>(win)) {
    double sq = 0.0;
    for (int j = 0; j < win; ++j) {
      const double s = v[i + static_cast<size_t>(j)];
      sq += s * s;
    }
    const float r = static_cast<float>(std::sqrt(sq / win));
    mx = std::max(mx, r);
    mn = std::min(mn, r);
    any = true;
  }
  if (!any) return 1.0f;
  if (mn <= 1e-6f) return 1e6f;
  return mx / mn;
}

}  // namespace

TEST(StudioDelayTest, TremoloGatesTheWetAtModRate) {
  // Wave-3 pin: mode 17 is the engine's first AMPLITUDE modulator -- a
  // triangle LFO at the Mod Rate gates the wet gain (the bbdchorus lfos
  // triangle law run as a gate; StudioDelay.cpp case 17). Always-on: at
  // Mod=0 the base depth (kSigTremBaseDepth) still pulses; the Mod knob
  // scales it to a full gate; the Mod Rate IS the gate rate.
  // Pre-Wave-3 the mode int clamped to 16 (Analog): a level-steady wet.
  const auto in = makeNoise(16 * kBlock, 5150, 0.5f);
  auto renderTrem = [&](double mod, double modRate) {
    StudioDelay d;
    d.prepare(kFs);
    // slots: time, fb, tone, spread, mod, modRate, mode, density, ducking, eqLow
    d.setParams({300.0, 0.0, 0.5, 0.0, mod, modRate, 17, 0.0, 0.0, 0.0});
    return render(d, in);
  };
  // 50 ms windows resolve the 1 Hz (default ModRate) gate halves; skip the
  // first 400 ms so the 300 ms tap fill-in cannot mask the closed gate.
  const int win = static_cast<int>(kFs * 0.05);
  const size_t skip = static_cast<size_t>(kFs * 0.4);
  const float baseRatio = windowRmsRatio(renderTrem(0.0, 0.5), win, skip);
  EXPECT_GT(baseRatio, 1.25f)
      << "Tremolo does not gate the wet at the base depth (Mod=0)";
  // Mod Depth deepens the gate (base -> full): the envelope must swing wider.
  const float fullRatio = windowRmsRatio(renderTrem(1.0, 0.5), win, skip);
  EXPECT_GT(fullRatio, baseRatio * 1.2f)
      << "Mod Depth does not deepen the Tremolo gate";
  // Mod Rate IS the gate rate: different rates decorrelate the pulse train.
  EXPECT_GT(relRmsOf(renderTrem(1.0, 0.2), renderTrem(1.0, 0.8)), 0.05)
      << "Mod Rate does not move the Tremolo gate rate";
}

TEST(StudioDelayTest, OptoCompressesHotSignalProgramDependently) {
  // Wave-3 pin: mode 18 runs the OPTO compressor's detector law IN the loop
  // (the Compressor_Opto detectorOpto law: power x^2 metric -> fast LED ->
  // slow cell (the optical lag) -> soft GR curve; StudioDelay.cpp mode-18
  // block). Program-dependent: hot material is squeezed, quiet material
  // passes below the knee untouched, and the slow cell release keeps
  // squeezing AFTER the hot material stops. Pre-Wave-3 the mode int clamped
  // to 16 (Analog): a MEMORYLESS tanh -- no optical lag, no program
  // dependence, and only ~27% peak squeeze at these levels (ratio ~13x).
  // Strength pass (the ear-check "could be stronger"): the shared optical
  // law deepened (depth 0.3 -> 0.5, release 300 -> 450 ms) -- measured at
  // these levels: hot/quiet ratio 5.13 and burst early/late 0.435; the
  // bounds below are unchanged (the deeper law moves the measurements
  // away from every one).
  // Wave-7 (the ear-check: "opto still isnt really compressing much"): the
  // cell release deepened 450 -> 800 ms (the cell now holds charge ACROSS
  // the echo train instead of recovering between repeats -- each repeat is
  // squeezed deeper than the last) plus the matched wet-side makeup bump
  // (kSigOptoMakeupK 0.6, engagement memory, 2000 ms release). Re-measured:
  // ratio 5.13 -> 7.27 and early/late 0.435 -> 0.608 (bounds unchanged --
  // the deeper program dependence moves the measurements AWAY from 10.0/0.8
  // with 24-27% margin). The depth/threshold levers were re-swept and
  // rejected on the FET<->Opto family floor + the dirt ladder (the
  // kSigOptoReleaseMs header comment documents the sweep).
  auto renderOpto = [](const std::vector<float>& in) {
    StudioDelay d;
    d.prepare(kFs);
    // fb=0 isolates the wet transfer from the feedback path.
    d.setParams({100.0, 0.0, 0.5, 0.0, 0.0, 0.5, 18, 0.0, 0.0, 0.0});
    return render(d, in);
  };
  const auto hotIn = makeSine(2 * kFs, 440.0, 0.9f);
  const auto quietIn = makeSine(2 * kFs, 440.0, 0.05f);
  const auto hotOut = renderOpto(hotIn);
  const auto quietOut = renderOpto(quietIn);
  // (1) Compression: the 18x input-level ratio must come out well under 18x
  //     (the cell squeezes the hot pass; measure past the cell charge-up).
  const double ratio = rmsSlice(hotOut, kFs, 2 * kFs) /
                       (rmsSlice(quietOut, kFs, 2 * kFs) + 1e-12);
  EXPECT_LT(ratio, 10.0) << "Opto does not compress the hot pass (ratio "
                         << ratio << ")";
  // (2) Program dependence (the optical lag): a 300 ms hot burst followed by
  //     quiet material -- the slow cell release keeps squeezing the quiet
  //     tail early, then it recovers. Analog is memoryless: ratio ~1.
  std::vector<float> burstIn(2 * kFs);
  for (size_t i = 0; i < burstIn.size(); ++i) {
    const double t = static_cast<double>(i) / kFs;
    const double amp = (t < 0.3) ? 0.9 : 0.05;
    burstIn[i] = static_cast<float>(amp * std::sin(2.0 * M_PI * 440.0 * t));
  }
  const auto burstOut = renderOpto(burstIn);
  const double early = rmsSlice(burstOut, static_cast<size_t>(0.5 * kFs),
                                static_cast<size_t>(0.8 * kFs));
  const double late = rmsSlice(burstOut, static_cast<size_t>(1.6 * kFs),
                               static_cast<size_t>(1.9 * kFs));
  EXPECT_LT(early / (late + 1e-12), 0.8)
      << "Opto shows no program-dependent release (early/late "
      << early / (late + 1e-12) << ")";
}

TEST(StudioDelayTest, OptoVoiceCompressesHotSignalProgramDependently) {
  // Wave-6 pin (the mode-11 rebuild: Sheen -> Opto, the measured-weakest
  // voice; REPLACES ClarityCrosstalkBleedsIntoSilentChannel +
  // SheenGlossPeakIsAlwaysOn -- both signatures are retired with the
  // rebuild, the laws stay for their other users). Mode 11 now shares the
  // mode-18 optical detector law + constants (the Compressor_Opto
  // detectorOpto extraction: power x^2 -> LED -> cell -> soft GR, downward
  // only, IN the loop; only the tone stage + the wet signature differ).
  // Measured at these levels: the hot/quiet ratio 5.37 (vs the 18x input)
  // and the burst early/late 0.435 -- the mode-18 pin's bounds carry over
  // verbatim (same law, same ballistics). Pre-change (Sheen: memoryless
  // quantise + crosstalk + gloss) the ratio read ~18 and the burst ~1.0.
  // Strength pass (the ear-check "could be stronger"): the shared optical
  // law deepened (depth 0.3 -> 0.5, release 300 -> 450 ms; the earlier
  // 7.49 / 0.550 readings) -- the longer cell memory is the audible swell.
  // Wave-7: the shared law deepened again (cell release 450 -> 800 ms + the
  // matched makeup bump kSigOptoMakeupK 0.6): ratio 5.37 -> 7.62, early/late
  // 0.435 -> 0.607 -- the same bounds, now with 24% margin (the mode-18 pin
  // documents the lever sweep and the rejections).
  auto renderOpto = [](const std::vector<float>& in) {
    StudioDelay d;
    d.prepare(kFs);
    // fb=0 isolates the wet transfer from the feedback path.
    d.setParams({100.0, 0.0, 0.5, 0.0, 0.0, 0.5, 11, 0.0, 0.0, 0.0});
    return render(d, in);
  };
  const auto hotIn = makeSine(2 * kFs, 440.0, 0.9f);
  const auto quietIn = makeSine(2 * kFs, 440.0, 0.05f);
  const double ratio = rmsSlice(renderOpto(hotIn), kFs, 2 * kFs) /
                       (rmsSlice(renderOpto(quietIn), kFs, 2 * kFs) + 1e-12);
  EXPECT_LT(ratio, 10.0) << "Opto does not compress the hot pass (ratio "
                         << ratio << ")";
  std::vector<float> burstIn(2 * kFs);
  for (size_t i = 0; i < burstIn.size(); ++i) {
    const double t = static_cast<double>(i) / kFs;
    const double amp = (t < 0.3) ? 0.9 : 0.05;
    burstIn[i] = static_cast<float>(amp * std::sin(2.0 * M_PI * 440.0 * t));
  }
  const auto burstOut = renderOpto(burstIn);
  const double early = rmsSlice(burstOut, static_cast<size_t>(0.5 * kFs),
                                static_cast<size_t>(0.8 * kFs));
  const double late = rmsSlice(burstOut, static_cast<size_t>(1.6 * kFs),
                               static_cast<size_t>(1.9 * kFs));
  EXPECT_LT(early / (late + 1e-12), 0.8)
      << "Opto shows no program-dependent release (early/late "
      << early / (late + 1e-12) << ")";
}

TEST(StudioDelayTest, CompressorMakeupLiftsHotWithoutTouchingQuiet) {
  // Wave-7 pin (the ear-check on the strength build: FET "the repeats volume
  // wise are getting squashed a bit so it needs a slight volume compensation";
  // Opto "once it starts compressing on repeats it will also need a slight
  // volume bump to them"): the program-dependent makeup -- wet-side, OUT of
  // the feedback loop, keyed to the detector's engagement MEMORY ((1 - g) on
  // a fast-follow/2000 ms-release envelope; kSigFetMakeupK / kSigOptoMakeupK
  // at 0.6; the StudioDelay.cpp detector blocks + the case 4/11/18 wet
  // lines). The pin is the makeup's contract in two halves, on the
  // compressor pins' stimulus family (440 Hz sine, fb=0, tap 100 ms):
  //   (a) ACTIVE WHEN HOT: the single-pass hot gain sits ABOVE the pre-
  //       makeup (strength-pass) profile -- measured 0.288 (FET; strength
  //       pass 0.196), 0.424 (Opto; 0.299), 0.403 (Opto Tape; 0.285). The
  //       floors catch a makeup removal or shrink back to the shipped
  //       profile: they sit ~15-17% under the measured lifts and ~20% over
  //       the old readings.
  //   (b) ABSENT WHEN QUIET: the 0.05 pass stays EXACTLY unity -- the
  //       engagement envelope never charges while the detectors are gated
  //       (g == 1 -> env == 0 -> wet x 1.0f), so the makeup cannot leak into
  //       quiet material (a flat static wet gain would fail this band and
  //       the quietGain assertions on the FET pin).
  auto renderMk = [](int mode, const std::vector<float>& in) {
    StudioDelay d;
    d.prepare(kFs);
    d.setParams({100.0, 0.0, 0.5, 0.0, 0.0, 0.5, mode, 0.0, 0.0, 0.0});
    return render(d, in);
  };
  struct Case { int mode; double hotFloor; };
  const Case cases[] = {
      {4, 0.24},   // FET: measured 0.288, strength pass 0.196
      {11, 0.36},  // Opto: measured 0.424, strength pass 0.299
      {18, 0.34},  // Opto Tape: measured 0.403, strength pass 0.285
  };
  for (const auto& c : cases) {
    const auto hotIn = makeSine(2 * kFs, 440.0, 0.9f);
    const auto quietIn = makeSine(2 * kFs, 440.0, 0.05f);
    const double hotGain = rmsSlice(renderMk(c.mode, hotIn), kFs, 2 * kFs) /
                           (rmsSlice(hotIn, kFs, 2 * kFs) + 1e-12);
    EXPECT_GE(hotGain, c.hotFloor)
        << "mode " << c.mode << ": the wave-7 makeup lift is gone (hot gain "
        << hotGain << " < floor " << c.hotFloor << ")";
    const double quietGain = rmsSlice(renderMk(c.mode, quietIn), kFs, 2 * kFs) /
                             (rmsSlice(quietIn, kFs, 2 * kFs) + 1e-12);
    EXPECT_GE(quietGain, 0.98)
        << "mode " << c.mode << ": the makeup leaks into the quiet pass";
    EXPECT_LE(quietGain, 1.02)
        << "mode " << c.mode << ": the makeup leaks into the quiet pass";
  }
}

TEST(StudioDelayTest, OptoTapeLoopStaysStableAtMaxFb) {
  // Wave-6 pin: Opto Tape (18) keeps the max-fb loop authority after the
  // tape rebuild -- the tape stack (NAB core + ceiling + hiss bed) runs
  // WET-SIDE only, after the loop write (case 18 shares the case 5/10 wet
  // branch), and the optical detector is downward-only (gr <= 1) -> the
  // echo train still decays monotonically at fb=0.9 (measured on this tree
  // with the pin's own harness: 0.2013 -> 0.1630 -> 0.1275 -> 0.0922 ->
  // 0.0716; rep5 ~0.36x rep1 -- the strength pass left the profile
  // unchanged: the 0.3 impulse's detector power 0.09 sits under the 0.12
  // knee, so the first echo is untouched and the decay is fb-dominated).
  // The window is
  // WIDER than TapeFeedbackStaysAuthoritativeAtMaxFb's +/-16: mode 18's
  // decorrelated wow phase seed (0.13/0.29/0.41 -- the Tape-vs-Opto-Tape
  // differentiation, the Wave-5 phase-offset mechanism) walks the echo
  // arrival +3..+31 samples across the five reps (measured); +/-64 covers
  // the bounded wow drift with margin (the echoes are 15360 samples apart
  // at this tap -- no window collision).
  StudioDelay d;
  d.prepare(kFs);
  d.setParams({320.0, 0.9, 0.5, 0.0, 0.0, 0.5, 18, 0.0, 0.0, 0.0});
  const int tap = d.latencySamples();
  std::vector<float> in(6 * tap + 64, 0.0f);
  in[0] = 0.3f;
  const auto out = render(d, in);
  const float rep1 = peakInWindow(out, tap - 64, tap + 64);
  ASSERT_GT(rep1, 0.1f);
  float prev = rep1;
  for (int k = 2; k <= 5; ++k) {
    const float p = peakInWindow(out, k * tap - 64, k * tap + 64);
    EXPECT_LT(p, prev) << "repeat " << k << " grew (loop gain >= 1)";
    prev = p;
  }
  EXPECT_LT(prev, 0.8f * rep1);  // the train decays (measured ~0.36 by rep5)
}

TEST(StudioDelayTest, CompressorVoicesStayStableAtMaxFb) {
  // Strength-pass pin (the cheap FET/Opto sibling of
  // OptoTapeLoopStaysStableAtMaxFb): the strengthened in-loop detectors
  // (FET threshold 0.09 -> 0.06 + release 60 -> 120 ms; optical depth
  // 0.3 -> 0.5 + release 300 -> 450 ms) stay downward-only (gr <= 1), so
  // the loop gain stays <= fb < 1 and the echo train still decays
  // monotonically at fb=0.9 (measured on this tree with the pin's own
  // harness: mode 4 0.1025 -> 0.0406, rep5 ~0.40x rep1; mode 11 0.1051 ->
  // 0.0492, ~0.47x). The wet-side colour stages (the FET tanh edge, the
  // optical warmth whisper) run AFTER the loop write, so they cannot
  // recirculate -- stability is structural; this pin measures it anyway.
  // No wow phase walk here (modes 4/11 have none): the +/-16 windows of
  // TapeFeedbackStaysAuthoritativeAtMaxFb suffice.
  for (const int mode : {4, 11}) {
    StudioDelay d;
    d.prepare(kFs);
    d.setParams({320.0, 0.9, 0.5, 0.0, 0.0, 0.5, mode, 0.0, 0.0, 0.0});
    const int tap = d.latencySamples();
    std::vector<float> in(6 * tap + 64, 0.0f);
    in[0] = 0.3f;
    const auto out = render(d, in);
    const float rep1 = peakInWindow(out, tap - 16, tap + 16);
    ASSERT_GT(rep1, 0.1f) << "mode " << mode;
    float prev = rep1;
    for (int k = 2; k <= 5; ++k) {
      const float p = peakInWindow(out, k * tap - 16, k * tap + 16);
      EXPECT_LT(p, prev) << "mode " << mode << " repeat " << k
                         << " grew (loop gain >= 1)";
      prev = p;
    }
    EXPECT_LT(prev, 0.8f * rep1) << "mode " << mode << " train does not decay";
  }
}

TEST(StudioDelayTest, OptoTapeTapeStackIsWetSideOnly) {
  // Wave-6 pin: the tape stack is WET-SIDE ONLY -- it runs after the loop
  // write, so the recirculating ("dry") path is bit-unchanged when the
  // stack is the only addition. (a) On silence the render is BIT-IDENTICAL
  // at fb=0.0 and fb=0.9 (the bed is the only output and it never
  // recirculates -- an in-loop bed would recirculate at fb=0.9 to ~2.3x the
  // rms and break the identity; an in-loop saturation stage would too, at
  // any nonzero level), and the bed is alive (the TapeNoiseBedIsAlwaysOn
  // law rides along; measured rms ~3.4e-5). (b) Digital's silence stays
  // bit-silent (the contrast: the bed is real, not a numerical floor).
  // (c) The small-signal dirac passes the stack at the tape core's unity
  // slope with no makeup (the ceiling 0.055 = the
  // TapeSaturationIsUnityAtSmallSignal spirit; the floor 0.020 documents
  // the worst-case wow split ~0.5x + the ceiling blend 0.8x at mode 18's
  // phase seed -- measured 0.0250).
  const std::vector<float> silence(2 * kFs, 0.0f);
  auto renderSilent = [&](double fb) {
    StudioDelay d;
    d.prepare(kFs);
    d.setParams({300.0, fb, 0.5, 0.0, 0.0, 0.5, 18, 0.0, 0.0, 0.0});
    return render(d, silence);
  };
  const auto s0 = renderSilent(0.0);
  const auto s9 = renderSilent(0.9);
  ASSERT_EQ(s0.size(), s9.size());
  for (size_t i = 0; i < s0.size(); ++i)
    ASSERT_EQ(s0[i], s9[i])
        << "sample " << i << ": the wet-side stack recirculates (not wet-side)";
  EXPECT_GT(rmsOf(s0), 1e-5);
  const auto digSilent = renderMode(0, 0.9, silence);
  EXPECT_FLOAT_EQ(peakOf(digSilent), 0.0f);
  // (c) small-signal dirac unity through the stack.
  StudioDelay d;
  d.prepare(kFs);
  d.setParams({320.0, 0.0, 0.5, 0.0, 0.0, 0.5, 18, 0.0, 0.0, 0.0});
  const int tap = d.latencySamples();
  std::vector<float> in(2 * tap + 64, 0.0f);
  in[0] = 0.05f;
  const auto out = render(d, in);
  const float e1 = peakInWindow(out, tap - 64, tap + 64);
  EXPECT_GE(e1, 0.020f);
  EXPECT_LE(e1, 0.055f);  // unity slope (no makeup) -- the tape pin's ceiling
}

TEST(StudioDelayTest, TranceGateChopsOnTheSidechain) {
  // Wave-3 pin: mode 19 is the Duck family's RHYTHMIC gate -- a rate-locked
  // 8-step pattern (one cycle per Mod Rate period) x the side-chain dip (the
  // duck stage's 3-band detector via sidechainLevel) through a hard
  // attack/release envelope (the dub/trance chop; StudioDelay.cpp case 19).
  // The Duck knob is the gate DEPTH (always-on base + knob). Pre-Wave-3 the
  // mode int clamped to 16 (Analog): no chopping, no side-chain dependence,
  // Duck knob dead.
  const auto in = makeNoise(16 * kBlock, 6161, 0.5f);
  const auto quietIn = makeNoise(16 * kBlock, 6162, 0.05f);
  auto renderGate = [&](double ducking, const std::vector<float>& drive) {
    StudioDelay d;
    d.prepare(kFs);
    d.setParams({300.0, 0.0, 0.5, 0.0, 0.0, 0.5, 19, 0.0, ducking, 0.0});
    return render(d, drive);
  };
  // 50 ms windows resolve the 8 steps of the 1 Hz pattern cycle (125 ms per
  // step); skip the first 400 ms so the 300 ms tap fill-in cannot mask the
  // closed steps.
  const int win = static_cast<int>(kFs * 0.05);
  const size_t skip = static_cast<size_t>(kFs * 0.4);
  // (1) The pattern chop is always-on at Duck=0 (the base depth): the wet
  //     envelope must ripple -- the closed steps drive the quiet windows
  //     toward silence (the sentinel).
  const float chop0 = windowRmsRatio(renderGate(0.0, in), win, skip);
  EXPECT_GT(chop0, 1.3f) << "Trance Gate does not chop at the base depth";
  // (2) The Duck knob is the gate DEPTH: at Duck=1 the side-chain (saturated
  //     by the sustained loud drive) slams the gate shut -- the wet RMS must
  //     collapse. Pre-Wave-3 (Analog) the Duck knob was dead: ratio ~1.
  const auto duckOff = renderGate(0.0, in);
  const auto duckOn = renderGate(1.0, in);
  EXPECT_LT(rmsOf(duckOn), 0.3 * rmsOf(duckOff))
      << "the Duck knob does not deepen the Trance Gate";
  // (3) Side-chain dependence: at Duck=1 a QUIET dry leaves the side-chain
  //     dip small, so the gate keeps chopping (audible wet); the loud dry
  //     closes it. The wet RMS ratio (loud/quiet) must collapse far below
  //     the 10x drive ratio -- Analog's tanh would leave it ~10x.
  const double ratio =
      rmsSlice(duckOn, skip, duckOn.size()) /
      (rmsSlice(renderGate(1.0, quietIn), skip, duckOn.size()) + 1e-12);
  EXPECT_LT(ratio, 4.0)
      << "the side-chain does not close the gate on loud dry (ratio "
      << ratio << ")";
}

// ---------------------------------------------------------------------------
// Wave 4: the four identity jobs. (1) Duck went GLOBAL (useDuck_ excludes
// only Trance Gate 19 -- its Duck knob stays the gate DEPTH through the shared
// sidechainLevel detector). (2) Texture renames (pinned in effect_ui_scale_tests).
// (3) Shiny Tape chrome character. (4/5) the always-on waver bases are audible
// at Mod=0 (per-mode kSigWaverBase/kSigLushWaverBase scaling) + the Lush
// compander breathes + BBD Squash's pump/grain split the BBD-family texture.
// (6) Crystal: the Lagrange-5 read is gone (readAt everywhere -- its moving-read
// kernel variance was the Mod-on HF-noise source) + a stronger crystal peak.
// (7) Bloom: deeper/faster swell envelope + the always-on wet smear.
// ---------------------------------------------------------------------------

namespace {

// Wave-4 helper: HF-roughness ratio = rms(first difference)/rms -- the probe's
// noise-floor metric (wideband content lifts the difference energy; a fixed
// spectral peak does not lift it relative to rms the way moving-read artefacts
// do).
double hfRatio(const std::vector<float>& v) {
  double sq = 0.0, dSq = 0.0;
  for (size_t i = 0; i < v.size(); ++i) {
    sq += static_cast<double>(v[i]) * v[i];
    if (i > 0) {
      const double d = static_cast<double>(v[i]) - v[i - 1];
      dSq += d * d;
    }
  }
  const double rms = std::sqrt(sq / std::max<size_t>(v.size(), 1));
  return std::sqrt(dSq / std::max<size_t>(v.size() - 1, 1)) / (rms + 1e-12);
}

// Wave-4 helper: the click-train arrival spread (samples) of a mode's
// always-on waver at a given Mod depth. Clicks every 24883 samples (518 ms --
// incommensurate with the 1 Hz default ModRate so the wobble phase drifts
// across the train), fb=0 (single pass), each echo located within ±200 samples
// of click+tap; the population sd of (arrival - expected) IS the pitch-glide
// depth (FM deviation in cents scales with it: ±41 samples at 1 Hz ≈ ±8 cents
// -- clearly audible; the pre-Wave-4 base measured ±6).
double waverArrivalSd(int mode, double mod) {
  const int total = static_cast<int>(kFs) * 8;
  const int spacing = 24883;
  std::vector<float> in(static_cast<size_t>(total), 0.0f);
  for (int t = spacing; t < total - 20000; t += spacing)
    in[static_cast<size_t>(t)] = 1.0f;
  StudioDelay d;
  d.prepare(kFs);
  // slots: time, fb, tone, spread, mod, modRate, mode, density, ducking, eqLow
  d.setParams({300.0, 0.0, 0.5, 0.0, mod, 0.5, mode, 0.0, 0.0, 0.0});
  const auto out = render(d, in);
  const int tap = static_cast<int>(std::lround(300.0 * 0.001 * kFs));
  std::vector<double> offs;
  for (int t = spacing; t < total - 20000; t += spacing) {
    const int expect = t + tap;
    double best = -1.0;
    int bestPos = expect;
    for (int i = expect - 200; i <= expect + 200; ++i) {
      const double a = std::abs(static_cast<double>(out[static_cast<size_t>(i)]));
      if (a > best) { best = a; bestPos = i; }
    }
    offs.push_back(static_cast<double>(bestPos - expect));
  }
  double mean = 0.0;
  for (double o : offs) mean += o;
  mean /= static_cast<double>(offs.size());
  double var = 0.0;
  for (double o : offs) var += (o - mean) * (o - mean);
  return std::sqrt(var / static_cast<double>(offs.size()));
}

}  // namespace

TEST(StudioDelayTest, GlobalDuckIsLiveInEveryModeFamily) {
  // Wave-4 pin: the side-chain duck was gated to modes 3/6/10 (useDuck_) --
  // ducking 0 vs 1 measured ratio 1.000 (bit-dead) in Digital/Pitch/Opto/
  // ChromeTape. The gate is gone: depth 1 must measurably drop the wet level
  // in every mode family (measured ratios 0.366-0.390 at these levels).
  const auto noise = makeNoise(6 * kBlock, 31337, 0.3f);
  auto renderDuck = [&](int mode, double ducking) {
    StudioDelay d;
    d.prepare(kFs);
    d.setParams({300.0, 0.5, 0.5, 0.0, 0.0, 0.5, mode, 0.0, ducking, 0.0});
    return render(d, noise);
  };
  for (const int mode : {0, 1, 4, 11, 12, 18}) {
    const double off = rmsOf(renderDuck(mode, 0.0));
    const double on = rmsOf(renderDuck(mode, 1.0));
    EXPECT_LT(on, 0.6 * off) << "mode " << mode
                             << ": Duck does not attenuate the wet (off="
                             << off << " on=" << on << ")";
  }
}

TEST(StudioDelayTest, DuckDepthZeroIsTransparent) {
  // Wave-4 pin: the depth guard (duckDepth_ > 0.0f) keeps Duck=0
  // bit-transparent in the formerly-gated modes -- a zero-depth render must be
  // bit-identical to an infinitesimal-depth render (the detector runs, the
  // envelope target saturates at exactly 1.0f, y *= 1.0f is exact). This
  // catches both regressions: a dropped guard that attenuates at depth 0, and
  // a detector-state leak into the audio path.
  const auto noise = makeNoise(4 * kBlock, 27182818, 0.4f);
  auto renderDuck = [&](int mode, double ducking) {
    StudioDelay d;
    d.prepare(kFs);
    d.setParams({300.0, 0.5, 0.5, 0.0, 0.0, 0.5, mode, 0.0, ducking, 0.0});
    return render(d, noise);
  };
  for (const int mode : {0, 1, 4, 11, 18}) {
    const auto zero = renderDuck(mode, 0.0);
    const auto eps = renderDuck(mode, 1e-30);
    ASSERT_EQ(zero.size(), eps.size());
    for (size_t i = 0; i < zero.size(); ++i)
      ASSERT_EQ(zero[i], eps[i]) << "mode " << mode << " sample " << i
                                 << ": depth 0 is not transparent";
  }
}

TEST(StudioDelayTest, TranceGateDuckSetsDepthNotGlobalLevel) {
  // Wave-4 pin: Trance Gate (19) is the ONE mode excluded from the global
  // duck -- its Duck knob is the gate DEPTH (tranceDepth_ = 0.5+0.5·ducking),
  // and case 19 consumes the shared sidechainLevel() detector directly (running
  // the global multiply there too would double-advance the detector and slam
  // the level on top of the chop: measured rms ratio 0.24 vs the gate-depth
  // 0.62). The ratio must stay in the gate-depth band.
  const auto in = makeNoise(8 * kBlock, 6161, 0.3f);
  auto renderGate = [&](double ducking) {
    StudioDelay d;
    d.prepare(kFs);
    d.setParams({300.0, 0.5, 0.5, 0.0, 0.0, 0.5, 19, 0.0, ducking, 0.0});
    return render(d, in);
  };
  const double ratio = rmsOf(renderGate(1.0)) / (rmsOf(renderGate(0.0)) + 1e-12);
  EXPECT_GT(ratio, 0.45) << "Trance Gate looks globally ducked (ratio "
                         << ratio << ") -- the gate-depth semantics are gone";
  EXPECT_LT(ratio, 0.85) << "Trance Gate depth does not deepen the chop (ratio "
                         << ratio << ")";
}

TEST(StudioDelayTest, WaverGlideIsAudibleAtModZero) {
  // Wave-4 pin: the always-on pitch waver's base was inaudible (±~6 samples of
  // arrival deviation -- Pitch at Mod=0 read as Digital, the user ear report).
  // The per-mode base scaling (kSigWaverBase x for Pitch/Grain Waver,
  // kSigLushWaverBase x for Lush) puts the glide in the audible range:
  // measured arrival sd 41.1/41.2/52.8 samples at Mod=0 (≈ ±8 cents at 1 Hz).
  // The Mod knob still scales the same shared law (base + modDepth).
  EXPECT_GE(waverArrivalSd(1, 0.0), 25.0)
      << "Pitch: the always-on glide is inaudible at Mod=0";
  // Wave-5 retune (fail-pre-change floor): Grain Waver's base stepped 7 ->
  // 10.5 (kSigGrainWaverBase) -- the user ear-check at Mod=0 had BBD and
  // Grain Waver sounding similar (the shared grain bed masked the ~8-cent
  // glide); the deeper base puts the measured arrival sd at ~62 samples
  // (~+12 cents at 1 Hz -- the glide is heard FIRST; measured 61.6). The old
  // x7 base measured 41.2, so the 55 floor fails pre-change.
  EXPECT_GE(waverArrivalSd(3, 0.0), 55.0)
      << "Grain Waver: the always-on glide must LEAD at Mod=0";
  EXPECT_GE(waverArrivalSd(13, 0.0), 30.0)
      << "Lush: the always-on glide is inaudible at Mod=0";
}

TEST(StudioDelayTest, LushPumpBreathesAtDefaults) {
  // Wave-4 pin: Lush's NE570-style compander (kSigRichCompRef 0.05 -> 0.09,
  // release ~10 -> ~42 ms) must breathe AUDIBLY at defaults -- the old
  // fast/ shallow law tracked the level invisibly (measured window ripple
  // 1.130; the deepened law reads 1.173 on the same drive).
  const auto noise = makeNoise(16 * kBlock, 424242, 0.3f);
  const auto lush = renderMode(13, 0.5, noise);
  const int win = static_cast<int>(kFs * 0.05);
  const size_t skip = static_cast<size_t>(kFs * 0.4);
  EXPECT_GT(windowRmsRatio(lush, win, skip), 1.15f)
      << "Lush's compander does not breathe at defaults";
}

TEST(StudioDelayTest, BBDSquashPumpRipplesDeeper) {
  // Wave-4 pin: BBD Squash's compander pump (kSigBBDDuckFastMs/SlowMs
  // 15/250 -> 10/400) must read as a deep, slow-breathing squash at defaults
  // -- measured window ripple 2.735 -> 3.962 (the user ear report: Grain
  // Waver and BBD Squash sounded the same; the deeper pump is the measurable
  // half of the texture split, with the coarser kSigBBDGrainSquashBlend the
  // other half).
  const auto noise = makeNoise(16 * kBlock, 575757, 0.3f);
  const auto squash = renderMode(6, 0.5, noise);
  const int win = static_cast<int>(kFs * 0.05);
  const size_t skip = static_cast<size_t>(kFs * 0.4);
  EXPECT_GT(windowRmsRatio(squash, win, skip), 3.0f)
      << "BBD Squash's pump does not ripple at defaults";
}

TEST(StudioDelayTest, GrainWaverVsBBDSquashDistinctAtDefaults) {
  // Wave-4 pin (the perceptual gate for the two BBD-family modes): at
  // defaults the pair must stay far above the 0.05 distinctness floor --
  // measured 0.5680 pre-Wave-4 (the user ear report: they sound the same),
  // 0.6876 after the waver-base + pump + grain changes.
  const auto noise = makeNoise(6 * kBlock, 818181, 0.4f);
  const auto grainWaver = renderMode(3, 0.5, noise);
  const auto bbdSquash = renderMode(6, 0.5, noise);
  EXPECT_GE(pairNrmsd(grainWaver, bbdSquash), 0.30);
}

TEST(StudioDelayTest, CrystalModNoiseFloorStaysAtDigitalLevel) {
  // Wave-4 pin: Crystal's Mod-on HF noise floor must not exceed Digital's --
  // the Lagrange-5 moving-read kernel variance measured +6.4% hfRatio over
  // Digital at Mod=0.5 (the "noise with Mod on" ear report). The readAt
  // conversion + kSigQuartzModWeight 0.5 -> 0.3 close it to +0.7% (measured
  // ratios 1.007/1.0046; the fixed crystal peak sits in the identity band,
  // not the noise floor).
  const auto noise = makeNoise(16 * kBlock, 909090, 0.3f);
  auto renderMod = [&](int mode, double mod) {
    StudioDelay d;
    d.prepare(kFs);
    d.setParams({300.0, 0.5, 0.5, 0.0, mod, 0.5, mode, 0.0, 0.0, 0.0});
    return render(d, noise);
  };
  for (const double mod : {0.5, 1.0}) {
    const double dig = hfRatio(renderMod(0, mod));
    const double cry = hfRatio(renderMod(15, mod));
    EXPECT_LE(cry, 1.02 * dig) << "Crystal with Mod=" << mod << " is noisier "
                               << "than Digital (hfRatio " << cry << " vs "
                               << dig << ")";
  }
}

TEST(StudioDelayTest, BloomSwellsAgainstDigital) {
  // Wave-4 pin: Bloom's identity was envelope-only (g = 1+k(eS-eF) -> unity at
  // steady state) and measured "very similar to Digital even with Mod up"
  // (the user ear report). The deepened/faster swell (kSigRevEnvK 0.55, slow
  // TCs 110/420 ms) + the always-on wet smear (kSigBloomSmearFeedback) must
  // keep the repeats diffuse: sustained 440 Hz + loop (the Steer-3(a) case)
  // measured 0.2871 pre-Wave-4 -> 0.8570; defaults noise 0.6488 -> 0.7190.
  const auto tone = makeSine(2 * static_cast<int>(kFs), 440.0, 0.3f);
  auto renderBloom = [&](int mode, const std::vector<float>& in, double fb) {
    StudioDelay d;
    d.prepare(kFs);
    d.setParams({300.0, fb, 0.5, 0.0, 0.0, 0.5, mode, 0.0, 0.0, 0.0});
    return render(d, in);
  };
  const auto bloomSust = renderBloom(7, tone, 0.7);
  const auto digitalSust = renderBloom(0, tone, 0.7);
  EXPECT_GE(pairNrmsd(bloomSust, digitalSust), 0.30)
      << "Bloom collapses into Digital on sustained material";
  const auto noise = makeNoise(16 * kBlock, 121212, 0.3f);
  EXPECT_GE(pairNrmsd(renderBloom(7, noise, 0.5), renderBloom(0, noise, 0.5)),
            0.65)
      << "Bloom does not read distinct from Digital at defaults";
}

TEST(StudioDelayTest, ChromeBiasLeakScalesWithComp) {
  // Wave-4 pin: Shiny Tape's 3137 Hz ring-mod is reframed as bias-oscillator
  // leak -- the depth scales with Comp/colorDrive (kSigChromeBiasFloor +
  // colorDrive) so it reads as bias bleed, not a fixed chorus. The knob must
  // stay measurably alive on the mode (measured 0v1 nrmsd 0.8081).
  const auto noise = makeNoise(6 * kBlock, 314159, 0.3f);
  auto renderChrome = [&](double colorDrive) {
    StudioDelay d;
    d.prepare(kFs);
    // slots: time, fb, tone, spread, mod, modRate, mode, density, ducking,
    //        eqLow, diffSize, colorDrive
    d.setParams({300.0, 0.5, 0.5, 0.0, 0.0, 0.5, 12, 0.0, 0.0, 0.0, 0.5,
                 colorDrive});
    return render(d, noise);
  };
  EXPECT_GE(pairNrmsd(renderChrome(0.0), renderChrome(1.0)), 0.30);
}

TEST(StudioDelayTest, DigitalFamilyDistinctOnMusicalMaterial) {
  // Wave-5 pin (the user ear-check): "all the digital modes sound very
  // similar, some identical" -- on MUSICAL/harmonic material the family
  // {Digital, HiFi, Bloom, Sheen, Crystal} collapsed. Diagnosis: Sheen's
  // 13-bit quantise is -66 dB (inaudible) and its crosstalk nearly cancels
  // on narrow material; Crystal's only signature (the 10 kHz peak) is OUT OF
  // BAND for harmonic content (chord partials top ~3.5 kHz). Measured
  // pre-fix (probe, defaults+musical): D<->S 0.165 / D<->C 0.144 /
  // S<->C 0.109 while every pair read >=0.6 on bright transient-rich
  // material -- the stimulus was masking the collapse. The Wave-5 fixes
  // (Sheen gloss+crosstalk+warmth, Crystal quartz overtone+warmth, HiFi/Bloom
  // warmth whispers) lift every family pair above the floor.
  // FLOOR JUSTIFICATION (0.15): a +1 dB broadband shelf -- clearly audible
  // on bright material -- measures only 0.0093 nrmsd on this stimulus and
  // +3 dB 0.0283 (measured: RBJ high shelf at 3 kHz post-render on Digital);
  // 0.15 is ~5x the +3 dB shelf response, i.e. an unambiguous spectral
  // difference, and it sits just above the pre-fix collapse band (0.109-
  // 0.165, the user's "identical" zone) with every post-fix pair measured
  // >=0.16. Pairs the user did NOT complain about all read >=0.6.
  // Wave-6 note: the family now carries two compressor voices (FET 4,
  // Opto 11 -- the HiFi/Sheen rebuilds). The FET tuning was MEASURED-SWEPT
  // to hold this floor: at the law's published detent values (ratio 4,
  // -18 dB knee, 120 ms release) the FET<->Opto pair read 0.107 -- BELOW
  // the floor (two quasi-static compressors converge on sustained harmonic
  // material); the deeper/faster law (ratio 12, -20.9 dB knee, 60 ms
  // release) lifts the pair to 0.202, and the measured min family pair is
  // now 0.186 (Digital<->Crystal). STRENGTH PASS: the FET detents deepened
  // further (threshold 0.06, release 120 ms) -- the pair rises to 0.2388
  // (audit-probe matrix law; the sweep picked the strongest set that holds
  // the floor), and the min family pair is unchanged at 0.186 (Digital<->
  // Crystal -- neither mode was touched).
  const auto chords = makeMusicalChords(6.5);
  const std::vector<int> fam = {0, 4, 7, 11, 15};
  std::vector<std::vector<float>> outs;
  for (int m : fam) outs.push_back(renderMode(m, 0.5, chords));
  double minPair = 1.0;
  for (size_t i = 0; i < fam.size(); ++i)
    for (size_t j = i + 1; j < fam.size(); ++j) {
      const double d = pairNrmsd(outs[i], outs[j]);
      minPair = std::min(minPair, d);
      EXPECT_GE(d, 0.15) << StudioDelay::modeName(fam[i]) << " vs "
                         << StudioDelay::modeName(fam[j]) << " nrmsd " << d;
    }
  SUCCEED() << "min family pair nrmsd " << minPair;
}

// (Wave 6: SheenGlossPeakIsAlwaysOn RETIRED -- the gloss peak left mode 11
// with the Sheen -> Opto rebuild (the constants kSigSheenGloss* are gone;
// the metallicPeak law stays for Shiny Tape/Crystal). Mode 11's replacement
// pin is OptoVoiceCompressesHotSignalProgramDependently above.)

TEST(StudioDelayTest, CrystalOvertonePeakIsAlwaysOn) {
  // Wave-5 pin: Crystal's quartz OVERTONE (kSigQuartzOvertoneHz 3150 /
  // Q2.8 / +9 dB nominal, wet-only metallicPeak, metal2_ state) is the
  // mode's in-band always-on signature -- the 10 kHz peak is out of band
  // for harmonic material. Pre-fix a 3.15 kHz tone read == Digital (ratio
  // ~1.0: Crystal's cascade is the Digital half-wave law, transparent at
  // noon); post-fix the measured ratio is ~3.9. The 1.5 floor fails
  // pre-change. Still surgical: LTI peaks only, zero grain/noise.
  std::vector<float> in(6 * kBlock);
  for (size_t i = 0; i < in.size(); ++i)
    in[i] = 0.05f *
            std::sin(2.0 * M_PI * 3150.0 * static_cast<double>(i) / kFs);
  const auto crystal = renderMode(15, 0.0, in);
  const auto digital = renderMode(0, 0.0, in);
  const int tap = static_cast<int>(300.0 * 0.001 * kFs);
  EXPECT_GT(peakInWindow(crystal, tap - 64, tap + 64),
            1.5f * peakInWindow(digital, tap - 64, tap + 64));
}

TEST(StudioDelayTest, AnalogDirtLadderStaysInsideTheFence) {
  // Wave-5 pin, Wave-6 EXTENDED: the dirt ladder -- (H2+H3)/H1 on a 220 Hz
  // sine through each mode's wet (Goertzel single-bin, steady-state second
  // half; the same metric as the audit probe's ladder). The fence (the user:
  // Analog "not dirty to the point of BBD or tape"; the digital family stays
  // clean) with the chain RE-PLACED BY MEASUREMENT for the three rebuilt
  // voices, STRENGTH PASS re-measured (the deeper compressors pin the
  // recirculating train quieter -- less warmth deviance -- and the wet-side
  // colour stages are the ballast that holds the rungs apart):
  //   Digital 0.00000 < Opto Tape 0.00032 < Crystal 0.00039 < Opto 0.00044
  //   < FET 0.00061 < Bloom 0.00111 < Analog 0.00791 < Squash 0.00982
  //   < Tape 0.01459   (strict-rise margins 1.22x / 1.13x / 1.39x / 1.82x)
  // Worn (10) is deliberately NOT a rung: in this pin's harness (renderMode,
  // no reset -- the mode-keyed wow offset unapplied, see NoTwoModes) its
  // transport dirt measures 0.01414, only 1.03x above Tape's 0.01459 --
  // under the strict-rise 1.05x rule. Worn-vs-Tape separation is guarded by
  // WornTapeDiffersFromTapeAtZeroDuck instead. The chain still spans
  // Digital..Tape, the Wave-5 fence's own endpoints.
  // The rungs moved: Opto Tape ROSE 0.00013 -> 0.00032 (the strength pass's
  // mode-18 detune -- tape core 1.25 -> 1.7 deepens the single-pass knee and
  // the 0.12 optical whisper adds chord-band colour -- while still sitting
  // just above Digital, because the optical GR still squeezes the
  // recirculating level hard: the wet-side tape core sees a far quieter train
  // than Tape's); FET's rung FELL 0.00090 -> 0.00061 (the deeper/longer
  // detector -- threshold 0.06, release 120 ms -- pins the train harder, so
  // warmthStep's squared deviation shrinks, while the new wet-side odd-order
  // edge kSigFetColorK 3.25 adds harmonics; the net still clears Opto x1.05
  // and stays under Bloom /1.05); Opto (11) slipped 0.00053 -> 0.00044 for
  // the same pinning reason (the whisper 0.15 -> 0.18 compensates, holding
  // the rung over Crystal x1.05 = 0.00041 -- the tightest margin in the
  // chain, deterministic: the pin measures what this comment quotes). Wave-7
  // (opto release 450 -> 800 + the matched makeup): rung 11 slipped
  // 0.00044 -> 0.00043 (the release is ladder-safe BY CONSTRUCTION -- the
  // steady-state cell equilibrium is the LED level regardless of the release
  // coefficient, so the rungs move only by the transient bleed; measured
  // 0.00043 across releases 600-1000) and the FET rung is UNCHANGED at
  // 0.00061 (the makeup is a linear post-colour gain: (H2+H3)/H1 is
  // scale-invariant). The chain margins are unchanged; the pin stays green.
  // Shiny
  // Tape/BBD carry TRANSPORT-domain
  // dirt (gloss/ring, grain, dropouts) that no harmonic metric sees -- their
  // own pins guard them. Pre-Wave-5 the family rungs were all 0.00000 (the
  // strict ordering fails).
  const int n = 3 * static_cast<int>(kFs);  // 3 s: the window must span the
  // steady-state echo train (the output only exists AT/AFTER the tap --
  // 3*kBlock would measure silence).
  const auto sine = makeSine(n, 220.0, 0.4f);
  const int start = n / 2;
  auto dirt = [&](int mode) {
    const auto w = renderMode(mode, 0.5, sine);
    const double h1 = goertzelPower(w, start, 220.0);
    const double h2 = goertzelPower(w, start, 440.0);
    const double h3 = goertzelPower(w, start, 660.0);
    return (h2 + h3) / (h1 + 1e-12);
  };
  const int chain[] = {0, 18, 15, 11, 4, 7, 16, 6, 5};  // Digital..Tape
  double prev = 0.0;
  bool first = true;
  for (int m : chain) {
    const double d = dirt(m);
    std::printf("  ladder mode %2d %-11s (H2+H3)/H1 %.5f\n", m,
                StudioDelay::modeName(m), d);
    if (first) {
      // Digital is the clean reference: linear delay, no colouration.
      EXPECT_LT(d, 1e-5) << "Digital must measure the clean rung";
      first = false;
    } else {
      EXPECT_LT(prev * 1.05, d)
          << StudioDelay::modeName(m) << " dirt " << d
          << " must rise strictly above the previous rung";
    }
    prev = d;
  }
  // The binding fence: Analog stays clearly below BBD Squash (the harmonic
  // rung of the BBD family) and Tape.
  EXPECT_LT(dirt(16), 0.9 * dirt(6));
  EXPECT_LT(dirt(16), 0.6 * dirt(5));
}

