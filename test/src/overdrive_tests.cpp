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
  const auto in = sine(0.5f, 110.0f, 8192);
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
  const auto in = sine(0.5f, 110.0f, 8192);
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
  const auto in = sine(0.2f, 200.0f, 8192);
  Overdrive boost;
  boost.prepare(kFs);
  boost.setParams({11, 0.5, 0.5, 0.5});
  const auto out = render(boost, in);
  // (0.99·0.2·sin + 0.01)·boost(4.0)·level(2·0.5=1.0) ≈ 0.83 peak.
  EXPECT_GT(peak(out, 4096), 0.6f);
  EXPECT_LT(peak(out, 4096), 1.2f);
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
// 808/9-Scream and F-Fuzz/M-Fuzz, are differentiated by outGain + toneLo).
TEST(OverdriveTest, SonicProbeBaseline) {
  const auto in = sine(0.5f, 196.0f, 8192);
  // Pinned crest factors (peak/RMS) at drive=0.7, tone=0.5, level=0.5, 196 Hz,
  // 48 kHz (with the +12 dBu internal feed). LOWER crest = more driven/squashed.
  // The drive hierarchy is real: B-Drive (1.25, clean) < 808 (1.12, light) <
  // S/O-Drive (1.06-1.08, mid) < One-Dist/XXL/F/M-Fuzz (1.03, hot). BAT
  // (resonant) + M-Dist (scooped 3-band) are characterful (high crest from
  // their tone stage, not the drive). T-Boost is a clean boost (no drive path).
  const double crest[Overdrive::kNumModes] = {
      1.1170,  // 808-Scream
      1.0782,  // 9-Scream
      1.2463,  // B-Drive
      1.0552,  // O-Drive
      1.0792,  // S-Drive
      1.0266,  // One-Distortion
      1.8310,  // BAT-Distortion (resonant)
      1.0250,  // XXL-Distortion
      2.4954,  // M-Distortion (scooped 3-band)
      1.0286,  // F-Fuzz
      1.0342,  // M-Fuzz
      1.4386   // T-Boost (clean boost, no drive path)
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
  // The drive hierarchy the user asked for: the cleanest drive (B-Drive) is
  // noticeably less squashed than the hottest (F-Fuzz / XXL / One-Dist).
  EXPECT_GT(crestArr[2], crestArr[9] + 0.2f);   // B-Drive cleaner than F-Fuzz
  EXPECT_GT(crestArr[2], crestArr[7] + 0.2f);   // B-Drive cleaner than XXL
  EXPECT_GT(crestArr[0], crestArr[5] + 0.08f);  // 808 cleaner than One-Dist
}
