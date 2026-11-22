// Overdrive (EffectKind::Overdrive): the 12-pedal drive multimeter engine
// (Overdrive.h). Exercises the engine directly, the way studio_delay_tests.cpp
// drives StudioDelay: the drive law (the §7.0 S-curve), the master clip
// ceiling, the POST delta IIR, the per-pedal tone stages, and the T-Boost.
// Every pedal stays bounded and finite across a full knob sweep.

#include "Overdrive.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kBlock = 4096;

// Render `in` (per-sample mono, pushed identically to both channels) through
// the engine in kBlock-sized blocks, returning channel 0 in order.
std::vector<float> render(Overdrive& d, const std::vector<float>& in) {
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
      out.push_back(buf.getSample(0, i));
  }
  return out;
}

std::vector<float> sine(float amp, float freq, int n) {
  std::vector<float> v;
  v.reserve(n);
  const double w = 2.0 * M_PI * freq / kFs;
  for (int i = 0; i < n; ++i)
    v.push_back(amp * static_cast<float>(std::sin(w * i)));
  return v;
}

float peak(const std::vector<float>& v, int from = 0) {
  float p = 0.0f;
  for (size_t i = static_cast<size_t>(from); i < v.size(); ++i)
    p = std::max(p, std::abs(v[i]));
  return p;
}

// DFT single-bin amplitude at `freq` (Hz) over v[from..].
float dftAmp(const std::vector<float>& v, float freq, int from = 0) {
  const double w = 2.0 * M_PI * freq / kFs;
  double re = 0.0, im = 0.0;
  for (size_t i = static_cast<size_t>(from); i < v.size(); ++i) {
    re += v[i] * std::cos(w * (static_cast<double>(i) - from));
    im -= v[i] * std::sin(w * (static_cast<double>(i) - from));
  }
  const double n = static_cast<double>(v.size() - from);
  re *= 2.0 / n;
  im *= 2.0 / n;
  return static_cast<float>(std::sqrt(re * re + im * im));
}

// The 2nd-harmonic / fundamental amplitude ratio -- the "overdriven-ness"
// metric. A clean drive is near 0; a hot distortion / fuzz is high (a flat,
// harmonically-rich waveform). This is what "sounds more overdriven" means.
float harmonicRatio(const std::vector<float>& v, float f0, int from = 0) {
  const float h1 = dftAmp(v, f0, from);
  const float h2 = dftAmp(v, 2.0f * f0, from);
  return h1 > 1e-4f ? h2 / h1 : 0.0f;
}

// Crest factor = peak / RMS. A pure sine is sqrt(2)~1.414; a saturated
// square wave is 1.0. LOWER = more driven/squashed. This is the robust
// "overdriven-ness" metric (captures the whole harmonic spectrum, not just
// the 2nd, and is not fooled by the tone LP removing high harmonics).
float crestFactor(const std::vector<float>& v, int from = 0) {
  double sum = 0.0;
  int n = 0;
  float p = 0.0f;
  for (size_t i = static_cast<size_t>(from); i < v.size(); ++i) {
    const float x = v[i];
    sum += static_cast<double>(x) * x;
    p = std::max(p, std::abs(x));
    ++n;
  }
  if (n == 0) return 0.0f;
  const float rms = static_cast<float>(std::sqrt(sum / n));
  return rms > 1e-4f ? p / rms : 0.0f;
}

}  // namespace

// ---------------------------------------------------------------------------
// Overdrive
// ---------------------------------------------------------------------------

// TONE SWEEP (temporary diagnostic): at every TONE position (0..1), the output
// must be finite and non-silent for all 13 modes. Catches a tone-stack biquad
// that diverges (poles outside the unit circle) and kills the sound.
// (ToneSweepNoSilence temporary test removed — the tone-stack null-filter bug
// is fixed; SonicProbeBaseline + ToneDarkens cover the tone behaviour.)

// P6: params clamp to [0,1]; mode to [0, 11].
TEST(OverdriveTest, ParamsClamp) {
  Overdrive d;
  d.prepare(kFs);
  // order: {mode, drive, tone, level}
  d.setParams({99, 9.0, 9.0, 9.0});
  EXPECT_EQ(d.params().mode, Overdrive::kNumModes - 1);
  EXPECT_DOUBLE_EQ(d.params().drive, 1.0);
  EXPECT_DOUBLE_EQ(d.params().tone, 1.0);
  EXPECT_DOUBLE_EQ(d.params().level, 1.0);

  d.setParams({-1, -1.0, -1.0, -1.0});
  EXPECT_EQ(d.params().mode, 0);
  EXPECT_DOUBLE_EQ(d.params().drive, 0.0);
  EXPECT_DOUBLE_EQ(d.params().tone, 0.0);
  EXPECT_DOUBLE_EQ(d.params().level, 0.0);
}

TEST(OverdriveTest, ZeroLatency) {
  Overdrive d;
  d.prepare(kFs);
  EXPECT_EQ(d.latencySamples(), 0);  // all primitives causal
}

// P0: the drive law is the §7.0 S-curve — 0 at 0, 1 at 1, monotonic.
TEST(OverdriveTest, DriveLawIsTheSCurve) {
  EXPECT_NEAR(Overdrive::drivePoly(0.0f), 0.0f, 1e-4f);
  EXPECT_NEAR(Overdrive::drivePoly(1.0f), 1.0f, 1e-4f);
  float prev = 0.0f;
  for (int i = 0; i <= 100; ++i) {
    const float x = Overdrive::drivePoly(static_cast<float>(i) / 100.0f);
    EXPECT_GE(x, prev - 1e-6f);
    EXPECT_GE(x, 0.0f);
    EXPECT_LE(x, 1.0f);
    prev = x;
  }
}

// P1: every pedal stays bounded + finite over a full knob sweep (edges
// included: drive 0/1, tone 0/1, level 0/1).
TEST(OverdriveTest, AllPedalsBoundedFinite) {
  const auto in = sine(0.4f, 1000.0f, 8192);
  for (int mode = 0; mode < Overdrive::kNumModes; ++mode) {
    for (double drive = 0.0; drive <= 1.0001; drive += 0.25) {
      for (double tone = 0.0; tone <= 1.0001; tone += 0.5) {
        for (double level = 0.0; level <= 1.0001; level += 0.5) {
          Overdrive d;
          d.prepare(kFs);
          d.setParams({mode, drive, tone, level});
          const auto out = render(d, in);
          for (float s : out)
            EXPECT_TRUE(std::isfinite(s)) << "mode=" << mode;
          EXPECT_LT(peak(out), 100.0f) << "mode=" << mode;
        }
      }
    }
  }
}

// P2: more drive pushes harder — a louder, more-clipped peak for a driven pedal.
TEST(OverdriveTest, DriveIncreasesPeak) {
  const auto in = sine(0.4f, 1000.0f, 8192);
  Overdrive lo;
  lo.prepare(kFs);
  lo.setParams({0, 0.05, 0.5, 0.5});
  Overdrive hi;
  hi.prepare(kFs);
  hi.setParams({0, 0.95, 0.5, 0.5});
  const float pLo = peak(render(lo, in), 4096);
  const float pHi = peak(render(hi, in), 4096);
  EXPECT_GT(pHi, pLo);
}

// P3: the tone knob darkens — a darker tone lowers the high-frequency peak.
TEST(OverdriveTest, ToneDarkens) {
  const auto in = sine(0.5f, 1200.0f, 8192);  // a high tone to show the LP
  Overdrive bright;
  bright.prepare(kFs);
  bright.setParams({0, 0.5, 0.0, 0.5});
  Overdrive dark;
  dark.prepare(kFs);
  dark.setParams({0, 0.5, 1.0, 0.5});
  const float pBright = peak(render(bright, in), 4096);
  const float pDark = peak(render(dark, in), 4096);
  EXPECT_LT(pDark, pBright);
}

// P4: T-Boost (mode 11) is a clean boost — well above unity, bounded.
TEST(OverdriveTest, TBoostIsCleanBoost) {
  // Treble Boost (mode 11) is a clean high-shelf treble boost (500 Hz up). The
  // Drive knob sets the boost (0 = flat, 1 = +18 dB); a 2 kHz tone (above the
  // shelf) is boosted, a 196 Hz tone (below) is not. No clip, no drive path.
  const auto inHi = sine(0.1f, 2000.0f, 8192);
  const auto inLo = sine(0.1f, 196.0f, 8192);
  Overdrive boost;
  boost.prepare(kFs);
  boost.setParams({11, 1.0, 0.5, 0.5});  // drive=1 -> +18 dB shelf, level=1.0
  const float hiPeak = peak(render(boost, inHi), 4096);   // 2 kHz, above shelf
  const float loPeak = peak(render(boost, inLo), 4096);   // 196 Hz, below shelf
  EXPECT_GT(hiPeak, 0.5f);     // the treble is boosted
  EXPECT_GT(hiPeak, loPeak);   // the boost is frequency-dependent (treble up)
}

// P5: the level knob scales the output (level 0.25 → gain 0.5, 0.5 → gain 1.0).
TEST(OverdriveTest, LevelScalesOutput) {
  const auto in = sine(0.3f, 110.0f, 8192);
  Overdrive a;
  a.prepare(kFs);
  a.setParams({4, 0.3, 0.5, 0.25});  // levelGain = 0.5
  Overdrive b;
  b.prepare(kFs);
  b.setParams({4, 0.3, 0.5, 0.5});   // levelGain = 1.0
  const float pa = peak(render(a, in), 4096);
  const float pb = peak(render(b, in), 4096);
  EXPECT_NEAR(pb, pa * 2.0f, pa * 0.05f + 1e-3f);
}

// Sonic probe (the standing rule — MEASURE DSP changes): render a note through
// every pedal at a driven setting and PIN the measured peak so a future change
// to a pedal's constants (driveMax / outGain / tone) that shifts its character
// is caught. Measured 2026-11-22 at drive=0.7, tone=0.5, level=0.5, 196 Hz
// sine, 48 kHz — the per-pedal peaks are distinct (the two near-twin pairs,
// TS-808/TS-9 and Fuzz Face/Big Fuzz, are differentiated by outGain + toneLo).
TEST(OverdriveTest, SonicProbeBaseline) {
  const auto in = sine(0.5f, 196.0f, 8192);
  // Pinned crest factors (peak/RMS) at drive=0.7, tone=0.5, level=0.5, 196 Hz,
  // 48 kHz (with the +12 dBu internal feed). LOWER crest = more driven/squashed.
  // The per-mode TONE STACK (the measured tone-control curve) now dominates the
  // crest for the tone-active modes: the HF-boosting pedals (808/9/SD-1) and the
  // LF-cut/HF-boost tilts (DS-1, Big Fuzz) get a higher crest, while the no-tone
  // modes (OD-1, MXR Distortion, Fuzz Face, Treble Boost) and the 3-band (MT-2)
  // are unchanged.
  const double crest[Overdrive::kNumModes] = {
      1.7737,  // Screamer 808 (tone stack: upper-mid peak + high shelf)
      1.1323,  // Screamer 9 (tone stack: low shelf + high shelf, fuller)
      1.2466,  // Boss BD-2 (tone stack: +HF, clean drive)
      1.0552,  // Boss OD-1 (no tone)
      2.1637,  // Boss SD-1 (tone stack: +HF + presence)
      3.3464,  // Boss DS-1 (tilt: -LF +HF, very peaky)
      1.8253,  // Rodent (resonant LP driven by TONE: 500 Hz dark -> 5 kHz bright)
      1.0250,  // MXR Distortion (no tone)
      2.4839,  // Boss MT-2 (scooped 3-band, less gainy than Big Fuzz)
      1.8928,  // Big Fuzz (tilt: -LF +HF)
      1.0286,  // Fuzz Face (no tone)
      1.4171,  // Treble Boost (clean boost, no drive path)
      1.4175   // Nashville Drive (ODR-1 core drive + measured SPECTRUM treble-boost)
  };
  float crestArr[Overdrive::kNumModes];
  for (int mode = 0; mode < Overdrive::kNumModes; ++mode) {
    Overdrive d;
    d.prepare(kFs);
    d.setParams({mode, 0.7, 0.5, 0.5});
    const auto out = render(d, in);
    const float p = peak(out, 4096);
    const float cf = crestFactor(out, 4096);
    crestArr[mode] = cf;
    std::printf("[overdrive-probe] pedal %2d (%-15s) drive=0.7 tone=0.5 peak=%.4f crest=%.4f\n",
                mode, Overdrive::modeName(mode), p, cf);
    EXPECT_TRUE(std::isfinite(p));
    EXPECT_NEAR(cf, crest[mode], 0.02f) << "pedal " << mode;
  }
  // The cleanest drive (Boss BD-2) is still noticeably less squashed than the
  // hottest no-tone fuzzes (Fuzz Face / MXR Distortion). The TONE STACK adds HF to the
  // tone-active modes, so the LF-cut/HF-boost tilts (DS-1, Big Fuzz) now sit
  // well above their no-tone hot counterparts — that's the measured tone curve
  // working, not a drive change.
  EXPECT_GT(crestArr[2], crestArr[10] + 0.2f);  // Boss BD-2 cleaner than Fuzz Face
  EXPECT_GT(crestArr[2], crestArr[7] + 0.2f);   // Boss BD-2 cleaner than MXR Distortion
  EXPECT_GT(crestArr[9], crestArr[10] + 0.5f);  // Big Fuzz tilt > no-tone Fuzz Face
  EXPECT_GT(crestArr[5], crestArr[7] + 1.0f);   // DS-1 tilt >> no-tone XXL
}

// Systematic: every mode's TONE knob must (a) never go silent across its sweep
// and (b) be audible (change the output) for the tone-active modes. The no-tone
// modes (3,7,10,11) are exempt from (b) — their TONE knob is greyed out in the UI.
TEST(OverdriveTest, AllToneKnobsAreAudible) {
  // Broadband test signal: a sum of sines across the range the tone stacks
  // affect (100 Hz .. 10 kHz), so a high-shelf / low-shelf / tilt / resonant LP
  // all move the output. A single 196 Hz tone would miss the HF shelves.
  std::vector<float> in(8192, 0.0f);
  for (float f : {100.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f})
    for (int i = 0; i < 8192; ++i) in[i] += 0.1f * std::sin(2.0f * M_PI * f * i / kFs);
  const bool noTone[Overdrive::kNumModes] = {
      false, false, false, true,  // 0-3 (OD-1 no tone)
      false, false, false, true,  // 4-7 (MXR Distortion no tone)
      false, false, true, true,   // 8-11 (MT-2 3-band; Fuzz Face + Treble Boost no tone)
      false};                     // 12 (Nashville Drive SPECTRUM)
  for (int mode = 0; mode < Overdrive::kNumModes; ++mode) {
    float p0 = 0, pMid = 0, p1 = 0;
    for (int ti = 0; ti <= 10; ++ti) {
      const float tone = static_cast<float>(ti) / 10.0f;
      Overdrive d;
      d.prepare(kFs);
      d.setParams({mode, 0.5, tone, 0.5});
      const auto out = render(d, in);
      const float p = peak(out, 4096);
      EXPECT_TRUE(std::isfinite(p)) << "mode=" << mode << " tone=" << tone;
      EXPECT_GT(p, 0.005f) << "mode=" << mode << " tone=" << tone << " (silence)";
      if (ti == 0) p0 = p;
      if (ti == 5) pMid = p;
      if (ti == 10) p1 = p;
    }
    if (!noTone[mode]) {
      const float spread = std::max({std::abs(p0 - p1), std::abs(pMid - p0), std::abs(pMid - p1)});
      EXPECT_GT(spread, 0.02f) << "mode=" << mode << " tone knob has no audible effect (p0=" << p0
          << " pMid=" << pMid << " p1=" << p1 << ")";
    }
  }
}

