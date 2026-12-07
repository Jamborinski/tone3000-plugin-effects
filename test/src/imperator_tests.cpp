// Imperator (EffectKind::Imperator, single-channel dual-stage overdrive)
// engine + UI-scale regression pins.
//
// What these pin:
//   1. Basic DSP hygiene: silence in -> silence out, no NaN/inf at any
//      drive/clip-mode/supply corner, zero latency.
//   2. Param semantics: drive raises harmonic content, clip mode changes the
//      output, supply raises the headroom, setParams clamps wild values.
//   3. The audio-taper volume scale's storage pair round-trips exactly (the
//      permanent snap-back guard: a stored gain reads back as its knob
//      position bit-for-bit) and noon ~= -18 dB.
//   4. THE 5 % DEVIATION PIN: the shipped perturbed circuit constants must
//      stay within 5 % of the unperturbed first-pass derivations
//      (baselineCircuit()) in fundamental gain AND THD across a
//      drive x clip-mode x input-level sweep. This is the guard that keeps
//      the "own derivation, perturbed" constants honest.
//   5. ABSOLUTE BEHAVIOR TARGETS (re-derived from an independent topology
//      audit): the stage-1
//      gain tracks the drive knob linearly below the makeup onset; THD
//      sweeps from near-zero at quiet levels to clip-limited at hot ones;
//      Distortion (hard-clip mode) is near-symmetric (rail asymmetry gated
//      off) while clipper-off mode shows strong even harmonics; the presence
//      default (CCW) is darker than presence max; and the drive-keyed HF
//      pole rolls the top octave off measurably more at high drive.
#include "gtest/gtest.h"

#include <cmath>
#include <string>
#include <vector>

#include "Imperator.h"
#include "KnobScale.h"

using namespace t3k::ui;

namespace {

constexpr double kSr = 48000.0;
constexpr double kTestHz = 1000.0;  // integer cycles over the analysis window

// Fill a sine burst (one channel) at an arbitrary tone frequency and run it
// through a fresh engine.
void renderSine(Imperator& eff, std::vector<float>& out, double inputAmp,
                double hz, const Imperator::Params& p, int numSamples) {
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

// Fill a sine burst (one channel) and run it through a fresh engine.
void render(Imperator& eff, std::vector<float>& out, double inputAmp,
            const Imperator::Params& p, int numSamples) {
  renderSine(eff, out, inputAmp, kTestHz, p, numSamples);
}

// Steady-state amplitude of `out` at `hz`, correlated over the tail
// (post-settling) window.
double ampAt(const std::vector<float>& out, double hz, int skipSamples) {
  const int n = static_cast<int>(out.size()) - skipSamples;
  double s = 0, c = 0;
  for (int i = skipSamples; i < static_cast<int>(out.size()); ++i) {
    const double t = static_cast<double>(i) / kSr;
    const double w = 2.0 * juce::MathConstants<double>::pi * hz * t;
    const double x = out[static_cast<size_t>(i)];
    s += x * std::sin(w);
    c += x * std::cos(w);
  }
  const double scale = 2.0 / n;
  return std::hypot(s * scale, c * scale);
}

// Correlate the tail of the render (post-settling) against sin/cos at the
// test frequency and its 2nd/3rd harmonics. Returns the fundamental amplitude
// and the THD (sqrt(H2^2 + H3^2) / H1).
struct Spectrum {
  double h1 = 0.0, h2 = 0.0, thd = 0.0;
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
  sp.h2 = a2;
  sp.thd = a1 > 1e-12 ? std::hypot(a2, a3) / a1 : 0.0;
  return sp;
}

Imperator::Params makeParams(double drive, int clipMode, int supply) {
  Imperator::Params p;
  p.drive = drive;
  p.tone = 0.5;
  p.presence = 0.0;
  p.volume = 1.0;  // isolate the gain stages from the volume taper
  p.clipMode = clipMode;
  p.supply = supply;
  return p;
}

}  // namespace

TEST(ImperatorTests, SilenceInSilenceOut) {
  Imperator eff;
  eff.prepare(kSr);
  Imperator::Params p;
  p.drive = 1.0;
  p.clipMode = 2;
  eff.setParams(p);
  juce::AudioBuffer<float> buf(1, 1024);
  buf.clear();
  eff.process(buf);
  for (int i = 0; i < buf.getNumSamples(); ++i)
    EXPECT_FLOAT_EQ(buf.getSample(0, i), 0.0f);
}

TEST(ImperatorTests, NoNaNAtCorners) {
  const double drives[] = {0.0, 0.25, 0.5, 0.75, 1.0};
  for (double d : drives) {
    for (int mode = 0; mode < Imperator::kNumClipModes; ++mode) {
      for (int supply = 0; supply < Imperator::kNumSupplies; ++supply) {
        Imperator eff;
        std::vector<float> out;
        render(eff, out, 0.9, makeParams(d, mode, supply), 4096);
        for (float v : out)
          ASSERT_TRUE(std::isfinite(v))
              << "non-finite sample at drive=" << d << " mode=" << mode
              << " supply=" << supply;
      }
    }
  }
}

TEST(ImperatorTests, LatencyZero) {
  Imperator eff;
  eff.prepare(kSr);
  EXPECT_EQ(eff.latencySamples(), 0);
}

TEST(ImperatorTests, DriveRaisesHarmonics) {
  // The inverting stage's fixed x22 puts the clipper threshold at ~0.025 of
  // full scale, so at hot input levels BOTH drive settings clamp fully and
  // the THD is clipper-limited (identical). The drive dependence lives at
  // quiet levels, where low drive stays below the clipper knee and high
  // drive slams into it -- compare there.
  Imperator eff;
  std::vector<float> lo, hi;
  render(eff, lo, 0.005, makeParams(0.05, 1, 0), 16384);
  render(eff, hi, 0.005, makeParams(1.0, 1, 0), 16384);
  const auto slo = analyse(lo, 4096);
  const auto shi = analyse(hi, 4096);
  ASSERT_GT(slo.thd, 0.0);
  EXPECT_GT(shi.thd, slo.thd * 1.5)
      << "THD low=" << slo.thd << " high=" << shi.thd;
}

TEST(ImperatorTests, ClipModeChangesOutput) {
  Imperator eff;
  std::vector<float> soft, hard;
  render(eff, soft, 0.6, makeParams(0.8, 1, 0), 16384);
  render(eff, hard, 0.6, makeParams(0.8, 2, 0), 16384);
  // Same input, different clipper: the waveforms must not match sample for
  // sample (both are finite and audible).
  int differing = 0;
  for (size_t i = 4096; i < soft.size(); ++i)
    if (std::fabs(soft[i] - hard[i]) > 1e-6f)
      ++differing;
  EXPECT_GT(differing, 1000);
}

TEST(ImperatorTests, SupplyRaisesHeadroom) {
  Imperator eff;
  std::vector<float> v9, v18;
  render(eff, v9, 0.6, makeParams(0.9, 1, 0), 16384);
  render(eff, v18, 0.6, makeParams(0.9, 1, 2), 16384);
  double rms9 = 0, rms18 = 0;
  for (size_t i = 4096; i < v9.size(); ++i) {
    rms9 += static_cast<double>(v9[i]) * v9[i];
    rms18 += static_cast<double>(v18[i]) * v18[i];
  }
  rms9 = std::sqrt(rms9 / (v9.size() - 4096));
  rms18 = std::sqrt(rms18 / (v18.size() - 4096));
  EXPECT_GT(rms18, rms9)
      << "18 V should sit further below saturation: rms9=" << rms9
      << " rms18=" << rms18;
}

TEST(ImperatorTests, SetParamsClampsWildValues) {
  Imperator eff;
  eff.prepare(kSr);
  Imperator::Params p;
  p.drive = 7.0;
  p.tone = -3.0;
  p.presence = 42.0;
  p.volume = -1.0;
  p.clipMode = 99.0;
  p.supply = -5.0;
  eff.setParams(p);
  const auto& c = eff.params();
  EXPECT_DOUBLE_EQ(c.drive, 1.0);
  EXPECT_DOUBLE_EQ(c.tone, 0.0);
  EXPECT_DOUBLE_EQ(c.presence, 1.0);
  EXPECT_DOUBLE_EQ(c.volume, 0.0);
  EXPECT_DOUBLE_EQ(c.clipMode, Imperator::kNumClipModes - 1);
  EXPECT_DOUBLE_EQ(c.supply, 0);
  // And it still renders finite samples with the clamped state.
  std::vector<float> out;
  render(eff, out, 0.8, eff.params(), 2048);
  for (float v : out)
    ASSERT_TRUE(std::isfinite(v));
}

TEST(ImperatorTests, VolumeTaperRoundTripsAndNoonIs18dB) {
  const auto& vol = scales::imperatorVolume();
  for (double pos : {0.0, 0.125, 0.25, 0.5, 0.625, 0.75, 1.0}) {
    const double stored = knobToStored(vol, pos);
    ASSERT_GE(stored, 0.0);
    ASSERT_LE(stored, 1.0) << "stored taper gain must stay inside 0..1";
    const double back = knobFromStored(vol, stored);
    EXPECT_NEAR(back, pos, 1e-9) << "round-trip broke at pos=" << pos;
  }
  // Noon (pos 0.5) ~= pow(10, -0.9) ~= 0.1259 ~= -18 dB.
  const double noon = knobToStored(vol, 0.5);
  EXPECT_NEAR(noon, 0.1259, 0.001);
  EXPECT_NEAR(20.0 * std::log10(noon), -18.0, 0.05);
}

TEST(ImperatorTests, DetentScalesLandOnIntegerStops) {
  for (const auto* sc : {&scales::imperatorClipMode(), &scales::imperatorSupply()}) {
    EXPECT_EQ(sc->steps, 3);
    for (double v : {0.0, 0.2, 0.4, 0.5, 0.6, 0.8, 1.0}) {
      const double stored = knobToStored(*sc, v);
      EXPECT_DOUBLE_EQ(stored, std::lround(stored));
      EXPECT_GE(stored, 0.0);
      EXPECT_LE(stored, 2.0);
    }
  }
  // format() takes the NORMALISED 0..1 position (same domain as toDisplay).
  // The strip display order is Open|Soft|Hard over the identity storage
  // (0 = clipper off, 1 = soft knee, 2 = hard shunt).
  EXPECT_EQ(scales::imperatorClipMode().format(0.0).toStdString(), "Open");
  EXPECT_EQ(scales::imperatorClipMode().format(0.5).toStdString(), "Soft");
  EXPECT_EQ(scales::imperatorClipMode().format(1.0).toStdString(), "Hard");
  EXPECT_EQ(scales::imperatorSupply().format(0.0).toStdString(), "9V");
  EXPECT_EQ(scales::imperatorSupply().format(0.5).toStdString(), "12V");
  EXPECT_EQ(scales::imperatorSupply().format(1.0).toStdString(), "18V");
}

// THE 5 % DEVIATION PIN: shipped perturbed constants vs the unperturbed
// first-pass derivations. Fundamental gain and THD must both stay within 5 %
// across the drive x clip-mode x input sweep.
TEST(ImperatorTests, PerturbedVsBaselineWithinFivePercent) {
  Imperator perturbed;   // default-constructed circuit (shipped)
  Imperator baseline;    // baselineCircuit() (first-pass derivations)
  baseline.setCircuit(Imperator::baselineCircuit());

  const double drives[] = {0.2, 0.5, 0.8, 1.0};
  const double amps[] = {0.1, 0.3, 0.6};
  int worstGainPct = 0.0, worstThdPct = 0.0;
  std::string worstWhere;

  for (int mode = 0; mode < Imperator::kNumClipModes; ++mode) {
    for (double d : drives) {
      for (double amp : amps) {
        std::vector<float> a, b;
        render(perturbed, a, amp, makeParams(d, mode, 0), 16384);
        render(baseline, b, amp, makeParams(d, mode, 0), 16384);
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
          worstWhere = "mode=" + std::to_string(mode) + " drive=" +
                       std::to_string(d) + " amp=" + std::to_string(amp);
        }
        EXPECT_LT(gainDev, 5.0) << "gain deviation at mode=" << mode
                                << " drive=" << d << " amp=" << amp;
        EXPECT_LT(thdDev, 5.0) << "THD deviation at mode=" << mode
                               << " drive=" << d << " amp=" << amp;
      }
    }
  }
  std::fprintf(stderr, "[imperator] worst fundamental-gain deviation: %d%%\n",
               worstGainPct);
  std::fprintf(stderr, "[imperator] worst THD deviation: %d%% (%s)\n",
               worstThdPct, worstWhere.c_str());
}

// ---------------------------------------------------------------------------
// ABSOLUTE BEHAVIOR TARGETS -- re-derived from an independent topology
// audit. These pin the QUALITATIVE
// circuit behavior the fidelity fixes introduce, independently of the exact
// perturbed constant values.
// ---------------------------------------------------------------------------

// Item 6 + 1: the stage-1 drive law is LINEAR in gain (the real drive pot is
// resistance-linear, no exponent). Below the makeup onset (0.48) the output
// fundamental must rise linearly with the drive knob: gain(0.25) ~= halfway
// between gain(0) and gain(0.45), within the makeup stage's own smoothness.
TEST(ImperatorTests, DriveLawIsLinearBelowMakeupOnset) {
  Imperator eff;
  std::vector<float> a, b, c, d;
  // Quiet input: the whole sweep must stay below the stage-1 rails AND the
  // stage-2 pin-7 rails (drive 1.0 multiplies by ~22 x stage-1 gain x makeup),
  // so the measurement is gain-only.
  render(eff, a, 0.001, makeParams(0.0, 0, 0), 16384);
  render(eff, b, 0.001, makeParams(0.25, 0, 0), 16384);
  render(eff, c, 0.001, makeParams(0.45, 0, 0), 16384);
  render(eff, d, 0.001, makeParams(1.0, 0, 0), 16384);
  const double g0 = analyse(a, 4096).h1;
  const double g25 = analyse(b, 4096).h1;
  const double g45 = analyse(c, 4096).h1;
  const double g100 = analyse(d, 4096).h1;
  ASSERT_GT(g0, 1e-9);
  // Linear law: gain(0.25) must sit on the straight line from gain(0) to
  // gain(0.45) (the ladder HPF and HF pole are drive-keyed but smooth, so
  // residual curvature stays small below the makeup onset).
  const double interp = g0 + (g45 - g0) * (0.25 / 0.45);
  EXPECT_NEAR(g25, interp, std::fabs(interp) * 0.08)
      << "gain-vs-drive is not linear below the makeup onset: g0=" << g0
      << " g25=" << g25 << " g45=" << g45;
  // And past the onset the makeup gain lifts the curve further up.
  EXPECT_GT(g100, g45 * 1.3)
      << "makeup gain should keep lifting the curve past drive 0.45";
}

// Item 2 + 3: THD sweep sanity. At a quiet input the new identity-below-knee
// maps keep THD very low; at a hot input every mode must distort hard, and
// Distortion (hard shunt) must be the most compressive of the three at the
// hot end relative to clipper-off.
TEST(ImperatorTests, ThdSweepSanity) {
  Imperator eff;
  std::vector<float> quiet, hot0, hot1, hot2;
  render(eff, quiet, 0.001, makeParams(0.8, 1, 0), 16384);
  render(eff, hot0, 0.5, makeParams(0.8, 0, 0), 16384);
  render(eff, hot1, 0.5, makeParams(0.8, 1, 0), 16384);
  render(eff, hot2, 0.5, makeParams(0.8, 2, 0), 16384);
  const double tq = analyse(quiet, 4096).thd;
  const double t0 = analyse(hot0, 4096).thd;
  const double t1 = analyse(hot1, 4096).thd;
  const double t2 = analyse(hot2, 4096).thd;
  // Quiet input: the identity regions dominate -> near-linear.
  EXPECT_LT(tq, 0.05) << "quiet-input THD should stay low: " << tq;
  // Hot input: every mode clips hard.
  EXPECT_GT(t0, 0.05) << "clipper-off mode should still rail-saturate: " << t0;
  EXPECT_GT(t1, 0.05);
  EXPECT_GT(t2, 0.05);
  // The hard shunt clamp (mode 2) is the tightest ceiling: its THD must be
  // at least as large as the soft clipper's at the same hot drive.
  EXPECT_GE(t2, t1 * 0.9) << "hard clip THD " << t2 << " vs soft " << t1;
}

// Item 3: per-mode H2 expectation. The rail asymmetry is gated OFF in hard-
// clip mode (the shunt clipper loads the output stage), so Distortion must
// be near-symmetric (H2 << H1), while clipper-off mode keeps the asymmetric
// rails and shows a strong even component.
//
// Measured at MODERATE drive (0.25), not deep drive: at deep drive (this
// amplitude: >= ~0.45) the cascaded pin-7 re-clip of IMPERATOR-SOURCE-
// DELTA.md §2.3 drives the second op-amp output into a sample-grid relay
// square wave (1 kHz @ 48 kHz = 48 samples/cycle; a 24/24 duty square has
// exactly zero even DFT bins), collapsing H2 regardless of rail asymmetry.
// Rail curvature only dominates H2 where the rails begin to curve. Mode 2
// keeps H2 ~ 0 at every drive (asymmetry gated off + odd-symmetric shunt
// clip), so the mode contrast is what this test pins.
TEST(ImperatorTests, DistortionModeIsNearSymmetric) {
  Imperator eff;
  std::vector<float> clean, dist;
  render(eff, clean, 0.4, makeParams(0.25, 0, 0), 16384);
  render(eff, dist, 0.4, makeParams(0.25, 2, 0), 16384);
  const Spectrum sc = analyse(clean, 4096);
  const Spectrum sd = analyse(dist, 4096);
  ASSERT_GT(sc.h1, 1e-9);
  ASSERT_GT(sd.h1, 1e-9);
  const double h2rClean = sc.h2 / sc.h1;
  const double h2rDist = sd.h2 / sd.h1;
  // Clipper-off mode rides the asymmetric rails alone -> strong H2.
  EXPECT_GT(h2rClean, 0.05) << "asymmetric rails should produce H2: "
                            << h2rClean;
  // Hard-clip mode gates the asymmetry off -> near-symmetric.
  EXPECT_LT(h2rDist, h2rClean * 0.5)
      << "Distortion H2 ratio " << h2rDist << " should be far below the "
      << "clipper-off " << h2rClean;
  EXPECT_LT(h2rDist, 0.02) << "Distortion should be near-symmetric: "
                           << h2rDist;
}

// Item 4: presence is a hi-cut RELEASE -- the default (CCW = 0) must be
// measurably darker than presence max on the same signal.
TEST(ImperatorTests, PresenceDefaultIsDarkerThanMax) {
  Imperator eff;
  std::vector<float> ccw, max;
  Imperator::Params pDark = makeParams(0.6, 1, 0);
  pDark.presence = 0.0;
  Imperator::Params pBright = makeParams(0.6, 1, 0);
  pBright.presence = 1.0;
  // Bright test tone well above the hi-cut corner so the cut dominates;
  // quiet enough that every clip map stays in its identity region, so the
  // measurement is the presence network alone.
  renderSine(eff, ccw, 0.002, 8000.0, pDark, 16384);
  renderSine(eff, max, 0.002, 8000.0, pBright, 16384);
  const double aDark = ampAt(ccw, 8000.0, 4096);
  const double aBright = ampAt(max, 8000.0, 4096);
  ASSERT_GT(aBright, 1e-9);
  EXPECT_LT(aDark, aBright * 0.9)
      << "presence CCW should cut the top: dark=" << aDark
      << " bright=" << aBright;
}

// Item 1: the drive-keyed HF pole must roll the top octave off measurably
// more at high drive than at low drive (the C2 corner walks down with the
// drive resistance).
TEST(ImperatorTests, DriveKeyedHfRolloffMeasurable) {
  Imperator eff;
  std::vector<float> loLo, loHi, hiLo, hiHi;
  // Two frequencies: 1 kHz (passband) and 14 kHz (near the walked-down
  // pole). Compare the 14k/1k transfer ratio at low vs high drive: high
  // drive must attenuate the top more. Input stays quiet so the fixed x22
  // stage-2 gain and the clip maps never leave their identity regions.
  renderSine(eff, loLo, 0.0005, 1000.0, makeParams(0.1, 0, 0), 16384);
  renderSine(eff, loHi, 0.0005, 14000.0, makeParams(0.1, 0, 0), 16384);
  renderSine(eff, hiLo, 0.0005, 1000.0, makeParams(1.0, 0, 0), 16384);
  renderSine(eff, hiHi, 0.0005, 14000.0, makeParams(1.0, 0, 0), 16384);
  const double ratioLo = ampAt(loHi, 14000.0, 4096) /
                         std::max(ampAt(loLo, 1000.0, 4096), 1e-12);
  const double ratioHi = ampAt(hiHi, 14000.0, 4096) /
                         std::max(ampAt(hiLo, 1000.0, 4096), 1e-12);
  // The HF pole alone only shaves a little at low drive; at high drive the
  // corner has walked into the top octave, so the 14k/1k ratio must drop
  // visibly.
  EXPECT_LT(ratioHi, ratioLo * 0.85)
      << "drive-keyed HF rolloff missing: ratioLo=" << ratioLo
      << " ratioHi=" << ratioHi;
}

// Item 8: the 5 ms volume de-zipper ramp must smooth a step in the stored
// volume gain -- the output envelope glides across the step instead of
// jumping, then reaches silence.
TEST(ImperatorTests, VolumeDeZipperRampSmoothsSteps) {
  Imperator eff;
  eff.prepare(kSr);
  Imperator::Params p = makeParams(0.5, 0, 0);
  p.volume = 1.0;
  eff.setParams(p);
  // Two contiguous chunks: settle at volume 1.0, then step to 0.
  juce::AudioBuffer<float> a(1, 4096), b(1, 4096);
  const auto fill = [](juce::AudioBuffer<float>& buf, int offset) {
    for (int i = 0; i < buf.getNumSamples(); ++i)
      buf.setSample(0, i,
                    0.05f * std::sin(2.0 * juce::MathConstants<double>::pi *
                                         kTestHz * (offset + i) / kSr));
  };
  fill(a, 0);
  fill(b, 4096);
  eff.process(a);
  p.volume = 0.0;
  eff.setParams(p);
  eff.process(b);
  const auto rms = [](const juce::AudioBuffer<float>& buf, int from, int to) {
    double acc = 0;
    for (int i = from; i < to; ++i) {
      const double v = buf.getSample(0, i);
      acc += v * v;
    }
    return std::sqrt(acc / (to - from));
  };
  const double rmsA = rms(a, 3000, 4096);
  const double rmsB0 = rms(b, 0, 64);
  const double rmsBtail = rms(b, 3500, 4096);
  ASSERT_GT(rmsA, 1e-9);
  // A hard step would drop the first post-step window to ~0; the one-pole
  // ramp (tau = 5 ms ~ 240 samples) keeps it near the pre-step level.
  EXPECT_GT(rmsB0, rmsA * 0.7)
      << "volume step was not smoothed: rmsB0=" << rmsB0 << " rmsA=" << rmsA;
  // ...and the ramp actually reaches silence well inside the chunk.
  EXPECT_LT(rmsBtail, rmsA * 0.05)
      << "de-zipper ramp never settled: tail=" << rmsBtail;
  for (int i = 0; i < b.getNumSamples(); ++i)
    ASSERT_TRUE(std::isfinite(b.getSample(0, i)));
}