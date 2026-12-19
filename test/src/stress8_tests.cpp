// Stress8DSP (EffectKind::Stress8): a stereo compressor with a trimmed,
// driven input stage, an always-on soft clipper, a feedforward level
// detector, a tunable audio-path HPF, three selectable saturation characters
// and a three-band post EQ. These tests drive the engine directly (the chain
// path is covered by the sweep / gate suites): prepare + choice clamping, the
// input-side laws (the 2026-12 input redesign: the In trim centres on
// 0 dB, the Gain drive inserts at +14 dB as a NORMALIZED operating point --
// the defaults render unity), the THRESHOLD knob's knee placement, the 1:1
// compression bypass, gain reduction above the threshold in every ratio, the
// HPF knob's attenuation + click-free on/off, the post EQ's band shaping +
// flat true bypass, the audio-character axis, the Dist characters' harmonic
// contract (Dist 2 even-order dominant, Dist 3 odd-order dominant, the modes
// level-matched), the dual-stage program-dependent release
// of the 10:1 character, the ALWAYS-linked stereo shared gain, the
// oversampled Dist characters' boundedness, the Dist 2 DC blocker, the
// chunking contract, and the non-finite detector-sample guard.

#include "Stress8DSP.h"
#include "Stress8Ranges.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace {

// The engine runs at the chain's base rate in these tests (kFs from
// test_helpers.h). kBlock stays under the engine's kChunkSamples so the main
// tests exercise the plain per-sample path; ChunkingIsInvariant varies it.
constexpr double kTestFs = kFs;
constexpr int kBlock = 1024;

// Push a mono signal identically into both channels, process in blockSize
// chunks, and return channel 0.
std::vector<float> render(Stress8DSP& d, const std::vector<float>& in,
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

struct StereoRender {
  std::vector<float> l, r;
};

StereoRender renderStereo(Stress8DSP& d, const std::vector<float>& inL,
                          const std::vector<float>& inR) {
  juce::AudioBuffer<float> buf(2, kBlock);
  StereoRender out;
  out.l.reserve(inL.size());
  out.r.reserve(inR.size());
  for (size_t off = 0; off < inL.size(); off += static_cast<size_t>(kBlock)) {
    const int n = static_cast<int>(std::min<size_t>(kBlock, inL.size() - off));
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

float peak(const std::vector<float>& v, size_t from = 0) {
  float p = 0.0f;
  for (size_t i = from; i < v.size(); ++i)
    p = std::max(p, std::abs(v[i]));
  return p;
}

// The settled-tail peak: skips the SmoothBand glide-in window (the 0.02 s
// one-pole needs ~8.5 time constants; 8 blocks of kBlock covers it with
// margin), so band-shape assertions measure the settled filter, not the
// dry first samples.
float tailPeak(const std::vector<float>& v) { return peak(v, 8 * kBlock); }

// A whole number of kBlock-sized sine blocks (so renders never end on a stub).
std::vector<float> sineBlocks(int blocks, double freq = 440.0, float amp = 0.5f) {
  return makeSine(blocks * kBlock, freq, amp, kTestFs);
}

// Sine + noise: the sine loads the gain law, the noise exercises the detector
// on broadband material (the studio-compressor suite's probe signal).
std::vector<float> stressSignal(int blocks = 24) {
  const int n = blocks * kBlock;
  auto sine = makeSine(n, 440.0, 0.5f, kTestFs);
  auto noise = makeNoise(n, 0x5EEDu, 0.25f);
  for (size_t i = 0; i < sine.size(); ++i)
    sine[i] += noise[i];
  return sine;
}

Stress8DSP::Params baseParams() { return Stress8DSP::Params{}; }

} // namespace

// ---------------------------------------------------------------------------
// Prepare arms the engine; idle meters are sane; out-of-range choices clamp.
// ---------------------------------------------------------------------------
TEST(Stress8Test, PrepareArmsAndClampsChoices) {
  Stress8DSP d;
  EXPECT_FALSE(d.ready());
  EXPECT_EQ(d.latencySamples(), 0); // not prepared -> no reported latency

  d.prepare(kTestFs);
  EXPECT_TRUE(d.ready());
  // Idle meters straight after prepare/reset: GR at idle (0), levels at floor.
  EXPECT_FLOAT_EQ(d.gainReductionDb(), 0.0f);
  EXPECT_FLOAT_EQ(d.inputLevelDb(), -60.0f);
  EXPECT_FLOAT_EQ(d.outputLevelDb(), -60.0f);

  // Out-of-range choice ints clamp into the valid axes.
  Stress8DSP::Params p = baseParams();
  p.ratio = 99;
  p.detectorMode = 99;
  p.audioMode = 99;
  p.dynamicsMode = 99;
  d.setParams(p);
  EXPECT_EQ(d.params().ratio, Stress8DSP::kNumRatios - 1);
  EXPECT_EQ(d.params().detectorMode, Stress8DSP::kNumDetectorModes - 1);
  EXPECT_EQ(d.params().audioMode, Stress8DSP::kNumAudioModes - 1);
  EXPECT_EQ(d.params().dynamicsMode, Stress8DSP::kNumDynamicsModes - 1);

  // Negative faces clamp too (setParams keeps the faces as given; the mapping
  // helpers clamp internally, but the engine must still run cleanly).
  p.ratio = -5;
  p.detectorMode = -1;
  p.audioMode = -3;
  p.dynamicsMode = -2;
  d.setParams(p);
  EXPECT_EQ(d.params().ratio, 0);
  EXPECT_EQ(d.params().detectorMode, 0);
  EXPECT_EQ(d.params().audioMode, 0);
  EXPECT_EQ(d.params().dynamicsMode, 0);

  // Name tables cover every axis index with a non-empty label.
  for (int i = 0; i < Stress8DSP::kNumRatios; ++i) {
    const char* nm = Stress8DSP::ratioName(i);
    ASSERT_NE(nm, nullptr) << "ratio " << i;
    EXPECT_NE(nm[0], '\0') << "ratio " << i;
  }
  for (int i = 0; i < Stress8DSP::kNumDetectorModes; ++i) {
    const char* nm = Stress8DSP::detectorModeName(i);
    ASSERT_NE(nm, nullptr) << "det " << i;
    EXPECT_NE(nm[0], '\0') << "det " << i;
  }
  for (int i = 0; i < Stress8DSP::kNumAudioModes; ++i) {
    const char* nm = Stress8DSP::audioModeName(i);
    ASSERT_NE(nm, nullptr) << "audio " << i;
    EXPECT_NE(nm[0], '\0') << "audio " << i;
  }
  for (int i = 0; i < Stress8DSP::kNumDynamicsModes; ++i) {
    const char* nm = Stress8DSP::dynamicsModeName(i);
    ASSERT_NE(nm, nullptr) << "dyn " << i;
    EXPECT_NE(nm[0], '\0') << "dyn " << i;
  }
}

// ---------------------------------------------------------------------------
// The shaped colors add the oversampler's latency; Clean does not. The HPF
// knob and the post EQ are latency-free biquads: they never add latency.
// ---------------------------------------------------------------------------
TEST(Stress8Test, LatencyOnlyInShapedCharacters) {
  Stress8DSP clean, dist2, dist3, grit, xfmr, classA, filtered;
  clean.prepare(kTestFs);
  dist2.prepare(kTestFs);
  dist3.prepare(kTestFs);
  grit.prepare(kTestFs);
  xfmr.prepare(kTestFs);
  classA.prepare(kTestFs);
  filtered.prepare(kTestFs);

  Stress8DSP::Params p = baseParams();
  p.audioMode = 0; // Clean
  clean.setParams(p);
  p.audioMode = 1; // Dist 2
  dist2.setParams(p);
  p.audioMode = 2; // Dist 3
  dist3.setParams(p);
  p.audioMode = 3; // Grit
  grit.setParams(p);
  p.audioMode = 4; // Transformer
  xfmr.setParams(p);
  p.audioMode = 5; // Class A
  classA.setParams(p);
  // HPF + all three EQ bands live, still on the Clean character.
  p.audioMode = 0;
  p.hpf = 0.6;
  p.eqLowGain = 0.8;
  p.eqMidGain = 0.2;
  p.eqHighGain = 1.0;
  filtered.setParams(p);

  EXPECT_EQ(clean.latencySamples(), 0);
  EXPECT_EQ(filtered.latencySamples(), 0);
  EXPECT_GT(dist2.latencySamples(), 0);
  EXPECT_GT(dist3.latencySamples(), 0);
  EXPECT_GT(grit.latencySamples(), 0);
  EXPECT_GT(xfmr.latencySamples(), 0);
  EXPECT_GT(classA.latencySamples(), 0);
  // Every shaped color shares the same oversampler, hence the same latency.
  EXPECT_EQ(dist2.latencySamples(), dist3.latencySamples());
  EXPECT_EQ(dist2.latencySamples(), grit.latencySamples());
  EXPECT_EQ(dist2.latencySamples(), xfmr.latencySamples());
  EXPECT_EQ(dist2.latencySamples(), classA.latencySamples());
}

// ---------------------------------------------------------------------------
// The two header mode axes: six named COLOR characters (every index >= 1
// engages the oversampled saturation stage) and five named DYNAMICS laws
// (Feed = the classic feedforward computer).
// ---------------------------------------------------------------------------
TEST(Stress8Test, ColorAndDynamicsAxesAreNamedModes) {
  EXPECT_EQ(Stress8DSP::kNumAudioModes, 6);
  EXPECT_STREQ(Stress8DSP::audioModeName(0), "Clean");
  EXPECT_STREQ(Stress8DSP::audioModeName(1), "Dist 2");
  EXPECT_STREQ(Stress8DSP::audioModeName(2), "Dist 3");
  EXPECT_STREQ(Stress8DSP::audioModeName(3), "Grit");
  EXPECT_STREQ(Stress8DSP::audioModeName(4), "Transformer");
  EXPECT_STREQ(Stress8DSP::audioModeName(5), "Class A");
  // Out-of-range indices clamp onto the ends.
  EXPECT_STREQ(Stress8DSP::audioModeName(-1), "Clean");
  EXPECT_STREQ(Stress8DSP::audioModeName(9), "Class A");
  EXPECT_FALSE(stress8::s8AudioModeIsShaped(0));
  for (int m = 1; m <= 5; ++m)
    EXPECT_TRUE(stress8::s8AudioModeIsShaped(m)) << "color " << m;

  EXPECT_EQ(Stress8DSP::kNumDynamicsModes, 5);
  EXPECT_STREQ(Stress8DSP::dynamicsModeName(0), "Feed");
  EXPECT_STREQ(Stress8DSP::dynamicsModeName(1), "FET");
  EXPECT_STREQ(Stress8DSP::dynamicsModeName(2), "Program");
  EXPECT_STREQ(Stress8DSP::dynamicsModeName(3), "Lift");
  EXPECT_STREQ(Stress8DSP::dynamicsModeName(4), "AtMod");
  EXPECT_STREQ(Stress8DSP::dynamicsModeName(-1), "Feed");
  EXPECT_STREQ(Stress8DSP::dynamicsModeName(9), "AtMod");
  EXPECT_TRUE(stress8::s8DynamicsModeIsFeed(0));
  EXPECT_FALSE(stress8::s8DynamicsModeIsFeed(1));

  // The detector axis: eight detents, the original four first (save order).
  EXPECT_EQ(Stress8DSP::kNumDetectorModes, 8);
  EXPECT_STREQ(Stress8DSP::detectorModeName(0), "Clean");
  EXPECT_STREQ(Stress8DSP::detectorModeName(1), "SC HPF 100Hz");
  EXPECT_STREQ(Stress8DSP::detectorModeName(2), "Band Emph 6kHz");
  EXPECT_STREQ(Stress8DSP::detectorModeName(3), "Both");
  EXPECT_STREQ(Stress8DSP::detectorModeName(4), "SC LPF");
  EXPECT_STREQ(Stress8DSP::detectorModeName(5), "RMS");
  EXPECT_STREQ(Stress8DSP::detectorModeName(6), "M/S");
  EXPECT_STREQ(Stress8DSP::detectorModeName(7), "Feedback");
  EXPECT_TRUE(stress8::s8DetectorModeUsesLpf(4));
  EXPECT_FALSE(stress8::s8DetectorModeUsesLpf(3));
  EXPECT_TRUE(stress8::s8DetectorModeIsRms(5));
  EXPECT_TRUE(stress8::s8DetectorModeIsMs(6));
  EXPECT_TRUE(stress8::s8DetectorModeIsFeedback(7));
}

// ---------------------------------------------------------------------------
// The 2026-12 input redesign's contract: the In TRIM centres on 0 dB
// (-24..+24 dB) and is applied FIRST; the Gain DRIVE runs 0..+30 dB and
// inserts at +14 dB as the engine's nominal operating point -- the audio
// path is normalized by the drive's small-signal gain, so loudness at
// defaults IS unity. Pinned: the -24 trim attenuates ~24 dB; the drive at
// its 0 dB face is unity into the (small-signal-transparent) clipper; the
// factory drive renders unity too (the loudness regression).
// ---------------------------------------------------------------------------
TEST(Stress8Test, InputTrimAndGainDriveLaws) {
  // Laws: the trim is -24..+24 with 0 dB at the centre; the drive 0..+30.
  EXPECT_DOUBLE_EQ(stress8::s8InputTrimDb(0.0), -24.0);
  EXPECT_DOUBLE_EQ(stress8::s8InputTrimDb(0.5), 0.0);
  EXPECT_DOUBLE_EQ(stress8::s8InputTrimDb(1.0), 24.0);
  EXPECT_DOUBLE_EQ(stress8::s8InputGainDb(0.0), 0.0);
  EXPECT_DOUBLE_EQ(stress8::s8InputGainDb(1.0), 30.0);
  // Factory defaults: trim centred, drive +14 dB; the rest unchanged.
  EXPECT_FLOAT_EQ(baseParams().inputTrim, 0.5f);
  EXPECT_FLOAT_EQ(baseParams().inputGain,
                  static_cast<float>(stress8::kS8GainDefaultFace));
  EXPECT_DOUBLE_EQ(stress8::s8InputGainDb(baseParams().inputGain), 14.0);
  EXPECT_DOUBLE_EQ(stress8::s8OutputGainDb(0.5), 0.0);
  EXPECT_NEAR(stress8::s8ThresholdDb(baseParams().threshold), -18.0, 1e-9);

  const auto in = sineBlocks(14, 440.0, 0.05f);
  auto rms = [](const std::vector<float>& v, size_t from) {
    double sum = 0.0;
    for (size_t i = from; i < v.size(); ++i)
      sum += static_cast<double>(v[i]) * v[i];
    return std::sqrt(sum / static_cast<double>(v.size() - from));
  };
  // 1:1 isolates the input side from the gain law; 0 dB makeup keeps the
  // measurement on the trim + drive alone.
  auto renderAt = [&](double trimFace, double gainFace) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.ratio = 0;
    p.inputTrim = trimFace;
    p.inputGain = gainFace;
    p.outputGain = 0.5;
    d.setParams(p);
    const auto out = render(d, in);
    EXPECT_EQ(out.size(), in.size());  // EXPECT (not ASSERT): the lambda returns a value
    return rms(out, kBlock) / rms(in, kBlock);
  };

  // The -24 dB trim attenuates ~24 dB (10^(-24/20) ~ 0.0631; the clipper is
  // linear at this level).
  EXPECT_NEAR(renderAt(0.0, 0.0), 0.0631, 0.01);
  // The +24 dB trim drives up hard; the clipper pulls the ideal x15.85 down
  // a little (the 0.05 signal lands at ~0.79 pre-clip).
  const double upRatio = renderAt(1.0, 0.0);
  EXPECT_GT(upRatio, 12.0) << "trim +24 dB: x" << upRatio;
  EXPECT_LT(upRatio, 16.5) << "trim +24 dB: x" << upRatio;
  // The drive at its 0 dB face is unity-ish: the quiet signal rides through
  // the transparent clipper at ~its input level (the audio-path
  // normalization is 1 at this face, so a 0 dB drive is untouched).
  EXPECT_NEAR(renderAt(0.5, 0.0), 1.0, 0.05);
  // UNITY AT DEFAULTS (the loudness regression): the +14 dB factory drive is
  // an operating point, not a level lift -- the audio path divides the
  // drive's small-signal gain out (driveNorm), so the quiet signal renders
  // unity (Out = 0 dB is true 0 dB). Within +/-0.5 dB.
  const double factoryRatio = renderAt(0.5, stress8::kS8GainDefaultFace);
  const double factoryDb = 20.0 * std::log10(factoryRatio);
  EXPECT_NEAR(factoryDb, 0.0, 0.5)
      << "defaults loudness: " << factoryDb << " dB (ratio x" << factoryRatio
      << ")";
}

// ---------------------------------------------------------------------------
// 1:1 is a compression bypass: the gain law never engages, so the GR meter
// stays at idle even with the input driven hard. The saturation path is
// untouched (the signal still passes).
// ---------------------------------------------------------------------------
TEST(Stress8Test, RatioOneBypassesCompression) {
  const auto in = sineBlocks(14);
  Stress8DSP d;
  d.prepare(kTestFs);
  Stress8DSP::Params p = baseParams();
  p.ratio = 0;          // 1:1
  p.inputGain = 1.0;    // max drive — would compress hard at any ratio > 1
  p.attack = 0.0;
  p.release = 0.5;
  p.outputGain = 0.5;   // 0 dB makeup
  d.setParams(p);

  const auto out = render(d, in);
  ASSERT_EQ(out.size(), in.size());
  // No gain reduction at 1:1, no matter how hard it is driven.
  EXPECT_GT(d.gainReductionDb(), -0.01);
  // The signal still gets through (the clipper / makeup path is live). The
  // engine normalizes the audio path by the drive's small-signal gain, so at
  // max drive (+30 dB) the output rides at ~1/31.6 of the clipper's ceiling
  // (~0.03) -- present, not muted.
  EXPECT_GT(peak(out), 0.02f);
  for (float s : out)
    ASSERT_TRUE(std::isfinite(s));
}

// ---------------------------------------------------------------------------
// Above the threshold, every ratio produces measurable gain reduction, and the
// deepest ratio (NUKE) pulls the hardest.
// ---------------------------------------------------------------------------
TEST(Stress8Test, CompressionAboveThresholdInEveryRatio) {
  const auto in = sineBlocks(14);
  float prevGr = 0.0f; // tracks the shallowest reduction seen so far
  for (int ratio = 1; ratio < Stress8DSP::kNumRatios; ++ratio) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.ratio = ratio;
    p.inputGain = 1.0; // drive well above the default -18 dBFS threshold
    p.attack = 0.0;
    p.release = 0.5;
    p.outputGain = 0.5;
    d.setParams(p);

    render(d, in);
    const float gr = d.gainReductionDb();
    EXPECT_LT(gr, -1.0f) << "ratio index " << ratio << " ("
                         << Stress8DSP::ratioName(ratio) << ") GR=" << gr;
    // Deeper ratios reduce at least as hard as the one before (NUKE deepest).
    if (ratio > 1)
      EXPECT_LE(gr, prevGr + 0.01f) << "ratio " << ratio << " GR=" << gr
                                    << " shallower than previous " << prevGr;
    prevGr = std::min(prevGr, gr);
  }
}

// ---------------------------------------------------------------------------
// The THRESHOLD knob moves the knee: with the detector parked at ~0 dBFS (the
// clipper's asymptote under +30 dB drive), a -40 dBFS set point compresses
// far harder than the -18 dBFS default, which in turn compresses far harder
// than a 0 dBFS set point (the detector sits inside the knee there).
// ---------------------------------------------------------------------------
TEST(Stress8Test, ThresholdKnobMovesTheKnee) {
  const auto in = sineBlocks(14); // 0.5 amp, +30 dB drive -> clipped ~0 dBFS
  auto runAt = [&](double thresholdFace) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.ratio = 3;         // 4:1
    p.inputGain = 1.0;   // +30 dB drive: the clipper parks the detector ~0 dBFS
    p.attack = 0.0;
    p.release = 0.5;
    p.outputGain = 0.5;
    p.threshold = thresholdFace;
    d.setParams(p);
    render(d, in);
    return d.gainReductionDb();
  };

  const float grDeep = runAt(0.0);    // -40 dBFS: everything is above the knee
  const float grMid = runAt(0.55);    // -18 dBFS (the default face)
  const float grShallow = runAt(1.0); // 0 dBFS: the detector sits in the knee

  EXPECT_LT(grDeep, -20.0f) << "GR at the -40 dBFS set point: " << grDeep;
  EXPECT_LT(grMid, -8.0f) << "GR at the -18 dBFS set point: " << grMid;
  EXPECT_GT(grMid, grDeep) << "the higher set point must reduce less";
  EXPECT_GT(grShallow, grMid) << "the 0 dBFS set point must reduce least";
  EXPECT_GT(grShallow, -5.0f) << "GR at the 0 dBFS set point: " << grShallow;
}

// ---------------------------------------------------------------------------
// Below the threshold the detector never engages: no gain reduction even at a
// high ratio. (The THR knob sets the knee; at unity drive a quiet signal stays
// below it.)
// ---------------------------------------------------------------------------
TEST(Stress8Test, NoCompressionBelowThreshold) {
  const auto in = sineBlocks(14, 440.0, 0.05f); // quiet
  Stress8DSP d;
  d.prepare(kTestFs);
  Stress8DSP::Params p = baseParams();
  p.ratio = 7;         // NUKE
  p.inputGain = 0.0;   // unity drive — the quiet signal stays below threshold
  p.attack = 0.0;
  p.release = 0.5;
  p.outputGain = 0.5;
  d.setParams(p);

  render(d, in);
  EXPECT_GT(d.gainReductionDb(), -0.5f);
}

// ---------------------------------------------------------------------------
// The audio-path HPF knob: face 0 is OFF (a dry, latency-free pass-through);
// any higher face maps logarithmically onto 20..500 Hz. At the 500 Hz top face
// a 100 Hz tone is strongly attenuated while 4 kHz rides through; flipping the
// face mid-stream glides (click-free), never steps.
// ---------------------------------------------------------------------------
TEST(Stress8Test, HpfKnobAttenuatesLowsAndIsClickless) {
  // Law sanity: face 0 = Off; the top face = 500 Hz; the inverse round-trips;
  // anything at/below 20 Hz parks on Off.
  EXPECT_DOUBLE_EQ(stress8::s8HpfHz(0.0), 0.0);
  EXPECT_DOUBLE_EQ(stress8::s8HpfHz(1.0), 500.0);
  EXPECT_NEAR(stress8::s8HpfFace(stress8::s8HpfHz(0.42)), 0.42, 1e-9);
  EXPECT_DOUBLE_EQ(stress8::s8HpfFace(10.0), 0.0);

  const auto low = sineBlocks(14, 100.0, 0.05f);
  const auto high = sineBlocks(14, 4000.0, 0.05f);

  auto runWithHpf = [&](const std::vector<float>& in, double face) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.ratio = 0;      // 1:1: isolate the HPF from the gain law
    p.inputGain = 0.0; // 0 dB drive: the level assertions read the HPF alone
    p.hpf = face;
    d.setParams(p);
    return render(d, in);
  };

  const auto off = runWithHpf(low, 0.0);
  const auto on = runWithHpf(low, 1.0);
  // Off is the dry path: the quiet signal rides through at ~unity.
  EXPECT_NEAR(tailPeak(off), 0.05f, 0.005f);
  // 100 Hz sits well below the 500 Hz knee: strongly attenuated once the
  // band has glided in (the tail measurement skips the glide window).
  EXPECT_LT(tailPeak(on), 0.3f * tailPeak(off));
  // 4 kHz rides through the 500 Hz HPF essentially untouched.
  const auto offHi = runWithHpf(high, 0.0);
  const auto onHi = runWithHpf(high, 1.0);
  EXPECT_NEAR(tailPeak(onHi), tailPeak(offHi), 0.15f * tailPeak(offHi));

  // Click-free on/off: flipping the face mid-stream must not step the output
  // (a clean 100 Hz sine at amp 0.05 steps by ~0.0007/sample; a hard switch
  // would step by a large fraction of the signal).
  {
    const auto sig = sineBlocks(20, 100.0, 0.05f);
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.ratio = 0;
    p.inputGain = 0.0;  // 0 dB drive: the click floor scales with the signal
    d.setParams(p);
    juce::AudioBuffer<float> buf(2, kBlock);
    float maxJump = 0.0f;
    float prev = 0.0f;
    for (size_t off = 0; off < sig.size(); off += static_cast<size_t>(kBlock)) {
      const int block = static_cast<int>(off / kBlock);
      if (block == 8) {
        p.hpf = 1.0;
        d.setParams(p); // Off -> On
      }
      if (block == 14) {
        p.hpf = 0.0;
        d.setParams(p); // On -> Off
      }
      const int n = static_cast<int>(
          std::min<size_t>(kBlock, sig.size() - off));
      buf.clear();
      for (int i = 0; i < n; ++i) {
        buf.setSample(0, i, sig[off + static_cast<size_t>(i)]);
        buf.setSample(1, i, sig[off + static_cast<size_t>(i)]);
      }
      d.process(buf);
      for (int i = 0; i < n; ++i) {
        const float s = buf.getSample(0, i);
        maxJump = std::max(maxJump, std::abs(s - prev));
        prev = s;
      }
    }
    EXPECT_LT(maxJump, 0.01f) << "HPF on/off click: max jump " << maxJump;
  }
}

// ---------------------------------------------------------------------------
// The post EQ: low shelf / mid peak / high shelf around the StudioComp numbers
// (100 Hz / 1 kHz Q 1 / 8 kHz, +/-12 dB). Each band shapes its own corner;
// the flat (centre-face) EQ is a true bypass — the quiet signal rides through
// at ~unity; band switches glide (click-free), never step.
// ---------------------------------------------------------------------------
TEST(Stress8Test, EqBandsShapeAndTrueBypassWhenFlat) {
  const auto at60 = sineBlocks(14, 60.0, 0.1f);
  const auto at440 = sineBlocks(14, 440.0, 0.1f);
  const auto at1k = sineBlocks(14, 1000.0, 0.1f);
  const auto at12k = sineBlocks(14, 12000.0, 0.1f);

  auto runEq = [&](const std::vector<float>& in, double lowG, double midG,
                   double highG) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.ratio = 0; // 1:1: isolate the EQ from the gain law
    p.inputGain = 0.0; // 0 dB drive: the level assertions read the EQ alone
    p.eqLowGain = lowG;
    p.eqMidGain = midG;
    p.eqHighGain = highG;
    d.setParams(p);
    return render(d, in);
  };

  // Flat (all centre faces) is the true bypass: ~unity pass-through.
  const auto flat440 = runEq(at440, 0.5, 0.5, 0.5);
  EXPECT_NEAR(peak(flat440), 0.1f, 0.008f);

  // Low shelf: +12 lifts 60 Hz, -12 cuts it (corner ~100 Hz), and the shelf
  // leaves the mid band alone. Settled-tail measurements (the band glides in
  // over the first ~0.2 s of each render).
  const auto flat60 = runEq(at60, 0.5, 0.5, 0.5);
  EXPECT_GT(tailPeak(runEq(at60, 1.0, 0.5, 0.5)), 1.5f * tailPeak(flat60));
  EXPECT_LT(tailPeak(runEq(at60, 0.0, 0.5, 0.5)), 0.6f * tailPeak(flat60));
  EXPECT_NEAR(tailPeak(runEq(at440, 1.0, 0.5, 0.5)), tailPeak(flat440),
              0.25f * tailPeak(flat440));

  // Mid peak: +12 at 1 kHz (the default corner) lifts a 1 kHz tone ~4x.
  const auto flat1k = runEq(at1k, 0.5, 0.5, 0.5);
  EXPECT_GT(tailPeak(runEq(at1k, 0.5, 1.0, 0.5)), 2.0f * tailPeak(flat1k));

  // High shelf: +12 at 8 kHz lifts 12 kHz; -12 cuts it.
  const auto flat12k = runEq(at12k, 0.5, 0.5, 0.5);
  EXPECT_GT(tailPeak(runEq(at12k, 0.5, 0.5, 1.0)), 1.5f * tailPeak(flat12k));
  EXPECT_LT(tailPeak(runEq(at12k, 0.5, 0.5, 0.0)), 0.6f * tailPeak(flat12k));

  // Click-free band switch: flipping the mid gain mid-stream glides. The
  // boosted 1 kHz tone's own max sample step is ~0.05; a hard switch would
  // step by a large fraction of the signal.
  {
    const auto sig = sineBlocks(20, 1000.0, 0.1f);
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.ratio = 0;
    p.inputGain = 0.0;  // 0 dB drive: the click floor scales with the signal
    d.setParams(p);
    juce::AudioBuffer<float> buf(2, kBlock);
    float maxJump = 0.0f;
    float prev = 0.0f;
    for (size_t off = 0; off < sig.size(); off += static_cast<size_t>(kBlock)) {
      const int block = static_cast<int>(off / kBlock);
      if (block == 8) {
        p.eqMidGain = 1.0;
        d.setParams(p);
      }
      const int n = static_cast<int>(
          std::min<size_t>(kBlock, sig.size() - off));
      buf.clear();
      for (int i = 0; i < n; ++i) {
        buf.setSample(0, i, sig[off + static_cast<size_t>(i)]);
        buf.setSample(1, i, sig[off + static_cast<size_t>(i)]);
      }
      d.process(buf);
      for (int i = 0; i < n; ++i) {
        const float s = buf.getSample(0, i);
        maxJump = std::max(maxJump, std::abs(s - prev));
        prev = s;
      }
    }
    EXPECT_LT(maxJump, 0.12f) << "EQ band switch click: max jump " << maxJump;
  }
}

// ---------------------------------------------------------------------------
// The 10:1 character uses the dual-stage (program-dependent) release, which
// recovers more slowly than the single-stage release of, say, 4:1 with the
// same release setting. Measure the release time of each after a burst.
// ---------------------------------------------------------------------------
TEST(Stress8Test, OptoDualStageReleaseIsSlowerThanSingleStage) {
  auto releaseSamples = [](int ratioIdx) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.ratio = ratioIdx;
    p.attack = 0.0;    // fast attack so the envelope pins high during the burst
    p.release = 0.2;   // identical release face for both characters
    p.inputGain = 1.0; // drive the detector hard during the burst
    p.outputGain = 0.5;
    d.setParams(p);

    // 0.2 s burst, then silence; count blocks until the GR meter returns to
    // within 0.5 dB of idle (release complete).
    const auto burst = sineBlocks(10); // ~0.21 s
    juce::AudioBuffer<float> buf(2, kBlock);
    for (size_t off = 0; off < burst.size(); off += static_cast<size_t>(kBlock)) {
      const int n = static_cast<int>(std::min<size_t>(kBlock, burst.size() - off));
      buf.clear();
      for (int i = 0; i < n; ++i) {
        buf.setSample(0, i, burst[off + static_cast<size_t>(i)]);
        buf.setSample(1, i, burst[off + static_cast<size_t>(i)]);
      }
      d.process(buf);
    }
    EXPECT_LT(d.gainReductionDb(), -3.0f) << "ratio " << ratioIdx
                                          << " did not compress during burst";

    int samples = 0;
    const int maxSilence = static_cast<int>(kTestFs) * 3; // up to 3 s
    juce::AudioBuffer<float> silence(2, kBlock);
    while (samples < maxSilence && d.gainReductionDb() <= -0.5f) {
      silence.clear();
      d.process(silence);
      samples += kBlock;
    }
    return samples;
  };

  const int single = releaseSamples(3); // 4:1 — single-stage release
  const int dual = releaseSamples(5);   // 10:1 — dual-stage release
  EXPECT_GT(single, 0);
  EXPECT_GT(dual, 0);
  EXPECT_GT(dual, single)
      << "dual-stage release (" << dual << ") should recover more slowly than "
      << "single-stage (" << single << ")";
}

// ---------------------------------------------------------------------------
// Stereo is ALWAYS linked (the Link control left the product): one envelope
// driven by the louder channel's detector level, one gain applied to both.
// A quiet left channel therefore ducks when the right is loud — with the same
// quiet signal on both channels the shared envelope stays below threshold and
// the left channel rides through untouched.
// ---------------------------------------------------------------------------
TEST(Stress8Test, AlwaysLinkedStereoDucksTheQuietChannel) {
  const int blocks = 20;
  auto quiet = sineBlocks(blocks, 440.0, 0.05f); // below threshold at unity drive
  auto loud = sineBlocks(blocks, 440.0, 0.5f);   // well above threshold

  auto run = [&](const std::vector<float>& l, const std::vector<float>& r) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.ratio = 3;         // 4:1
    p.inputGain = 0.0;   // unity drive
    p.attack = 0.0;
    p.release = 0.5;
    p.outputGain = 0.5;
    d.setParams(p);
    return renderStereo(d, l, r);
  };

  const auto ducked = run(quiet, loud);
  const size_t half = ducked.l.size() / 2;
  const float duckedL = peak(ducked.l, half);

  const auto clean = run(quiet, quiet);
  const float cleanL = peak(clean.l, half);

  // The quiet-both reference rides through essentially untouched.
  EXPECT_GT(cleanL, 0.04f) << "the quiet reference channel should ride through";
  // The loud right channel drags the shared envelope up: the quiet left
  // channel is pulled down with it.
  EXPECT_LT(duckedL, cleanL * 0.7f)
      << "ducked L peak " << duckedL << " vs quiet-both L peak " << cleanL;
}

// ---------------------------------------------------------------------------
// The oversampled shaped colors never produce NaN / inf and stay bounded
// across the param extremes and input levels.
// ---------------------------------------------------------------------------
TEST(Stress8Test, DistCharactersAreBoundedAndFinite) {
  const double kSweep[] = {0.0, 0.25, 0.5, 0.75, 1.0};
  const auto in = stressSignal(12);
  for (int audioMode = 1; audioMode <= 5; ++audioMode) {
    for (double ig : kSweep)
      for (double og : kSweep)
        for (double rel : kSweep) {
          Stress8DSP d;
          d.prepare(kTestFs);
          Stress8DSP::Params p = baseParams();
          p.audioMode = audioMode;
          p.ratio = 4;
          p.inputGain = ig;
          p.outputGain = og;
          p.release = rel;
          p.attack = 0.3;
          d.setParams(p);
          const auto out = render(d, in);
          ASSERT_EQ(out.size(), in.size()) << "mode " << audioMode;
          for (float s : out)
            ASSERT_TRUE(std::isfinite(s)) << "mode " << audioMode << " ig=" << ig
                                          << " og=" << og << " rel=" << rel;
          // Bounded: every shaper's curve is bounded by its own limit (the
          // tanh pair by ~1.12, Grit by its rational asymptote, Transformer
          // by the curve peak + the low-end blend, Class A by the soft odd
          // limit); the makeup caps at 10^(24/20) ~ 15.85.
          EXPECT_LT(peak(out), 20.0f) << "mode " << audioMode << " ig=" << ig
                                      << " og=" << og;
        }
  }
}

// ---------------------------------------------------------------------------
// The asymmetric colors' bias stages leave a DC offset; the 5 Hz first-order
// DC blocker removes it, so a steady (DC) input decays to silence at the
// output (Dist 2, Grit, Transformer -- Class A is odd-order and needs none).
// ---------------------------------------------------------------------------
TEST(Stress8Test, DcBlockerRemovesDcOnAsymmetricColors) {
  const int blocks = 30; // ~0.64 s, plenty for the 5 Hz blocker to settle
  std::vector<float> dc(static_cast<size_t>(blocks * kBlock), 0.3f);
  for (const int audioMode : {1, 3, 4}) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.audioMode = audioMode;
    p.ratio = 0;         // 1:1 so the gain law stays out of the way
    p.inputGain = 0.5;
    p.attack = 0.5;
    p.release = 0.5;
    p.outputGain = 0.5;  // 0 dB makeup
    d.setParams(p);

    const auto out = render(d, dc);
    ASSERT_EQ(out.size(), dc.size());
    for (float s : out)
      ASSERT_TRUE(std::isfinite(s));
    // The steady-state tail is blocked (the first samples carry the step edge).
    const float tailPeak = peak(out, out.size() - kBlock * 5);
    EXPECT_LT(tailPeak, 0.01f) << "mode " << audioMode << " DC tail not blocked: "
                               << tailPeak;
    // And the block did pass the initial edge (it is a high-pass, not a mute).
    float edgePeak = 0.0f;
    for (size_t i = 0; i < static_cast<size_t>(kBlock * 2) && i < out.size(); ++i)
      edgePeak = std::max(edgePeak, std::abs(out[i]));
    EXPECT_GT(edgePeak, 0.05f) << "mode " << audioMode;
  }
}

// ---------------------------------------------------------------------------
// The Dist characters' harmonic contract: the per-mode pre-drive puts the
// nominal peaks into the waveshaper's knee, so Dist 2 shows clear EVEN-order
// saturation and Dist 3 clear ODD-order saturation. Measurement: whole-cycle
// windows of a Hann-windowed DFT (the window holds an integer number of
// probe cycles -- a non-integer window fakes harmonics through leakage; the
// dsp-invariants harmonic rule), at the nominal operating point: a -6 dBFS
// 1 kHz sine, unity drive, 1:1 (the clipper is ~transparent there, so the
// reading is the Dist shaper itself).
// ---------------------------------------------------------------------------
namespace {

// The character probes' geometry: skip the oversampler's settling, then
// analyze a window of whole 1 kHz cycles (48 samples each at 48 kHz; 4800 =
// 100 cycles, so the 1k/2k/3k bins land exactly on DFT bins).
constexpr int kCharSkip = 2 * kBlock;
constexpr int kCharWindow = 4800;

// Render the -6 dBFS 1 kHz probe through the given audio character at the
// nominal operating point (unity drive, 1:1, 0 dB makeup).
std::vector<float> renderCharacter(int audioMode) {
  Stress8DSP d;
  d.prepare(kTestFs);
  Stress8DSP::Params p = baseParams();
  p.audioMode = audioMode;
  p.ratio = 0;        // 1:1: the gain law stays out of the measurement
  p.inputGain = 0.0;  // unity drive: the clipper is ~transparent at -6 dBFS
  p.attack = 0.0;
  p.release = 0.5;
  p.outputGain = 0.5; // 0 dB makeup: the mode trims alone set the level
  d.setParams(p);
  return render(d, makeSine(kCharSkip + kCharWindow, 1000.0, 0.5f, kTestFs));
}

// The Hann-windowed DFT amplitude (test_helpers' goertzel reads a full-scale
// sine as 1.0) of one harmonic in the settled window.
double harmonicAmp(const std::vector<float>& out, double hz) {
  return std::sqrt(goertzelPower(out.data() + kCharSkip,
                                 static_cast<size_t>(kCharWindow), hz));
}

double windowRms(const std::vector<float>& out) {
  double sum = 0.0;
  for (size_t i = kCharSkip; i < out.size(); ++i)
    sum += static_cast<double>(out[i]) * out[i];
  return std::sqrt(sum / static_cast<double>(out.size() - kCharSkip));
}

} // namespace

TEST(Stress8Test, Dist2HarmonicContentDominatesEven) {
    const auto out = renderCharacter(1);
    const double h1 = harmonicAmp(out, 1000.0);
    const double h2 = harmonicAmp(out, 2000.0);
    const double h3 = harmonicAmp(out, 3000.0);
    // Clear even-order saturation at the nominal -6 dBFS level: the 2nd
    // harmonic dominates the 3rd and stands a few percent above the
    // fundamental (the asymmetric bias stage). Measured at the calibrated
    // operating point: H2/H1 ~ 14%, H2/H3 ~ 1.7.
    EXPECT_GT(h2, h3) << "Dist 2: H2=" << h2 << " vs H3=" << h3;
    EXPECT_GT(h2 / h1, 0.05)
            << "Dist 2: H2/H1=" << h2 / h1 << " (H1=" << h1 << ", H2=" << h2 << ")";
}

TEST(Stress8Test, Dist3DominatesOdd) {
    const auto out = renderCharacter(2);
    const double h1 = harmonicAmp(out, 1000.0);
    const double h2 = harmonicAmp(out, 2000.0);
    const double h3 = harmonicAmp(out, 3000.0);
    // Clear odd-order saturation: the symmetric tanh has no even-order terms
    // (H2 ~ 0); the 3rd harmonic dominates and stands a few percent above the
    // fundamental. Measured at the calibrated operating point: H3/H1 ~ 15%.
    EXPECT_GT(h3, h2) << "Dist 3: H3=" << h3 << " vs H2=" << h2;
    EXPECT_GT(h3 / h1, 0.05)
            << "Dist 3: H3/H1=" << h3 / h1 << " (H1=" << h1 << ", H3=" << h3 << ")";
}

TEST(Stress8Test, ModeSwitchLevelMatched) {
    // Switching colors at the fixed -6 dBFS probe must not jump in volume:
    // the per-mode output trims level-match every shaped color against
    // Clean, all within +/-0.5 dB RMS.
    const double clean = windowRms(renderCharacter(0));
    const auto spreadDb = [](double a, double b) {
        return std::fabs(20.0 * std::log10(a / b));
    };
    for (int m = 1; m <= 5; ++m) {
        const double rms = windowRms(renderCharacter(m));
        EXPECT_LT(spreadDb(clean, rms), 0.5)
                << "Clean x" << clean << " vs color " << m << " x" << rms;
    }
    const double dist2 = windowRms(renderCharacter(1));
    const double dist3 = windowRms(renderCharacter(2));
    EXPECT_LT(spreadDb(dist2, dist3), 0.5)
            << "Dist 2 x" << dist2 << " vs Dist 3 x" << dist3;
}

// ---------------------------------------------------------------------------
// The chunking contract: a host block larger than the oversampler's
// initProcessing() size is sliced internally, and the render is identical to
// smaller blocks. Clean is exact; the oversampled Dist characters match to
// numerical tolerance.
// ---------------------------------------------------------------------------
TEST(Stress8Test, ChunkingIsInvariant) {
  const auto in = stressSignal(24);

  auto runWith = [&](int audioMode, int blockSize) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.audioMode = audioMode;
    p.ratio = 5; // 10:1
    p.inputGain = 0.7;
    p.attack = 0.2;
    p.release = 0.4;
    p.outputGain = 0.5;
    d.setParams(p);
    return render(d, in, blockSize);
  };

  // Clean: bit-for-bit identical regardless of the host block size.
  {
    const auto small = runWith(0, 512);
    const auto big = runWith(0, 4096); // sliced into 2048 + 2048 internally
    ASSERT_EQ(small.size(), big.size());
    for (size_t i = 0; i < small.size(); ++i)
      ASSERT_NEAR(small[i], big[i], 1e-6) << "at sample " << i;
  }
  // Dist 2 (oversampled): identical up to a small numerical tolerance.
  {
    const auto small = runWith(1, 512);
    const auto big = runWith(1, 4096);
    ASSERT_EQ(small.size(), big.size());
    float maxDiff = 0.0f;
    for (size_t i = 0; i < small.size(); ++i)
      maxDiff = std::max(maxDiff, std::abs(small[i] - big[i]));
    EXPECT_LT(maxDiff, 1e-3f) << "max chunking diff " << maxDiff;
  }
}

// ---------------------------------------------------------------------------
// A non-finite detector sample must not latch the one-pole envelope. Without
// the isfinite guard in updateEnv, a single NaN drives envLevel_/envSec_ to
// NaN, and every NaN comparison in the gain law falls through to the bypass
// branch: compression is silently dead (1:1 forever) until a reset. The
// guard turns the bad sample into 0; the envelope must then recover: the
// sub-threshold tail renders audibly with GR back at idle, and a SECOND hot
// burst re-engages compression.
// ---------------------------------------------------------------------------
TEST(Stress8Test, NanDetectorSampleDoesNotLatchTheEnvelope) {
  Stress8DSP d;
  d.prepare(kTestFs);
  Stress8DSP::Params p = baseParams();
  p.ratio = 5;        // 10:1 (the dual-stage character)
  p.inputGain = 1.0;  // +30 dB drive: the burst lands far above the knee
  p.attack = 0.0;     // fastest attack: the burst engages immediately
  p.release = 0.2;    // the dual-stage secondary pole is relCoef^0.25 -- its
                      // time constant is ~4x the release face (~0.47 s here);
                      // the recovery tail below has to clear THAT pole.
  p.outputGain = 0.5; // 0 dB makeup
  d.setParams(p);

  // Hot burst: compression is engaged before the fault.
  const auto burst = sineBlocks(8);
  render(d, burst);
  ASSERT_LT(d.gainReductionDb(), -1.0f)
      << "the hot burst failed to engage compression (setup fault)";

  // The fault: one NaN sample on the block input.
  std::vector<float> poisoned(static_cast<size_t>(kBlock), 0.0f);
  poisoned[3] = std::numeric_limits<float>::quiet_NaN();
  render(d, poisoned);

  // Recovery pass 1: a sub-threshold tail (amp 0.002 * +30 dB drive ~ -24 dB,
  // below the -18 dB knee) must render AUDIBLY (a latched-high envelope would
  // mute it) and GR must return to idle once the envelope decays (~4 s clears
  // the ~0.47 s secondary pole with margin). The tail rides through the
  // drive normalization at ~its input level (amp 0.002); a latched envelope
  // would floor it ~1000x lower.
  const auto quiet = sineBlocks(190, 440.0, 0.002f);
  const auto outQuiet = render(d, quiet);
  ASSERT_EQ(outQuiet.size(), quiet.size());
  for (float s : outQuiet)
    ASSERT_TRUE(std::isfinite(s));
  EXPECT_GT(peak(outQuiet), 0.001f)
      << "the clean tail was muted: the envelope latched non-finite";
  EXPECT_GT(d.gainReductionDb(), -0.5f)
      << "GR did not return to idle after the tail";

  // Recovery pass 2: the envelope is usable again -- a second hot burst
  // pulls gain reduction (pre-fix this renders 1:1: every NaN comparison in
  // the gain law fell through to the bypass branch).
  render(d, sineBlocks(8));
  EXPECT_LT(d.gainReductionDb(), -1.0f)
      << "compression stayed dead after the NaN sample";
}
// ---------------------------------------------------------------------------
// Wave-2 color contract: the three new shapers carry their own harmonic
// signature at the nominal -6 dBFS probe (the same measurement geometry as
// the Dist pair): Grit mixes odd + even (the bias kink + the hard odd
// limit), Transformer is even-dominant (the rational curve around the
// squared-bias operating point), Class A is odd-dominant and smooth (the
// fifth-order odd polynomial -- no even-order terms at all).
// ---------------------------------------------------------------------------
TEST(Stress8Test, GritHarmonicContentMixesOddAndEven) {
    const auto out = renderCharacter(3);
    const double h1 = harmonicAmp(out, 1000.0);
    const double h2 = harmonicAmp(out, 2000.0);
    const double h3 = harmonicAmp(out, 3000.0);
    // The odd limit dominates (H3 the biggest harmonic) but the zero-crossing
    // kink keeps a clear even component: both stand above a couple percent of
    // the fundamental (measured at the calibrated operating point:
    // H3/H1 ~ 17%, H2/H1 ~ 1-4% depending on the asymmetry pair).
    EXPECT_GT(h3, h2) << "Grit: H3=" << h3 << " vs H2=" << h2;
    EXPECT_GT(h2 / h1, 0.005)
            << "Grit: H2/H1=" << h2 / h1 << " (H1=" << h1 << ", H2=" << h2 << ")";
    EXPECT_GT(h3 / h1, 0.05)
            << "Grit: H3/H1=" << h3 / h1 << " (H1=" << h1 << ", H3=" << h3 << ")";
}

TEST(Stress8Test, TransformerHarmonicContentDominatesEven) {
    const auto out = renderCharacter(4);
    const double h1 = harmonicAmp(out, 1000.0);
    const double h2 = harmonicAmp(out, 2000.0);
    const double h3 = harmonicAmp(out, 3000.0);
    // Even-order saturation dominates (the squared-bias operating point on
    // the rational curve). Measured at the calibrated operating point:
    // H2/H1 ~ 23%, H2/H3 ~ 1.3.
    EXPECT_GT(h2, h3) << "Transformer: H2=" << h2 << " vs H3=" << h3;
    EXPECT_GT(h2 / h1, 0.05)
            << "Transformer: H2/H1=" << h2 / h1 << " (H1=" << h1 << ", H2=" << h2 << ")";
}

TEST(Stress8Test, TransformerLiftsTheLowEndWhenQuietAndSagsWhenDriven) {
    // The low-end control: a one-pole low-pass blended into the output, its
    // weight lifted at quiet levels and sagging below unity once the drive
    // follower says the stage is driven. Measurement: the 100 Hz / 1 kHz
    // output-level ratio against Clean (linear -> ratio 1.0) at the same
    // trim; the quiet probe sits ABOVE the ratio, the driven probe BELOW it.
    const auto ratioAt = [](int audioMode, float amp, double freq) {
        Stress8DSP d;
        d.prepare(kTestFs);
        Stress8DSP::Params p = baseParams();
        p.audioMode = audioMode;
        p.ratio = 0;
        p.inputGain = 0.0;
        p.attack = 0.0;
        p.release = 0.5;
        p.outputGain = 0.5;
        d.setParams(p);
        const auto out = render(d, makeSine(24 * kBlock, freq, amp, kTestFs));
        return static_cast<double>(peak(out, 8 * kBlock));
    };
    const double xfmrQuiet = ratioAt(4, 0.1f, 100.0) / ratioAt(4, 0.1f, 1000.0);
    const double cleanQuiet = ratioAt(0, 0.1f, 100.0) / ratioAt(0, 0.1f, 1000.0);
    const double xfmrDriven = ratioAt(4, 0.5f, 100.0) / ratioAt(4, 0.5f, 1000.0);
    // Quiet: the low-end lift raises 100 Hz relative to 1 kHz.
    EXPECT_GT(xfmrQuiet, cleanQuiet + 0.02)
            << "quiet 100Hz/1kHz ratio: transformer " << xfmrQuiet
            << " vs clean " << cleanQuiet;
    // Driven: the sag pulls the low end back below the flat reference.
    EXPECT_LT(xfmrDriven, 0.98)
            << "driven 100Hz/1kHz ratio: " << xfmrDriven;
}

TEST(Stress8Test, ClassADominatesOddAndStaysSmooth) {
    const auto out = renderCharacter(5);
    const double h1 = harmonicAmp(out, 1000.0);
    const double h2 = harmonicAmp(out, 2000.0);
    const double h3 = harmonicAmp(out, 3000.0);
    // The fifth-order ODD polynomial has no even-order terms at all (H2 ~ 0,
    // the one-pole smoother keeps it that way); the 3rd harmonic dominates.
    // Measured at the calibrated operating point: H3/H1 ~ 10%, H2/H1 ~ 0.
    EXPECT_GT(h3, h2) << "Class A: H3=" << h3 << " vs H2=" << h2;
    EXPECT_LT(h2 / h1, 0.005)
            << "Class A: H2/H1=" << h2 / h1 << " (H1=" << h1 << ", H2=" << h2 << ")";
    EXPECT_GT(h3 / h1, 0.03)
            << "Class A: H3/H1=" << h3 / h1 << " (H1=" << h1 << ", H3=" << h3 << ")";
}

// ---------------------------------------------------------------------------
// The dynamics laws: every law STRUCTURALLY changes the render against the
// Feed baseline at a compressing ratio, and each carries its behavioral
// signature: FET recovers faster, Program recovers slower at deep reduction,
// Lift lifts quiet passages (gain > 1) while loud passages pass (~unity),
// AtMod pumps (the applied gain varies over time).
// ---------------------------------------------------------------------------
namespace {

// Render `in` through the given dynamics law at a compressing ratio and
// return the output (channel 0 of the mirrored stereo render).
std::vector<float> renderDynamics(int dynamicsMode, const std::vector<float>& in,
                                  int ratioIdx = 5) {
  Stress8DSP d;
  d.prepare(kTestFs);
  Stress8DSP::Params p = baseParams();
  p.dynamicsMode = dynamicsMode;
  p.ratio = ratioIdx;
  p.inputGain = 0.0;  // unity drive: the detector must see SMOOTH magnitudes
                      // (a hot drive squares the probe flat, and a flat
                      // magnitude pins the envelope -- nothing to recover,
                      // nothing to modulate)
  p.attack = 0.3;
  p.release = 0.4;
  p.outputGain = 0.5;
  d.setParams(p);
  return render(d, in);
}

// Count the samples of silence until the GR meter returns to within 0.5 dB
// of idle after a hot burst (the recovery-time measure).
int recoverySamples(int dynamicsMode, int ratioIdx, double releaseFace) {
  Stress8DSP d;
  d.prepare(kTestFs);
  Stress8DSP::Params p = baseParams();
  p.dynamicsMode = dynamicsMode;
  p.ratio = ratioIdx;
  p.attack = 0.0;          // fast attack: the envelope pins high during the burst
  p.release = releaseFace; // identical release face for both laws
  p.inputGain = 1.0;       // drive the detector hard during the burst
  p.outputGain = 0.5;
  d.setParams(p);

  const auto burst = sineBlocks(10); // ~0.21 s
  const auto out = render(d, burst);
  (void)out;
  EXPECT_LT(d.gainReductionDb(), -3.0f)
      << "dynamics " << dynamicsMode << " did not compress during burst";

  int samples = 0;
  const int maxSilence = static_cast<int>(kTestFs) * 3; // up to 3 s
  juce::AudioBuffer<float> silence(2, kBlock);
  while (samples < maxSilence && d.gainReductionDb() <= -0.5f) {
    silence.clear();
    d.process(silence);
    samples += kBlock;
  }
  return samples;
}

} // namespace

TEST(Stress8Test, DynamicsLawsAreAliveAgainstFeed) {
  // A hot burst into a quiet tail: the laws differ in WHEN and HOW the gain
  // moves (attack/release scaling, depth-stretched recovery, the lift, the
  // LFO pumping), so the probe carries an amplitude event, not a flat tone.
  // The tail is a QUIET TONE (not silence): the recovery-time difference only
  // reads where there is signal to apply the differing gains to, and the
  // tail level stays above the threshold so both laws are still bending it.
  auto probe = [] {
    auto burst = sineBlocks(8, 440.0, 0.5f);
    auto tail = sineBlocks(24, 440.0, 0.25f);
    std::vector<float> in;
    in.reserve(burst.size() + tail.size());
    in.insert(in.end(), burst.begin(), burst.end());
    in.insert(in.end(), tail.begin(), tail.end());
    return in;
  };
  const auto in = probe();
  const auto feed = renderDynamics(0, in);
  for (int m = 1; m <= 4; ++m) {
    const auto out = renderDynamics(m, in);
    ASSERT_EQ(out.size(), feed.size()) << "dynamics " << m;
    float maxDiff = 0.0f;
    for (size_t i = 0; i < out.size(); ++i)
      maxDiff = std::max(maxDiff, std::abs(out[i] - feed[i]));
    EXPECT_GT(maxDiff, 1e-3f) << "dynamics " << m << " identical to Feed";
  }
}

TEST(Stress8Test, FetRecoversFasterThanFeed) {
  const int feed = recoverySamples(0, 3, 0.5);   // 4:1, mid release face
  const int fet = recoverySamples(1, 3, 0.5);
  // The FET law scales the release into the fast region: it must recover in
  // measurably fewer samples than the Feed baseline at the same face.
  EXPECT_LT(fet, feed) << "FET recovery " << fet << " vs Feed " << feed;
  EXPECT_LT(fet, feed / 2)
          << "FET recovery " << fet << " not clearly faster than Feed " << feed;
}

TEST(Stress8Test, ProgramRecoversSlowerAtDeepReduction) {
  // 4:1 (single-stage under Feed) at the fastest release face: Feed recovers
  // on its one-pole; Program runs the dual-stage machinery with the
  // secondary pole stretched by the reduction depth -- measurably slower.
  const int feed = recoverySamples(0, 3, 0.0);
  const int program = recoverySamples(2, 3, 0.0);
  EXPECT_GT(program, feed)
      << "Program recovery " << program << " vs Feed " << feed;
}

TEST(Stress8Test, LiftLiftsQuietAndPassesLoud) {
  auto runLift = [](float amp) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.dynamicsMode = 3; // Lift
    p.ratio = 5;        // 10:1: the law replaces the downward computer
    p.inputGain = 0.0;  // unity drive: the level ratio reads the lift alone
    p.attack = 0.0;
    p.release = 0.5;
    p.outputGain = 0.5;
    d.setParams(p);
    const auto out = render(d, sineBlocks(24, 440.0, amp));
    double sum = 0.0;
    for (size_t i = 8 * kBlock; i < out.size(); ++i)
      sum += static_cast<double>(out[i]) * out[i];
    return std::sqrt(sum / static_cast<double>(out.size() - 8 * kBlock));
  };
  // Quiet passage (amp 0.02 ~ -34 dBFS, far below the -18 dBFS threshold):
  // the inverted knee lifts it -- the output rides ABOVE the input.
  const double quietIn = 0.02 * 0.7071;
  const double quietOut = runLift(0.02f);
  EXPECT_GT(quietOut, quietIn * 1.3)
      << "quiet lift: out " << quietOut << " vs in " << quietIn;
  // Loud passage (amp 0.5, above the threshold): unity pass (the clipper's
  // own gentle saturation aside, within ~15%).
  const double loudIn = 0.5 * 0.7071;
  const double loudOut = runLift(0.5f);
  EXPECT_GT(loudOut, loudIn * 0.85) << "loud pass: out " << loudOut;
  EXPECT_LT(loudOut, loudIn * 1.05) << "loud pass: out " << loudOut;
}

TEST(Stress8Test, AtModPumpsTheGainOverTime) {
  // The slow LFO modulates the envelope speeds: under a sustained hot tone
  // the applied gain varies over time (windowed output level differs between
  // the LFO's fast and slow halves), while the Feed law settles flat.
  const auto sig = sineBlocks(200, 440.0, 0.5f); // ~4.3 s
  auto windowSpread = [&](int dynamicsMode) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.dynamicsMode = dynamicsMode;
    p.ratio = 3;        // 4:1: the single-stage computer (the law's clearest
                        // operating point -- the dual-stage 10:1 pins the
                        // envelope to its peak follower)
    p.inputGain = 0.0;  // unity drive: the detector must see a SMOOTH tone --
                        // a squared (flat-magnitude) tone gives the envelope
                        // nothing to follow, and nothing to pump
    p.attack = 0.5;
    p.release = 0.5;
    p.outputGain = 0.5;
    d.setParams(p);
    const auto out = render(d, sig);
    // Two half-second windows a full LFO period apart, sitting on OPPOSITE
    // halves of the 0.5 Hz law (the anti-phase attack/release swing):
    // window A ~0.25-0.75 s (attack-fast half), window B ~1.25-1.75 s
    // (attack-slow half).
    const auto rms = [&](size_t from, size_t to) {
      double sum = 0.0;
      for (size_t i = from; i < to; ++i)
        sum += static_cast<double>(out[i]) * out[i];
      return std::sqrt(sum / static_cast<double>(to - from));
    };
    const size_t fs = static_cast<size_t>(kTestFs);
    const double a = rms(fs / 4, 3 * fs / 4);
    const double b = rms(5 * fs / 4, 7 * fs / 4);
    return std::fabs(20.0 * std::log10(a / b));
  };
  const double atMod = windowSpread(4);
  const double feed = windowSpread(0);
  // The pumping window differs by a clear margin; Feed's stays tight.
  EXPECT_GT(atMod, 0.25) << "AtMod window spread " << atMod << " dB";
  EXPECT_GT(atMod, feed + 0.1)
          << "AtMod spread " << atMod << " vs Feed " << feed;
}

// ---------------------------------------------------------------------------
// The detector-topology detents: SC LPF / RMS / M/S / Feedback each change
// the render against the Clean detent at a compressing ratio, and each
// carries its behavioral signature.
// ---------------------------------------------------------------------------
TEST(Stress8Test, DetectorTopologiesAreAliveAgainstClean) {
  // UNCORRELATED channels: a mirrored probe has side == 0, where the M/S
  // detection degenerates onto the linked law -- the liveness reading needs
  // real stereo width.
  const int n = 24 * kBlock;
  auto left = stressSignal(24);
  auto right = makeNoise(static_cast<size_t>(n), 0xBEEFu, 0.3f);
  for (size_t i = 0; i < right.size(); ++i)
    right[i] += 0.3f * std::sin(2.0 * 3.14159265358979323846 * 331.0 *
                                static_cast<double>(i) / kTestFs);
  auto runDet = [&](int det) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.detectorMode = det;
    p.ratio = 5;
    p.inputGain = 0.7;
    p.attack = 0.3;
    p.release = 0.4;
    p.outputGain = 0.5;
    d.setParams(p);
    return renderStereo(d, left, right);
  };
  const auto clean = runDet(0);
  for (int det = 4; det <= 7; ++det) {
    const auto out = runDet(det);
    ASSERT_EQ(out.l.size(), clean.l.size()) << "det " << det;
    float maxDiff = 0.0f;
    for (size_t i = 0; i < out.l.size(); ++i) {
      maxDiff = std::max(maxDiff, std::abs(out.l[i] - clean.l[i]));
      maxDiff = std::max(maxDiff, std::abs(out.r[i] - clean.r[i]));
    }
    EXPECT_GT(maxDiff, 1e-3f) << "detector " << det << " identical to Clean";
  }
}

TEST(Stress8Test, ScLpfTriggersOnBassAndIgnoresBright) {
  // The sidechain low-pass passes the bass and blocks the highs: a bass-heavy
  // trigger compresses at least as hard as the Clean detent (and clearly
  // harder than the SC HPF, which filters the bass out); a bright trigger
  // barely registers at all.
  auto grFor = [&](int det, double freq, float amp, double ig) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.detectorMode = det;
    p.ratio = 5;         // 10:1
    p.inputGain = ig;
    p.attack = 0.0;
    p.release = 0.5;
    p.outputGain = 0.5;
    d.setParams(p);
    render(d, sineBlocks(12, freq, amp));
    return d.gainReductionDb();
  };
  // The bass reading stays OUT of the clipper's square regime (amp 0.15 at
  // the factory +14 dB drive): a clipped 60 Hz square's edge harmonics ride
  // straight through the 100 Hz HPF and mask the fundamental's attenuation.
  const double bassClean = grFor(0, 60.0, 0.15f, 0.5);
  const double bassHpf = grFor(1, 60.0, 0.15f, 0.5);
  const double bassLpf = grFor(4, 60.0, 0.15f, 0.5);
  // Bass-heavy: the LPF passes it (as hard as Clean or harder); the HPF
  // filters the fundamental out -- clearly shallower.
  EXPECT_LT(bassLpf, bassClean + 1.5)
      << "SC LPF bass GR " << bassLpf << " vs Clean " << bassClean;
  EXPECT_GT(bassHpf, bassLpf + 3.0)
      << "SC HPF bass GR " << bassHpf << " vs SC LPF " << bassLpf;
  // Bright: the LPF blocks the 8 kHz trigger -- far less reduction than Clean.
  const double brightClean = grFor(0, 8000.0, 0.5f, 1.0);
  const double brightLpf = grFor(4, 8000.0, 0.5f, 1.0);
  EXPECT_GT(brightLpf, brightClean + 3.0)
      << "SC LPF bright GR " << brightLpf << " vs Clean " << brightClean;
}

TEST(Stress8Test, RmsDetectorMeteringIsSmootherOnTransients) {
  // A sparse impulse train: the peak detector pins to the impulse peaks and
  // holds them through the release; the RMS detector follows the level's
  // energy (the mean square decays between impulses) -- clearly less
  // reduction on the same signal.
  const int n = 24 * kBlock;
  std::vector<float> impulses(static_cast<size_t>(n), 0.0f);
  for (size_t i = 0; i < impulses.size(); i += 512)
    impulses[i] = 0.8f;
  auto grFor = [&](int det) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.detectorMode = det;
    p.ratio = 5;
    p.inputGain = 0.7;
    p.attack = 0.0;   // fastest attack both ways
    p.release = 0.5;
    p.outputGain = 0.5;
    d.setParams(p);
    render(d, impulses);
    return d.gainReductionDb();
  };
  const double peakGr = grFor(0);
  const double rmsGr = grFor(5);
  EXPECT_LT(peakGr, -6.0) << "peak detector did not bite: " << peakGr;
  EXPECT_GT(rmsGr, peakGr + 5.0)
      << "RMS GR " << rmsGr << " vs peak GR " << peakGr;
}

TEST(Stress8Test, MsDetectionKeepsTheMidIndependentOfSideTransients) {
  // A quiet mid + a loud SIDE-only burst: the linked (Clean) detector ducks
  // BOTH channels (the side transient drags the shared envelope); the M/S
  // detector ducks the side alone -- the mid content rides through.
  const int n = 16 * kBlock;
  std::vector<float> mid(static_cast<size_t>(n)), side(static_cast<size_t>(n), 0.0f);
  for (size_t i = 0; i < mid.size(); ++i) {
    mid[i] = 0.03f * std::sin(2.0 * 3.14159265358979323846 * 440.0 *
                              static_cast<double>(i) / kTestFs);
    if (i < static_cast<size_t>(8 * kBlock))
      side[i] = 0.5f * std::sin(2.0 * 3.14159265358979323846 * 220.0 *
                                static_cast<double>(i) / kTestFs);
  }
  auto runMs = [&](int det) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.detectorMode = det;
    p.ratio = 5;
    p.inputGain = 0.0;  // unity drive: the level readings are direct
    p.attack = 0.0;
    p.release = 0.5;
    p.outputGain = 0.5;
    d.setParams(p);
    return renderStereo(d, mid, side);
  };
  const auto linked = runMs(0);
  const auto ms = runMs(6);
  // Mid content ((L+R)/2) over the burst window: M/S keeps it, the linked
  // law ducks it with the side.
  float linkedMid = 0.0f, msMid = 0.0f;
  for (size_t i = 0; i < mid.size(); ++i) {
    linkedMid = std::max(linkedMid, std::abs(0.5f * (linked.l[i] + linked.r[i])));
    msMid = std::max(msMid, std::abs(0.5f * (ms.l[i] + ms.r[i])));
  }
  EXPECT_GT(msMid, linkedMid * 1.5f)
      << "M/S mid peak " << msMid << " vs linked " << linkedMid;
  // The side content ((L-R)/2) IS ducked under M/S (the side detector bites).
  float sideIn = 0.0f, sideMs = 0.0f;
  for (size_t i = 0; i < mid.size(); ++i) {
    sideIn = std::max(sideIn, std::abs(side[i]));
    sideMs = std::max(sideMs, std::abs(0.5f * (ms.l[i] - ms.r[i])));
  }
  EXPECT_LT(sideMs, sideIn * 0.7f)
      << "M/S side peak " << sideMs << " vs input " << sideIn;
}

TEST(Stress8Test, FeedbackSettlesGentlerThanFeedforward) {
  // The feedback detector taps the post-gain signal: at the same hot input
  // the gain law settles where the OUTPUT sits at the threshold (the
  // auto-leveling equilibrium), which is GENTLER (higher output) than the
  // feedforward law's ratio squash at the same settings.
  auto steadyRms = [](int det) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.detectorMode = det;
    p.ratio = 3;        // 4:1
    p.inputGain = 0.5;  // the factory drive: the tone lands well above the knee
    p.attack = 0.3;
    p.release = 0.5;
    p.outputGain = 0.5;
    d.setParams(p);
    const auto out = render(d, sineBlocks(40, 440.0, 0.5f));
    double sum = 0.0;
    for (size_t i = 10 * kBlock; i < out.size(); ++i)
      sum += static_cast<double>(out[i]) * out[i];
    return std::sqrt(sum / static_cast<double>(out.size() - 10 * kBlock));
  };
  const double feedRms = steadyRms(0);
  const double fbRms = steadyRms(7);
  // Both compress (the tone sits above the threshold), but the feedback
  // equilibrium rides clearly higher (gentler) than the feedforward squash.
  EXPECT_LT(feedRms, 0.5 * 0.7071)
      << "feedforward did not compress: " << feedRms;
  EXPECT_GT(fbRms, feedRms * 1.25)
      << "feedback equilibrium " << fbRms << " vs feedforward " << feedRms;
}

// ---------------------------------------------------------------------------
// Wave-2 liveness: every new mode axis value changes the render against its
// baseline (the per-mode behavioral pins above carry the signatures).
// ---------------------------------------------------------------------------
TEST(Stress8Test, NewColorModesAreAliveAgainstClean) {
  const auto in = stressSignal(24);
  auto runColor = [&](int m) {
    Stress8DSP d;
    d.prepare(kTestFs);
    Stress8DSP::Params p = baseParams();
    p.audioMode = m;
    p.ratio = 0;  // 1:1: the shapers render untouched by the gain law
    p.outputGain = 0.5;
    d.setParams(p);
    return render(d, in);
  };
  const auto clean = runColor(0);
  for (int m = 3; m <= 5; ++m) {
    const auto out = runColor(m);
    ASSERT_EQ(out.size(), clean.size()) << "color " << m;
    float maxDiff = 0.0f;
    for (size_t i = 0; i < out.size(); ++i)
      maxDiff = std::max(maxDiff, std::abs(out[i] - clean[i]));
    EXPECT_GT(maxDiff, 1e-3f) << "color " << m << " identical to Clean";
  }
}

