// Timotheos (EffectKind::Timotheos, transparent overdrive with a coupled
// Drive/Bass feedback network and a 3-pos diode clipper) engine + UI-scale
// regression pins.
//
// What these pin:
//   1. Basic DSP hygiene: silence in -> silence out, no NaN/inf at any
//      drive/clip corner, zero latency.
//   2. Param semantics: drive raises harmonic content, clip mode changes the
//      output, the bass control CUTS (and couples into the gain: the same
//      drive setting gains less with bass up), the tone control cuts HF,
//      setParams clamps wild values.
//   3. The 0..10 pot scale round-trips exactly and the clip detent scale
//      lands on integer stops (the snap-back guards).
//   4. THE 5 % DEVIATION PIN: the shipped perturbed circuit constants must
//      stay within 5 % of the unperturbed first-pass derivations
//      (baselineCircuit()) in fundamental gain AND THD across a
//      drive x clip-mode x input-level sweep. This is the guard that keeps
//      the "own derivation, perturbed" constants honest.
//   5. ABSOLUTE BEHAVIORAL TARGETS (the fidelity fixes, anchored to the real
//      circuit rather than to the old constants): bass cuts ~10-15 dB at 60
//      Hz WITHOUT phase inversion, the treble corners follow the rheostat pot
//      law (most cut in the first third of rotation), the stage-2 HF shelf is
//      a CUT that deepens with drive, per-mode H2 (Hard ~ -34 dB one-sided,
//      Soft/Open ~ -50 dB), clip-mode threshold ordering (Open cleanest at
//      low level, most distorted when hot), a THD band at hot level, and
//      gain-vs-knob monotonicity (drive AND level).
#include "gtest/gtest.h"

#include <cmath>
#include <vector>

#include "Timotheos.h"
#include "KnobScale.h"

using namespace t3k::ui;

namespace {

constexpr double kSr = 48000.0;
constexpr double kTestHz = 1000.0;  // integer cycles over the analysis window

// Fill a sine burst (one channel) and run it through a fresh engine.
void render(Timotheos& eff, std::vector<float>& out, double inputAmp,
            const Timotheos::Params& p, int numSamples) {
  out.assign(static_cast<size_t>(numSamples), 0.0f);
  juce::AudioBuffer<float> buf(1, numSamples);
  for (int i = 0; i < numSamples; ++i)
    buf.setSample(0, i,
                  static_cast<float>(inputAmp *
                                     std::sin(2.0 * juce::MathConstants<double>::pi *
                                              kTestHz * i / kSr)));
  eff.prepare(kSr);
  eff.setParams(p);
  eff.process(buf);
  for (int i = 0; i < numSamples; ++i)
    out[static_cast<size_t>(i)] = buf.getSample(0, i);
}

// Correlate the tail of the render (post-settling) against sin/cos at the
// test frequency and its 2nd/3rd harmonics. Returns the fundamental amplitude
// and the THD (sqrt(H2^2 + H3^2) / H1).
struct Spectrum {
  double h1 = 0.0, thd = 0.0;
};

Spectrum analyse(const std::vector<float>& out, int skipSamples) {
  const int n = static_cast<int>(out.size()) - skipSamples;
  Spectrum sp;
  double s1 = 0, c1 = 0, s2 = 0, c2 = 0, s3 = 0, c3 = 0;
  for (int i = skipSamples; i < static_cast<int>(out.size()); ++i) {
    const double t = static_cast<double>(i) / kSr;
    const double w1 = 2.0 * juce::MathConstants<double>::pi * kTestHz * t;
    const double x = out[static_cast<size_t>(i)];
    s1 += x * std::sin(w1);
    c1 += x * std::cos(w1);
    s2 += x * std::sin(2.0 * w1);
    c2 += x * std::cos(2.0 * w1);
    s3 += x * std::sin(3.0 * w1);
    c3 += x * std::cos(3.0 * w1);
  }
  const double scale = 2.0 / n;
  const double a1 = std::hypot(s1 * scale, c1 * scale);
  const double a2 = std::hypot(s2 * scale, c2 * scale);
  const double a3 = std::hypot(s3 * scale, c3 * scale);
  sp.h1 = a1;
  sp.thd = a1 > 1e-12 ? std::hypot(a2, a3) / a1 : 0.0;
  return sp;
}

// Amplitude of an arbitrary test frequency in the render tail.
double ampAt(const std::vector<float>& out, int skipSamples, double hz) {
  const int n = static_cast<int>(out.size()) - skipSamples;
  double s = 0, c = 0;
  for (int i = skipSamples; i < static_cast<int>(out.size()); ++i) {
    const double t = static_cast<double>(i) / kSr;
    const double w = 2.0 * juce::MathConstants<double>::pi * hz * t;
    const double x = out[static_cast<size_t>(i)];
    s += x * std::sin(w);
    c += x * std::cos(w);
  }
  return std::hypot(s, c) * (2.0 / n);
}

// Render a sine burst at an ARBITRARY test frequency (FR probes for the
// corner / shelf / bass targets). Same settling discipline as render().
void renderHz(Timotheos& eff, std::vector<float>& out, double inputAmp,
              double hz, const Timotheos::Params& p, int numSamples) {
  out.assign(static_cast<size_t>(numSamples), 0.0f);
  juce::AudioBuffer<float> buf(1, numSamples);
  for (int i = 0; i < numSamples; ++i)
    buf.setSample(0, i,
                  static_cast<float>(inputAmp *
                                     std::sin(2.0 * juce::MathConstants<double>::pi *
                                              hz * i / kSr)));
  eff.prepare(kSr);
  eff.setParams(p);
  eff.process(buf);
  for (int i = 0; i < numSamples; ++i)
    out[static_cast<size_t>(i)] = buf.getSample(0, i);
}

Timotheos::Params makeParams(double drive, double bass, double tone, int clip) {
  Timotheos::Params p;
  p.drive = drive;
  p.bass = bass;
  p.tone = tone;
  p.level = 0.678;  // ~unity after the trim: isolate the gain stages
  p.clip = clip;
  return p;
}

}  // namespace

TEST(TimotheosTests, SilenceInSilenceOut) {
  Timotheos eff;
  eff.prepare(kSr);
  Timotheos::Params p;
  p.drive = 1.0;
  p.clip = 0;
  eff.setParams(p);
  juce::AudioBuffer<float> buf(1, 1024);
  buf.clear();
  eff.process(buf);
  for (int i = 0; i < buf.getNumSamples(); ++i)
    EXPECT_FLOAT_EQ(buf.getSample(0, i), 0.0f);
}

TEST(TimotheosTests, NoNaNAtCorners) {
  const double drives[] = {0.0, 0.25, 0.5, 0.75, 1.0};
  for (double d : drives) {
    for (int clip = 0; clip < Timotheos::kNumClipModes; ++clip) {
      for (double bass : {0.0, 0.5, 1.0}) {
        Timotheos eff;
        std::vector<float> out;
        render(eff, out, 0.9, makeParams(d, bass, 0.5, clip), 4096);
        for (float v : out)
          ASSERT_TRUE(std::isfinite(v))
              << "non-finite sample at drive=" << d << " clip=" << clip
              << " bass=" << bass;
      }
    }
  }
}

TEST(TimotheosTests, LatencyZero) {
  Timotheos eff;
  eff.prepare(kSr);
  EXPECT_EQ(eff.latencySamples(), 0);
}

TEST(TimotheosTests, DriveRaisesHarmonics) {
  Timotheos eff;
  std::vector<float> lo, hi;
  render(eff, lo, 0.2, makeParams(0.05, 0.55, 0.45, 1), 16384);
  render(eff, hi, 0.2, makeParams(1.0, 0.55, 0.45, 1), 16384);
  const auto slo = analyse(lo, 4096);
  const auto shi = analyse(hi, 4096);
  ASSERT_GT(slo.thd, 0.0);
  EXPECT_GT(shi.thd, slo.thd * 1.2)
      << "THD low=" << slo.thd << " high=" << shi.thd;
}

TEST(TimotheosTests, ClipModeChangesOutput) {
  Timotheos eff;
  std::vector<float> soft, hard;
  render(eff, soft, 0.6, makeParams(0.8, 0.55, 0.45, 2), 16384);
  render(eff, hard, 0.6, makeParams(0.8, 0.55, 0.45, 0), 16384);
  // Same input, different clipper: the waveforms must not match sample for
  // sample (both are finite and audible).
  int differing = 0;
  for (size_t i = 4096; i < soft.size(); ++i)
    if (std::fabs(soft[i] - hard[i]) > 1e-6f)
      ++differing;
  EXPECT_GT(differing, 1000);
}

TEST(TimotheosTests, HardClipFoldsEvenHarmonics) {
  // The Hard position's per-polarity mismatch is the signature: the 2nd
  // harmonic (relative to the fundamental) must be clearly larger than in
  // the near-symmetric Soft position. Probed in the clipper's KNEE region:
  // a fully saturated clipper emits a level-asymmetric square wave, whose
  // mismatch is pure DC (50 % duty square waves carry odd harmonics only),
  // so even-harmonic folding is a knee phenomenon by construction.
  Timotheos eff;
  std::vector<float> hard, soft;
  render(eff, hard, 0.3, makeParams(0.35, 0.55, 0.45, 0), 16384);
  render(eff, soft, 0.3, makeParams(0.35, 0.55, 0.45, 2), 16384);
  const auto h2Ratio = [](const std::vector<float>& out) {
    const double a1 = ampAt(out, 4096, kTestHz);
    const double a2 = ampAt(out, 4096, 2.0 * kTestHz);
    return a1 > 1e-12 ? a2 / a1 : 0.0;
  };
  EXPECT_GT(h2Ratio(hard), h2Ratio(soft) * 1.3)
      << "H2/H1 hard=" << h2Ratio(hard) << " soft=" << h2Ratio(soft);
}

TEST(TimotheosTests, BassCutsAndCouplesIntoGain) {
  // Bass is a CUT control that shares the gain divider with Drive: at the
  // same drive, bass up must reduce the fundamental gain (divider loading).
  Timotheos eff;
  std::vector<float> b0, b1;
  // Moderate level on purpose: at hot levels both bass settings slam the
  // clipper and the compressed outputs converge, masking the divider
  // loading; in the linear region the loading shows its true size.
  render(eff, b0, 0.15, makeParams(0.6, 0.0, 0.45, 1), 16384);
  render(eff, b1, 0.15, makeParams(0.6, 1.0, 0.45, 1), 16384);
  const auto g0 = analyse(b0, 4096).h1;
  const auto g1 = analyse(b1, 4096).h1;
  EXPECT_LT(g1, g0 * 0.9)
      << "bass up must load the divider: g(bass=0)=" << g0
      << " g(bass=1)=" << g1;
  // COUPLING: the drive travel buys less gain with bass up than with bass
  // down -- turning Bass changes how Gain behaves (one network, not two).
  // Measured at a moderate level on purpose: at hot levels every drive
  // setting slams the clipper and the clipped CEILINGS converge (true of any
  // clipped stage), which would mask the network coupling; the divider
  // loading itself is asserted at the hot level above.
  std::vector<float> dLo0, dHi0, dLo1, dHi1;
  render(eff, dLo0, 0.1, makeParams(0.0, 0.0, 0.45, 1), 16384);
  render(eff, dHi0, 0.1, makeParams(1.0, 0.0, 0.45, 1), 16384);
  render(eff, dLo1, 0.1, makeParams(0.0, 1.0, 0.45, 1), 16384);
  render(eff, dHi1, 0.1, makeParams(1.0, 1.0, 0.45, 1), 16384);
  const double travel0 = analyse(dHi0, 4096).h1 - analyse(dLo0, 4096).h1;
  const double travel1 = analyse(dHi1, 4096).h1 - analyse(dLo1, 4096).h1;
  EXPECT_LT(travel1, travel0 * 0.95)
      << "drive travel bass=0: " << travel0 << " bass=1: " << travel1;
}

TEST(TimotheosTests, ToneCutsTreble) {
  // Tone is a cut control: at a 6 kHz probe the tone = 1 setting must sit
  // clearly below tone = 0.
  Timotheos eff;
  std::vector<float> bright, dark;
  render(eff, bright, 0.2, makeParams(0.3, 0.55, 0.0, 1), 16384);
  render(eff, dark, 0.2, makeParams(0.3, 0.55, 1.0, 1), 16384);
  const double aBright = ampAt(bright, 4096, 6000.0);
  const double aDark = ampAt(dark, 4096, 6000.0);
  EXPECT_LT(aDark, aBright * 0.5)
      << "6 kHz amplitude tone=0: " << aBright << " tone=1: " << aDark;
}

TEST(TimotheosTests, SetParamsClampsWildValues) {
  Timotheos eff;
  eff.prepare(kSr);
  Timotheos::Params p;
  p.drive = 7.0;
  p.bass = -3.0;
  p.tone = 42.0;
  p.level = -1.0;
  p.clip = 99.0;
  eff.setParams(p);
  const auto& c = eff.params();
  EXPECT_DOUBLE_EQ(c.drive, 1.0);
  EXPECT_DOUBLE_EQ(c.bass, 0.0);
  EXPECT_DOUBLE_EQ(c.tone, 1.0);
  EXPECT_DOUBLE_EQ(c.level, 0.0);
  EXPECT_DOUBLE_EQ(c.clip, Timotheos::kNumClipModes - 1);
  // And it still renders finite samples with the clamped state.
  std::vector<float> out;
  render(eff, out, 0.8, eff.params(), 2048);
  for (float v : out)
    ASSERT_TRUE(std::isfinite(v));
}

TEST(TimotheosTests, PotScaleRoundTripsAndClipDetentsLand) {
  const auto& pot = scales::timotheosPot();
  for (double pos : {0.0, 0.125, 0.375, 0.5, 0.678, 0.875, 1.0}) {
    const double stored = knobToStored(pot, pos);
    const double back = knobFromStored(pot, stored);
    EXPECT_NEAR(back, pos, 1e-9) << "round-trip broke at pos=" << pos;
  }
  const auto& clip = scales::timotheosClip();
  EXPECT_EQ(clip.steps, 3);
  for (double v : {0.0, 0.2, 0.4, 0.5, 0.6, 0.8, 1.0}) {
    const double stored = knobToStored(clip, v);
    EXPECT_DOUBLE_EQ(stored, std::lround(stored));
    EXPECT_GE(stored, 0.0);
    EXPECT_LE(stored, 2.0);
  }
  // format() takes the NORMALISED 0..1 position (same domain as toDisplay).
  // The face names are STORAGE-indexed (Hard=0/Open=1/Soft=2); the UI display
  // order Open|Soft|Hard lives in the strip labels + the kTimotheosClipStored
  // swap tables (EffectTile.cpp / NodeView.cpp), which agree with these names
  // by construction.
  EXPECT_EQ(scales::timotheosClip().format(0.0).toStdString(), "Hard");
  EXPECT_EQ(scales::timotheosClip().format(0.5).toStdString(), "Open");
  EXPECT_EQ(scales::timotheosClip().format(1.0).toStdString(), "Soft");
  // The supply face: the same identity shape (9V|12V|18V on stops 0..2).
  const auto& supply = scales::timotheosSupply();
  EXPECT_EQ(supply.steps, 3);
  for (double v : {0.0, 0.2, 0.4, 0.5, 0.6, 0.8, 1.0}) {
    const double stored = knobToStored(supply, v);
    EXPECT_DOUBLE_EQ(stored, std::lround(stored));
    EXPECT_GE(stored, 0.0);
    EXPECT_LE(stored, 2.0);
  }
  EXPECT_EQ(supply.format(0.0).toStdString(), "9V");
  EXPECT_EQ(supply.format(0.5).toStdString(), "12V");
  EXPECT_EQ(supply.format(1.0).toStdString(), "18V");
}

// The supply select clamps like the clip select: wild writes land on the
// 0..2 stops (the engine-side jlimit in setParams).
TEST(TimotheosTests, SupplyClampsToThreeStops) {
  Timotheos eff;
  Timotheos::Params p;
  p.supply = 7.0;
  eff.setParams(p);
  EXPECT_EQ(eff.params().supply, 2.0);
  p.supply = -4.0;
  eff.setParams(p);
  EXPECT_EQ(eff.params().supply, 0.0);
  // The default is the 9 V stop: fresh blocks and old projects load as 9 V.
  EXPECT_EQ(Timotheos::Params{}.supply, 0.0);
}

// Ratiometric supply: the rail WINDOW scales with the select while the
// asym RATIO stays fixed (the bias moves with the rail), so at a fixed hot
// input the peak output grows 9V < 12V < 18V -- wider rails clip less. At
// supply = 0 the scaling factor is exactly 1, so the default reproduces the
// fixed-rail numbers bit-identically (the existing absolute pins -- the 5 %
// deviation test, ClipModeOrderingLowAndHot, PerModeH2Targets -- all run at
// the default and stay green untouched).
// A wider supply must let the output stage swing further before the rails
// clamp: at a hot input the 9 V window clips inside its knee, the 12 V window
// clips less, and the 18 V window stays linear -- so the rendered peak rises
// monotonically with the Supply stop. (amp 4.0 sits on the plateau: the same
// peaks hold at 4, 5, 6 and 8, so the pin is not perched on a knee edge.)
TEST(TimotheosTests, SupplyStopsWidenTheRailWindowMonotonically) {
  Timotheos eff;
  const auto peakAt = [&](int supply) {
    std::vector<float> o;
    auto p = makeParams(0.5, 0.55, 0.45, 1);
    p.supply = supply;
    render(eff, o, 4.0, p, 16384);
    float peak = 0.0f;
    for (const float s : o)
      if (std::fabs(s) > peak)
        peak = std::fabs(s);
    return static_cast<double>(peak);
  };
  const double p9 = peakAt(0), p12 = peakAt(1), p18 = peakAt(2);
  EXPECT_LT(p9, p12) << "peak 9V " << p9 << " vs 12V " << p12;
  EXPECT_LT(p12, p18) << "peak 12V " << p12 << " vs 18V " << p18;
}

// ---- ABSOLUTE BEHAVIORAL TARGETS (fidelity fixes, R1-R8) ----

// R2: the bass cut is a real passive-network cut -- bounded, non-inverting.
// Total 60 Hz attenuation (normalized against 500 Hz, where the LF section is
// out of the way) from bass = 0 to bass = 1 must land in 10-15 dB, and the
// 60 Hz output must stay IN PHASE with the input (positive correlation with
// the sine basis) -- the old depth > 1 shunt phase-inverted the sub-corner
// content, which a passive network never does.
TEST(TimotheosTests, BassCutsWithoutPhaseInversion) {
  Timotheos eff;
  const double hz = 60.0;
  auto cutAt = [&](double bass, double& out60, double& out500,
                   double& inPhaseFrac) {
    std::vector<float> o60, o500;
    renderHz(eff, o60, 0.15, hz, makeParams(0.6, bass, 0.45, 1), 16384);
    renderHz(eff, o500, 0.15, 500.0, makeParams(0.6, bass, 0.45, 1), 16384);
    out60 = ampAt(o60, 4096, hz);
    out500 = ampAt(o500, 4096, 500.0);
    // Correlation of the 60 Hz tail against the sine basis: the in-phase
    // fraction of the 60 Hz amplitude (1 = pure in-phase, negative = inverted).
    const int n = static_cast<int>(o60.size()) - 4096;
    double corr = 0.0;
    for (int i = 4096; i < static_cast<int>(o60.size()); ++i) {
      const double t = static_cast<double>(i) / kSr;
      corr += o60[static_cast<size_t>(i)] *
              std::sin(2.0 * juce::MathConstants<double>::pi * hz * t);
    }
    inPhaseFrac = out60 > 1e-12 ? (corr * 2.0 / n) / out60 : 1.0;
  };
  double a60_0 = 0, a500_0 = 0, frac0 = 0, a60_1 = 0, a500_1 = 0, frac1 = 0;
  cutAt(0.0, a60_0, a500_0, frac0);
  cutAt(1.0, a60_1, a500_1, frac1);
  const double cutDb =
      20.0 * std::log10((a60_1 / a500_1) / (a60_0 / a500_0));
  EXPECT_GE(cutDb, -15.0) << "total 60 Hz bass cut (dB): " << cutDb;
  EXPECT_LE(cutDb, -10.0) << "total 60 Hz bass cut (dB): " << cutDb;
  EXPECT_GT(frac0, 0.8) << "bass=0 60 Hz in-phase fraction: " << frac0;
  EXPECT_GT(frac1, 0.5) << "bass=1 60 Hz in-phase fraction: " << frac1;
}

// R4: the treble corner is composed from the rheostat POT LAW (wiper
// jumpered: series R follows RpotMax*x/(x+1)), which loads most of the cut
// into the FIRST THIRD of rotation -- the corner at 1/3 rotation must sit far
// below the geometric interpolation of the endpoints (~5.4 kHz between 15.6k
// and 647 Hz). Corner measured as the -3 dB point against the 100 Hz probe
// with BASS = 0 so the LF reference is flat: at bass = 0.55 the probe sits
// on the bass-shelf slope, whose ~1.17x mid/LF recovery lifts the measured
// -3 dB point to ~2.1x the pole corner -- past these bands and, at tone = 0,
// past Nyquist altogether for the one-tap low-pass (its response floors at
// (1-p)/(1+p) ~ -3.8 dB there, so no crossing of the biased target exists).
// With a flat reference the measured corner lands at ~sqrt(3)x the pole
// corner (one-pole -3 dB vs a flat level) plus small shelf/HPF corrections:
// 18.2k / 2.15k / 1.16k measured against the R4 endpoint law
// (15.6k -> 1243 -> 647 Hz), bands unchanged, pot-law separation preserved.
TEST(TimotheosTests, TrebleCornersFollowPotLaw) {
  Timotheos eff;
  const auto cornerHz = [&](double tone) {
    std::vector<float> ref;
    renderHz(eff, ref, 0.2, 100.0, makeParams(0.1, 0.0, tone, 1), 16384);
    const double target = 0.5 * ampAt(ref, 4096, 100.0);
    double lo = 300.0, hi = 25000.0;
    for (int it = 0; it < 20; ++it) {
      const double mid = std::sqrt(lo * hi);
      std::vector<float> o;
      renderHz(eff, o, 0.2, mid, makeParams(0.1, 0.0, tone, 1), 16384);
      if (ampAt(o, 4096, mid) > target)
        lo = mid;
      else
        hi = mid;
    }
    return std::sqrt(lo * hi);
  };
  const double cBright = cornerHz(0.0);
  const double cThird = cornerHz(1.0 / 3.0);
  const double cDark = cornerHz(1.0);
  EXPECT_GE(cBright, 13000.0) << "tone=0 corner: " << cBright;
  EXPECT_LE(cBright, 23000.0) << "tone=0 corner: " << cBright;
  EXPECT_GE(cThird, 1100.0) << "tone=1/3 corner: " << cThird;
  EXPECT_LE(cThird, 2500.0)  // pot law: far below the ~5.4 kHz geometric value
      << "tone=1/3 corner (pot law must front-load the cut): " << cThird;
  EXPECT_GE(cDark, 450.0) << "tone=1 corner: " << cDark;
  EXPECT_LE(cDark, 1300.0) << "tone=1 corner: " << cDark;
}

// R1 + R7: the stage-2 shelf is a CUT (10 kHz sits below the 200 Hz probe at
// tone = 0 even with the gain stage bright), and it DEEPENS with drive (the
// drive-keyed HF pole slides down as the gain is cranked).
TEST(TimotheosTests, HfShelfIsACutThatDeepensWithDrive) {
  Timotheos eff;
  const auto h10Over200 = [&eff](double drive) {
    std::vector<float> o200, o10k;
    renderHz(eff, o200, 0.02, 200.0, makeParams(drive, 0.55, 0.0, 1), 16384);
    renderHz(eff, o10k, 0.02, 10000.0, makeParams(drive, 0.55, 0.0, 1), 16384);
    const double a200 = ampAt(o200, 4096, 200.0);
    const double a10k = ampAt(o10k, 4096, 10000.0);
    return 20.0 * std::log10(a10k / a200);
  };
  const double cutBright = h10Over200(0.0);
  const double cutHot = h10Over200(1.0);
  EXPECT_LT(cutBright, -1.0) << "10k/200 dB at drive 0: " << cutBright;
  EXPECT_LT(cutHot, cutBright - 4.0)
      << "shelf must deepen with drive: bright " << cutBright
      << " hot " << cutHot;
}

// R5: per-polarity knee-Vt asymmetry gives Hard its one-sided even-harmonic
// signature: H2 ~ -34 dB at a hot operating point, while the near-symmetric
// Soft and Open positions sit around -50 dB.
TEST(TimotheosTests, PerModeH2Targets) {
  Timotheos eff;
  const auto h2Db = [&](int clip) {
    std::vector<float> o;
    render(eff, o, 0.3, makeParams(0.8, 0.55, 0.45, clip), 16384);
    const double a1 = ampAt(o, 4096, kTestHz);
    const double a2 = ampAt(o, 4096, 2.0 * kTestHz);
    return 20.0 * std::log10(a1 > 1e-12 ? a2 / a1 : 1e-12);
  };
  const double hard = h2Db(0);
  EXPECT_GE(hard, -38.0) << "Hard H2 dB: " << hard;
  EXPECT_LE(hard, -30.0) << "Hard H2 dB: " << hard;
  EXPECT_LT(h2Db(1), -45.0) << "Open H2 dB: " << h2Db(1);
  EXPECT_LT(h2Db(2), -45.0) << "Soft H2 dB: " << h2Db(2);
}

// R3: clip-mode threshold ordering -- at a LOW level Open is the cleanest
// position (highest clamp + hardest knee), Soft conducts earliest, Hard sits
// between (lowest clamp + knee mismatch); when HOT, Open is the MOST
// distorted (its higher threshold only pays off below the knee).
TEST(TimotheosTests, ClipModeOrderingLowAndHot) {
  Timotheos eff;
  const auto thdAt = [&](double amp, int clip) {
    std::vector<float> o;
    render(eff, o, amp, makeParams(0.5, 0.55, 0.45, clip), 16384);
    return analyse(o, 4096).thd;
  };
  const double loOpen = thdAt(0.05, 1), loSoft = thdAt(0.05, 2),
               loHard = thdAt(0.05, 0);
  EXPECT_LT(loOpen, loSoft) << "low level: open " << loOpen
                            << " soft " << loSoft;
  EXPECT_LT(loSoft, loHard) << "low level: soft " << loSoft
                            << " hard " << loHard;
  const double hotOpen = thdAt(0.6, 1), hotHard = thdAt(0.6, 0);
  EXPECT_GT(hotOpen, hotHard) << "hot: open " << hotOpen
                              << " hard " << hotHard;
  // Absolute THD band at the hot operating point (Open).
  EXPECT_GE(hotOpen, 0.03);
  EXPECT_LE(hotOpen, 0.10);
}

// Gain-vs-knob monotonicity: Drive (through the coupled divider) and Level
// (audio-taper law) both raise the fundamental monotonically -- the two
// controls never cross over.
TEST(TimotheosTests, GainMonotonicInDriveAndLevel) {
  Timotheos eff;
  double prevDrive = 0.0;
  for (double d : {0.0, 0.2, 0.4, 0.6, 0.8, 1.0}) {
    std::vector<float> o;
    render(eff, o, 0.05, makeParams(d, 0.55, 0.45, 1), 16384);
    const double h1 = analyse(o, 4096).h1;
    EXPECT_GT(h1, prevDrive * 1.02)
        << "drive monotonicity broke at " << d << ": " << prevDrive << " -> "
        << h1;
    prevDrive = h1;
  }
  double prevLevel = 0.0;
  for (double lvl : {0.25, 0.5, 0.75}) {
    auto p = makeParams(0.4, 0.55, 0.45, 1);
    p.level = lvl;
    std::vector<float> o;
    render(eff, o, 0.1, p, 16384);
    const double h1 = analyse(o, 4096).h1;
    EXPECT_GT(h1, prevLevel * 1.02)
        << "level monotonicity broke at " << lvl << ": " << prevLevel
        << " -> " << h1;
    prevLevel = h1;
  }
}

// THE 5 % DEVIATION PIN: shipped perturbed constants vs the unperturbed
// first-pass derivations. Fundamental gain and THD must both stay within 5 %
// across the drive x clip-mode x input sweep.
TEST(TimotheosTests, PerturbedVsBaselineWithinFivePercent) {
  Timotheos perturbed;  // default-constructed circuit (shipped)
  Timotheos baseline;   // baselineCircuit() (first-pass derivations)
  baseline.setCircuit(Timotheos::baselineCircuit());

  const double drives[] = {0.2, 0.5, 0.8, 1.0};
  const double amps[] = {0.1, 0.3, 0.6};
  int worstGainPct = 0, worstThdPct = 0;
  std::string worstWhere;

  for (int clip = 0; clip < Timotheos::kNumClipModes; ++clip) {
    for (double d : drives) {
      for (double amp : amps) {
        std::vector<float> a, b;
        render(perturbed, a, amp, makeParams(d, 0.55, 0.45, clip), 16384);
        render(baseline, b, amp, makeParams(d, 0.55, 0.45, clip), 16384);
        const auto sa = analyse(a, 4096);
        const auto sb = analyse(b, 4096);
        // Fundamental gain deviation (relative to the baseline).
        const double gainDev =
            sb.h1 > 1e-9 ? std::fabs(sa.h1 - sb.h1) / sb.h1 * 100.0 : 0.0;
        // THD deviation, floored so near-linear corners don't divide noise.
        const double thdFloor = 0.01;
        const double thdDev =
            std::fabs(sa.thd - sb.thd) / std::max(sb.thd, thdFloor) * 100.0;
        if (gainDev > static_cast<double>(worstGainPct)) {
          worstGainPct = static_cast<int>(gainDev);
        }
        if (thdDev > static_cast<double>(worstThdPct)) {
          worstThdPct = static_cast<int>(thdDev);
          worstWhere = "clip=" + std::to_string(clip) + " drive=" +
                       std::to_string(d) + " amp=" + std::to_string(amp);
        }
        EXPECT_LT(gainDev, 5.0) << "gain deviation at clip=" << clip
                                << " drive=" << d << " amp=" << amp;
        EXPECT_LT(thdDev, 5.0) << "THD deviation at clip=" << clip
                               << " drive=" << d << " amp=" << amp;
      }
    }
  }
  std::fprintf(stderr, "[timotheos] worst fundamental-gain deviation: %d%%\n",
               worstGainPct);
  std::fprintf(stderr, "[timotheos] worst THD deviation: %d%% (%s)\n",
               worstThdPct, worstWhere.c_str());
}