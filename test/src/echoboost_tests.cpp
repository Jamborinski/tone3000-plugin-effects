// Echo Boost (EffectKind::EchoBoost, single-JFET clean boost) engine +
// UI-scale regression pins.
//
// What these pin:
//   1. Basic DSP hygiene: silence in -> silence out, no NaN/inf at any
//      volume/tone-mode/load corner, zero latency.
//   2. Param semantics: the bridged volume law is NON-monotonic (silence at
//      full CCW, peak near 2 o'clock, fallback toward CW -- deliberate
//      vintage wiring), the tone modes change the spectrum, the load selector
//      moves the level, the trim link mirrors the trims, setParams clamps.
//   3. Scale pins: detent scales land on integer stops with the right labels;
//      the trim scale round-trips and centres on 0 dB.
//   4. THE 5 % DEVIATION PIN: the shipped perturbed circuit constants must
//      stay within 5 % of the unperturbed first-pass derivations
//      (baselineCircuit()) in fundamental gain AND THD across a
//      volume x tone-mode x input-level sweep. This is the guard that keeps
//      the "own derivation, perturbed" constants honest.
//   5. ABSOLUTE BEHAVIORAL TARGETS (fidelity, not self-consistency): the
//      bias-point transfer law gives constant small-signal gm (low-level gain
//      linearity); degeneration suppresses distortion twice (THD at equal
//      fundamental: Dark well under Bright); the drain-swing ceiling
//      compresses hot drive instead of slamming; and the load selector spans
//      ~7.8 dB (the published figure, vs the old static divider's 6.6).
#include "gtest/gtest.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "EchoBoost.h"
#include "KnobScale.h"

using namespace t3k::ui;

namespace {

constexpr double kSr = 48000.0;
constexpr double kTestHz = 1000.0;  // integer cycles over the analysis window
constexpr double kTestHzHf = 6000.0; // integer cycles too (8000-sample window)

// Fill a sine burst (one channel) and run it through a fresh engine.
void render(EchoBoost& eff, std::vector<float>& out, double inputAmp,
            const EchoBoost::Params& p, int numSamples,
            double hz = kTestHz) {
  out.assign(static_cast<size_t>(numSamples), 0.0f);
  juce::AudioBuffer<float> buf(1, numSamples);
  for (int i = 0; i < numSamples; ++i)
    buf.setSample(0, i, static_cast<float>(inputAmp *
                                               std::sin(2.0 * juce::MathConstants<double>::pi *
                                                        hz * i / kSr)));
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

Spectrum analyse(const std::vector<float>& out, int skipSamples,
                 double hz = kTestHz) {
  const int n = static_cast<int>(out.size()) - skipSamples;
  Spectrum sp;
  double s1 = 0, c1 = 0, s2 = 0, c2 = 0, s3 = 0, c3 = 0;
  for (int i = skipSamples; i < static_cast<int>(out.size()); ++i) {
    const double t = static_cast<double>(i) / kSr;
    const double w1 = 2.0 * juce::MathConstants<double>::pi * hz * t;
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

EchoBoost::Params makeParams(double volume, int mode, int load) {
  EchoBoost::Params p;
  p.volume = volume;
  p.mode = mode;
  p.inputTrim = 0.5;
  p.outputTrim = 0.5;
  p.trimLink = 0;
  p.outputLoad = load;
  return p;
}

// The volume knob has a ~100 ms smoother; both engines share it, so the
// settled tail is what the level/deviation tests compare.
constexpr int kSettle = 48000;      // 1 s at 48 kHz = 10 time constants
constexpr int kRenderSamples = 56000;

}  // namespace

TEST(EchoBoostTests, SilenceInSilenceOut) {
  EchoBoost eff;
  eff.prepare(kSr);
  EchoBoost::Params p;
  p.volume = 1.0;
  p.mode = 0;
  eff.setParams(p);
  juce::AudioBuffer<float> buf(1, 1024);
  buf.clear();
  eff.process(buf);
  for (int i = 0; i < buf.getNumSamples(); ++i)
    EXPECT_FLOAT_EQ(buf.getSample(0, i), 0.0f);
}

TEST(EchoBoostTests, NoNaNAtCorners) {
  const double volumes[] = {0.0, 0.25, 0.5, 0.638, 0.9, 1.0};
  for (double v : volumes) {
    for (int mode = 0; mode < EchoBoost::kNumToneModes; ++mode) {
      for (int load = 0; load < EchoBoost::kNumLoads; ++load) {
        EchoBoost eff;
        std::vector<float> out;
        render(eff, out, 0.9, makeParams(v, mode, load), 4096);
        for (float x : out)
          ASSERT_TRUE(std::isfinite(x))
              << "non-finite sample at volume=" << v << " mode=" << mode
              << " load=" << load;
      }
    }
  }
}

TEST(EchoBoostTests, LatencyZero) {
  EchoBoost eff;
  eff.prepare(kSr);
  EXPECT_EQ(eff.latencySamples(), 0);
}

TEST(EchoBoostTests, BridgedVolumeIsNonMonotonic) {
  // The genuine vintage wiring: silence at full CCW, peak near 2 o'clock,
  // then a few dB of fallback toward CW. Do not "fix" it.
  EchoBoost eff;
  std::vector<float> ccw, mid, peak, cwr;
  render(eff, ccw, 0.3, makeParams(0.0, 1, 1), kRenderSamples);
  render(eff, mid, 0.3, makeParams(0.35, 1, 1), kRenderSamples);
  render(eff, peak, 0.3, makeParams(0.638, 1, 1), kRenderSamples);
  render(eff, cwr, 0.3, makeParams(1.0, 1, 1), kRenderSamples);
  const auto sMid = analyse(mid, kSettle);
  const auto sPeak = analyse(peak, kSettle);
  const auto sCw = analyse(cwr, kSettle);
  // CCW is silent (the bridged pot shorts at Ra -> 0).
  for (size_t i = static_cast<size_t>(kSettle); i < ccw.size(); ++i)
    ASSERT_LT(std::fabs(ccw[i]), 1.0e-4) << "full CCW must be silent";
  // Peak beats the 35 % position...
  EXPECT_GT(sPeak.h1, sMid.h1) << "peak=" << sPeak.h1 << " mid=" << sMid.h1;
  // ...and CW sits a few dB BELOW the peak (the fallback).
  EXPECT_LT(sCw.h1, sPeak.h1) << "cw=" << sCw.h1 << " peak=" << sPeak.h1;
  const double fallbackDb = 20.0 * std::log10(sCw.h1 / sPeak.h1);
  EXPECT_GT(fallbackDb, -8.0) << "fallback deeper than -8 dB: " << fallbackDb;
  EXPECT_LT(fallbackDb, -1.0) << "fallback shallower than -1 dB: " << fallbackDb;
}

TEST(EchoBoostTests, ToneModeChangesSpectrum) {
  // TWO-POLE mode shelf: 1/k(s) = (1 + s*tau)/(K0 + s*tau) -- a zero at the
  // bypass corner (1.86 kHz Bright / 4.17 kHz Mid) and a pole K0x ABOVE it.
  // Below the zero every mode sits on the degeneration plateau (Bright ~=
  // Dark), and the lift appears above the corner -- so the mode signature is
  // measured at 6 kHz, where Bright is ~4.8 dB over Dark, not at 1 kHz where
  // the old one-pole shelf wrongly plateaued already.
  EchoBoost eff;
  std::vector<float> brightHf, darkHf, brightLf, darkLf;
  render(eff, brightHf, 0.3, makeParams(0.638, 0, 1), kRenderSamples, kTestHzHf);
  render(eff, darkHf, 0.3, makeParams(0.638, 2, 1), kRenderSamples, kTestHzHf);
  render(eff, brightLf, 0.3, makeParams(0.638, 0, 1), kRenderSamples);
  render(eff, darkLf, 0.3, makeParams(0.638, 2, 1), kRenderSamples);
  const auto sbH = analyse(brightHf, kSettle, kTestHzHf);
  const auto sdH = analyse(darkHf, kSettle, kTestHzHf);
  const auto sbL = analyse(brightLf, kSettle);
  const auto sdL = analyse(darkLf, kSettle);
  // Above the corner: Bright's HF plateau sits well over Dark's 1/K0.
  EXPECT_GT(sbH.h1, sdH.h1 * 1.5) << "bright=" << sbH.h1 << " dark=" << sdH.h1;
  // Below the corner (1 kHz < 1.86 kHz zero): both modes are degenerated to
  // the SAME plateau -- the two-pole shelf must NOT lift here.
  EXPECT_LT(sbL.h1, sdL.h1 * 1.25)
      << "below-corner lift means a one-pole shelf: bright=" << sbL.h1
      << " dark=" << sdL.h1;
  // Both stay finite and audible.
  ASSERT_GT(sdH.h1, 1.0e-6);
}

TEST(EchoBoostTests, OutputLoadMovesLevel) {
  // The moving output impedance meets the selected load: 68 k loads hardest,
  // 1 M lighter, "none" lightest.
  EchoBoost eff;
  std::vector<float> l68, l1m, lnone;
  render(eff, l68, 0.3, makeParams(0.638, 1, 0), kRenderSamples);
  render(eff, l1m, 0.3, makeParams(0.638, 1, 1), kRenderSamples);
  render(eff, lnone, 0.3, makeParams(0.638, 1, 2), kRenderSamples);
  const auto s68 = analyse(l68, kSettle);
  const auto s1m = analyse(l1m, kSettle);
  const auto sn = analyse(lnone, kSettle);
  EXPECT_LT(s68.h1, s1m.h1) << "68k=" << s68.h1 << " 1M=" << s1m.h1;
  EXPECT_LT(s1m.h1, sn.h1) << "1M=" << s1m.h1 << " none=" << sn.h1;
}

// ABSOLUTE FIDELITY TARGETS (independent of baselineCircuit()): these pin the
// re-derived nonlinear core against the real circuit's behavior, so the 5 %
// self-deviation pin cannot be satisfied by a structurally wrong engine.

TEST(EchoBoostTests, LowLevelGainIsConstantGmAndMatchesDerivation) {
  // Bias-point transfer law: id = curveScale*((1 + v/vBias)^m - 1) has slope
  // gm at rest BY CONSTRUCTION, so the small-signal gain must be
  // amplitude-independent (the old knee law collapsed it) and must land on
  // the analytic chain gm*(1/K0)*rdEff*loadDiv*makeup*inputLpf.
  EchoBoost eff;
  std::vector<float> a, b, c;
  render(eff, a, 0.02, makeParams(0.638, 1, 1), kRenderSamples);
  render(eff, b, 0.05, makeParams(0.638, 1, 1), kRenderSamples);
  render(eff, c, 0.10, makeParams(0.638, 1, 1), kRenderSamples);
  const auto sa = analyse(a, kSettle);
  const auto sb = analyse(b, kSettle);
  const auto sc = analyse(c, kSettle);
  const double gA = sa.h1 / 0.02, gB = sb.h1 / 0.05, gC = sc.h1 / 0.10;
  EXPECT_NEAR(gB, gA, gA * 0.005) << "gain must not ride amplitude at low level";
  EXPECT_NEAR(gC, gA, gA * 0.005) << "gain must not ride amplitude at low level";
  // Analytic small-signal prediction from the SHIPPED circuit constants.
  const EchoBoost::Circuit& cir = eff.circuit();
  const double k0 = 1.0 + cir.gm * cir.rSourceDeg;
  const double loadDiv = cir.load1M / (cir.load1M + cir.rSrcOutPk);  // vol ~ peak
  const double rdEff = cir.rDrain * (1.0 - cir.drainLoadCouple * (1.0 - loadDiv));
  const double inLpf = 1.0 / std::sqrt(1.0 + (kTestHz / cir.inputLpfHz) * (kTestHz / cir.inputLpfHz));
  const double pred = cir.gm * (1.0 / k0) * rdEff * loadDiv * cir.makeup * inLpf;
  EXPECT_NEAR(gA, pred, pred * 0.03)
      << "low-level gain " << gA << " vs derived " << pred;
}

TEST(EchoBoostTests, ThdAtEqualFundamentalDarkBeatsBright) {
  // Degeneration suppresses the GENERATED distortion twice: the curve-gm*v
  // excess is low-passed by the same source network before re-add, so at an
  // EQUAL fundamental the unbypassed (Dark) stage must be markedly cleaner
  // than the bypassed (Bright) one. Measured at 6 kHz (above the shelf
  // corners, where the modes differ), load "none": Dark ~0.41x Bright's THD.
  EchoBoost eff;
  std::vector<float> bright, darkRaw, darkEq;
  render(eff, bright, 0.6, makeParams(0.638, 0, 2), kRenderSamples, kTestHzHf);
  render(eff, darkRaw, 0.6, makeParams(0.638, 2, 2), kRenderSamples, kTestHzHf);
  const auto sBright = analyse(bright, kSettle, kTestHzHf);
  const auto sDarkRaw = analyse(darkRaw, kSettle, kTestHzHf);
  // Equalize the fundamental by scaling Dark's drive by the h1 ratio (one
  // pass: the stage is near-linear in drive at these levels).
  render(eff, darkEq, 0.6 * sBright.h1 / sDarkRaw.h1, makeParams(0.638, 2, 2),
         kRenderSamples, kTestHzHf);
  const auto sDarkEq = analyse(darkEq, kSettle, kTestHzHf);
  ASSERT_NEAR(sDarkEq.h1, sBright.h1, sBright.h1 * 0.05) << "equalization";
  EXPECT_LT(sDarkEq.thd, sBright.thd * 0.6)
      << "dark=" << sDarkEq.thd << " bright=" << sBright.thd;
  // And both stay in a plausible clean-boost range (not fuzz, not silence).
  EXPECT_GT(sBright.thd, 0.005);
  EXPECT_LT(sBright.thd, 0.15);
}

TEST(EchoBoostTests, HeadroomCompressesInsteadOfClipping) {
  // Drain-swing ceiling: at moderate drive the gain is flat (linear region),
  // but a +16 dB drive step past the ceiling buys only ~13 dB of output
  // (>= 2 dB of compression), and the output peak stays bounded well under
  // what an unbounded power law would deliver -- the real stage's top-of-
  // range compression, not a slam into the float clip.
  EchoBoost eff;
  std::vector<float> lo, mid, hot, vhot;
  render(eff, lo, 0.1, makeParams(0.638, 1, 1), kRenderSamples);
  render(eff, mid, 0.3, makeParams(0.638, 1, 1), kRenderSamples);
  render(eff, hot, 2.0, makeParams(0.638, 1, 1), kRenderSamples);
  render(eff, vhot, 4.0, makeParams(0.638, 1, 1), kRenderSamples);
  const auto g = [](const std::vector<float>& v, double amp) {
    return 20.0 * std::log10(analyse(v, kSettle).h1 / amp);
  };
  const double gl = g(lo, 0.1), gm = g(mid, 0.3), gh = g(hot, 2.0);
  EXPECT_NEAR(gm, gl, 0.5) << "linear region must be flat: " << gl << " -> " << gm;
  const double stepIn = 20.0 * std::log10(2.0 / 0.3);
  EXPECT_LT(gh - gm, stepIn - 2.0)
      << "ceiling must compress: in " << stepIn << " dB, out " << (gh - gm) << " dB";
  double peak = 0.0;
  for (size_t i = static_cast<size_t>(kSettle); i < vhot.size(); ++i)
    peak = std::max(peak, static_cast<double>(std::fabs(vhot[i])));
  // Bounded by drainSwingCeil*(1 + knee) scaled by the output stage; an
  // unbounded law at amp 4.0 would run far past this.
  EXPECT_LT(peak, 1.6) << "hot peak " << peak;
}

TEST(EchoBoostTests, LoadSpreadMatchesPublishedBehaviour) {
  // Volume/load coupling: the pot's source impedance MOVES with the knob and
  // a heavy load also pulls the effective drain impedance, so the 68 k ->
  // "none" level spread widens toward the published ~7.8 dB (the old static
  // divider gave only ~6.6). Pinned at the gain-peak rotation.
  EchoBoost eff;
  std::vector<float> l68, lnone;
  render(eff, l68, 0.3, makeParams(0.638, 1, 0), kRenderSamples);
  render(eff, lnone, 0.3, makeParams(0.638, 1, 2), kRenderSamples);
  const double spreadDb =
      20.0 * std::log10(analyse(lnone, kSettle).h1 / analyse(l68, kSettle).h1);
  EXPECT_GT(spreadDb, 7.0) << "68k->none spread " << spreadDb << " dB";
  EXPECT_LT(spreadDb, 8.6) << "68k->none spread " << spreadDb << " dB";
}

TEST(EchoBoostTests, TrimLinkMirrorsTheTrims) {
  // With the link on, the engine DERIVES the output trim from the input
  // trim (mirror around unity) and ignores the stored output trim: the same
  // input trim must render identically whatever outputTrim holds. With the
  // link off, the output trim takes effect. (+/-x level symmetry is still not
  // expected at hot drive: the bias-point curve cuts off on one half-cycle
  // and the drain ceiling compresses asymmetrically -- that is the block's
  // colouration, not a bug.)
  EchoBoost eff;
  EchoBoost::Params pa = makeParams(0.638, 1, 1);
  pa.trimLink = 1;
  pa.inputTrim = 0.75;
  pa.outputTrim = 0.0;  // must be ignored while linked
  EchoBoost::Params pb = pa;
  pb.outputTrim = 1.0;  // different stored output trim, same render expected
  std::vector<float> a, b;
  render(eff, a, 0.3, pa, kRenderSamples);
  render(eff, b, 0.3, pb, kRenderSamples);
  int differing = 0;
  for (size_t i = static_cast<size_t>(kSettle); i < a.size(); ++i)
    if (std::fabs(a[i] - b[i]) > 1.0e-9f)
      ++differing;
  EXPECT_EQ(differing, 0) << "linked trims must ignore the stored output trim";
  // Unlinked, the output trim takes effect on its own: with the input path
  // identical, moving out trim from 0 dB to -12 dB must land exactly -12 dB
  // (the curve's amplitude dependence cancels -- only the output scalar
  // changes).
  EchoBoost::Params pc = pa;
  pc.trimLink = 0;
  pc.inputTrim = 0.5;
  pc.outputTrim = 0.5;
  EchoBoost::Params pd = pc;
  pd.outputTrim = 0.0;  // -12 dB
  std::vector<float> c, d;
  render(eff, c, 0.3, pc, kRenderSamples);
  render(eff, d, 0.3, pd, kRenderSamples);
  const auto sc = analyse(c, kSettle);
  const auto sd = analyse(d, kSettle);
  EXPECT_NEAR(20.0 * std::log10(sd.h1 / sc.h1), -12.0, 0.1)
      << "unlinked out trim 0 dB -> -12 dB";
}

TEST(EchoBoostTests, SetParamsClampsWildValues) {
  EchoBoost eff;
  eff.prepare(kSr);
  EchoBoost::Params p;
  p.volume = 7.0;
  p.mode = -3.0;
  p.inputTrim = 42.0;
  p.outputTrim = -1.0;
  p.trimLink = 0.5;
  p.outputLoad = 99.0;
  eff.setParams(p);
  const auto& c = eff.params();
  EXPECT_DOUBLE_EQ(c.volume, 1.0);
  EXPECT_DOUBLE_EQ(c.mode, 0.0);
  EXPECT_DOUBLE_EQ(c.inputTrim, 1.0);
  EXPECT_DOUBLE_EQ(c.outputTrim, 0.0);
  EXPECT_DOUBLE_EQ(c.trimLink, 1.0);
  EXPECT_DOUBLE_EQ(c.outputLoad, EchoBoost::kNumLoads - 1);
  // And it still renders finite samples with the clamped state.
  std::vector<float> out;
  render(eff, out, 0.8, eff.params(), 2048);
  for (float v : out)
    ASSERT_TRUE(std::isfinite(v));
}

TEST(EchoBoostTests, DetentScalesLandOnIntegerStops) {
  for (const auto* sc : {&scales::echoBoostMode(), &scales::echoBoostOutputLoad()}) {
    EXPECT_EQ(sc->steps, 3);
    for (double v : {0.0, 0.2, 0.4, 0.5, 0.6, 0.8, 1.0}) {
      const double stored = knobToStored(*sc, v);
      EXPECT_DOUBLE_EQ(stored, std::lround(stored));
      EXPECT_GE(stored, 0.0);
      EXPECT_LE(stored, 2.0);
    }
  }
  // format() takes the NORMALISED 0..1 position (same domain as toDisplay).
  // The Tone face reads Dark|Mid|Bright (the strip order, UI-side swap over
  // the engine's Bright=0/Mid=1/Dark=2 storage); Style reads Vint|Mod|Hifi
  // (the relabelled 68k/1M/none output loads, stored directly).
  EXPECT_EQ(scales::echoBoostMode().format(0.0).toStdString(), "Dark");
  EXPECT_EQ(scales::echoBoostMode().format(0.5).toStdString(), "Mid");
  EXPECT_EQ(scales::echoBoostMode().format(1.0).toStdString(), "Bright");
  EXPECT_EQ(scales::echoBoostOutputLoad().format(0.0).toStdString(), "Vint");
  EXPECT_EQ(scales::echoBoostOutputLoad().format(0.5).toStdString(), "Mod");
  EXPECT_EQ(scales::echoBoostOutputLoad().format(1.0).toStdString(), "Hifi");
  EXPECT_EQ(scales::echoBoostTrimLink().format(0.0).toStdString(), "Off");
  EXPECT_EQ(scales::echoBoostTrimLink().format(1.0).toStdString(), "Link");
}

TEST(EchoBoostTests, TrimScaleCentresOnZeroAndRoundTrips) {
  const auto& tr = scales::echoBoostTrim();
  for (double pos : {0.0, 0.25, 0.5, 0.75, 1.0}) {
    const double stored = knobToStored(tr, pos);
    EXPECT_NEAR(stored, pos, 1e-12) << "trim storage must be the identity";
    const double back = knobFromStored(tr, stored);
    EXPECT_NEAR(back, pos, 1e-9);
  }
  EXPECT_EQ(tr.format(0.5).toStdString(), "0 dB");
  EXPECT_EQ(tr.format(1.0).toStdString(), "+12.0 dB");
  EXPECT_EQ(tr.format(0.0).toStdString(), "-12.0 dB");
}

// THE 5 % DEVIATION PIN: shipped perturbed constants vs the unperturbed
// first-pass derivations. Fundamental gain and THD must both stay within 5 %
// across the volume x tone-mode x input sweep.
TEST(EchoBoostTests, PerturbedVsBaselineWithinFivePercent) {
  EchoBoost perturbed;  // default-constructed circuit (shipped)
  EchoBoost baseline;   // baselineCircuit() (first-pass derivations)
  baseline.setCircuit(EchoBoost::baselineCircuit());

  const double volumes[] = {0.35, 0.638, 0.9};
  const double amps[] = {0.1, 0.3, 0.6};
  int worstGainPct = 0.0, worstThdPct = 0.0;
  std::string worstWhere;

  for (int mode = 0; mode < EchoBoost::kNumToneModes; ++mode) {
    for (double v : volumes) {
      for (double amp : amps) {
        std::vector<float> a, b;
        render(perturbed, a, amp, makeParams(v, mode, 1), kRenderSamples);
        render(baseline, b, amp, makeParams(v, mode, 1), kRenderSamples);
        const auto sa = analyse(a, kSettle);
        const auto sb = analyse(b, kSettle);
        // Fundamental gain deviation (relative to the baseline).
        const double gainDev =
            sb.h1 > 1e-9 ? std::fabs(sa.h1 - sb.h1) / sb.h1 * 100.0 : 0.0;
        // THD deviation, floored so near-linear corners don't divide noise.
        const double thdFloor = 0.01;
        const double thdDev =
            std::fabs(sa.thd - sb.thd) / std::max(sb.thd, thdFloor) * 100.0;
        if (gainDev > static_cast<double>(worstGainPct)) {
          worstGainPct = static_cast<int>(gainDev);
          worstWhere = "gain mode=" + std::to_string(mode) + " vol=" +
                       std::to_string(v) + " amp=" + std::to_string(amp);
        }
        if (thdDev > static_cast<double>(worstThdPct)) {
          worstThdPct = static_cast<int>(thdDev);
        }
        EXPECT_LT(gainDev, 5.0) << "gain dev " << gainDev << "% at mode=" << mode
                                << " vol=" << v << " amp=" << amp;
        EXPECT_LT(thdDev, 5.0) << "THD dev " << thdDev << "% at mode=" << mode
                               << " vol=" << v << " amp=" << amp;
      }
    }
  }
  // Report the worst corners for the acceptance record.
  std::cout << "[EchoBoost] worst gain dev = " << worstGainPct << "% ("
            << worstWhere << "), worst THD dev = " << worstThdPct << "%"
            << std::endl;
}