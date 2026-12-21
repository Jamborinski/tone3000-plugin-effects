// EpTapeDSP (EffectKind::EpTape): the stereo tape-echo engine -- behavioral
// tests. These drive the engine DIRECTLY (the chain path is covered by the
// sweep / gate suites): the control laws (delay, varispeed, the sustain loop
// gain, the sound-on-sound loop), the unity-at-defaults quiet-sine RMS ratio
// per mode, the mode / preamp level matching (< 0.5 dB spread), the echo-onset
// delay accuracy, the varispeed read-scale, the bounded-feedback /
// self-oscillation contract, the sound-on-sound loop attenuation, the chunking
// invariance, the choice clamping, the non-finite guard, the meters, the ERASE
// momentary, the sample-rate sanity, and the no-allocation audio-thread gate.
//
// Engine-correctness contract these tests pin (wave-3, acceptance-criteria
// driven -- see the report's ENGINE FIX entries):
//   - the bass tone shelf a1 sign: a 0 dB shelf is the exact passthrough;
//   - the DC-blocker coefficient: the decay form exp(-2 pi fc/sr), NOT the
//     one-pole lowpass form (which annihilated the audible band);
//   - the capture-smoother cutoff: a transparent ~8 kHz one-pole, NOT a
//     318 Hz sink (which broke the unity-at-defaults contract).

#include "EpTapeDSP.h"
#include "EpTapeRanges.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <atomic>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <limits>
#include <new>
#include <vector>

// The no-allocation gate reuses the program-wide operator-new replacement
// defined in amp_spring_tests.cpp (a program may replace operator new only
// once); the counters live there at external linkage. gtest runs test cases
// sequentially, so the shared tracking flag never races.
extern std::atomic<long> g_asAllocCount;
extern std::atomic<bool> g_asTrackAllocs;

namespace {

constexpr double kTestFs = kFs;
constexpr int kBlock = 1024;

// The quiet operating point: -18 dBFS (the unity-at-defaults measurement
// input; the engine is linear at this level, so the ratio is amplitude-
// independent).
constexpr float kQuietAmp = 0.12589254117941673f;  // 10^(-18/20)

// The factory broadband level ceiling (dB, wet out vs dry in at the TRUE
// factory state): the 30 % feedback's resonance buildup is the FEATURE; this
// ceiling only catches a runaway feedback law. Measured 2026-12-20: +1.24 dB
// (12-tone multitone, factory Echo); pinned with ~3 dB of margin.
constexpr double kFactoryBroadbandCeilingDb = 4.5;

EpTapeDSP::Params factory() { return EpTapeDSP::Params{}; }

// Push a mono signal identically into both channels; return channel 0.
std::vector<float> render(EpTapeDSP& d, const std::vector<float>& in,
                          int blockSize = kBlock) {
  juce::AudioBuffer<float> buf(2, blockSize);
  std::vector<float> out;
  out.reserve(in.size());
  for (size_t off = 0; off < in.size(); off += static_cast<size_t>(blockSize)) {
    const int n = static_cast<int>(std::min<size_t>(blockSize, in.size() - off));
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

// Push independent L/R signals; return both channels.
struct StereoOut {
  std::vector<float> l, r;
};
StereoOut renderStereo(EpTapeDSP& d, const std::vector<float>& inL,
                       const std::vector<float>& inR, int blockSize = kBlock) {
  juce::AudioBuffer<float> buf(2, blockSize);
  StereoOut out;
  out.l.reserve(inL.size());
  out.r.reserve(inR.size());
  for (size_t off = 0; off < inL.size(); off += static_cast<size_t>(blockSize)) {
    const int n = static_cast<int>(std::min<size_t>(blockSize, inL.size() - off));
    buf.clear();
    for (int i = 0; i < n; ++i) {
      buf.setSample(0, i, inL[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, inR[off + static_cast<size_t>(i)]);
    }
    d.process(buf);
    for (int i = 0; i < n; ++i) {
      out.l.push_back(buf.getSample(0, i));
      out.r.push_back(buf.getSample(1, i));
    }
  }
  return out;
}

double rmsDb(const float* x, size_t n) {
  double acc = 0.0;
  for (size_t i = 0; i < n; ++i) acc += static_cast<double>(x[i]) * x[i];
  return acc > 0.0 ? 10.0 * std::log10(acc / static_cast<double>(n)) : -999.0;
}

// The steady-state RMS (dB) of `out` over the window [fromFrac, toFrac).
double steadyRmsDb(const std::vector<float>& out, double fromFrac, double toFrac) {
  const size_t a = static_cast<size_t>(fromFrac * out.size());
  const size_t b = static_cast<size_t>(toFrac * out.size());
  return rmsDb(out.data() + a, b - a);
}

double peakAbs(const std::vector<float>& out) {
  double p = 0.0;
  for (float s : out) p = std::max(p, std::fabs(static_cast<double>(s)));
  return p;
}

bool allFinite(const std::vector<float>& out) {
  for (float s : out)
    if (!std::isfinite(static_cast<double>(s))) return false;
  return true;
}

double maxDiff(const std::vector<float>& a, const std::vector<float>& b) {
  double m = 0.0;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i)
    m = std::max(m, std::fabs(static_cast<double>(a[i] - b[i])));
  return m;
}

// bestCorrelationLag restricted to [lo, hi]: the head-onset tests must NOT
// scan lag 0..maxLag wholesale -- with several heads active every head's
// delay is a correlation peak, and the scan would happily return the BASE
// delay for an H2/H3 window.
int bestLagInRange(const std::vector<float>& out, const std::vector<float>& in,
                   int start, int window, int lo, int hi) {
  int bestLag = lo;
  double bestCorr = -1e30;
  for (int lag = lo; lag <= hi; ++lag) {
    double corr = 0.0;
    for (int i = start; i < start + window; ++i)
      corr += static_cast<double>(out[static_cast<size_t>(i)]) *
              static_cast<double>(in[static_cast<size_t>(i - lag)]);
    if (corr > bestCorr) {
      bestCorr = corr;
      bestLag = lag;
    }
  }
  return bestLag;
}

}  // namespace

// ---------------------------------------------------------------------------
// The control laws (derived-law seams): delay ms + samples, varispeed IPS,
// the sustain -> loop-gain law, the sound-on-sound loop length, zero latency.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, ControlLawsMatchTheDocumentedTables) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  EXPECT_TRUE(d.ready());
  EXPECT_EQ(d.latencySamples(), 0);

  const double faces[4] = {0.0, 0.25, 0.5, 1.0};

  // The delay law: face -> 10..1500 ms; derivedDelaySamples = ms * 0.001 * sr.
  for (double f : faces) {
    EpTapeDSP::Params p = factory();
    p.delay = f;
    d.setParams(p);
    EXPECT_NEAR(d.derivedDelayMs(), eptape::epDelayMs(f), 1e-9);
    EXPECT_NEAR(d.derivedDelaySamples(), eptape::epDelayMs(f) * 0.001 * kTestFs, 1e-6);
  }
  // The factory face lands at 270 ms (the RackDelay time default).
  EpTapeDSP::Params fp = factory();
  d.setParams(fp);
  EXPECT_NEAR(d.derivedDelayMs(), 270.0, 0.5);

  // The varispeed law: face -> 3..15 IPS; the factory face is 6.2 IPS.
  for (double f : faces) {
    EpTapeDSP::Params p = factory();
    p.varispeed = f;
    d.setParams(p);
    EXPECT_NEAR(d.derivedVarispeedIps(), eptape::epVarispeedIps(f), 1e-9);
  }
  d.setParams(factory());
  EXPECT_NEAR(d.derivedVarispeedIps(), 6.2, 1e-9);

  // The sustain -> feedback law: loopGain = (sus/5)^2 * (rec/0.707). At the
  // factory record (0.707) SUSTAIN 5 crosses unity (the self-oscillation
  // contract); SUSTAIN 10 is 4x.
  EpTapeDSP::Params sp = factory();
  sp.sustain = 0.5;  // sus = 5
  sp.record = 0.707;
  d.setParams(sp);
  EXPECT_NEAR(d.derivedLoopGain(), 1.0, 1e-9);
  sp.sustain = 1.0;  // sus = 10
  d.setParams(sp);
  EXPECT_NEAR(d.derivedLoopGain(), 4.0, 1e-9);
  sp.sustain = 0.0;  // open loop (the factory Feedback face is 0.30 = sus 3)
  d.setParams(sp);
  EXPECT_NEAR(d.derivedLoopGain(), 0.0, 1e-12);

  // SUSTAIN is NOT operative in SoundOnSound (the loop runs at its ring gain)
  // or Off (no loop at all): derivedLoopGain() == 0 in both.
  sp.sustain = 1.0;
  sp.mode = 2;
  d.setParams(sp);
  EXPECT_NEAR(d.derivedLoopGain(), 0.0, 1e-12);
  sp.mode = 1;
  d.setParams(sp);
  EXPECT_NEAR(d.derivedLoopGain(), 0.0, 1e-12);

  // The sound-on-sound loop length is 20 s.
  EpTapeDSP::Params sos = factory();
  sos.mode = 2;
  d.setParams(sos);
  EXPECT_NEAR(d.derivedSosLoopSamples(), 20.0 * kTestFs, 1.0);

  // The hum bed is 60 Hz by law.
  EXPECT_NEAR(EpTapeDSP::kHumHz, 60.0, 1e-12);

  // The mode / preamp axes are the documented counts + names (the modes
  // wave: the three topologies + the seven character voicings; the nine
  // preamp characters -- the legacy ints/names never move, append-only).
  EXPECT_EQ(EpTapeDSP::kNumModes, 10);
  EXPECT_EQ(EpTapeDSP::kNumPreampTypes, 9);
  EXPECT_STREQ(EpTapeDSP::modeName(0), "Echo");
  EXPECT_STREQ(EpTapeDSP::modeName(1), "Off");
  EXPECT_STREQ(EpTapeDSP::modeName(2), "SoundOnSound");
  EXPECT_STREQ(EpTapeDSP::modeName(3), "Studio");
  EXPECT_STREQ(EpTapeDSP::modeName(4), "Vintage");
  EXPECT_STREQ(EpTapeDSP::modeName(5), "Worn");
  EXPECT_STREQ(EpTapeDSP::modeName(6), "Slap");
  EXPECT_STREQ(EpTapeDSP::modeName(7), "Dub");
  EXPECT_STREQ(EpTapeDSP::modeName(8), "Cosmic");
  EXPECT_STREQ(EpTapeDSP::modeName(9), "Punch");
  EXPECT_STREQ(EpTapeDSP::preampTypeName(0), "Early");
  EXPECT_STREQ(EpTapeDSP::preampTypeName(1), "Late");
  EXPECT_STREQ(EpTapeDSP::preampTypeName(2), "FET");
  EXPECT_STREQ(EpTapeDSP::preampTypeName(3), "Tube");
  EXPECT_STREQ(EpTapeDSP::preampTypeName(4), "Clean");
  EXPECT_STREQ(EpTapeDSP::preampTypeName(5), "Grit");
  EXPECT_STREQ(EpTapeDSP::preampTypeName(6), "Modern");
  EXPECT_STREQ(EpTapeDSP::preampTypeName(7), "Fat");
  EXPECT_STREQ(EpTapeDSP::preampTypeName(8), "Air");
}

// ---------------------------------------------------------------------------
// The unity-at-defaults CALIBRATION gate (HARD acceptance spec, re-specified
// by the 2026-12 UI tweak wave): at the factory faces with FEEDBACK AT 0 (the
// first-pass / pre-accumulation state)
// a quiet -18 dBFS 1 kHz sine renders at out/in ~= 1 (0 dB) within +/-0.5 dB
// in EVERY mode. Echo + Off reach steady state quickly; SoundOnSound needs the
// 20 s loop to fill, so it is rendered long and measured in the steady tail.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, UnityAtDefaultsPerMode) {
  EpTapeDSP d;
  d.prepare(kTestFs);

  const int shortFrames = static_cast<int>(3.0 * kTestFs);
  const int sosFrames = static_cast<int>(25.0 * kTestFs);
  const auto inShort = makeSine(shortFrames, 1000.0, kQuietAmp);
  const auto inSos = makeSine(sosFrames, 1000.0, kQuietAmp);
  const double inShortDb = steadyRmsDb(inShort, 0.66, 1.0);
  const double inSosDb = steadyRmsDb(inSos, 0.96, 1.0);

  double worst = 0.0;
  auto measure = [&](const char* name, EpTapeDSP::Params p,
                     const std::vector<float>& in, double inDb, double from, double to) {
    d.setParams(p);
    d.reset();
    const auto out = render(d, in);
    const double r = steadyRmsDb(out, from, to) - inDb;
    std::printf("[EpTape] unity %-13s: %+.3f dB\n", name, r);
    EXPECT_TRUE(allFinite(out));
    worst = std::max(worst, std::fabs(r));
  };

  // The engine mix is pinned fully wet and the factory Feedback face is 30 %,
  // so the steady-state wet leg now CARRIES the intended resonance buildup
  // (pinned by FactoryFeedbackBounded). This gate isolates the wet-path
  // CALIBRATION (kWetCalibTrim closes record x stage to unity): measure with
  // feedback at 0, per mode.
  EpTapeDSP::Params echo = factory();  // mode 0 Echo
  echo.sustain = 0.0;
  measure("Echo", echo, inShort, inShortDb, 0.66, 1.0);
  EpTapeDSP::Params off = factory();
  off.mode = 1;
  off.sustain = 0.0;
  measure("Off", off, inShort, inShortDb, 0.66, 1.0);
  EpTapeDSP::Params sos = factory();
  sos.mode = 2;
  sos.sustain = 0.0;
  measure("SoundOnSound", sos, inSos, inSosDb, 0.96, 1.0);

  std::printf("[EpTape] worst |unity| deviation: %.3f dB (spec +/-0.5)\n", worst);
  EXPECT_LT(worst, 0.5);
}

// ---------------------------------------------------------------------------
// The mode level-match contract (HARD acceptance spec): switching mode at
// otherwise-identical factory faces moves the steady-state level by < 0.5 dB
// -- every mode (the modes wave: the three topologies + the six character
// voicings, whose trims are calibrated against Echo's unity). Measured with
// FEEDBACK AT 0 (the 2026-12 re-spec): the gate isolates the per-mode
// CALIBRATION level-match; the factory 30 % feedback's resonance buildup is a
// per-mode physics property pinned by FactoryFeedbackBounded, not a
// level-match defect.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, ModeSwitchLevelMatched) {
  EpTapeDSP d;
  d.prepare(kTestFs);

  const int shortFrames = static_cast<int>(3.0 * kTestFs);
  const int sosFrames = static_cast<int>(25.0 * kTestFs);
  const auto inShort = makeSine(shortFrames, 1000.0, kQuietAmp);
  const auto inSos = makeSine(sosFrames, 1000.0, kQuietAmp);

  double lo = 1e30, hi = -1e30;
  auto level = [&](EpTapeDSP::Params p, const std::vector<float>& in,
                   double from, double to) {
    d.setParams(p);
    d.reset();
    const auto out = render(d, in);
    const double db = steadyRmsDb(out, from, to);
    lo = std::min(lo, db);
    hi = std::max(hi, db);
    return db;
  };

  // The modes wave: EVERY mode rides the gate. SoundOnSound keeps its long
  // render (the 20 s loop fills in the steady tail); every other mode
  // (all Echo topology) reaches steady state in the 3 s window.
  for (int mode = 0; mode < EpTapeDSP::kNumModes; ++mode) {
    EpTapeDSP::Params p = factory();
    p.mode = mode;
    p.sustain = 0.0;  // calibration measurement (see the header comment)
    if (mode == 2)
      std::printf("[EpTape] mode %d (%s): %+.3f dB\n", mode, EpTapeDSP::modeName(mode),
                  level(p, inSos, 0.96, 1.0));
    else
      std::printf("[EpTape] mode %d (%s): %+.3f dB\n", mode, EpTapeDSP::modeName(mode),
                  level(p, inShort, 0.66, 1.0));
  }
  std::printf("[EpTape] mode spread: %.3f dB (spec < 0.5)\n", hi - lo);
  EXPECT_LT(hi - lo, 0.5);
}

// ---------------------------------------------------------------------------
// The preamp level-match contract: switching the record-stage character
// Early / Late at otherwise-identical factory faces moves the steady-state
// level by < 0.5 dB (the character is colour, not level). Measured with
// FEEDBACK AT 0 (the 2026-12 re-spec): the factory 30 % feedback sums through
// each character's own saturation, so at the true factory state the two
// characters' resonance buildup differs by design (FactoryFeedbackBounded
// pins that); this gate isolates the calibration-level character match.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, PreampSwitchLevelMatched) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  const int frames = static_cast<int>(3.0 * kTestFs);
  const auto in = makeSine(frames, 1000.0, kQuietAmp);

  double lo = 1e30, hi = -1e30;
  for (int pre = 0; pre < EpTapeDSP::kNumPreampTypes; ++pre) {
    EpTapeDSP::Params p = factory();
    p.preampType = pre;
    p.sustain = 0.0;  // calibration measurement (see the header comment)
    d.setParams(p);
    d.reset();
    const auto out = render(d, in);
    const double db = steadyRmsDb(out, 0.66, 1.0);
    std::printf("[EpTape] preamp %d (%s): %+.3f dB\n", pre,
                EpTapeDSP::preampTypeName(pre), db);
    lo = std::min(lo, db);
    hi = std::max(hi, db);
  }
  std::printf("[EpTape] preamp spread: %.3f dB (spec < 0.5)\n", hi - lo);
  EXPECT_LT(hi - lo, 0.5);
}

// ---------------------------------------------------------------------------
// The factory-feedback feature contract (the 2026-12 UI tweak wave): at the
// TRUE factory state (Feedback 30 % -> sus 3 -> loopGain 0.36, the engine mix
// pinned fully wet) the wet leg's steady state CARRIES the intended resonance
// buildup -- the ~1 kHz in-loop bandpass sums the 0.36-gain loop to ~1.5x in
// phase. The calibration gates (UnityAtDefaultsPerMode / ModeSwitchLevelMatched
// / PreampSwitchLevelMatched) measure with feedback at 0; THIS gate pins the
// factory physics: bounded resonance (the measured per-frequency table), no
// runaway at max feedback, and the broadband level ceiling.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, FactoryFeedbackBounded) {
  EpTapeDSP d;
  d.prepare(kTestFs);

  // (a) The steady-state resonance table (Echo mode at the TRUE factory faces,
  // quiet sine per frequency, 3 s render, skip 0.66). Measured 2026-12-20 with
  // the Early character makeup (kEpPreampVoicings' Early row): pinned with a +-1.0 dB
  // tolerance so a law drift re-opens this test instead of silently moving the
  // factory voicing.
  const double freqs[4] = {100.0, 440.0, 1000.0, 4000.0};
  const double pinnedDb[4] = {-0.60, -2.14, +4.28, -1.69};
  for (int i = 0; i < 4; ++i) {
    const int frames = static_cast<int>(3.0 * kTestFs);
    const auto in = makeSine(frames, freqs[i], kQuietAmp);
    const double inDb = steadyRmsDb(in, 0.66, 1.0);
    const EpTapeDSP::Params p = factory();  // the TRUE factory: feedback 30 %
    d.setParams(p);
    d.reset();
    const auto out = render(d, in);
    const double db = steadyRmsDb(out, 0.66, 1.0) - inDb;
    std::printf("[EpTape] factory resonance %.0fHz: %+.2f dB (pinned %+.2f)\n",
                freqs[i], db, pinnedDb[i]);
    EXPECT_NEAR(db, pinnedDb[i], 1.0);
    EXPECT_TRUE(allFinite(out));
  }

  // (b) No runaway / NaN at max record + max feedback (the loop stays under
  // the engine's safety clip). Mode 0 keeps the original 10 s pin; the modes
  // wave revalidates EVERY mode (the loop-gain scalars -- the retuned Dub
  // x1.15, Cosmic x1.05, with their in-loop losses -- plus max feedback push
  // the loop deeper into the tanh + safety-clip chain, which is
  // the boundedness contract) over a 4 s window (~15 laps at the factory
  // delay: enough for the saturation to settle).
  {
    EpTapeDSP::Params p = factory();
    p.sustain = 1.0;  // sus = 10 -> loopGain = 4 x recNorm
    p.record = 1.0;   // recNorm = 1/0.707
    d.setParams(p);
    d.reset();
    const int frames = static_cast<int>(10.0 * kTestFs);
    const auto in = makeNoise(frames, 909, 0.3f);
    const auto out = render(d, in);
    EXPECT_TRUE(allFinite(out));
    const double peak = peakAbs(out);
    std::printf("[EpTape] 10 s max-feedback mode 0: peak %.3f (engine clip 8.0), all finite\n",
                peak);
    EXPECT_LT(peak, 8.0 + 1e-3);
  }
  {
    const int frames = static_cast<int>(4.0 * kTestFs);
    const auto in = makeNoise(frames, 909, 0.3f);
    for (int mode = 0; mode < EpTapeDSP::kNumModes; ++mode) {
      EpTapeDSP::Params p = factory();
      p.mode = mode;
      p.sustain = 1.0;
      p.record = 1.0;
      d.setParams(p);
      d.reset();
      const auto out = render(d, in);
      EXPECT_TRUE(allFinite(out)) << "mode " << mode << " went non-finite at max feedback";
      const double peak = peakAbs(out);
      std::printf("[EpTape] 4 s max-feedback mode %d (%s): peak %.3f (engine clip 8.0)\n",
                  mode, EpTapeDSP::modeName(mode), peak);
      EXPECT_LT(peak, 8.0 + 1e-3) << "mode " << mode << " escaped the safety clip";
    }
  }

  // (c) The broadband level ceiling: a 12-tone log-spaced multitone
  // (80 Hz .. 5.4 kHz, the pink-band proxy; -24 dB per tone) through the
  // factory Echo state -- the wet RMS vs the dry RMS. The factory Feedback
  // adds the documented resonance energy; the ceiling pins it so a runaway
  // feedback law fails here.
  {
    const int frames = static_cast<int>(5.0 * kTestFs);
    const double tones[12] = {80.0, 117.0, 172.0, 253.0, 371.0, 545.0,
                              800.0, 1174.0, 1724.0, 2531.0, 3716.0, 5455.0};
    std::vector<float> in(frames, 0.0f);
    for (int i = 0; i < frames; ++i) {
      const double t = static_cast<double>(i) / kTestFs;
      float v = 0.0f;
      for (double f : tones)
        v += static_cast<float>(0.063 * std::sin(2.0 * juce::MathConstants<double>::pi * f * t));
      in[static_cast<size_t>(i)] = v;
    }
    const EpTapeDSP::Params p = factory();  // the TRUE factory: feedback 30 %
    d.setParams(p);
    d.reset();
    const auto out = render(d, in);
    EXPECT_TRUE(allFinite(out));
    const double inDb = steadyRmsDb(in, 0.66, 1.0);
    const double addDb = steadyRmsDb(out, 0.66, 1.0) - inDb;
    std::printf("[EpTape] factory broadband multitone: out-in %+.2f dB (ceiling %+.2f)\n",
                addDb, kFactoryBroadbandCeilingDb);
    EXPECT_LT(addDb, kFactoryBroadbandCeilingDb);
  }
}

// ---------------------------------------------------------------------------
// The modes are measurably distinct (the modes wave: the full 10x10 pairwise
// matrix -- the topologies differ by construction, the character voicings
// differ through their tone offsets / wear-wobble / noise floors / loop-gain
// scalars): the same signal renders pairwise-different output in every mode
// -- asserted with margins, never equality (the house distinctness floor).
// ---------------------------------------------------------------------------
TEST(EpTapeTest, ModesProduceDistinctOutputs) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  const int frames = static_cast<int>(1.5 * kTestFs);
  const auto in = makeSine(frames, 1000.0, 0.25f);

  std::vector<float> r[EpTapeDSP::kNumModes];
  for (int mode = 0; mode < EpTapeDSP::kNumModes; ++mode) {
    EpTapeDSP::Params p = factory();
    p.mode = mode;
    d.setParams(p);
    d.reset();
    r[mode] = render(d, in);
  }
  // Echo carries the delayed wet (the echo window); Off is the dry+preamp
  // only; SoundOnSound (rendered here for < 20 s) has its loop wet still
  // empty. Every off-diagonal of the matrix must be distinct.
  double worst = 1e30;
  int worstI = -1, worstJ = -1;
  for (int i = 0; i < EpTapeDSP::kNumModes; ++i) {
    for (int j = i + 1; j < EpTapeDSP::kNumModes; ++j) {
      const double diff = maxDiff(r[i], r[j]);
      std::printf("[EpTape] mode %d/%d max-diff: %.5f\n", i, j, diff);
      if (diff < worst) { worst = diff; worstI = i; worstJ = j; }
      EXPECT_GT(diff, 1e-3) << "modes " << i << "/" << j << " collapsed";
    }
  }
  std::printf("[EpTape] worst mode pair: %d/%d at %.5f (floor 1e-3)\n", worstI, worstJ,
              worst);
}

// ---------------------------------------------------------------------------
// The Punch character pin (the 9th mode): mid-forward vs Echo. The voicing's
// identity is the +2.5 dB lift on the 1 kHz mid bell with the treble centred
// (mid-forward, NOT top-forward), so the (1 kHz response - 4 kHz response)
// mid-dominance gap must read clearly HIGHER for Punch than for Echo at the
// same faces (feedback 0: the dry+wet calibration leg only -- the in-loop HF
// loss is a feedback-loop law and stays out of this pin). The nominal voicing
// gap is +2.5 dB; the pin keeps a 1.5 dB margin.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, PunchIsMidForwardVersusEcho) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  const int frames = static_cast<int>(3.0 * kTestFs);
  const auto in1k = makeSine(frames, 1000.0, kQuietAmp);
  const auto in4k = makeSine(frames, 4000.0, kQuietAmp);
  const double in1kDb = steadyRmsDb(in1k, 0.66, 1.0);
  const double in4kDb = steadyRmsDb(in4k, 0.66, 1.0);

  auto responseDb = [&](int mode, double hz, const std::vector<float>& in,
                        double inDb) {
    EpTapeDSP::Params p = factory();
    p.mode = mode;
    p.sustain = 0.0;  // the calibration leg (see ModeSwitchLevelMatched)
    d.setParams(p);
    d.reset();
    const auto out = render(d, in);
    EXPECT_TRUE(allFinite(out));
    return steadyRmsDb(out, 0.66, 1.0) - inDb;
  };

  const double echoDominance =
      responseDb(0, 1000.0, in1k, in1kDb) - responseDb(0, 4000.0, in4k, in4kDb);
  const double punchDominance =
      responseDb(9, 1000.0, in1k, in1kDb) - responseDb(9, 4000.0, in4k, in4kDb);
  std::printf("[EpTape] mid-dominance (1k-4k): Echo %+.2f dB, Punch %+.2f dB "
              "(gap %+.2f, pin > +1.5)\n",
              echoDominance, punchDominance, punchDominance - echoDominance);
  EXPECT_GT(punchDominance - echoDominance, 1.5)
      << "Punch lost its mid-forward character vs Echo";
}

// ---------------------------------------------------------------------------
// The append-only law (the modes wave regression pin): the three legacy mode
// slots and the two legacy preamp slots keep their ints, names and voicing
// tables bit-exactly -- the engine applies the appended character rows
// WITHOUT touching the legacy rendering (the identity rows are exact no-ops:
// +0.0 / *1.0 / +0.0 dB in IEEE 754). Pinned here at the table + law level;
// the RENDERING side is pinned by FactoryFeedbackBounded's factory resonance
// table (mode 0 at the true factory faces, measured pre-wave) + the
// unity / level-match gates.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, AppendOnlyAxesKeepTheLegacyEntries) {
  // The legacy mode slots: ints + names never move.
  EXPECT_EQ(eptape::kEpModeDefault, 0);
  EXPECT_STREQ(eptape::epModeName(0), "Echo");
  EXPECT_STREQ(eptape::epModeName(1), "Off");
  EXPECT_STREQ(eptape::epModeName(2), "SoundOnSound");
  EXPECT_TRUE(eptape::epModeIsOff(1));
  EXPECT_TRUE(eptape::epModeIsSoundOnSound(2));
  EXPECT_FALSE(eptape::epModeIsCharacter(2));
  // The appended character voicings are all Echo topology.
  for (int m = 3; m < eptape::kEpNumModes; ++m)
    EXPECT_TRUE(eptape::epModeIsCharacter(m)) << "mode " << m;

  // The legacy voicing rows are the all-identity entries (the engine's
  // +0.0 / *1.0 application is an exact no-op -> bit-identical rendering).
  for (int m = 0; m <= 2; ++m) {
    const eptape::EpModeVoicing& v = eptape::epModeVoicing(m);
    EXPECT_TRUE(eptape::epModeVoicingIsIdentity(v)) << "mode " << m << " voicing drifted";
  }

  // The legacy preamp rows are the pre-wave design points bit-exact.
  EXPECT_EQ(eptape::kEpPreampTypeDefault, 0);
  EXPECT_STREQ(eptape::epPreampTypeName(0), "Early");
  EXPECT_STREQ(eptape::epPreampTypeName(1), "Late");
  const eptape::EpPreampVoicing early = eptape::epPreampVoicing(0);
  const eptape::EpPreampVoicing late = eptape::epPreampVoicing(1);
  EXPECT_DOUBLE_EQ(early.preLpHz, 2200.0);
  EXPECT_DOUBLE_EQ(early.clipThresh, 1.1);
  EXPECT_DOUBLE_EQ(early.preEmph, 0.5);
  EXPECT_DOUBLE_EQ(early.makeup, 0.9232);
  EXPECT_DOUBLE_EQ(late.preLpHz, 2200.0);
  EXPECT_DOUBLE_EQ(late.clipThresh, 1.8);
  EXPECT_DOUBLE_EQ(late.preEmph, 0.0);
  EXPECT_DOUBLE_EQ(late.makeup, 1.0);

  // The engine side: the character laws ride setParams per call and leave NO
  // state behind -- the legacy mode's derived laws are bit-restored when the
  // voicing is removed (the regression pin for "keep existing modes").
  EpTapeDSP d;
  d.prepare(kTestFs);
  EpTapeDSP::Params p = factory();
  d.setParams(p);  // mode 0 Echo
  const double loopEcho = d.derivedLoopGain();
  p.mode = 7;  // Dub: the loop-gain scalar rides the voicing (the 2026-12
  // oscillation-audit retune moved it 2.2 -> 1.15; the old > 2x pin predates
  // the retune and would re-open the oscillation-at-factory bug)
  d.setParams(p);
  EXPECT_GT(d.derivedLoopGain(), loopEcho * 1.1) << "Dub's loop-gain law did not apply";
  EXPECT_LT(d.derivedLoopGain(), loopEcho * 1.2) << "Dub's loop-gain scalar drifted off the retuned 1.15";
  EXPECT_GT(d.derivedWowDepth(), 0.0) << "the age bias did not wake the wobble law";
  p.mode = 0;
  d.setParams(p);
  EXPECT_DOUBLE_EQ(d.derivedLoopGain(), loopEcho) << "Echo's loop law did not restore";
  EXPECT_DOUBLE_EQ(d.derivedWowDepth(), 0.0) << "Echo's wobble law did not restore";
}

// ---------------------------------------------------------------------------
// The echo-onset delay accuracy: a wet-only (mix 100 %) burst render's echo
// onset matches derivedDelaySamples() within +/-1 block across low / mid /
// high delay faces.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, EchoOnsetMatchesDerivedDelay) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  const double faces[3] = {0.1, 0.5, 0.9};
  for (double f : faces) {
    EpTapeDSP::Params p = factory();
    p.delay = f;
    p.mix = 1.0;  // wet only: the output is the echo, no dry leg
    p.age = 1.0;  // clean: no wobble, so the onset is the nominal delay
    d.setParams(p);
    d.reset();

    const int delaySamp = static_cast<int>(d.derivedDelaySamples());
    const int preroll = static_cast<int>(0.15 * kTestFs);  // the mix smoother settles
    const int burst = 512;
    const int tail = delaySamp + 2 * kBlock;
    std::vector<float> in;
    in.reserve(static_cast<size_t>(preroll + burst + tail));
    in.insert(in.end(), static_cast<size_t>(preroll), 0.0f);
    const auto n = makeNoise(burst, 1234, 0.3f);
    in.insert(in.end(), n.begin(), n.end());
    in.insert(in.end(), static_cast<size_t>(tail), 0.0f);

    const auto out = render(d, in);
    // The echo sits in [preroll+delaySamp, ...); correlate THAT region against
    // the burst -- the lag that best matches out to a delayed copy of in IS the
    // echo delay. (Correlating from `preroll` instead indexes in[] out of bounds
    // and reads a spurious zero lag.)
    const int start = preroll + delaySamp;
    const int maxLag = delaySamp + kBlock;
    const int lag = bestCorrelationLag(out, in, start, burst, maxLag);
    std::printf("[EpTape] delay face %.2f: derived %d samp, measured onset %d samp "
                "(err %+d)\n", f, delaySamp, lag, lag - delaySamp);
    EXPECT_LE(std::abs(lag - delaySamp), kBlock);
  }
}

// ---------------------------------------------------------------------------
// The varispeed read-scale: the echo delay scales with the tape speed around
// the bit-neutral 6.2 IPS factory point (+/-3 % read-length scale). Clean
// age isolates the read-rate offset from the wobble.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, VarispeedScalesTheEchoDelay) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  // The read-rate offset law: (ips/6.2 - 1) * 0.03 scales the read length around
  // the bit-neutral 6.2 IPS. A large delay face gives the small (+/- few %)
  // offset enough sample resolution to measure.
  const double delayFace = 0.7;
  const double nominalSamp = eptape::epDelayMs(delayFace) * 0.001 * kTestFs;
  const int preroll = static_cast<int>(0.15 * kTestFs);
  const int burst = 512;
  const int tail = static_cast<int>(nominalSamp * 1.1) + 2 * kBlock;
  std::vector<float> in;
  in.insert(in.end(), static_cast<size_t>(preroll), 0.0f);
  const auto n = makeNoise(burst, 999, 0.3f);
  in.insert(in.end(), n.begin(), n.end());
  in.insert(in.end(), static_cast<size_t>(tail), 0.0f);

  double prevLag = -1.0;
  const double vfaces[3] = {0.0, 0.26666666666666666, 1.0};  // 3 / 6.2 / 15 IPS
  for (double vf : vfaces) {
    EpTapeDSP::Params p = factory();
    p.delay = delayFace;
    p.mix = 1.0;
    p.age = 1.0;  // clean: isolate the read-rate offset from the wobble
    p.varispeed = vf;
    d.setParams(p);
    d.reset();
    const double ips = d.derivedVarispeedIps();
    const double expectedScale = 1.0 + (ips / 6.2 - 1.0) * 0.03;
    const int expectedLag = static_cast<int>(nominalSamp * expectedScale);
    const auto out = render(d, in);
    const int start = preroll + expectedLag;
    const int maxLag = expectedLag + kBlock;
    const int lag = bestCorrelationLag(out, in, start, burst, maxLag);
    const double measuredScale = static_cast<double>(lag) / nominalSamp;
    std::printf("[EpTape] varispeed %.2f IPS: read-scale measured %.4f, law %.4f "
                "(lag %d vs %d)\n", ips, measuredScale, expectedScale, lag, expectedLag);
    // The faster tape reads the line shorter (higher pitch): the echo delay is
    // monotone in IPS.
    if (prevLag >= 0.0) EXPECT_GT(lag, prevLag);
    prevLag = lag;
    EXPECT_NEAR(measuredScale, expectedScale, 0.02);
  }
}

// ---------------------------------------------------------------------------
// The bounded-feedback / self-oscillation contract: at max SUSTAIN + high
// RECORD the output never goes NaN/Inf and stays under the safety ceiling;
// the loop gain is bounded by the law.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, SustainSelfOscillationStaysBounded) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  // Max sustain + max record: the loop runs at 4x gain through the in-loop
  // saturation + safety clip -- it must stay finite and bounded.
  EpTapeDSP::Params p = factory();
  p.sustain = 1.0;  // sus = 10 -> loopGain = 4 * recNorm
  p.record = 1.0;   // recNorm = 1/0.707
  p.mix = 1.0;      // wet only: hear the loop directly
  d.setParams(p);
  EXPECT_GT(d.derivedLoopGain(), 4.0);  // 4 * (1/0.707) = 5.66
  d.reset();
  const int frames = static_cast<int>(5.0 * kTestFs);  // 5 s of self-oscillation
  const auto in = makeNoise(frames, 4242, 0.3f);
  const auto out = render(d, in);
  EXPECT_TRUE(allFinite(out));
  const double peak = peakAbs(out);
  std::printf("[EpTape] max-sustain self-osc: peak %.3f (engine clip 8.0), all finite\n",
              peak);
  EXPECT_LT(peak, 8.0 + 1e-3);  // the engine output safety clip

  // The factory self-oscillation point (SUSTAIN 5, factory record) sustains
  // bounded -- finite peak, no divergence.
  EpTapeDSP::Params sp = factory();
  sp.sustain = 0.5;  // sus = 5 -> loopGain = 1.0 at the factory record
  sp.record = 0.707;
  sp.mix = 1.0;
  d.setParams(sp);
  d.reset();
  const auto out2 = render(d, in);
  EXPECT_TRUE(allFinite(out2));
  std::printf("[EpTape] SUSTAIN-5 self-osc: peak %.3f, loopGain %.3f\n",
              peakAbs(out2), d.derivedLoopGain());
  EXPECT_LT(peakAbs(out2), 8.0 + 1e-3);
}

// ---------------------------------------------------------------------------
// The sound-on-sound loop: the loop length is 20 s, SUSTAIN is inert, and the
// per-pass read attenuation is ~-1 dB (kEpSosLoopLossDb). The engine's SOS
// stage writes the wet return into the long loop and reads it one loop behind
// the write head at the ring gain, so a steady wet is attenuated ~1 dB per
// loop pass -- measured here against the Echo-mode wet.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, SosLoopDecayPerLap) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  // SUSTAIN inert in SOS: the loop runs at its ring gain regardless of the
  // dial (the per-lap ~-1 dB loss IS the bound).
  EpTapeDSP::Params sos = factory();
  sos.mode = 2;
  sos.sustain = 1.0;  // a high SUSTAIN must NOT change the SOS loop gain
  d.setParams(sos);
  EXPECT_NEAR(d.derivedLoopGain(), 0.0, 1e-12);
  EXPECT_NEAR(d.derivedSosLoopSamples(), 20.0 * kTestFs, 1.0);

  // The REAL loop decay: a 1 s burst then silence. The loop re-records the
  // burst and RECIRCULATES it (input + ring gain x the previous lap), so the
  // burst returns one lap (20 s) later and decays ~1 dB per lap. Render three
  // laps and measure each returning echo.
  const int burstSamples = kTestFs;            // 1 s burst
  const int totalSamples = 62 * kTestFs;       // 3 laps + margin
  std::vector<float> in(static_cast<size_t>(totalSamples), 0.0f);
  const auto burst = makeSine(burstSamples, 1000.0, 0.25f);
  std::copy(burst.begin(), burst.end(), in.begin());
  d.setParams(sos);
  d.reset();
  const auto out = render(d, in);
  EXPECT_TRUE(allFinite(out));

  // The RMS of each returning echo (a 0.5 s window centred in the 1 s echo
  // that lands at lap*20 s .. lap*20 s + 1 s).
  auto echoDb = [&](int lap) {
    const double centre = 20.0 * lap + 0.5;  // echo centre (s)
    const size_t start = static_cast<size_t>((centre - 0.25) * kTestFs);
    return rmsDb(out.data() + start, static_cast<size_t>(0.5 * kTestFs));
  };
  const double e1 = echoDb(1);  // lap 1 (t ~ 20 s), full level
  const double e2 = echoDb(2);  // lap 2 (t ~ 40 s), one ring gain down
  const double e3 = echoDb(3);  // lap 3 (t ~ 60 s), two ring gains down
  const double d12 = e2 - e1;
  const double d23 = e3 - e2;
  std::printf("[EpTape] SOS loop echoes: lap1 %.2f, lap2 %.2f, lap3 %.2f dB; "
              "decay %+.3f / %+.3f dB per lap (spec ~-1)\n", e1, e2, e3, d12, d23);
  // Each lap decays ~-1 dB (generous tolerance -1 +/-0.5 dB/lap) and the
  // echo is monotone down (the loop loses energy, it never builds from silence).
  EXPECT_LT(d12, -0.5);
  EXPECT_GT(d12, -1.5);
  EXPECT_LT(d23, -0.5);
  EXPECT_GT(d23, -1.5);
}

// ---------------------------------------------------------------------------
// The sound-on-sound accumulation: a CONSTANT input over successive laps sums
// over the prior material (the returning level GROWS lap over lap) but stays
// bounded -- the per-lap gain < 1 + the in-loop safety clip, never diverging.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, SosSoundOnSoundAccumulation) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  EpTapeDSP::Params sos = factory();
  sos.mode = 2;
  d.setParams(sos);
  const int totalSamples = 62 * kTestFs;  // 3 laps
  const auto in = makeSine(totalSamples, 1000.0, kQuietAmp);
  d.reset();
  const auto out = render(d, in);
  EXPECT_TRUE(allFinite(out));

  auto lapDb = [&](int lap) {
    const double centre = 20.0 * lap + 0.5;  // echo centre (s)
    const size_t start = static_cast<size_t>((centre - 0.25) * kTestFs);
    return rmsDb(out.data() + start, static_cast<size_t>(0.5 * kTestFs));
  };
  const double l1 = lapDb(1);
  const double l2 = lapDb(2);
  const double l3 = lapDb(3);
  std::printf("[EpTape] SOS accumulation: lap1 %.2f, lap2 %.2f, lap3 %.2f dB; "
              "growth %+.3f / %+.3f dB; peak %.3f\n", l1, l2, l3, l2 - l1, l3 - l2,
              peakAbs(out));
  // Measurable energy growth lap over lap (the loop sums over prior material).
  EXPECT_GT(l2, l1);
  EXPECT_GT(l3, l2);
  // Bounded: the engine safety clip holds the peak (no runaway to infinity).
  EXPECT_LT(peakAbs(out), 8.01);
}

// ---------------------------------------------------------------------------
// The no-allocation audio-thread gate: prepare() does ALL allocation; a
// steady-state process() window allocates nothing.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, NoAllocationInProcess) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  EpTapeDSP::Params p = factory();
  p.sustain = 0.6;  // a live feedback loop exercises the whole path
  p.noise = 0.5;    // the hum/noise bed
  d.setParams(p);
  d.reset();

  const auto sine = makeSine(static_cast<int>(kBlock * 64), 1000.0, kQuietAmp);
  // One reusable buffer, filled OUTSIDE the measured window.
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> scratch(static_cast<size_t>(kBlock));

  size_t src = 0;
  auto renderWindow = [&]() {
    for (int i = 0; i < kBlock; ++i) {
      const float s = sine[src++ % sine.size()];
      scratch[static_cast<size_t>(i)] = s;
      buf.setSample(0, i, s);
      buf.setSample(1, i, s * 0.5f);
    }
    d.process(buf);
  };
  // Warm the path (the smoothers settle, the rings fill).
  for (int i = 0; i < 8; ++i) renderWindow();

  g_asAllocCount.store(0, std::memory_order_relaxed);
  g_asTrackAllocs.store(true, std::memory_order_relaxed);
  for (int i = 0; i < 16; ++i) renderWindow();
  const long allocs = g_asAllocCount.load(std::memory_order_relaxed);
  g_asTrackAllocs.store(false, std::memory_order_relaxed);
  std::printf("[EpTape] process() allocations in the measured window: %ld\n", allocs);
  EXPECT_EQ(allocs, 0L);
}

// ---------------------------------------------------------------------------
// The choice clamping (the house law): wild stored values are clamped into
// range and the engine still renders finite audio.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, ChoiceClamping) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  EpTapeDSP::Params p;
  p.delay = -5.0;
  p.sustain = 99.0;
  p.record = -1.0;
  p.volume = 42.0;
  p.bass = -100.0;
  p.treble = 100.0;
  p.varispeed = -3.0;
  p.noise = 7.0;
  p.ducking = -2.0;
  p.age = 50.0;
  p.inGain = 1000.0;
  p.outGain = -1000.0;
  p.mix = 3.0;
  p.mode = 17;
  p.preampType = -4;
  d.setParams(p);
  const EpTapeDSP::Params& q = d.params();
  EXPECT_GE(q.delay, 0.0);
  EXPECT_LE(q.delay, 1.0);
  EXPECT_GE(q.sustain, 0.0);
  EXPECT_LE(q.sustain, 1.0);
  EXPECT_GE(q.mode, 0);
  EXPECT_LT(q.mode, EpTapeDSP::kNumModes);
  EXPECT_GE(q.preampType, 0);
  EXPECT_LT(q.preampType, EpTapeDSP::kNumPreampTypes);

  d.reset();
  const auto in = makeNoise(static_cast<int>(0.5 * kTestFs), 7, 0.3f);
  const auto out = render(d, in);
  EXPECT_TRUE(allFinite(out));
}

// ---------------------------------------------------------------------------
// The non-finite input guard: NaN / Inf at the input never propagates.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, NonFiniteInputGuard) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  d.setParams(factory());
  d.reset();
  const int n = static_cast<int>(kBlock * 4);
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n / 4; ++i) {
    in[static_cast<size_t>(i)] = std::numeric_limits<float>::quiet_NaN();
    in[static_cast<size_t>(n / 4 + i)] = std::numeric_limits<float>::infinity();
    in[static_cast<size_t>(n / 2 + i)] = -std::numeric_limits<float>::infinity();
  }
  const auto out = render(d, in);
  EXPECT_TRUE(allFinite(out));
}

// ---------------------------------------------------------------------------
// The sample-rate sanity + zero latency: prepare + process at the house rates
// (and one odd rate) renders finite audio; latencySamples() is always 0.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, SampleRateSanityAndZeroLatency) {
  const double rates[4] = {8000.0, 44100.0, 48000.0, 96000.0};
  for (double sr : rates) {
    EpTapeDSP d;
    d.prepare(sr);
    EXPECT_EQ(d.latencySamples(), 0);
    EpTapeDSP::Params p = factory();
    p.sustain = 0.4;
    p.noise = 0.3;
    d.setParams(p);
    d.reset();
    const int frames = static_cast<int>(0.5 * sr);
    const auto in = makeSine(frames, 440.0, kQuietAmp, sr);
    const auto out = render(d, in);
    EXPECT_TRUE(allFinite(out)) << "non-finite at sr=" << sr;
    EXPECT_GT(peakAbs(out), 0.0) << "silent at sr=" << sr;
    std::printf("[EpTape] sr=%.0f: peak %.3f, finite\n", sr, peakAbs(out));
  }
}

// ---------------------------------------------------------------------------
// The chunking invariance: the render is identical (to float tolerance) at
// 256- and 1024-sample blocks -- process() is block-size independent.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, ChunkingIsInvariant) {
  const auto in = makeSine(static_cast<int>(1.0 * kTestFs), 1000.0, kQuietAmp);
  EpTapeDSP d1;
  d1.prepare(kTestFs);
  EpTapeDSP::Params p = factory();
  p.sustain = 0.5;
  p.noise = 0.4;
  d1.setParams(p);
  d1.reset();
  const auto out1 = render(d1, in, 256);

  EpTapeDSP d2;
  d2.prepare(kTestFs);
  d2.setParams(p);
  d2.reset();
  const auto out2 = render(d2, in, 1024);

  const double md = maxDiff(out1, out2);
  std::printf("[EpTape] chunking 256 vs 1024 max-diff: %.2e\n", md);
  EXPECT_LT(md, 1e-4);
}

// ---------------------------------------------------------------------------
// The meters track activity: a loud render drives the in/out meters above the
// floor; silence rests at the floor.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, MetersTrackActivity) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  d.setParams(factory());
  d.reset();
  const auto loud = makeSine(static_cast<int>(0.5 * kTestFs), 1000.0, 0.5f);
  render(d, loud);
  EXPECT_GT(d.inputLevelDb(), -50.0);
  EXPECT_GT(d.outputLevelDb(), -60.0);
  std::printf("[EpTape] meters loud: in %.1f dB, out %.1f dB\n",
              static_cast<double>(d.inputLevelDb()),
              static_cast<double>(d.outputLevelDb()));

  d.reset();
  const auto quiet = std::vector<float>(static_cast<size_t>(kBlock * 8), 0.0f);
  render(d, quiet);
  EXPECT_LE(d.inputLevelDb(), -55.0);
}

// ---------------------------------------------------------------------------
// The ERASE momentary: erase() zero-fills the tape rings + the SOS loop, so a
// sustaining echo is silenced and the output returns to the dry leg within a
// bounded window.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, EraseSilencesTheLoop) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  // A self-oscillating setting: the loop rings on after the input stops.
  EpTapeDSP::Params p = factory();
  p.sustain = 0.7;  // sus = 7 -> strong feedback
  p.record = 0.9;
  p.mix = 1.0;      // wet only: hear the loop directly
  d.setParams(p);
  d.reset();

  // Drive it, then stop the input and let it ring.
  const int drive = static_cast<int>(0.3 * kTestFs);
  const auto burst = makeNoise(drive, 31337, 0.4f);
  std::vector<float> in;
  in.insert(in.end(), burst.begin(), burst.end());
  in.insert(in.end(), static_cast<size_t>(kTestFs), 0.0f);  // 1 s of silence
  auto out = render(d, in);
  const double ringDb = steadyRmsDb(out, 0.7, 0.85);  // the ringing tail
  EXPECT_GT(ringDb, -60.0);

  // Now the same render, but erase() during the silence: the loop is silenced
  // and the tail collapses to the (dry-only, mix-gated) floor.
  d.setParams(p);
  d.reset();
  // Render the drive, erase, then render the silence.
  {
    juce::AudioBuffer<float> buf(2, kBlock);
    for (int off = 0; off < drive; off += kBlock) {
      const int n = std::min(kBlock, drive - off);
      buf.clear();
      for (int i = 0; i < n; ++i) {
        buf.setSample(0, i, burst[static_cast<size_t>(off + i)]);
        buf.setSample(1, i, burst[static_cast<size_t>(off + i)]);
      }
      d.process(buf);
    }
  }
  d.erase();
  std::vector<float> after;
  {
    juce::AudioBuffer<float> buf(2, kBlock);
    const int silence = static_cast<int>(0.5 * kTestFs);
    for (int off = 0; off < silence; off += kBlock) {
      const int n = std::min(kBlock, silence - off);
      buf.clear();  // silent input
      d.process(buf);
      for (int i = 0; i < n; ++i) after.push_back(buf.getSample(0, i));
    }
  }
  const double erasedPeak = peakAbs(after);
  std::printf("[EpTape] ERASE: ringing tail %.1f dB -> post-erase peak %.4f\n",
              ringDb, erasedPeak);
  // After erase, with no input and mix wet-only, the output collapses to
  // silence (the rings + the SOS loop are zeroed; no feedback source remains).
  EXPECT_LT(erasedPeak, 1e-3);
}

// ---------------------------------------------------------------------------
// A rich measurement probe (the wave-3 ground truth for the recalibration):
// prints the unity ratio per mode at several frequencies + the mode / preamp
// spreads, so the engine's measured behaviour is on the record.
// ---------------------------------------------------------------------------
TEST(EpTapeTest, MeasureWetLegResponsePerMode) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  const double freqs[4] = {100.0, 440.0, 1000.0, 4000.0};
  const int sosFrames = static_cast<int>(25.0 * kTestFs);
  const int shortFrames = static_cast<int>(3.0 * kTestFs);

  // The engine mix is pinned fully wet (2026-12 wave) and the factory Feedback
  // is 30 %: this probe table IS the factory-state resonance record that
  // FactoryFeedbackBounded pins.
  std::printf("[EpTape] === unity out/in dB per mode (mix pinned wet, factory feedback) ===\n");
  for (int mode = 0; mode < 3; ++mode) {
    std::printf("[EpTape] mode %d (%s):", mode, EpTapeDSP::modeName(mode));
    for (double f : freqs) {
      const bool longRender = (mode == 2);
      const int frames = longRender ? sosFrames : shortFrames;
      const auto in = makeSine(frames, f, kQuietAmp);
      const double inDb = steadyRmsDb(in, longRender ? 0.96 : 0.66,
                                      longRender ? 1.0 : 1.0);
      EpTapeDSP::Params p = factory();
      p.mode = mode;
      d.setParams(p);
      d.reset();
      const auto out = render(d, in);
      const double r = steadyRmsDb(out, longRender ? 0.96 : 0.66, 1.0) - inDb;
      std::printf("  %.0fHz:%+.2f", f, r);
    }
    std::printf("\n");
  }
  // The mode spread at the house test frequency (1 kHz).
  double lo = 1e30, hi = -1e30;
  for (int mode = 0; mode < 3; ++mode) {
    const bool longRender = (mode == 2);
    const int frames = longRender ? sosFrames : shortFrames;
    const auto in = makeSine(frames, 1000.0, kQuietAmp);
    EpTapeDSP::Params p = factory();
    p.mode = mode;
    d.setParams(p);
    d.reset();
    const auto out = render(d, in);
    const double db = steadyRmsDb(out, longRender ? 0.96 : 0.66, 1.0);
    lo = std::min(lo, db);
    hi = std::max(hi, db);
  }
  std::printf("[EpTape] mode spread @1kHz: %.3f dB\n", hi - lo);
  // The preamp spread at 1 kHz (Echo mode).
  double plo = 1e30, phi = -1e30;
  for (int pre = 0; pre < 2; ++pre) {
    const auto in = makeSine(shortFrames, 1000.0, kQuietAmp);
    EpTapeDSP::Params p = factory();
    p.preampType = pre;
    d.setParams(p);
    d.reset();
    const auto out = render(d, in);
    const double db = steadyRmsDb(out, 0.66, 1.0);
    plo = std::min(plo, db);
    phi = std::max(phi, db);
  }
  std::printf("[EpTape] preamp spread @1kHz: %.3f dB\n", phi - plo);
}
// ---------------------------------------------------------------------------
// The 2026-12 8+8 wave: MID (the tone-bank peaking bell), WOW (the wear
// wobble depth scale) and FLUTTER (the fast irregular read-path layer).
// ---------------------------------------------------------------------------
TEST(EpTapeTest, MidBellCentreTransparentAndExtremesBounded) {
  // (1) Centre transparency BY COEFFICIENT IDENTITY: at 0 dB gain the RBJ
  // peaking design normalises to the EXACT passthrough set (b0 == 1,
  // b1 == a1, b2 == a2) -- the DF-I identity map -- so the default (centre)
  // mid face is bit-transparent and cannot shift the unity gates.
  {
    EpTapeDSP d;
    d.prepare(kTestFs);
    EpTapeDSP::Params p = factory();  // mid default = centre
    d.setParams(p);
    const auto c = d.midBellCoefsForTest(0);
    EXPECT_NEAR(c[0], 1.0, 1e-12) << "mid bell b0 moved off unity at centre";
    EXPECT_DOUBLE_EQ(c[1], c[3]) << "mid bell a1 != b1 at centre";
    EXPECT_DOUBLE_EQ(c[2], c[4]) << "mid bell a2 != b2 at centre";
  }
  // (2) The extremes are audible AND bounded: a 1 kHz sine (the bell centre)
  // renders the wet leg at ~+/-12 dB around the centre face.
  EpTapeDSP d;
  d.prepare(kTestFs);
  const int frames = static_cast<int>(2.0 * kTestFs);
  const auto in = makeSine(frames, 1000.0, kQuietAmp);
  const double inDb = steadyRmsDb(in, 0.66, 1.0);
  double centreDb = 0.0, plusDb = 0.0, minusDb = 0.0;
  for (int face = 0; face < 3; ++face) {
    EpTapeDSP::Params p = factory();
    p.mid = face == 0 ? 0.0 : (face == 1 ? 0.5 : 1.0);
    d.setParams(p);
    d.reset();
    const auto out = render(d, in);
    ASSERT_TRUE(allFinite(out)) << "mid face " << p.mid << " produced a non-finite render";
    const double r = steadyRmsDb(out, 0.66, 1.0) - inDb;
    std::printf("[EpTape] MID face %.1f: wet/in %+.2f dB\n", p.mid, r);
    if (face == 1) centreDb = r;
    else if (face == 2) plusDb = r;
    else minusDb = r;
  }
  EXPECT_GT(plusDb - centreDb, 9.0) << "mid +12 dB extreme not audible";
  EXPECT_LT(plusDb - centreDb, 14.0) << "mid +12 dB extreme overshot (unbounded)";
  EXPECT_LT(minusDb - centreDb, -9.0) << "mid -12 dB extreme not audible";
  EXPECT_GT(minusDb - centreDb, -14.0) << "mid -12 dB extreme overshot (unbounded)";
}

TEST(EpTapeTest, WowScalesTheWearWobbleLawOnly) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  // The law seam: the WOW knob scales the wear wobble depth linearly; the
  // frequency law and the 6.2 IPS reference never move. The full-wear depth
  // (age 0) at 100 % is the house kWowDepth constant -- the PRE-wave law's
  // depth, unchanged.
  EpTapeDSP::Params p = factory();
  p.age = 0.0;  // fully worn: the wobble law runs at full depth
  p.flutter = 0.0;
  p.wow = 1.0;
  d.setParams(p);
  EXPECT_DOUBLE_EQ(d.derivedWowDepth(), 0.003)
      << "wow 100 % no longer matches the pre-wave factory wobble depth";
  p.wow = 0.5;
  d.setParams(p);
  EXPECT_DOUBLE_EQ(d.derivedWowDepth(), 0.0015) << "wow law not linear in the knob";
  p.wow = 0.0;
  d.setParams(p);
  EXPECT_DOUBLE_EQ(d.derivedWowDepth(), 0.0) << "wow 0 % is not a steady transport";
  // The factory face (age 100 % = clean) zeroes the wear law at ANY wow
  // face -- the documented factory-state identity (the sweep's age companion
  // is what makes the dial live).
  p = factory();
  p.wow = 0.0;
  d.setParams(p);
  EXPECT_DOUBLE_EQ(d.derivedWowDepth(), 0.0)
      << "the factory (clean) tape must not wobble";
  // Render-level: at half wear the dial moves the read (audible modulation).
  p = factory();
  p.age = 0.5;
  p.flutter = 0.0;
  p.wow = 0.0;
  d.setParams(p);
  d.reset();
  const int frames = static_cast<int>(2.0 * kTestFs);
  const auto in = makeSine(frames, 440.0, kQuietAmp);
  const auto off = render(d, in);
  p.wow = 1.0;
  d.setParams(p);
  d.reset();
  const auto on = render(d, in);
  const double diff = maxDiff(off, on);
  std::printf("[EpTape] WOW wear-0.5: wow0-vs-wow1 maxDiff %.5f\n", diff);
  EXPECT_GT(diff, 1e-4) << "the wow dial renders identically at half wear";
}

TEST(EpTapeTest, FlutterOffIsRegularAndExtremesBounded) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  // 0 % = off BY LAW: the depth is exactly zero (the pure regular read).
  EpTapeDSP::Params p = factory();
  p.flutter = 0.0;
  d.setParams(p);
  EXPECT_DOUBLE_EQ(d.derivedFlutterDepth(), 0.0) << "flutter 0 % is not off";
  p.flutter = 1.0;
  d.setParams(p);
  EXPECT_DOUBLE_EQ(d.derivedFlutterDepth(), eptape::kEpFlutterKnobDepth)
      << "flutter 100 % depth moved off the documented constant";
  // 100 % bounded: a 4 s render at hot feedback stays finite, clipped and
  // non-runaway (the engine's safety clip is the ceiling).
  p.flutter = 1.0;
  p.sustain = 0.5;
  d.setParams(p);
  d.reset();
  const int frames = static_cast<int>(4.0 * kTestFs);
  const auto in = makeSine(frames, 440.0, kQuietAmp);
  const auto hot = render(d, in);
  ASSERT_TRUE(allFinite(hot)) << "flutter 100 % ran away (non-finite)";
  EXPECT_LE(peakAbs(hot), 8.0 + 1e-6) << "flutter 100 % exceeded the safety clip";
  // The default 25 % is SUBTLE: against flutter-off (clean tape, wow law
  // zero at the factory age) the shimmer only nudges the render.
  EpTapeDSP::Params off = factory();
  off.flutter = 0.0;
  d.setParams(off);
  d.reset();
  const auto base = render(d, in);
  EpTapeDSP::Params def = factory();  // flutter default 0.25
  d.setParams(def);
  d.reset();
  const auto subtle = render(d, in);
  ASSERT_TRUE(allFinite(subtle));
  const double diff = maxDiff(base, subtle);
  const double basePk = peakAbs(base);
  std::printf("[EpTape] FLUTTER 25%%: maxDiff %.5f (base peak %.4f)\n", diff, basePk);
  EXPECT_GT(diff, 1e-6) << "the factory flutter face renders identically to off";
  EXPECT_LT(diff, 0.25 * basePk)
      << "the 25 % factory flutter is not subtle (it dominates the render)";
}

// ---------------------------------------------------------------------------
// The playback heads (the TapeEcho house precedent): H1 reads the base delay
// law, H2/H3 are the kEpHeadMult multipliers (1.9x / 2.75x) on the SAME
// ring; the active heads' reads sum UN-WEIGHTED into the wet OUTPUT (each
// head full-level -- the additive-output law), while the FEEDBACK path reads
// the head-count-NORMALIZED sum (the head-count loop-gain law -- the shared
// feedback path stays calibrated at any head count; one head = exactly 1.0,
// so the H1-alone factory rendering is bit-identical to the pre-heads
// engine).
// ---------------------------------------------------------------------------
TEST(EpTapeTest, HeadCarrierDefaultsAndClamping) {
  // The NSDMI defaults: H1 on, H2/H3 off (the TapeEcho default law -- the
  // pre-heads single-head rendering is the factory state).
  EpTapeDSP::Params p;
  EXPECT_DOUBLE_EQ(p.head1, eptape::kEpHead1Default);
  EXPECT_DOUBLE_EQ(p.head2, eptape::kEpHead2Default);
  EXPECT_DOUBLE_EQ(p.head3, eptape::kEpHead3Default);
  EXPECT_DOUBLE_EQ(p.head1, 1.0);
  EXPECT_DOUBLE_EQ(p.head2, 0.0);
  EXPECT_DOUBLE_EQ(p.head3, 0.0);

  // The clamping law: the toggles are pure 0/1 routing (>= 0.5 snaps to 1).
  EpTapeDSP d;
  d.prepare(kTestFs);
  p.head1 = 7.0;
  p.head2 = -3.0;
  p.head3 = 0.5;
  d.setParams(p);
  EXPECT_DOUBLE_EQ(d.params().head1, 1.0);
  EXPECT_DOUBLE_EQ(d.params().head2, 0.0);
  EXPECT_DOUBLE_EQ(d.params().head3, 1.0);

  // No active head -> no echo return (the TapeEcho law): with every head
  // off the wet leg is silent once the mix smoother has settled.
  EpTapeDSP::Params q = factory();
  q.age = 1.0;
  q.head1 = 0.0;
  q.head2 = 0.0;
  q.head3 = 0.0;
  d.setParams(q);
  d.reset();
  const int preroll = static_cast<int>(0.15 * kTestFs);
  std::vector<float> in;
  in.reserve(static_cast<size_t>(preroll + 512 + 24 * kBlock));
  in.insert(in.end(), static_cast<size_t>(preroll), 0.0f);
  const auto n = makeNoise(512, 77, 0.3f);
  in.insert(in.end(), n.begin(), n.end());
  in.insert(in.end(), 24 * kBlock, 0.0f);
  const auto out = render(d, in);
  // Measure only after 0.5 s: the pinned-fully-wet mix smoother (20 ms 2-pole)
  // must have fully settled or its dry leak dwarfs the (zero) wet leg.
  const int measureFrom = static_cast<int>(0.5 * kTestFs);
  double pk = 0.0;
  for (size_t i = static_cast<size_t>(measureFrom); i < out.size(); ++i)
    pk = std::max(pk, std::fabs(static_cast<double>(out[i])));
  EXPECT_LT(pk, 1e-6) << "a head-less engine still returns wet signal";
}

TEST(EpTapeTest, HeadMultipliersPlaceTheEchoOnsets) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  const double faces[2] = {0.25, 0.6};
  for (double f : faces) {
    EpTapeDSP::Params p = factory();
    p.delay = f;
    p.age = 1.0;      // clean: no wobble -> the onsets are the nominal law
    p.sustain = 0.0;  // single pass per head: no repeat trains to confuse
    p.flutter = 0.0;  // the pure regular read
    p.head1 = 1.0;
    p.head2 = 1.0;
    p.head3 = 1.0;
    d.setParams(p);
    d.reset();

    const int dSamp = static_cast<int>(d.derivedDelaySamples());
    const int h2Samp = static_cast<int>(d.derivedHeadDelaySamples(1));
    const int h3Samp = static_cast<int>(d.derivedHeadDelaySamples(2));
    const int preroll = static_cast<int>(0.15 * kTestFs);  // glide settles
    const int burst = 512;
    const int tail = h3Samp + 2 * kBlock;
    std::vector<float> in;
    in.reserve(static_cast<size_t>(preroll + burst + tail));
    in.insert(in.end(), static_cast<size_t>(preroll), 0.0f);
    const auto nz = makeNoise(burst, 1234, 0.3f);
    in.insert(in.end(), nz.begin(), nz.end());
    in.insert(in.end(), static_cast<size_t>(tail), 0.0f);

    const auto out = render(d, in);
    // Each head's onset sits at base x its multiplier; the correlation is
    // range-restricted to +/- kBlock around the expected onset (the base
    // delay is a peak everywhere else in the scan).
    const int lag1 = bestLagInRange(out, in, preroll + dSamp, burst,
                                    dSamp - kBlock, dSamp + kBlock);
    const int lag2 = bestLagInRange(out, in, preroll + h2Samp, burst,
                                    h2Samp - kBlock, h2Samp + kBlock);
    const int lag3 = bestLagInRange(out, in, preroll + h3Samp, burst,
                                    h3Samp - kBlock, h3Samp + kBlock);
    std::printf("[EpTape] heads face %.2f: H1 %d (exp %d, err %+d), "
                "H2 %d (exp %d, err %+d), H3 %d (exp %d, err %+d)\n",
                f, lag1, dSamp, lag1 - dSamp, lag2, h2Samp, lag2 - h2Samp,
                lag3, h3Samp, lag3 - h3Samp);
    EXPECT_LE(std::abs(lag1 - dSamp), kBlock);
    EXPECT_LE(std::abs(lag2 - h2Samp), kBlock);
    EXPECT_LE(std::abs(lag3 - h3Samp), kBlock);
    // The multiplier law itself (the derived seam): 1.0 / 1.9 / 2.75.
    EXPECT_DOUBLE_EQ(d.derivedHeadDelaySamples(0), d.derivedDelaySamples());
    EXPECT_DOUBLE_EQ(d.derivedHeadDelaySamples(1),
                     1.9 * d.derivedDelaySamples());
    EXPECT_DOUBLE_EQ(d.derivedHeadDelaySamples(2),
                     2.75 * d.derivedDelaySamples());
  }
}

TEST(EpTapeTest, HeadTogglesRouteThePlaybackSum) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  EpTapeDSP::Params p = factory();
  p.delay = 0.35;
  p.age = 1.0;
  p.sustain = 0.0;  // single pass: the diff renders isolate each head
  p.flutter = 0.0;
  p.head1 = 1.0;
  p.head2 = 0.0;
  p.head3 = 0.0;
  d.setParams(p);
  d.reset();
  const int dSamp = static_cast<int>(d.derivedDelaySamples());
  const int h2Samp = static_cast<int>(d.derivedHeadDelaySamples(1));
  const int h3Samp = static_cast<int>(d.derivedHeadDelaySamples(2));
  const int preroll = static_cast<int>(0.15 * kTestFs);
  const int burst = 512;
  const int tail = h3Samp + burst + kBlock;
  std::vector<float> in;
  in.reserve(static_cast<size_t>(preroll + burst + tail));
  in.insert(in.end(), static_cast<size_t>(preroll), 0.0f);
  const auto nz = makeNoise(burst, 99, 0.3f);
  in.insert(in.end(), nz.begin(), nz.end());
  in.insert(in.end(), static_cast<size_t>(tail), 0.0f);

  // A: H1 only. B: H1+H2. C: all three (each render restarts clean; the
  // preroll settles every active head's glide before the burst).
  const auto outA = render(d, in);
  p.head2 = 1.0;
  d.setParams(p);
  d.reset();
  const auto outB = render(d, in);
  p.head3 = 1.0;
  d.setParams(p);
  d.reset();
  const auto outC = render(d, in);

  // Before the H2/H3 onsets the extra heads read exact zeros (the rings
  // hold only the pre-start silence): C carries ONLY H1's read there.
  // OLD (the head-count-normalization wave) the invariant was C == A/3 in
  // this window, because the 1/N divide scaled the playback AND the feedback
  // together. NEW (the split-normalization contract): the wet OUTPUT is the
  // un-weighted head sum (only the feedback path is normalized), so C is
  // BIT-IDENTICAL to A again in this window -- the equality now proves BOTH
  // that no inactive-window head leaks signal before its onset AND that H1's
  // first repeat keeps its level when the extra heads join (the operator's
  // acceptance law).
  const int safeUpTo = preroll + h2Samp - kBlock;
  double earlyDiff = 0.0;
  for (int i = 0; i < safeUpTo && i < static_cast<int>(outA.size()); ++i)
    earlyDiff = std::max(earlyDiff,
                         std::fabs(static_cast<double>(outC[static_cast<size_t>(i)]) -
                                   static_cast<double>(outA[static_cast<size_t>(i)])));
  EXPECT_LT(earlyDiff, 1e-6)
      << "an inactive-window head leaked signal before its onset (or the "
         "additive-output law broke the C == A first-repeat equality)";

  // H2 adds energy at the 1.9x window; H3 adds energy at the 2.75x window.
  auto windowPeak = [](const std::vector<float>& a,
                       const std::vector<float>& b, int from, int to) {
    double pk = 0.0;
    for (int i = std::max(0, from); i < std::min<int>(to, (int)a.size()); ++i)
      pk = std::max(pk, std::fabs(static_cast<double>(b[i] - a[i])));
    return pk;
  };
  const double h2Pk =
      windowPeak(outA, outC, preroll + h2Samp - kBlock,
                 preroll + h2Samp + burst + kBlock);
  const double h3Pk =
      windowPeak(outB, outC, preroll + h3Samp - kBlock,
                 preroll + h3Samp + burst + kBlock);
  std::printf("[EpTape] head routing: H2-window peak %.4f, H3-window peak "
              "%.4f (burst ~0.3 x the wet trim)\n", h2Pk, h3Pk);
  EXPECT_GT(h2Pk, 0.05) << "H2 on added no energy at the 1.9x window";
  EXPECT_GT(h3Pk, 0.05) << "H3 on added no energy at the 2.75x window";

  // Boundedness: multi-head + hot feedback at the max delay stays finite
  // and inside the engine's +-8 output safety clip.
  EpTapeDSP::Params hot = factory();
  hot.delay = 1.0;
  hot.sustain = 0.9;
  hot.age = 0.5;
  hot.head1 = 1.0;
  hot.head2 = 1.0;
  hot.head3 = 1.0;
  d.setParams(hot);
  d.reset();
  std::vector<float> hotIn(48000, 0.0f);
  const auto hn = makeNoise(48000, 555, 0.3f);
  hotIn = hn;
  const auto hotOut = render(d, hotIn);
  EXPECT_TRUE(allFinite(hotOut)) << "multi-head + max feedback ran away";
  EXPECT_LE(peakAbs(hotOut), 8.001) << "the output safety clip was breached";
}

TEST(EpTapeTest, HeadsEnsembleWithPhaseOffsetWow) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  EpTapeDSP::Params p = factory();
  p.delay = 0.4;
  p.age = 1.0;
  p.sustain = 0.0;
  p.flutter = 0.0;
  p.head1 = 1.0;
  p.head2 = 1.0;
  p.head3 = 1.0;
  d.setParams(p);
  d.reset();
  const double dSamp = d.derivedDelaySamples();

  // Clean tape: every head's glide settles exactly on its multiplier law.
  juce::AudioBuffer<float> buf(2, kBlock);
  for (int blk = 0; blk < 20; ++blk) {  // ~0.43 s >> the 20 ms glide tau
    buf.clear();
    d.process(buf);
  }
  EXPECT_NEAR(d.headReadPosSamp(0), dSamp, 1.0);
  EXPECT_NEAR(d.headReadPosSamp(1), 1.9 * dSamp, 1.0);
  EXPECT_NEAR(d.headReadPosSamp(2), 2.75 * dSamp, 1.0);

  // Worn tape (AGE 0 = max wear, WOW 100 %): the wear-wobble sine rides each
  // head at a phase offset (0 / 1/3 / 2/3 of the 0.7 Hz cycle -- the
  // kEpHeadWowPhaseOff law), so the heads ENSEMBLE instead of triple-copying
  // one wobble. Sample the per-head read positions per block and compare the
  // normalized wobble traces by cross-correlation.
  p.age = 0.0;
  p.wow = 1.0;
  d.setParams(p);
  d.reset();
  const int nBlocks = 150;  // ~3.2 s: > 2 wow cycles (1.43 s each)
  std::vector<double> t1, t2, t3;
  t1.reserve(nBlocks);
  t2.reserve(nBlocks);
  t3.reserve(nBlocks);
  // Warm-up: the post-reset glide transient is HUGE on the normalized traces
  // (all heads ride -e^-t/tau identically for the first ~10 blocks) and sits
  // at correlation lag 0 -- it would drown the 0.3 %-scale wobble. Settle it
  // before sampling.
  for (int blk = 0; blk < 15; ++blk) {
    buf.clear();
    d.process(buf);
  }
  for (int blk = 0; blk < nBlocks; ++blk) {
    buf.clear();
    d.process(buf);
    t1.push_back((d.headReadPosSamp(0) - dSamp) / dSamp);
    t2.push_back((d.headReadPosSamp(1) / 1.9 - dSamp) / dSamp);
    t3.push_back((d.headReadPosSamp(2) / 2.75 - dSamp) / dSamp);
  }
  // The traces must differ at all (a triple-copy would be identical).
  double traceDiff = 0.0;
  for (size_t i = 0; i < t1.size(); ++i)
    traceDiff = std::max(traceDiff, std::fabs(t1[i] - t2[i]));
  EXPECT_GT(traceDiff, 1e-4) << "the heads copy one wobble (no phase offset)";

  // Cross-correlate H1 vs H2 / H1 vs H3 over block lags: the shared
  // (head-independent) terms sit at lag 0; the phase-offset sine peaks at
  // 1/3 and 2/3 of the wow cycle = 0.476 / 0.952 s = 22.3 / 44.7 blocks at
  // 1024 samples per block. The shared jitter/flutter terms are uncorrelated
  // at those lags, so the sine peak wins.
  auto bestLag = [](const std::vector<double>& a, const std::vector<double>& b,
                    int lo, int hi) {
    int best = lo;
    double bestCorr = -1e30;
    for (int lag = lo; lag <= hi && lag < (int)a.size(); ++lag) {
      double corr = 0.0;
      for (int i = lag; i < (int)a.size(); ++i)
        corr += a[i] * b[i - lag];
      if (corr > bestCorr) {
        bestCorr = corr;
        best = lag;
      }
    }
    return best;
  };
  const int lag12 = bestLag(t1, t2, 0, 60);
  const int lag13 = bestLag(t1, t3, 0, 60);
  std::printf("[EpTape] ensemble: H1-vs-H2 wobble lag %d blocks (exp ~22), "
              "H1-vs-H3 %d (exp ~45)\n", lag12, lag13);
  EXPECT_GE(lag12, 16) << "H2 does not lag H1 by the 1/3-cycle phase offset";
  EXPECT_LE(lag12, 30);
  EXPECT_GE(lag13, 36) << "H3 does not lag H1 by the 2/3-cycle phase offset";
  EXPECT_LE(lag13, 54);
}

TEST(EpTapeTest, SosModeIgnoresTheHeadToggles) {
  // The heads are the MAIN echo path's routing; the SoundOnSound loop stage
  // is separate (the TapeEcho precedent: heads do NOT alter the SOS loop).
  // The SOS wet is the loop read, so the head toggles must leave the output
  // bit-identical.
  EpTapeDSP d;
  d.prepare(kTestFs);
  EpTapeDSP::Params p = factory();
  p.mode = 2;
  p.delay = 0.3;
  p.age = 1.0;
  p.head1 = 1.0;
  p.head2 = 0.0;
  p.head3 = 0.0;
  d.setParams(p);
  d.reset();
  const int preroll = static_cast<int>(0.15 * kTestFs);
  std::vector<float> in;
  in.reserve(static_cast<size_t>(preroll + 512 + 4 * kBlock));
  in.insert(in.end(), static_cast<size_t>(preroll), 0.0f);
  const auto nz = makeNoise(512, 31, 0.3f);
  in.insert(in.end(), nz.begin(), nz.end());
  in.insert(in.end(), 4 * kBlock, 0.0f);

  const auto outA = render(d, in);
  p.head2 = 1.0;
  p.head3 = 1.0;
  d.setParams(p);
  d.reset();
  const auto outB = render(d, in);
  EXPECT_EQ(maxDiff(outA, outB), 0.0)
      << "the head toggles altered the SoundOnSound loop output";
}

TEST(EpTapeTest, MaxDelayWithAllHeadsStaysInsideTheRing) {
  // The prepare-time ring sizing law: the ring must hold H3's 2.75x read at
  // the MAX delay face (1500 ms -> ~4.15 s of read length) with wobble
  // margin -- no runtime growth, no wrap-around aliasing.
  EpTapeDSP d;
  d.prepare(kTestFs);
  EpTapeDSP::Params p = factory();
  p.delay = 1.0;  // the 1500 ms max face
  p.age = 1.0;
  p.sustain = 0.0;
  p.flutter = 0.0;
  p.head1 = 1.0;
  p.head2 = 1.0;
  p.head3 = 1.0;
  d.setParams(p);
  d.reset();
  const int h3Samp = static_cast<int>(d.derivedHeadDelaySamples(2));
  const int preroll = static_cast<int>(0.15 * kTestFs);
  const int burst = 512;
  std::vector<float> in;
  in.reserve(static_cast<size_t>(preroll + burst + h3Samp + kBlock));
  in.insert(in.end(), static_cast<size_t>(preroll), 0.0f);
  const auto nz = makeNoise(burst, 17, 0.3f);
  in.insert(in.end(), nz.begin(), nz.end());
  in.insert(in.end(), static_cast<size_t>(h3Samp + kBlock), 0.0f);
  const auto out = render(d, in);
  EXPECT_TRUE(allFinite(out));
  // The H3 onset lands at the full 2.75x distance (a wrapped/aliased ring
  // would pull the correlation peak somewhere else).
  const int lag3 = bestLagInRange(out, in, preroll + h3Samp, burst,
                                  h3Samp - kBlock, h3Samp + kBlock);
  std::printf("[EpTape] max-delay H3: onset %d (exp %d, err %+d)\n", lag3,
              h3Samp, lag3 - h3Samp);
  EXPECT_LE(std::abs(lag3 - h3Samp), kBlock);
}


// ---------------------------------------------------------------------------
// The head-count loop-gain law (the 2026-12 multi-head oscillation fix):
// the playback sum feeds the SHARED feedback path, so the unweighted head
// sum scaled the per-lap loop gain ~N x -- measured pre-fix at the FACTORY
// 30 % feedback: H1+H2 grew +6.5 dB over 12 s of sustained noise and
// H1+H2+H3 ran away to peak 4.26 with a -12.9 dB standing line at 445 Hz
// (the operator's "weird high pitched standing oscillation"); H1 alone was
// flat (the operator's clean control). The engine normalizes the sum that
// feeds the LOOP by the active-head count (headNorm_ = 1/N -- the
// feedback path only; the wet OUTPUT is the un-weighted sum), keeping the
// per-lap loop gain calibrated at ANY head count. These tests pin the
// post-fix physics: no growth, no narrow standing line, no runaway at the
// factory feedback in any head config. (The output-side level contract is
// pinned by HeadToggleLevelIsStableAndBounded.)
// ---------------------------------------------------------------------------
TEST(EpTapeTest, MultiHeadFeedbackStaysCalibratedAtFactoryFeedback) {
  struct Cfg { const char* name; double h1, h2, h3; };
  const Cfg cfgs[3] = { {"H1", 1, 0, 0}, {"H1H2", 1, 1, 0}, {"H1H2H3", 1, 1, 1} };
  const int frames = static_cast<int>(12.0 * kTestFs);
  // The factory-feedback spectral-line ceiling (dB, Hann-windowed Goertzel
  // power, full-scale sine = 0 dB): a sustained narrow standing oscillation
  // reads far above this; the post-fix noise floor's strongest grid line is
  // ~-60 dB. Pre-fix H1H2H3 read -12.9 dB at 445 Hz.
  constexpr double kFactoryLineCeilingDb = -35.0;

  for (const auto& c : cfgs) {
    EpTapeDSP d;
    d.prepare(kTestFs);
    EpTapeDSP::Params p = factory();  // the TRUE factory: feedback 30 %
    p.head1 = c.h1;
    p.head2 = c.h2;
    p.head3 = c.h3;
    d.setParams(p);
    d.reset();
    const auto in = makeNoise(frames, 4242, 0.2f);
    const auto out = render(d, in);
    ASSERT_TRUE(allFinite(out)) << c.name << " produced a non-finite render";
    EXPECT_LE(peakAbs(out), 8.001) << c.name << " breached the output safety clip";

    // (a) No per-window RMS growth: the steady tail must not build over the
    // render (a >unity loop at any head count grows every lap). Measured
    // post-fix: ~0.0 dB in every config; pre-fix H1H2 +2.5 dB and H1H2H3
    // +11.5 dB over these windows (and still climbing at 12 s).
    const double growDb = steadyRmsDb(out, 0.75, 1.0) - steadyRmsDb(out, 0.2, 0.4);
    std::printf("[EpTape] head-calib %s (fb 30%%): peak %.3f, tail-early growth "
                "%+.2f dB\n", c.name, peakAbs(out), growDb);
    EXPECT_LT(growDb, 1.0) << c.name << " grows per window at the factory feedback";

    // (b) No sustained narrow-band standing line in the tail (last 4 s):
    // the strongest log-spaced grid frequency must stay under the ceiling.
    const size_t tStart = static_cast<size_t>(8.0 * kTestFs);
    const size_t tLen = static_cast<size_t>(4.0 * kTestFs);
    double worstLineDb = -999.0;
    double worstLineHz = 0.0;
    for (int i = 0; i < 120; ++i) {
      const double f = 80.0 * std::pow(15000.0 / 80.0, static_cast<double>(i) / 119.0);
      const double lineDb = db(goertzelPower(out.data() + tStart, tLen, f));
      if (lineDb > worstLineDb) {
        worstLineDb = lineDb;
        worstLineHz = f;
      }
    }
    std::printf("[EpTape] head-calib %s: strongest tail line %.1f dB @ %.0f Hz "
                "(ceiling %.1f)\n", c.name, worstLineDb, worstLineHz,
                kFactoryLineCeilingDb);
    EXPECT_LT(worstLineDb, kFactoryLineCeilingDb)
        << c.name << " sustains a narrow standing oscillation at the factory "
           "feedback (the multi-head loop-gain regression)";
  }
}

// ---------------------------------------------------------------------------
// The head-toggle level law (the 2026-12 SPLIT-normalization re-spec):
// the wet OUTPUT is the un-weighted sum of the active heads (each head
// full-level), while only the FEEDBACK path keeps the 1/N divide (the
// oscillation fix). The operator contract: H1's FIRST REPEAT keeps its level
// when H2/H3 join (extra heads layer additively on top -- the TapeEcho
// precedent), and the total wet level is non-decreasing as heads are enabled
// (bounded by the saturation + the safety clip, never a runaway).
//   (a) the H1 first-repeat window level is tight across head counts (the
//       first echo lands before H2's 1.9x onset and H1's own 2x repeat);
//   (b) the steady wet RMS never DROPS when a head is added (direction pin)
//       and stays bounded (no runaway);
//   (c) the derivedHeadNorm() feedback seam still pins 1.0 / 0.5 / 1/3;
//   (d) max feedback + all heads never breaches the +-8 output safety clip.
// OLD (the normalization wave) pinned the opposite direction -- a monotone
// DOWN spread (the output was divided by N too); the split contract inverts
// it: additive output, normalized feedback. The H1-alone factory rendering
// stays bit-identical to the pre-heads engine (headNorm == 1.0 exactly).
// ---------------------------------------------------------------------------
TEST(EpTapeTest, HeadToggleLevelIsStableAndBounded) {
  EpTapeDSP d;
  d.prepare(kTestFs);
  const int frames = static_cast<int>(8.0 * kTestFs);
  const auto in = makeNoise(frames, 777, 0.2f);

  double level[3] = {0.0, 0.0, 0.0};
  double firstRepeat[3] = {0.0, 0.0, 0.0};
  const double norms[3] = {1.0, 0.5, 1.0 / 3.0};
  for (int heads = 1; heads <= 3; ++heads) {
    EpTapeDSP::Params p = factory();  // the TRUE factory: feedback 30 %
    p.head1 = heads >= 1 ? 1.0 : 0.0;
    p.head2 = heads >= 2 ? 1.0 : 0.0;
    p.head3 = heads >= 3 ? 1.0 : 0.0;
    d.setParams(p);
    EXPECT_DOUBLE_EQ(d.derivedHeadNorm(), norms[heads - 1])
        << "the head-count FEEDBACK normalization law moved";
    d.reset();
    const auto out = render(d, in);
    ASSERT_TRUE(allFinite(out));
    level[heads - 1] = steadyRmsDb(out, 0.75, 1.0);
    // The H1 FIRST-REPEAT window: [1.2 x delay, 1.8 x delay) -- the first
    // echo has landed (1.0x), H2's onset (1.9x) and H1's own 2x repeat have
    // NOT, and the feedback's second lap (which carries the head-sum
    // interaction) cannot have returned yet. This window IS H1's first
    // repeat at every head count.
    const int dSamp = static_cast<int>(d.derivedDelaySamples());
    const int wFrom = static_cast<int>(1.2 * dSamp);
    const int wTo = static_cast<int>(1.8 * dSamp);
    firstRepeat[heads - 1] = rmsDb(out.data() + wFrom, wTo - wFrom);
    std::printf("[EpTape] head toggle %d head(s): steady wet RMS %.2f dB, "
                "H1 first-repeat RMS %.2f dB\n",
                heads, level[heads - 1], firstRepeat[heads - 1]);
  }
  // (a) The FIRST REPEAT is the operator's acceptance surface: H1's echo
  // level must not move when H2/H3 join (tight tolerance -- the window is
  // pre-interaction, so the spread is float-level, not comb physics).
  const double firstSpread =
      std::max({std::fabs(firstRepeat[1] - firstRepeat[0]),
                std::fabs(firstRepeat[2] - firstRepeat[0])});
  std::printf("[EpTape] H1 first-repeat spread across head counts: %.3f dB "
              "(spec < 0.25)\n", firstSpread);
  EXPECT_LT(firstSpread, 0.25)
      << "H1's first repeat changed level when the extra heads joined";
  // (b) Additive direction: enabling a head never LOWERS the steady wet
  // level (the un-weighted output sums on top), and the total stays bounded
  // (no runaway: the additive ceiling for three uncorrelated-ish taps is
  // ~+10 dB; pin a generous +14 dB so a real regression still trips).
  EXPECT_GE(level[1], level[0] - 0.5) << "H2 dropped the wet level (not additive)";
  EXPECT_GE(level[2], level[1] - 0.5) << "H3 dropped the wet level (not additive)";
  const double upSpread = level[2] - level[0];
  std::printf("[EpTape] head-toggle additive spread: %+.2f dB (bounded < +14)\n",
              upSpread);
  EXPECT_LT(upSpread, 14.0) << "the head-toggle level spread is unbounded";
  // (d) Max feedback + all heads: the additive output is bounded by the
  // saturation + the engine safety clip -- never a runaway.
  EpTapeDSP::Params hot = factory();
  hot.sustain = 1.0;  // sus = 10 -> loopGain = 4 x recNorm
  hot.record = 1.0;
  hot.head1 = 1.0;
  hot.head2 = 1.0;
  hot.head3 = 1.0;
  d.setParams(hot);
  d.reset();
  const auto hotIn = makeNoise(frames, 31337, 0.2f);
  const auto hotOut = render(d, hotIn);
  EXPECT_TRUE(allFinite(hotOut)) << "max feedback + all heads ran away";
  std::printf("[EpTape] max-feedback all-heads peak: %.3f (engine clip 8.0)\n",
              peakAbs(hotOut));
  EXPECT_LE(peakAbs(hotOut), 8.0 + 1e-3)
      << "the output safety clip was breached at max feedback + all heads";
}

// ---------------------------------------------------------------------------
// The oscillation-audit seams + tail-line helper (the 2026-12 Dub/Cosmic
// retune measurement wave; the probe became the OscillationAuditBoundedAtFactory
// guard, and the seam doubles as its discriminator arm).
// ---------------------------------------------------------------------------
struct EpTapeLoopSweep {
  static void setGain(EpTapeDSP& d, double v) { d.testLoopGainScale_ = v; }
  static void setLp(EpTapeDSP& d, double hz) { d.testLoopLpHz_ = hz; }
};

namespace {
// The strongest log-spaced grid line (dB) in `out[tStartS, tStartS+tLenS)`.
struct TailLine { double db; double hz; };
TailLine strongestTailLine(const std::vector<float>& out, double tStartS, double tLenS) {
  const size_t tStart = static_cast<size_t>(tStartS * kTestFs);
  const size_t tLen = static_cast<size_t>(tLenS * kTestFs);
  TailLine best{-999.0, 0.0};
  for (int i = 0; i < 120; ++i) {
    const double f = 80.0 * std::pow(15000.0 / 80.0, static_cast<double>(i) / 119.0);
    const double lineDb = db(goertzelPower(out.data() + tStart, tLen, f));
    if (lineDb > best.db) { best.db = lineDb; best.hz = f; }
  }
  return best;
}
}  // namespace

TEST(EpTapeTest, OscillationAuditBoundedAtFactory) {
  EpTapeDSP d;
  d.prepare(kTestFs);

  // (a) The factory-30 % state, every mode: a 12 s noise render whose tail
  // (last 25 % vs the first 25 %) must not grow past 3 dB and whose strongest
  // tail line must stay under -45 dB -- no self-oscillation at or near the
  // factory Feedback. Measured post-retune envelope: <= +1.00 dB growth and
  // <= -55.9 dB line per mode (the pre-retune Dub was +24.3 dB growth with a
  // -26.4 dB standing line at 981 Hz).
  const int frames12 = static_cast<int>(12.0 * kTestFs);
  const auto noiseIn = makeNoise(frames12, 4242, 0.2f);
  for (int mode = 0; mode < EpTapeDSP::kNumModes; ++mode) {
    EpTapeDSP::Params p = factory();
    p.mode = mode;
    d.setParams(p);
    d.reset();
    const auto out = render(d, noiseIn);
    EXPECT_TRUE(allFinite(out)) << "mode " << mode << " went non-finite at factory feedback";
    const double grow = steadyRmsDb(out, 0.75, 1.0) - steadyRmsDb(out, 0.0, 0.25);
    const TailLine tl = strongestTailLine(out, 8.0, 4.0);
    std::printf("[EpTape] oscillation audit mode %d (%s): grow %+.2f dB, tail line "
                "%.1f dB @ %.0f Hz, peak %.3f\n",
                mode, EpTapeDSP::modeName(mode), grow, tl.db, tl.hz, peakAbs(out));
    EXPECT_LT(grow, 3.0) << "mode " << mode << " grows at the factory 30 % feedback";
    EXPECT_LT(tl.db, -45.0) << "mode " << mode << " sustains a standing line at factory";
    EXPECT_LT(peakAbs(out), 1.0) << "mode " << mode << " left the factory level envelope";
  }

  // (b) The retuned high-loop-gain character modes stay quiet through the 45 %
  // face, below the 50 % house edge (the face where the legacy Echo resonance
  // law starts to build). Measured: Dub +0.10 dB / -45.8 dB line, Cosmic
  // +0.70 dB / -50.5 dB line.
  const int frames10 = static_cast<int>(10.0 * kTestFs);
  const auto noise10 = makeNoise(frames10, 4242, 0.2f);
  for (int mode : {7, 8}) {
    EpTapeDSP::Params p = factory();
    p.mode = mode;
    p.sustain = 0.45;
    d.setParams(p);
    d.reset();
    const auto out = render(d, noise10);
    const double grow = steadyRmsDb(out, 0.75, 1.0) - steadyRmsDb(out, 0.2, 0.4);
    const TailLine tl = strongestTailLine(out, 6.0, 4.0);
    std::printf("[EpTape] 45 %% face mode %d (%s): grow %+.2f dB, tail line %.1f dB @ %.0f Hz\n",
                mode, EpTapeDSP::modeName(mode), grow, tl.db, tl.hz);
    EXPECT_LT(grow, 1.5) << "mode " << mode << " grows at the 45 % face (the retune regressed)";
    EXPECT_LT(tl.db, -40.0) << "mode " << mode << " sustains a line at the 45 % face";
  }

  // (c) The discriminator: the PRE-retune Dub law (loop-gain scalar 2.2, no
  // in-loop loss -- the constants the 2026-12 audit replaced) DOES escape in
  // the same window, proving arm (a) has teeth against a constants regression.
  {
    EpTapeDSP::Params p = factory();
    p.mode = 7;
    EpTapeLoopSweep::setGain(d, 2.2);
    EpTapeLoopSweep::setLp(d, 0.0);
    d.setParams(p);
    d.reset();
    const auto out = render(d, noiseIn);
    const double grow = steadyRmsDb(out, 0.75, 1.0) - steadyRmsDb(out, 0.0, 0.25);
    std::printf("[EpTape] discriminator pre-retune Dub (2.2 / no-LP): grow %+.2f dB\n", grow);
    EXPECT_GT(grow, 6.0)
        << "the pre-retune Dub law no longer escapes -- the audit gate lost its bite";
    // Restore the inert defaults (the guard tests below read the table laws).
    EpTapeLoopSweep::setGain(d, 0.0);
    EpTapeLoopSweep::setLp(d, -1.0);
  }

  // (d) The Punch onset pin (the 9th mode): the 45 % face -- below the 50 %
  // house edge -- stays bounded with no standing line, while the legacy Echo
  // at the SAME face is the documented build-up reference (measured
  // 2026-12-20: Echo +18.77 dB growth / a -21.7 dB standing line at 981 Hz;
  // Punch +2.52 dB / -50.8 dB). Punch's onset therefore rides the house ~50 %
  // edge (the face sweep: +0.51 dB at 30 %, +0.67 dB at 40 %, +2.52 dB at
  // 45 %, +28.0 dB at 50 % -- the build-up itself is the feedback FEATURE,
  // bounded by the engine safety clip), and the factory 30 % stays quiet
  // (arm (a)).
  {
    EpTapeDSP::Params p = factory();
    p.mode = 9;
    p.sustain = 0.45;
    d.setParams(p);
    d.reset();
    const auto out = render(d, noise10);
    const double grow = steadyRmsDb(out, 0.75, 1.0) - steadyRmsDb(out, 0.2, 0.4);
    const TailLine tl = strongestTailLine(out, 6.0, 4.0);
    std::printf("[EpTape] 45 %% face mode 9 (Punch): grow %+.2f dB, tail line "
                "%.1f dB @ %.0f Hz (Echo reference: +18.77 dB / -21.7 dB)\n",
                grow, tl.db, tl.hz);
    EXPECT_TRUE(allFinite(out));
    EXPECT_LT(grow, 6.0) << "Punch oscillates below the 50 % house edge";
    EXPECT_LT(tl.db, -40.0) << "Punch sustains a standing line at the 45 % face";
  }
}
