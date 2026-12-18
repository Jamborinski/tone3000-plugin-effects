// FetCompressor (EffectKind::FetCompressor): a FET feedback
// compressor (see FetCompressor.h).
// The detector reads the ALREADY-COMPRESSED signal (feedback law), the
// threshold is tied to the ratio button (no threshold control), the Attack /
// Release are 7 detents each, Sag delays the detector only (zero host
// latency), and the side-chain carries an HPF/LPF/semiparametric band.
//
// Exercises the engine directly, the way ocean_reverb_effect_tests.cpp drives
// OceanReverb: the params clamp, zero latency, the GR law (ratio ordering,
// the All button's flat + FET drive), Sag's transient escape, the five
// detection modes, the SC EQ's audible effect, and boundedness/finite over a
// full knob sweep.
//
// The engine runs at its native 48 kHz (the house 48k chain domain); at any
// other rate the block is not prepared and process() passes the dry through
// untouched.

#include "ChainBlock.h"
#include "FetCompressor.h"
#include "KnobScale.h"
#include "Processor.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace {

constexpr int kBlock = 4096;
// The pinned circuit-mode table size (the append-only contract: a NEW mode
// bumps this pin on purpose, in the same commit as the engine table).
constexpr int kFetCircuitModesPinned = 8;

// Render `in` (mono, pushed identically to both channels) through the engine
// in kBlock-sized blocks, returning channel 0 in order. The engine GAINS the
// signal in place (out = x * gr [+ FET drive in All mode]), so this is the
// compressed output.
std::vector<float> render(FetCompressor& d, const std::vector<float>& in) {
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

// Render a STEREO pair (L and R may differ) through the engine in
// kBlock-sized blocks; returns {channel0, channel1}. The detection-mode
// tests need genuinely different L/R drives, which render() (mono-mirrored)
// cannot provide.
std::pair<std::vector<float>, std::vector<float>> renderStereo(
    FetCompressor& d, const std::vector<float>& inL, const std::vector<float>& inR) {
  const size_t total = std::max(inL.size(), inR.size());
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> outL, outR;
  outL.reserve(total);
  outR.reserve(total);
  for (size_t off = 0; off < total; off += static_cast<size_t>(kBlock)) {
    const int n = static_cast<int>(std::min<size_t>(kBlock, total - off));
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
  return {outL, outR};
}

// A steady sine (the GR law settles on a constant; a tone is the compressor's
// bread-and-butter program).
std::vector<float> tone(float amp, double hz, int len) {
  std::vector<float> v;
  v.reserve(static_cast<size_t>(len));
  const double w = 2.0 * M_PI * hz / kFs;
  for (int i = 0; i < len; ++i)
    v.push_back(static_cast<float>(amp * std::sin(w * static_cast<double>(i))));
  return v;
}

// A hard pluck burst followed by `tailLen` samples of silence (the transient
// the Sag law is about).
std::vector<float> burstThenSilence(float amp, int burstLen, int tailLen) {
  std::vector<float> v;
  v.reserve(static_cast<size_t>(burstLen + tailLen));
  uint32_t seed = 0x12345678u;
  for (int i = 0; i < burstLen; ++i) {
    seed = seed * 1664525u + 1013904223u;
    const float n = static_cast<float>(static_cast<int32_t>(seed) >> 8) / 8388608.0f;
    const float env = 1.0f - static_cast<float>(i) / static_cast<float>(burstLen);
    v.push_back(amp * n * env);
  }
  for (int i = 0; i < tailLen; ++i)
    v.push_back(0.0f);
  return v;
}

float peak(const std::vector<float>& v, int from = 0) {
  float p = 0.0f;
  for (size_t i = static_cast<size_t>(from); i < v.size(); ++i)
    p = std::max(p, std::abs(v[i]));
  return p;
}

// RMS of v[from..from+len] -- the steady-state GR reads on a settled tone.
float rms(const std::vector<float>& v, int from, int len) {
  double sum = 0.0;
  int n = 0;
  for (size_t i = static_cast<size_t>(from); i < v.size() && n < len; ++i, ++n) {
    const float x = v[i];
    sum += static_cast<double>(x) * x;
  }
  if (n == 0)
    return 0.0f;
  return static_cast<float>(std::sqrt(sum / static_cast<double>(n)));
}

// Steady-state output RMS of a 440 Hz tone at `amp` through a freshly
// prepared engine with the given params (settled: skip the first 2048).
float steadyRms(FetCompressor::Params p, float amp = 0.5f) {
  FetCompressor d;
  d.prepare(kFs);
  d.setParams(p);
  const std::vector<float> out = render(d, tone(amp, 440.0, 8192));
  return rms(out, 2048, 8192 - 2048);
}

}  // namespace

// ---------------------------------------------------------------------------
// FetCompressor
// ---------------------------------------------------------------------------

// P0: every stored param clamps to [0,1] (the round-trip gate's clamp range).
TEST(FetCompressorTest, ParamsClamp) {
  FetCompressor d;
  d.prepare(kFs);
  FetCompressor::Params p;
  p.ratio = 9.0;
  p.attack = -1.0;
  p.release = 9.0;
  p.sag = -1.0;
  p.scHp = 9.0;
  p.scLp = -1.0;
  p.scBand = 9.0;
  p.scBandGain = -1.0;
  p.detect = 9.0;
  p.threshold = 9.0;
  p.body = -1.0;
  p.mid = 9.0;
  p.presence = -1.0;
  p.sat = 9.0;
  d.setParams(p);

  const FetCompressor::Params& q = d.params();
  EXPECT_DOUBLE_EQ(q.ratio, 1.0);
  EXPECT_DOUBLE_EQ(q.attack, 0.0);
  EXPECT_DOUBLE_EQ(q.release, 1.0);
  EXPECT_DOUBLE_EQ(q.sag, 0.0);
  EXPECT_DOUBLE_EQ(q.scHp, 1.0);
  EXPECT_DOUBLE_EQ(q.scLp, 0.0);
  EXPECT_DOUBLE_EQ(q.scBand, 1.0);
  EXPECT_DOUBLE_EQ(q.scBandGain, 0.0);
  EXPECT_DOUBLE_EQ(q.detect, 1.0);
  EXPECT_DOUBLE_EQ(q.threshold, 1.0);
  EXPECT_DOUBLE_EQ(q.body, 0.0);
  EXPECT_DOUBLE_EQ(q.mid, 1.0);
  EXPECT_DOUBLE_EQ(q.presence, 0.0);
  EXPECT_DOUBLE_EQ(q.sat, 1.0);
}

// Zero latency: the detector's Sag delays the DETECTOR'S READING, not
// the output -- the host latency is 0 samples.
TEST(FetCompressorTest, ZeroLatency) {
  FetCompressor d;
  d.prepare(kFs);
  EXPECT_EQ(d.latencySamples(), 0);
}

// The ratio-tied GR law: this circuit has NO threshold control -- the
// threshold is tied to the ratio button and RISES with it (-24 / -18 /
// -12 / -6 dB for 4:1 / 8:1 / 12:1 / 20:1). So at a fixed signal level the
// LOW ratio compresses hardest (its knee is deepest below the level) and the
// output RMS RISES as the ratio button rises -- the opposite of a
// compressor with an independent threshold knob.
TEST(FetCompressorTest, RatioOrdersCompressionDepth) {
  const double ratios[4] = {0.2, 0.4, 0.6, 0.8};  // detents 1..4 (4/8/12/20; 1:1 bypass is 0.0)
  float prev = 0.0f;
  for (double r : ratios) {
    FetCompressor::Params p;
    p.ratio = r;
    // The chain re-bases the threshold to the button's internal value on a
    // ratio change; the engine alone honours whatever threshold it's given.
    p.threshold = FetCompressor::baselineThresholdNorm(
        FetCompressor::ratioIndexFromNorm(r));
    const float outRms = steadyRms(p, 0.9f);  // -3.9 dBFS tone
    EXPECT_GT(outRms, 1e-4f) << "ratio pos " << r << " must not kill the tone";
    EXPECT_LT(outRms, 0.9f / std::sqrt(2.0) + 1e-3f);  // gain never INCREASES
    if (prev > 0.0f)
      EXPECT_GT(outRms, prev + 1e-4f)
          << "ratio pos " << r << " must compress LESS (higher ratio-tied threshold)";
    prev = outRms;
  }
}

// The threshold fine-tune law: at a fixed level, raising the threshold
// releases the compressor (less GR); lowering it clamps harder. The
// ratio-change re-basing itself is a chain-layer concern (tested in
// effect_ui_scale_tests.cpp).
TEST(FetCompressorTest, ThresholdFineTuneChangesGainReduction) {
  FetCompressor::Params p;
  p.ratio = 0.4;  // 8:1 (detent 2 of 6)
  p.threshold = FetCompressor::baselineThresholdNorm(2);  // -18 dB
  const float atBaseline = steadyRms(p, 0.9f);

  p.threshold = FetCompressor::baselineThresholdNorm(2) + 0.1;  // ~-12.6 dB
  const float raised = steadyRms(p, 0.9f);
  EXPECT_GT(raised, atBaseline + 1e-3f)
      << "raising the threshold must release the compressor";

  p.threshold = FetCompressor::baselineThresholdNorm(2) - 0.1;  // ~-23.4 dB
  const float lowered = steadyRms(p, 0.9f);
  EXPECT_LT(lowered, atBaseline - 1e-3f)
      << "lowering the threshold must clamp harder";
  EXPECT_GT(raised, lowered + 1e-3f);
}

// The "All" button: flat GR (no compression) but the FET drive is added --
// its soft-clip core gain is 0.75/0.85 ~ -1 dB on every signal, so "flat"
// means flat gain REDUCTION, not unity gain.
TEST(FetCompressorTest, BypassModeTurnsOffCompression) {
  // 1:1 (detent 0): the compression circuit is off -- no GR, no drive, no
  // Sat. A hot tone passes through the tone EQ (noon = identity) at its
  // input level; the same tone through a real ratio button compresses.
  FetCompressor d;
  d.prepare(kFs);
  FetCompressor::Params p;
  p.ratio = 0.0;  // 1:1 bypass
  d.setParams(p);
  ASSERT_TRUE(d.isBypassMode());
  const std::vector<float> in = tone(0.9f, 500.0f, 9216);
  const std::vector<float> out = render(d, in);
  EXPECT_NEAR(peak(out), 0.9f, 1e-2f) << "1:1 must pass the tone at input level";
  for (float s : out) EXPECT_TRUE(std::isfinite(s));

  // The same tone through a real ratio button compresses (peak drops).
  FetCompressor c;
  c.prepare(kFs);
  FetCompressor::Params q;
  q.ratio = 0.4;  // 8:1
  q.threshold = FetCompressor::baselineThresholdNorm(2);
  c.setParams(q);
  const std::vector<float> comp = render(c, in);
  EXPECT_LT(peak(comp), peak(out) - 1e-2f) << "8:1 must compress the same tone";
}

TEST(FetCompressorTest, AllModeIsFlatPlusDrive) {
  // Quiet tone (well below the ratio thresholds): All = no compression, only
  // the FET drive's core gain (0.75/0.85; a 0.05 tone never leaves the core).
  FetCompressor::Params all;
  all.ratio = 1.0;  // detent 5 = All (1.0 snaps to the top detent)
  const float quietOut = steadyRms(all, 0.05f);
  const float dryQuiet = 0.05f / std::sqrt(2.0);
  EXPECT_NEAR(quietOut, dryQuiet * (0.75f / 0.85f), 5e-4f)
      << "All mode must be flat-GR (only the FET core gain) on a quiet tone";

  // The FET drive is an odd-symmetric soft-clip (core 0.75/c): a loud tone's
  // output must measurably deviate from a plain gain-0 pass (the drive adds
  // harmonic content, which a single-band RMS on the same sine can see as a
  // level change through the 0.75/0.85 core gain).
  FetCompressor d;
  d.prepare(kFs);
  d.setParams(all);
  const std::vector<float> in = tone(0.8f, 440.0, 8192);
  const std::vector<float> out = render(d, in);
  const float outRms = rms(out, 2048, 8192 - 2048);
  const float dryRms = rms(in, 2048, 8192 - 2048);
  EXPECT_GT(std::fabs(outRms - dryRms), 1e-3f) << "All mode must add the FET drive";
  EXPECT_LT(peak(out), 1.01f) << "the soft-clip must stay in range";
}

// Sag law: the detector's reading is one-pole delayed by the dialed ms,
// so a hard transient sees LESS instantaneous gain reduction at max sag than
// at zero (the reading has not caught up). The output stays in range either
// way (zero host latency).
TEST(FetCompressorTest, SagLetsTransientsEscape) {
  auto burstRms = [](double sag) {
    FetCompressor d;
    d.prepare(kFs);
    FetCompressor::Params p;
    p.ratio = 0.75;  // 20:1 (the deepest GR)
    p.sag = sag;
    d.setParams(p);
    const std::vector<float> out = render(d, burstThenSilence(0.9f, 512, 4096));
    // The first sample sees GR = 1 in both cases (the env has not developed),
    // so the whole-buffer peak is identical; the escape is in the burst body
    // (samples ~10-300), where the direct detector has caught up and the
    // sagged one has not.
    return rms(out, 0, 512);
  };
  const float direct = burstRms(0.0);
  const float sagged = burstRms(1.0);
  EXPECT_GT(sagged, direct) << "max Sag must let the transient body through";
  EXPECT_LT(sagged, 1.2f) << "the FET gain must stay bounded";
}

// Detection modes: Side on a MONO signal (L == R) sees zero difference -> no
// GR (the dry passes); Mid sees the full signal -> GR applies.
TEST(FetCompressorTest, SideDetectionIsSilentOnMono) {
  auto modeRms = [](double detect) {
    FetCompressor::Params p;
    p.ratio = 0.75;  // 20:1
    p.detect = detect;
    return steadyRms(p, 0.8f);  // -4.95 dBFS: above the 20:1 button's -6 dB knee, but
                                 // 0.8 peak stays in the linear Sat region (sat noon = identity)
  };
  const float side = modeRms(1.0);  // detent 4 = Side
  const float mid = modeRms(0.75f);   // detent 3 = Mid (3/4 = 0.75, the 0..1 param)
  const float dry = 0.8f / std::sqrt(2.0);
  EXPECT_NEAR(side, dry, 2e-3f) << "Side on a mono tone must be inaudible (no GR)";
  EXPECT_LT(mid, side - 1e-4f) << "Mid must compress the mono tone";
}

// Detection-mode routing on a STEREO input (L != R): the five detents must
// produce genuinely different output. Dual (per-channel) vs Reversed
// (cross-driven) swap WHICH detector drives WHICH output channel; Linked
// (L+R) vs Mid (0.5(L+R)) differ by the documented 6 dB drive factor --
// through the GR law that reads as a steady level separation (the hotter
// Linked drive compresses deeper, but its 6 dB head start keeps its output
// louder), never equality.
TEST(FetCompressorTest, DetectModesDifferOnStereoInput) {
  // L hot, R half its level (-6 dB): the L detector engages, the R detector
  // idles at the 20:1 button's -6 dB baseline -- the two drive profiles are
  // clearly distinct, so cross-driving them is measurable.
  const std::vector<float> inL = tone(0.9f, 440.0f, 8192);
  const std::vector<float> inR = tone(0.45f, 440.0f, 8192);
  auto runMode = [&](double detect) {
    FetCompressor d;
    d.prepare(kFs);
    FetCompressor::Params p;
    p.ratio = 0.75;  // 20:1
    p.threshold = FetCompressor::baselineThresholdNorm(4);  // -6 dB baseline
    p.detect = detect;
    d.setParams(p);
    return renderStereo(d, inL, inR);
  };
  // Dual (detent 1) vs Reversed (detent 2): sample-wise difference -- each
  // mode assigns the hot-L GR and the idle-R GR to the opposite channels.
  const auto dual = runMode(0.25);
  const auto rev = runMode(0.5);
  float maxDiff = 0.0f;
  for (size_t i = 2048; i < dual.first.size(); ++i) {
    maxDiff = std::max(maxDiff, std::fabs(dual.first[i] - rev.first[i]));
    maxDiff = std::max(maxDiff, std::fabs(dual.second[i] - rev.second[i]));
  }
  EXPECT_GT(maxDiff, 1e-3f) << "Dual and Reversed must differ on L != R input";

  // Linked (detent 0) vs Mid (detent 3): the 6 dB drive factor. Both modes
  // apply the SAME per-channel input (L), so the separation is purely the
  // GR difference the two drives produce: the 6 dB hotter Linked drive
  // compresses deeper and its output is the QUIETER one. Measured ~-3.7 dB
  // at 20:1 (the soft knee + feedback settle eat more than half of the raw
  // 6 dB factor). The contract is the SEPARATION and its direction, not the
  // exact figure.
  const auto linked = runMode(0.0);
  const auto mid = runMode(0.75);
  const float linkedRms = rms(linked.first, 2048, 8192 - 2048);
  const float midRms = rms(mid.first, 2048, 8192 - 2048);
  EXPECT_LT(linkedRms, midRms * 0.85f)
      << "the 6 dB hotter Linked drive must compress deeper (quieter output)";
  EXPECT_GT(linkedRms, midRms * 0.45f)
      << "the GR law's image of the 6 dB factor is ~-3.7 dB, not a raw 6 dB+ spread";
}

// The side-chain HPF: a 50 Hz tone is compressed with the default (~100 Hz)
// HPF, but passes flat when the HPF is pushed past the tone (1200 Hz at max).
// 50 Hz at 48 kHz is 960 samples/cycle; 9600 samples = exactly 10 cycles so
// the window RMS is exact (a non-aligned window's RMS deviates by ~0.05%).
TEST(FetCompressorTest, ScHighPassChangesDetection) {
  auto lowRms = [](double scHp) {
    FetCompressor::Params p;
    p.ratio = 0.75;  // 20:1
    p.scHp = scHp;
    FetCompressor d;
    d.prepare(kFs);
    d.setParams(p);
    const std::vector<float> out = render(d, tone(0.8f, 50.0, 9600));
    return rms(out, 0, 9600);
  };
  const float hpfLow = lowRms(0.0);   // 20 Hz: the 50 Hz tone is detected
  const float hpfHigh = lowRms(1.0);  // 1200 Hz: the 50 Hz tone is not
  const float dry = 0.8f / std::sqrt(2.0);
  EXPECT_LT(hpfLow, dry - 1e-4f) << "with the HPF below the tone, GR must apply";
  EXPECT_NEAR(hpfHigh, dry, 1e-3f) << "with the HPF past the tone, no GR";
}

// The side-chain LPF (mirror of ScHighPassChangesDetection): an 8 kHz tone
// is detected with the LPF open (20 kHz max) but NOT with it closed past
// the tone (3 kHz min: the 2-pole -12 dB/oct stage is ~-16 dB at 8 kHz,
// leaving the detector far below the 20:1 button's -6 dB baseline).
TEST(FetCompressorTest, ScLowPassChangesDetection) {
  auto highRms = [](double scLp) {
    FetCompressor::Params p;
    p.ratio = 0.75;  // 20:1
    p.threshold = FetCompressor::baselineThresholdNorm(4);  // -6 dB baseline
    p.scLp = scLp;
    FetCompressor d;
    d.prepare(kFs);
    d.setParams(p);
    // reset() copies the SC targets -> live coefficients: without it the
    // LPF would START at the default (open, 20 kHz) and ramp toward the
    // target over ~10 ms, charging the envelope with detected highs before
    // the closed leg's window opens.
    d.reset();
    const std::vector<float> out = render(d, tone(0.8f, 8000.0, 9600));
    return rms(out, 1920, 9600 - 1920);  // settled (skips the envelope charge)
  };
  const float lpfOpen = highRms(1.0);   // 20 kHz: the 8 kHz tone is detected
  const float lpfClosed = highRms(0.0); // 3 kHz: the tone is ~-16 dB down
  const float dry = 0.8f / std::sqrt(2.0);
  EXPECT_LT(lpfOpen, dry * 0.7f) << "with the LPF above the tone, GR must apply";
  EXPECT_NEAR(lpfClosed, dry, 1e-3f) << "with the LPF past the tone, no GR";
}

// P0: every knob, swept alone across its 0..1 range (with the others at the
// same value), keeps the output finite and bounded.
TEST(FetCompressorTest, AllKnobsBoundedFinite) {
  const std::vector<float> in = burstThenSilence(0.9f, 2048, 8192);
  const double grid[7] = {0.0, 0.1, 0.25, 0.5, 0.75, 0.9, 1.0};
  for (double v : grid) {
    FetCompressor d;
    d.prepare(kFs);
    FetCompressor::Params p;
    p.ratio = v;
    p.threshold = v;
    p.mid = v;
    p.attack = v;
    p.release = v;
    p.sag = v;
    p.scHp = v;
    p.scLp = v;
    p.scBand = v;
    p.scBandGain = v;
    p.detect = v;
    p.body = v;
    p.presence = v;
    p.sat = v;
    d.setParams(p);
    const std::vector<float> out = render(d, in);
    for (float s : out)
      EXPECT_TRUE(std::isfinite(s)) << "v=" << v;
    // The saturator is BOUNDED now (tanh shoulder: ceiling 1.0 pre-make-up,
    // kSatMake*1.0 ~ 1.133 in non-All modes), so the old unbounded-drive
    // stack (x3.98 corner gain + the +8 dB shelves) is gone: the cap is the
    // bounded-shaper ceiling under the worst-case +8/+8/+8 dB tone-EQ stack.
    // Measured worst corner on this grid: v=1.0 -> peak 3.124; 5.0 leaves
    // ~1.6x headroom.
    EXPECT_LT(peak(out), 5.0f) << "v=" << v;
  }
}

TEST(FetCompressorTest, DetentScalesStoreEveryDetent) {
  // Regression: the detent snap was INTEGER division (lround(v*n)/n with an
  // int n): 1/4 == 0, 2/4 == 0, 3/4 == 0, so every middle detent stored 0
  // and only the top position survived -- the ratio knob could only reach
  // 4:1/All, Attack/Release were stuck on 1.
  const struct {
    const t3k::ui::KnobScale* s;
    int n;
  } cases[] = {
      {&t3k::ui::scales::fetRatio(), 5},
      {&t3k::ui::scales::fetAttack(), 6},
      {&t3k::ui::scales::fetRelease(), 6},
      {&t3k::ui::scales::fetDetect(), 4},  // 5 detents, snapped to k/4
  };
  for (const auto& c : cases)
    for (int i = 0; i <= c.n; ++i) {
      const double pos = i / static_cast<double>(c.n);
      EXPECT_DOUBLE_EQ(t3k::ui::knobToStored(*c.s, pos), pos)
          << "n=" << c.n << " i=" << i;
    }
}

TEST(FetCompressorTest, BodyPresenceFlatAtNoon) {
  // Both shelves at 0 dB are the exact identity (verified numerically), so
  // noon must be a true bypass: unity gain, zero phase shift. 150 Hz and
  // 4 kHz tones (one on each shelf's band), 0.2 amp: the Linked detector sees
  // L+R = 0.4 peak (-8 dB, below the 20:1 knee) so there is no GR; 7680
  // samples = 24 cycles of 150 Hz and 640 of 4 kHz (cycle-aligned).
  auto flat = [](double hz) {
    FetCompressor d;
    d.prepare(kFs);
    FetCompressor::Params p;
    p.ratio = 0.75;  // 20:1
    p.threshold = 7.0 / 9.0;  // the 20:1 baseline (-6 dB), so a 0.2-amp tone is below the knee
    d.setParams(p);
    const std::vector<float> in = tone(0.2f, static_cast<float>(hz), 7680);
    const std::vector<float> out = render(d, in);
    EXPECT_NEAR(rms(out, 0, 7680), rms(in, 0, 7680), 1e-3f);
  };
  flat(150.0);
  flat(4000.0);
}

TEST(FetCompressorTest, BodyBendsLowShelf) {
  // Max Body (+8 dB low shelf @180 Hz) lifts 150 Hz ~+8 dB and leaves 4 kHz
  // at ~0 dB; min Body cuts 150 Hz ~-8 dB. The two tones must separate by a
  // wide margin in both directions.
  auto pair = [](double body) {
    auto run = [body](double hz) {
      FetCompressor d;
      d.prepare(kFs);
      FetCompressor::Params p;
      p.ratio = 0.75;
      p.threshold = 7.0 / 9.0;  // 20:1 baseline (-6 dB): 0.2 amp is below the knee -> no GR
      p.body = body;
      d.setParams(p);
      const std::vector<float> in = tone(0.2f, static_cast<float>(hz), 7680);
      // The shelf ramps its COEFFICIENTS identity -> target over ~10 ms
      // (zipper-free); a coefficient ramp is not a gain blend, so measure from
      // 1920 (40 ms, ~98% settled). 5760 = 6x960 stays cycle-aligned for both
      // 150 Hz and 4 kHz.
      return rms(render(d, in), 1920, 5760);
    };
    return std::make_pair(run(150.0), run(4000.0));
  };
  const auto up = pair(1.0);
  EXPECT_GT(up.first, up.second * 1.5) << "max Body must lift the lows";
  const auto down = pair(0.0);
  EXPECT_GT(down.second, down.first * 1.5) << "min Body must cut the lows";
}

TEST(FetCompressorTest, PresenceBendsHighShelf) {
  // Max Presence (+8 dB high shelf @3.2 kHz) lifts 4 kHz ~+8 dB and leaves
  // 150 Hz at ~0 dB; min Presence cuts 4 kHz ~-8 dB.
  auto pair = [](double pres) {
    auto run = [pres](double hz) {
      FetCompressor d;
      d.prepare(kFs);
      FetCompressor::Params p;
      p.ratio = 0.75;
      p.threshold = 7.0 / 9.0;  // 20:1 baseline (-6 dB): 0.2 amp is below the knee -> no GR
      p.presence = pres;
      d.setParams(p);
      const std::vector<float> in = tone(0.2f, static_cast<float>(hz), 7680);
      return rms(render(d, in), 1920, 5760);  // ~98% settled (skips the coeff ramp); 5760 = 6x960 cycle-aligned
    };
    return std::make_pair(run(150.0), run(4000.0));
  };
  const auto up = pair(1.0);
  EXPECT_GT(up.second, up.first * 1.5) << "max Presence must lift the highs";
  const auto down = pair(0.0);
  EXPECT_GT(down.first, down.second * 1.5) << "min Presence must cut the highs";
}

TEST(FetCompressorTest, MidIsFlatAtNoon) {
  // Mid at 0.5 (0 dB) is a true bypass: 850 Hz (the bell center), 150 Hz and
  // 4 kHz all pass flat. 7680 = 8x960 cycle-aligned for 150 Hz + 4 kHz; the
  // 850 Hz windowing error is ~0.5% (17 cycles), well under the tolerance.
  auto run = [](double hz) {
    FetCompressor d;
    d.prepare(kFs);
    FetCompressor::Params p;
    p.ratio = 0.75;
    p.threshold = 7.0 / 9.0;  // 20:1 baseline (-6 dB): 0.2 amp below the knee -> no GR
    p.mid = 0.5;              // 0 dB = true bypass
    d.setParams(p);
    const std::vector<float> in = tone(0.2f, static_cast<float>(hz), 7680);
    return rms(render(d, in), 1920, 5760);  // settled (skips the coeff ramp)
  };
  const double dry = 0.2 / std::sqrt(2.0);
  for (double hz : {850.0, 150.0, 4000.0})
    EXPECT_NEAR(run(hz), dry, 1e-3) << "h=" << hz << " Hz must be flat at 0 dB";
}

TEST(FetCompressorTest, MidBendsPeakingBell) {
  // Max Mid (+8 dB peaking @850 Hz) lifts 850 Hz ~+8 dB and leaves 150 Hz +
  // 4 kHz near 0 dB; min Mid scoops 850 Hz ~-8 dB. The 850 Hz tone must
  // separate from the flanks in both directions.
  auto run = [](double mid, double hz) {
    FetCompressor d;
    d.prepare(kFs);
    FetCompressor::Params p;
    p.ratio = 0.75;
    p.threshold = 7.0 / 9.0;
    p.mid = mid;
    d.setParams(p);
    const std::vector<float> in = tone(0.2f, static_cast<float>(hz), 7680);
    return rms(render(d, in), 1920, 5760);  // settled (skips the coeff ramp)
  };
  const double cUp = run(1.0, 850.0), lUp = run(1.0, 150.0), hUp = run(1.0, 4000.0);
  EXPECT_GT(cUp, lUp * 1.5) << "max Mid must lift 850 Hz over the low flank";
  EXPECT_GT(cUp, hUp * 1.5) << "max Mid must lift 850 Hz over the high flank";
  const double cDn = run(0.0, 850.0), lDn = run(0.0, 150.0), hDn = run(0.0, 4000.0);
  EXPECT_GT(lDn, cDn * 1.5) << "min Mid must scoop 850 Hz below the low flank";
  EXPECT_GT(hDn, cDn * 1.5) << "min Mid must scoop 850 Hz below the high flank";
}

TEST(FetCompressorTest, SatIsTransparentAtNoon) {
  // Non-All modes: the shaper is gain-compensated (kSatMake inverts the
  // 0.75/0.85 core), so noon is a transparent pass at low levels (0.2 amp
  // never leaves the core; Linked peak 0.4 = -8 dB is below the 20:1 knee so
  // there is no GR). 500 Hz = 96 samples/cycle, 9216 = 96 cycles.
  // MEASURED from sample 2048: setParams moves thrDb_ and the applied
  // threshold ramps (~8 ms one-pole), so the first ~40 ms can carry extra GR
  // while the threshold catches up -- the settled window is the contract.
  FetCompressor d;
  d.prepare(kFs);
  FetCompressor::Params p;
  p.ratio = 0.75;  // 20:1
  p.threshold = 7.0 / 9.0;  // 20:1 baseline (-6 dB): 0.2 amp is below the knee -> no GR
  d.setParams(p);
  const std::vector<float> in = tone(0.2f, 500.0f, 9216);
  const std::vector<float> out = render(d, in);
  EXPECT_NEAR(rms(out, 2048, 9216 - 2048), rms(in, 2048, 9216 - 2048), 1e-3f)
      << "Sat at noon must be transparent in non-All modes";

  // The knee itself (0.85 = kClipC): the shoulder meets the core at value
  // 0.75 with matching slope, and kSatMake inverts the core -- the knee
  // point must ALSO pass transparently (C1 + make-up pinned end to end).
  // Threshold parked at +6 dB so the 1.7 Linked peak (+4.6 dB) stays under
  // it (no GR), and the 0.85 amp probe never leaves the linear core.
  FetCompressor e;
  e.prepare(kFs);
  FetCompressor::Params q;
  q.ratio = 0.75;  // 20:1
  q.threshold = 1.0;  // +6 dB
  e.setParams(q);
  const std::vector<float> kneeIn = tone(0.85f, 500.0f, 9216);
  const std::vector<float> kneeOut = render(e, kneeIn);
  EXPECT_NEAR(rms(kneeOut, 2048, 9216 - 2048), rms(kneeIn, 2048, 9216 - 2048), 1e-3f)
      << "Sat at noon must be transparent AT the knee too";
}

TEST(FetCompressorTest, SatDrivesHarder) {
  // All mode: max Sat pushes ~2x into the bounded tanh-shoulder shaper, so
  // the peak rises well above noon while riding the shaper's 1.0 ceiling
  // (All mode applies no make-up).
  auto run = [](double sat) {
    FetCompressor d;
    d.prepare(kFs);
    FetCompressor::Params p;
    p.ratio = 1.0;  // All: flat + drive
    p.sat = sat;
    d.setParams(p);
    const std::vector<float> in = tone(0.6f, 500.0f, 9216);
    return render(d, in);
  };
  const std::vector<float> noon = run(0.5);
  const std::vector<float> hot = run(1.0);
  EXPECT_GT(peak(hot), peak(noon) * 1.2f) << "max Sat must drive harder";
  for (float s : hot)
    EXPECT_TRUE(std::isfinite(s));
  // Max Sat (+12 dB = x3.98) on the 0.6 tone drives 2.39 into the shaper:
  // the peak rides the 1.0 ceiling (0.75 + 0.25*tanh(0.529*(2.39-0.85)/0.15)
  // ~ 1.0) -- the bounded-shoulder ceiling, not the old unbounded 4.0.
  EXPECT_LE(peak(hot), 1.001f) << "the soft-clip ceiling is 1.0 in All mode";
}

// ---------------------------------------------------------------------------
// Audit regressions: bounded saturator, soft knee, prepare()/reset(), the
// All-mode detection early-out, threshold smoothing, GR meter parity.
// ---------------------------------------------------------------------------

// Regression (audit MAJOR): the saturator EXPANDED above the knee -- the old
// upper leg had slope 1.667 with no clamp, and the non-All make-up (x1.1333)
// turned an input of 1.0 into an output of 1.133. The tanh-shoulder rewrite
// must be BOUNDED (ceiling 1.0 pre-make-up), odd-symmetric and strictly
// non-expanding: the output peak never exceeds the input peak, and the slope
// above the knee is gentler than the core slope (saturation, not expansion).
TEST(FetCompressorTest, SaturatorIsBoundedAndNonExpanding) {
  // All mode (flat GR, no make-up): the ceiling is exactly 1.0.
  auto runAll = [](double sat, float amp) {
    FetCompressor d;
    d.prepare(kFs);
    FetCompressor::Params p;
    p.ratio = 1.0;  // All
    p.sat = sat;
    d.setParams(p);
    return peak(render(d, tone(amp, 500.0f, 9216)));
  };
  for (float amp : {4.0f, 10.0f}) {
    EXPECT_LE(runAll(0.5, amp), 1.0001f) << "noon Sat, amp " << amp;
    EXPECT_LE(runAll(1.0, amp), 1.0001f) << "max Sat, amp " << amp;
    // No expansion: the output peak never exceeds the input peak.
    EXPECT_LT(runAll(0.5, amp), amp) << "amp " << amp;
  }
  // Non-All: the documented ceiling is kSatMake * 1.0 ~ 1.1334 (GR pulls
  // first, then the bounded shaper + make-up).
  {
    FetCompressor d;
    d.prepare(kFs);
    FetCompressor::Params p;
    p.ratio = 0.4;  // 8:1
    p.threshold = FetCompressor::baselineThresholdNorm(2);
    p.sat = 1.0;  // max Sat
    d.setParams(p);
    EXPECT_LE(peak(render(d, tone(10.0f, 500.0f, 9216))), 1.1335f)
        << "the non-All ceiling is kSatMake * 1.0";
  }
  // Slope above the knee gentler than below (indirect, via the block): the
  // incremental gain from 2.0 -> 4.0 amp must be far below the sub-knee
  // core slope (0.75/0.85 ~ 0.882).
  const float p05 = runAll(0.5, 0.5f);  // core: 0.5 * 0.75/0.85
  const float p1 = runAll(0.5, 1.0f);   // shoulder
  const float p2 = runAll(0.5, 2.0f);   // deep shoulder
  const float p4 = runAll(0.5, 4.0f);   // ceiling
  const float belowKnee = p05 / 0.5f;        // core slope ~0.882
  const float aboveKnee = (p4 - p2) / 2.0f;  // incremental 2 -> 4
  EXPECT_LT(aboveKnee, belowKnee * 0.5f) << "saturation, not expansion";
  // Monotone, approaching (never passing) the ceiling.
  EXPECT_GT(p1, p05);
  EXPECT_GT(p2, p1);
  EXPECT_GE(p4, p2);
  EXPECT_LE(p4, 1.0001f);
}

// Regression (audit): the GR law was a HARD knee (GR = A*max(0, over)). The
// standalone law must be the textbook two-piece quadratic soft knee (the
// house vcaLawDb shape): zero GR at/below the threshold, a parabola rising
// from zero slope across the 6 dB knee, and the FULL (1 - 1/R) slope above
// it -- C1 at both joints, never ceilinged. Pinned at the law level.
TEST(FetCompressorTest, SoftKneeLawIsC1AndFullSlopeAboveKnee) {
  const float A = 1.0f - 1.0f / 4.0f;  // 4:1 slope = 0.75
  const float K = static_cast<float>(FetCompressor::kKneeDb);  // 6
  // Below/at the threshold: no GR, and a ~zero onset slope (smooth).
  EXPECT_FLOAT_EQ(FetCompressor::softKneeGrDb(-1.0f, 4.0f), 0.0f);
  EXPECT_FLOAT_EQ(FetCompressor::softKneeGrDb(0.0f, 4.0f), 0.0f);
  const float eps = 0.01f;
  EXPECT_LT(FetCompressor::softKneeGrDb(eps, 4.0f), 0.01f * A * eps)
      << "the knee must leave the threshold at ~zero slope (a hard knee gave A*eps)";
  // Mid-knee (over = K/2 = 3 dB): the incremental GR rate is HALF the full
  // rate -- the smooth-onset property.
  const float midSlope =
      FetCompressor::softKneeGrDb(3.5f, 4.0f) - FetCompressor::softKneeGrDb(2.5f, 4.0f);
  EXPECT_NEAR(midSlope, 0.5f * A, 0.01f);
  // C1 at the top of the knee: value A*K/2 and slope A on BOTH sides.
  EXPECT_NEAR(FetCompressor::softKneeGrDb(K, 4.0f), 0.5f * A * K, 1e-4f);
  const float dLeft =
      (FetCompressor::softKneeGrDb(K, 4.0f) - FetCompressor::softKneeGrDb(K - eps, 4.0f)) / eps;
  const float dRight =
      (FetCompressor::softKneeGrDb(K + eps, 4.0f) - FetCompressor::softKneeGrDb(K, 4.0f)) / eps;
  EXPECT_NEAR(dLeft, A, 0.01f);
  EXPECT_NEAR(dRight, A, 0.01f);
  // Above the knee: the FULL (1 - 1/R) slope, un-ceilinged (the GR keeps
  // following the slope -- no flattening; the sibling fetLawDb's soft
  // ceiling is explicitly NOT the standalone law).
  EXPECT_NEAR(FetCompressor::softKneeGrDb(12.0f, 4.0f), A * (12.0f - 0.5f * K), 1e-4f);
  EXPECT_NEAR(FetCompressor::softKneeGrDb(40.0f, 4.0f) - FetCompressor::softKneeGrDb(30.0f, 4.0f),
              A * 10.0f, 1e-3f);
  // Ratio scaling + the degenerate ratio.
  EXPECT_GT(FetCompressor::softKneeGrDb(20.0f, 12.0f), FetCompressor::softKneeGrDb(20.0f, 4.0f));
  EXPECT_FLOAT_EQ(FetCompressor::softKneeGrDb(10.0f, 1.0f), 0.0f);
}

// Block-level soft knee: the smooth onset reads end to end -- a tone 1 dB
// over the threshold compresses only a whisper (the hard knee gave ~0.48 dB
// settled), the GR grows monotonically with level, and 3 dB over gets far
// less than half of what well above gets.
TEST(FetCompressorTest, SoftKneeBlockSmoothOnset) {
  // Settled GR (dB) of a 440 Hz tone whose Linked (L+R) peak sits `overDb`
  // above the threshold. 4:1, noon Sat (a transparent pass below the knee,
  // so the rms ratio reads the GR cleanly).
  auto grAt = [](float overDb) {
    constexpr double thrDb = -24.0;  // the 4:1 baseline
    FetCompressor::Params p;
    p.ratio = 0.2;  // 4:1 detent
    p.threshold = FetCompressor::thresholdNormFromDb(thrDb);
    p.sat = 0.5;  // noon
    const double driveLin = std::pow(10.0, (thrDb + overDb) / 20.0);
    const float amp = static_cast<float>(driveLin / 2.0);  // Linked sees L+R
    const float out = steadyRms(p, amp);
    return 20.0f * std::log10f((amp / std::sqrt(2.0f)) / out);
  };
  const float gNear = grAt(1.0f);   // 1 dB over
  const float gMid = grAt(3.0f);    // 3 dB over (mid-knee)
  const float gFar = grAt(12.0f);   // well above
  EXPECT_GT(gNear, 0.0f) << "1 dB over must still compress a little";
  EXPECT_LT(gNear, 0.2f) << "smooth onset: far below the hard knee's ~0.48 dB";
  EXPECT_LT(gMid, 0.5f * gFar) << "3 dB over gets far less than half the well-above GR";
  EXPECT_LT(gNear, gMid);
  EXPECT_LT(gMid, gFar);
}

// Regression (audit): reset() had ZERO callers -- prepare() never cleared
// the detector/envelope/filter state, so a re-prepare (init / sample-rate
// change) carried a charged envelope into the fresh context. prepare() now
// calls reset(): the first samples after a re-prepare behave as if the
// engine were new (the envelope starts at 0), and the SC EQ tuning survives
// (the SC setters keep the biquad targets current, so reset()'s
// targets -> live copy preserves it).
TEST(FetCompressorTest, PrepareResetsDetectorState) {
  FetCompressor::Params p;
  p.ratio = 0.4;  // 8:1
  p.threshold = FetCompressor::baselineThresholdNorm(2);  // -18 dB

  // Charge the detector hard: deep, settled GR. NOTE: the default SC HPF
  // (100 Hz) must stay for the 440 Hz charge -- a 1.2 kHz SC HPF would
  // attenuate the charge tone ~17 dB in the detector and never reach deep
  // GR (the SC-preservation check below sets scHp separately).
  FetCompressor d;
  d.prepare(kFs);
  d.setParams(p);
  const std::vector<float> hot = tone(0.9f, 440.0f, 8192);
  render(d, hot);
  ASSERT_LT(d.gainReductionDb(), -6.0f) << "sanity: the hot tone must be compressed";

  // Re-prepare (the house init / sample-rate-change path): every state must
  // come back fresh. The first ~16 samples of the same hot tone pass at
  // unity (envelope 0 -> no GR until it charges); WITHOUT the reset the
  // charged state (env/grPrev ~0.3) compressed from sample 1.
  d.prepare(kFs);
  const std::vector<float> out = render(d, hot);
  EXPECT_GT(rms(out, 0, 16), rms(hot, 0, 16) * 0.9f)
      << "the envelope must start at 0 after prepare() (no residual GR)";
  // ...and the re-prepared engine still compresses once the envelope
  // re-charges (the reset cleared state, it did not disable the engine).
  EXPECT_LT(d.gainReductionDb(), -6.0f) << "the re-prepared engine must still compress";

  // The SC tuning survives a bare reset(): move the SC HPF to 1.2 kHz, then
  // reset() must preserve it (targets -> live). Before the fix the SC
  // setters wrote the LIVE coefficients only, so reset() restored the
  // identity targets and the 50 Hz tone got compressed.
  p.scHp = 1.0;
  d.setParams(p);
  d.reset();
  const std::vector<float> low = tone(0.5f, 50.0f, 4096);
  const std::vector<float> lowOut = render(d, low);
  EXPECT_NEAR(rms(lowOut, 0, 4096), rms(low, 0, 4096), 2e-3f)
      << "50 Hz must stay out of detection after reset() (SC HPF preserved)";
}

// The sample-rate-derived coefficient path: every one-pole is
// coef = 1 - exp(-1/(t*sr)), so the ~8 ms threshold-smoothing time constant
// is WALL-CLOCK -- the SAMPLE COUNT to settle a slam scales with the rate
// (a fixed per-sample coefficient -- rate-independent -- would settle in
// EQUAL sample counts at both rates). Counts the samples from a full-range
// slam (-24 -> +6 dB) until the GR meter idles at 48 kHz vs 96 kHz and
// pins the 2x sample-count law; also exercises the re-prepare reset at a
// non-native rate (the engine's state must come back fresh at 96 kHz too).
TEST(FetCompressorTest, SampleRateSwitchRescalesThresholdSmoothing) {
  auto settleSamples = [](double sr) {
    FetCompressor d;
    d.prepare(sr);
    FetCompressor::Params p;
    p.ratio = 0.4;  // 8:1
    p.threshold = FetCompressor::thresholdNormFromDb(-24.0);
    d.setParams(p);
    // The tone at THIS rate (440 Hz, 0.5 amp): charge the detector deep.
    auto toneAt = [&](int len) {
      std::vector<float> v;
      v.reserve(static_cast<size_t>(len));
      const double w = 2.0 * M_PI * 440.0 / sr;
      for (int i = 0; i < len; ++i)
        v.push_back(static_cast<float>(0.5 * std::sin(w * static_cast<double>(i))));
      return v;
    };
    {
      const std::vector<float> charge = toneAt(8192);
      juce::AudioBuffer<float> buf(2, 8192);
      buf.clear();
      for (int i = 0; i < 8192; ++i)
        buf.setSample(0, i, charge[static_cast<size_t>(i)]),
        buf.setSample(1, i, charge[static_cast<size_t>(i)]);
      d.process(buf);
    }
    if (!(d.gainReductionDb() < -6.0f))
      return -1;  // sanity failed: the charge never compressed
    // Slam the threshold to +6 dB; count samples (64-sample granularity --
    // the settle is a few ms, so coarse blocks would quantise the ratio)
    // until the meter idles.
    p.threshold = FetCompressor::thresholdNormFromDb(6.0);
    d.setParams(p);
    int settled = -1;
    for (int b = 0; b < 512 && settled < 0; ++b) {  // cap: 512 x 64 = 32768 samples
      const std::vector<float> block = toneAt(64);
      juce::AudioBuffer<float> buf(2, 64);
      buf.clear();
      for (int i = 0; i < 64; ++i)
        buf.setSample(0, i, block[static_cast<size_t>(i)]),
        buf.setSample(1, i, block[static_cast<size_t>(i)]);
      d.process(buf);
      if (d.gainReductionDb() > -1.0f)
        settled = (b + 1) * 64;
    }
    return settled;
  };
  const int at48 = settleSamples(48000.0);
  const int at96 = settleSamples(96000.0);
  ASSERT_GT(at48, 0) << "the 48 kHz slam must release (meter idles within the cap)";
  ASSERT_GT(at96, 0) << "the 96 kHz slam must release (meter idles within the cap)";
  // Same wall-clock constant -> the 96 kHz settle takes ~2x the SAMPLES
  // (each sample advances the one-pole twice as fast, but there are twice
  // as many per second). The band leaves room for the envelope/feedback
  // dynamics around the pure threshold ramp; a rate-INDEPENDENT per-sample
  // coefficient would give a ratio of ~1 and fail the lower bound.
  const double ratio = static_cast<double>(at96) / static_cast<double>(at48);
  EXPECT_GT(ratio, 1.4) << "48k settled in " << at48 << ", 96k in " << at96;
  EXPECT_LT(ratio, 2.8) << "48k settled in " << at48 << ", 96k in " << at96;
}

// Regression (audit): in All mode the detectors used to run per sample with
// the GR forced to 1 -- wasted CPU, and detector state could leak across a
// mode switch. The early-out skips detection entirely: the output must be
// the saturation-only path, INVARIANT to every detection param and to any
// charged detector state (unity GR preserved).
TEST(FetCompressorTest, AllModeEarlyOutIsSaturationOnly) {
  auto runAll = [](double thr, double detect, bool precharge) {
    FetCompressor d;
    d.prepare(kFs);
    if (precharge) {
      // Charge the detectors deep in 8:1 first...
      FetCompressor::Params q;
      q.ratio = 0.4;  // 8:1
      d.setParams(q);
      render(d, tone(0.9f, 440.0f, 4096));
      EXPECT_LT(d.gainReductionDb(), -6.0f);
    }
    FetCompressor::Params p;
    p.ratio = 1.0;  // All
    p.threshold = thr;
    p.detect = detect;
    p.sat = 0.5;  // noon
    d.setParams(p);
    EXPECT_TRUE(d.isAllMode());
    const std::vector<float> out = render(d, tone(0.9f, 440.0f, 4096));
    // The early-out idles the meter on every sample -- checked AFTER the
    // render: a precharge leaves a charged meter value until process() runs.
    EXPECT_EQ(d.gainReductionDb(), 0.0f) << "All mode idles the GR meter";
    return out;
  };
  const std::vector<float> a = runAll(0.0, 0.0, false);  // thr -48 dB, Linked, fresh
  const std::vector<float> b = runAll(1.0, 1.0, false);  // thr +6 dB, Side
  const std::vector<float> c = runAll(0.0, 1.0, true);   // detectors pre-charged deep
  for (size_t i = 0; i < a.size(); ++i) {
    ASSERT_NEAR(a[i], b[i], 1e-6f)
        << "detection params must not touch All mode (sample " << i << ")";
    // c's precharge leaves the identity-EQ recursion's float-noise floor
    // behind (~ulp(signal)/0.0165 * k1 ~ 1e-5 at 0.9-amp peaks; ~0 where
    // the tone starts). A genuine detector-state leak would be O(0.06) of
    // signal -- three orders above this bound.
    // The first 1024 samples are EXEMPT for c only: the applied-gain step
    // smoothing (kGainSmoothSec ~2 ms = 96 samples at 48k, the detent-click
    // fix) deliberately GLIDES the residual gain of the pre-charged 8:1
    // state toward unity across the mode switch instead of stepping it --
    // that glide IS the state the test used to pin as absent. Settle math:
    // residual <= 0.9 * 0.75 * exp(-n/96) < 1e-3 needs n > ~630; 1024
    // (~10.7 tau) leaves margin. From sample 1024 the leak bound is
    // unchanged -- a genuine detector-state leak is O(0.06) of signal.
    if (i >= 1024)
      ASSERT_NEAR(a[i], c[i], 1e-3f)
          << "charged detector state must not leak into All mode (sample " << i << ")";
  }
  // Unity GR end to end: a quiet tone through All mode is EXACTLY the core
  // gain (0.75/0.85) at any threshold -- no reduction, no saturation (0.4
  // stays in the linear core).
  FetCompressor d;
  d.prepare(kFs);
  FetCompressor::Params p;
  p.ratio = 1.0;  // All
  p.threshold = 0.0;  // -48 dB: would crush 0.4 if detection ran
  d.setParams(p);
  const std::vector<float> in = tone(0.4f, 440.0f, 8192);
  const std::vector<float> out = render(d, in);
  const float core = 0.75f / 0.85f;
  float maxDiff = 0.0f;
  for (size_t i = 0; i < in.size(); ++i)
    maxDiff = std::max(maxDiff, std::fabs(out[i] - in[i] * core));
  // 1e-4 not 1e-5: the identity EQ recursion carries a float-noise floor
  // ~ulp(signal)/0.0165 (measured 1.56e-5 here); a genuine GR leak would be
  // >= 3 dB (>= 0.07 of signal) -- two orders above this bound.
  EXPECT_LT(maxDiff, 1e-4f) << "unity GR: the core gain only";
}

// Regression (audit): thrDb_ moved instantly on setParams while the
// threshold knob is a continuous -48..+6 dB face -- a fast turn stepped the
// GR (zipper). The applied threshold is now one-pole smoothed (~8 ms): a
// FULL-RANGE threshold slam mid-stream must move the gain in bounded
// per-sample steps (an unsmoothed 30 dB slam steps the gain ~4x in ONE
// sample).
TEST(FetCompressorTest, ThresholdSlamIsSmoothedPerSample) {
  FetCompressor d;
  d.prepare(kFs);
  FetCompressor::Params p;
  p.ratio = 0.4;  // 8:1 (A = 0.875)
  p.threshold = FetCompressor::thresholdNormFromDb(-24.0);
  p.sat = 0.5;  // noon: the 0.5 amp probe stays in the linear core, so
                // out/in reads the GR cleanly
  d.setParams(p);
  const std::vector<float> in = tone(0.5f, 440.0f, kBlock * 3);
  // Settle at -24 dB, then slam the threshold to +6 dB mid-stream.
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> out;
  out.reserve(in.size());
  auto runBlock = [&](size_t off) {
    for (int i = 0; i < kBlock; ++i)
      buf.setSample(0, i, in[off + static_cast<size_t>(i)]),
      buf.setSample(1, i, in[off + static_cast<size_t>(i)]);
    d.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
  };
  runBlock(0);
  p.threshold = FetCompressor::thresholdNormFromDb(6.0);  // full-range slam
  d.setParams(p);
  runBlock(static_cast<size_t>(kBlock));
  runBlock(2 * static_cast<size_t>(kBlock));
  // Sanity: the compressor really released (the slam is not a no-op).
  EXPECT_LT(rms(out, 0, 1024) / rms(in, 0, 1024), 0.5f)
      << "settled at -24 dB the 0.5 tone must be crushed";
  EXPECT_GT(rms(out, 2 * kBlock, 1024) / rms(in, 2 * kBlock, 1024), 0.9f)
      << "at +6 dB the threshold must have released";
  // The bound: across the slam, no per-sample gain change beyond a few %
  // (the ~8 ms one-pole + the envelope dynamics). An unsmoothed threshold
  // step would jump g by ~4x in a single sample.
  float maxRelStep = 0.0f;
  float gPrev = 0.0f;
  size_t lastI = 0;
  bool havePrev = false;
  for (size_t i = 1; i < out.size(); ++i) {
    // Skip near the zero crossings (the ratio is ill-conditioned there),
    // and only count a step between ADJACENT computed samples: a gap would
    // inflate the apparent change by the samples it spans.
    if (std::fabs(in[i]) < 0.02f || std::fabs(in[i - 1]) < 0.02f)
      continue;
    const float g = out[i] / in[i];
    if (havePrev && lastI + 1 == i)
      maxRelStep = std::max(maxRelStep, std::fabs(g / gPrev - 1.0f));
    gPrev = g;
    lastI = i;
    havePrev = true;
  }
  EXPECT_LT(maxRelStep, 0.05f) << "per-sample gain steps must stay bounded (zipper)";
}

// Regression (audit): ratio/attack/release are detent-quantised and the
// applied gain used to step by up to ~12 dB in ONE sample on a detent
// change (an audible click at high over-level). The applied gain is now
// one-pole smoothed (kGainSmoothSec ~2 ms -- faster than every release
// coefficient, so real dynamics pass through). A chain-style detent slam
// mid-stream (4:1@-24 -> 20:1@-6, WITH the threshold re-base the chain
// performs on a ratio change) must keep the per-sample gain step bounded --
// same metric as the threshold-slam test above (no tolerance change: the
// bound is identical because the smoothing only ever REDUCES per-sample
// steps).
TEST(FetCompressorTest, DetentGainStepIsSmoothed) {
  FetCompressor d;
  d.prepare(kFs);
  FetCompressor::Params p;
  p.ratio = 0.2;  // 4:1
  p.threshold = FetCompressor::thresholdNormFromDb(-24.0);
  p.sat = 0.5;  // noon: the 0.5 amp probe stays in the linear core, so
                // out/in reads the GR cleanly
  d.setParams(p);
  const std::vector<float> in = tone(0.5f, 440.0f, kBlock * 3);
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> out;
  out.reserve(in.size());
  auto runBlock = [&](size_t off) {
    for (int i = 0; i < kBlock; ++i)
      buf.setSample(0, i, in[off + static_cast<size_t>(i)]),
      buf.setSample(1, i, in[off + static_cast<size_t>(i)]);
    d.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
  };
  runBlock(0);
  // The chain-style slam: new detent + the threshold re-base that rides
  // with it (both move in one setParams, exactly as the fetRatio branch
  // does through the chain).
  p.ratio = 0.8;  // 20:1
  p.threshold = FetCompressor::thresholdNormFromDb(-6.0);
  d.setParams(p);
  runBlock(static_cast<size_t>(kBlock));
  runBlock(2 * static_cast<size_t>(kBlock));
  // Sanity: the gain really changed (deep at 4:1@-24 -> shallower at 20:1@-6).
  const float gBefore = rms(out, 0, 1024) / rms(in, 0, 1024);
  const float gAfter = rms(out, 2 * kBlock, 1024) / rms(in, 2 * kBlock, 1024);
  EXPECT_LT(gBefore, 0.5f) << "settled at 4:1@-24 the 0.5 tone must be crushed";
  EXPECT_GT(gAfter, gBefore + 0.1f) << "20:1@-6 must release toward unity";
  // The bound: across the slam, no per-sample gain change beyond a few %.
  // Unsmoothed, the ~8 dB step jumps g ~2.5x in a SINGLE sample; the ~2 ms
  // glide plus the envelope readjustment keeps every adjacent step small.
  float maxRelStep = 0.0f;
  float gPrev = 0.0f;
  size_t lastI = 0;
  bool havePrev = false;
  for (size_t i = 1; i < out.size(); ++i) {
    // Skip near the zero crossings (the ratio is ill-conditioned there),
    // and only count a step between ADJACENT computed samples.
    if (std::fabs(in[i]) < 0.02f || std::fabs(in[i - 1]) < 0.02f)
      continue;
    const float g = out[i] / in[i];
    if (havePrev && lastI + 1 == i)
      maxRelStep = std::max(maxRelStep, std::fabs(g / gPrev - 1.0f));
    gPrev = g;
    lastI = i;
    havePrev = true;
  }
  EXPECT_LT(maxRelStep, 0.05f) << "per-sample gain steps must stay bounded (detent click)";
}

// Regression (audit): during bypass/All the detector envelope FROZE at its
// last (possibly hot) value and thrSmoothDb_ kept ramping toward the 0 dB
// bypass threshold, so re-entering a compressing detent onto a quiet signal
// stamped a spurious GR decaying over the release (up to ~800 ms). Mode
// entry now re-seeds: fresh detector memory, applied threshold at its
// target, smoothed gain at unity. The first samples after re-entry must
// match a FRESH engine run with the same quiet signal -- and the saturated
// path is the exact identity below the clip knee at noon Sat, so the
// saturation crossfade cannot enter this comparison. Checked for BOTH idle
// detents (1:1 bypass and All).
TEST(FetCompressorTest, ModeReentryClearsFrozenDetector) {
  for (double idleRatio : {0.0, 1.0}) {  // 1:1 bypass, then All
    const std::vector<float> quiet = tone(0.05f, 440.0f, 2048);
    FetCompressor d;
    d.prepare(kFs);
    FetCompressor::Params p;
    p.ratio = 0.4;  // 8:1
    p.threshold = FetCompressor::thresholdNormFromDb(-18.0);
    d.setParams(p);
    render(d, tone(0.9f, 440.0f, 8192));  // charge the detector deep
    ASSERT_LT(d.gainReductionDb(), -6.0f) << "idle " << idleRatio;

    FetCompressor::Params idle = p;
    idle.ratio = idleRatio;
    d.setParams(idle);
    render(d, tone(0.9f, 440.0f, 4096));  // idle: detector frozen, threshold ramps to 0 dB

    // Re-enter 8:1 onto the quiet signal.
    d.setParams(p);
    const std::vector<float> reentered = render(d, quiet);
    // A fresh engine with the same params and the same quiet signal: the
    // re-entered engine must be indistinguishable from it (no frozen-state
    // residue). Float-noise floor only -- a genuine leak is O(percent).
    FetCompressor f;
    f.prepare(kFs);
    f.setParams(p);
    const std::vector<float> fresh = render(f, quiet);
    float maxDiff = 0.0f;
    for (size_t i = 0; i < quiet.size(); ++i)
      maxDiff = std::max(maxDiff, std::fabs(reentered[i] - fresh[i]));
    EXPECT_LT(maxDiff, 1e-3f)
        << "re-entry after idle detent " << idleRatio << " must match a fresh engine";
    // The GR meter must stay idle on the quiet signal (the frozen envelope
    // used to stamp dBs of spurious reduction here).
    EXPECT_GT(d.gainReductionDb(), -3.0f)
        << "re-entry after idle detent " << idleRatio << " must not stamp a spurious GR";
    // The engine is not disabled: a hot signal after re-entry still compresses.
    render(d, tone(0.9f, 440.0f, 8192));
    EXPECT_LT(d.gainReductionDb(), -6.0f)
        << "the re-entered engine must still compress (idle " << idleRatio << ")";
  }
}

// GR meter parity (StudioCompressor pattern): the engine publishes the most
// recent sample's applied reduction via gainReductionDb() (-60..0, 0 =
// idle), which Processor.cpp stores negated on ChainBlock::fetGrMeterDb for
// the getMeterLevels "gr" payload.
TEST(FetCompressorTest, GrMeterExposure) {
  FetCompressor d;
  d.prepare(kFs);
  EXPECT_EQ(d.gainReductionDb(), 0.0f) << "idle meter";
  FetCompressor::Params p;
  p.ratio = 0.4;  // 8:1
  p.threshold = FetCompressor::baselineThresholdNorm(2);
  p.release = 0.0;  // 10 ms: the release check settles fast
  d.setParams(p);
  render(d, tone(0.9f, 440.0f, 8192));
  const float gr = d.gainReductionDb();
  EXPECT_LT(gr, -6.0f) << "the hot tone must report deep reduction";
  EXPECT_GE(gr, -60.0f) << "the meter domain is -60..0";
  // Release: silence -> the meter idles back to 0.
  render(d, std::vector<float>(8192, 0.0f));
  EXPECT_GT(d.gainReductionDb(), -1.0f) << "GR must release back to idle";
  // All mode + bypass idle the meter (no GR by construction).
  FetCompressor a;
  a.prepare(kFs);
  FetCompressor::Params q;
  q.ratio = 1.0;  // All
  q.threshold = 0.0;
  a.setParams(q);
  render(a, tone(0.9f, 440.0f, 4096));
  EXPECT_EQ(a.gainReductionDb(), 0.0f)
      << "All mode never reduces (the early-out idles the meter)";
  FetCompressor b;
  b.prepare(kFs);
  FetCompressor::Params r;
  r.ratio = 0.0;  // 1:1 bypass
  b.setParams(r);
  render(b, tone(0.9f, 440.0f, 4096));
  EXPECT_EQ(b.gainReductionDb(), 0.0f) << "bypass never reduces";
}


//==============================================================================
// The two-axis contract: the pinned preset table + detect-mode names
//==============================================================================

// Every preset row is detent-legal (ratio k/5, attack/release k/6), every
// value sits inside the 0..1 storage face, the engine consumes the row with
// the detect axis untouched, and preset 0 (Studio) IS the Params default --
// the fresh-block anchor every state mirror parses back to.
TEST(FetCompressorTest, PresetReseedContract) {
  const FetCompressor::Params defaults;
  for (int p = 0; p < FetCompressor::kNumPresets; ++p) {
    const auto pr = FetCompressor::presetForMode(p);
    const double vals[] = {pr.ratio, pr.threshold, pr.attack, pr.release, pr.sag,
                           pr.scHp,  pr.scLp,      pr.body, pr.mid, pr.presence, pr.sat};
    for (double v : vals) {
      EXPECT_GE(v, FetCompressor::kMinParam) << "preset " << p;
      EXPECT_LE(v, FetCompressor::kMaxParam) << "preset " << p;
    }
    // Ratio detent legality: ratio * 5 is a whole number (detents are k/5).
    const double r5 = pr.ratio * (FetCompressor::kNumRatios - 1);
    EXPECT_NEAR(r5, std::round(r5), 1e-9) << "preset " << p;
    EXPECT_GE(r5, 0.0) << "preset " << p;
    EXPECT_LE(r5, FetCompressor::kNumRatios - 1) << "preset " << p;
    // Attack/release detent legality: value * 6 is a whole number (k/6).
    for (const double* v : {&pr.attack, &pr.release}) {
      const double s = *v * (FetCompressor::kNumAtkRel - 1);
      EXPECT_NEAR(s, std::round(s), 1e-9) << "preset " << p;
      EXPECT_GE(s, 0.0) << "preset " << p;
      EXPECT_LE(s, FetCompressor::kNumAtkRel - 1) << "preset " << p;
    }
    // The engine consumes the row exactly (the positional aggregate stops at
    // `sat`; the hidden tail keeps its NSDMI, so detect stays Linked).
    FetCompressor::Params pp{pr.ratio, pr.threshold, pr.attack, pr.release, pr.sag,
                             pr.scHp,  pr.scLp,      pr.body,  pr.mid, pr.presence, pr.sat};
    FetCompressor d;
    d.prepare(kFs);
    d.setParams(pp);
    EXPECT_EQ(d.ratioIndex(), FetCompressor::ratioIndexFromNorm(pr.ratio)) << "preset " << p;
    EXPECT_DOUBLE_EQ(d.derivedAttackMs(),
                     FetCompressor::kAttackMs[FetCompressor::atkRelIndexFromNorm(pr.attack)])
        << "preset " << p;
    EXPECT_DOUBLE_EQ(d.derivedReleaseMs(),
                     FetCompressor::kReleaseMs[FetCompressor::atkRelIndexFromNorm(pr.release)])
        << "preset " << p;
    EXPECT_EQ(d.detectIndex(), 0)
        << "preset " << p << " -- the preset axis must never touch detect";
    EXPECT_EQ(d.isAllMode(), pr.ratio >= 1.0) << "preset " << p;
    EXPECT_FALSE(d.isBypassMode()) << "preset " << p;
    // Preset 0 (Studio) == the Params defaults (the fresh-block anchor).
    if (p == 0) {
      EXPECT_DOUBLE_EQ(pr.ratio, defaults.ratio);
      EXPECT_DOUBLE_EQ(pr.threshold, defaults.threshold);
      EXPECT_DOUBLE_EQ(pr.attack, defaults.attack);
      EXPECT_DOUBLE_EQ(pr.release, defaults.release);
      EXPECT_DOUBLE_EQ(pr.sag, defaults.sag);
      EXPECT_DOUBLE_EQ(pr.scHp, defaults.scHp);
      EXPECT_DOUBLE_EQ(pr.scLp, defaults.scLp);
      EXPECT_DOUBLE_EQ(pr.body, defaults.body);
      EXPECT_DOUBLE_EQ(pr.mid, defaults.mid);
      EXPECT_DOUBLE_EQ(pr.presence, defaults.presence);
      EXPECT_DOUBLE_EQ(pr.sat, defaults.sat);
    }
  }
  // The pinned table's ratio/threshold consistency: each classic-ratio row's
  // threshold EQUALS that ratio's re-base baseline (4:1 -> 4/9 = -24 dB,
  // 8:1 -> 5/9 = -18 dB, 20:1 -> 7/9 = -6 dB). SnareSnap (ratio 0.8 = 20:1,
  // thr 7/9 = -6 dB, the fastest attack 0.3 ms, release 1/6 = 25 ms) sits
  // exactly on its baseline; AllFET parks at the All baseline (5/9). Pump is
  // the ONE deliberate exception: its thr 3/9 (-30 dB) sits below its 4:1
  // baseline (4/9) -- the deeper threshold IS the pumping character, and the
  // row is the push-order discriminator in the chain tests (threshold pushed
  // AFTER ratio, or the re-base clobbers it).
  EXPECT_DOUBLE_EQ(FetCompressor::baselineThresholdNorm(4), 7.0 / 9.0);
  EXPECT_NEAR(FetCompressor::thresholdDbFromNorm(FetCompressor::presetForMode(3).threshold),
              -6.0, 1e-9) << "SnareSnap: thr must equal the 20:1 baseline";
  EXPECT_NEAR(FetCompressor::thresholdDbFromNorm(FetCompressor::presetForMode(5).threshold),
              -18.0, 1e-9) << "AllFET: thr must park at the All baseline";
  EXPECT_LT(FetCompressor::presetForMode(4).threshold,
            FetCompressor::baselineThresholdNorm(1))
      << "Pump: thr must sit below the 4:1 baseline (the discriminator)";
  // Names + blurbs: the save contract never renumbers; every index resolves
  // (the names clamp at the edges), the preset names are distinct, and the
  // detect-mode names pin the ENGINE's order (the process() switch).
  EXPECT_STREQ(FetCompressor::detectModeName(0), "Linked");
  EXPECT_STREQ(FetCompressor::detectModeName(1), "Dual");
  EXPECT_STREQ(FetCompressor::detectModeName(2), "Reversed");
  EXPECT_STREQ(FetCompressor::detectModeName(3), "Mid");
  EXPECT_STREQ(FetCompressor::detectModeName(4), "Side");
  EXPECT_STREQ(FetCompressor::presetName(0), "Studio");
  EXPECT_STREQ(FetCompressor::presetName(1), "Vocal");
  EXPECT_STREQ(FetCompressor::presetName(2), "Fat Bass");
  EXPECT_STREQ(FetCompressor::presetName(3), "SnareSnap");
  EXPECT_STREQ(FetCompressor::presetName(4), "Pump");
  EXPECT_STREQ(FetCompressor::presetName(5), "AllFET");
  for (int i = -2; i <= FetCompressor::kNumPresets + 2; ++i) {
    ASSERT_NE(FetCompressor::presetName(i), nullptr);
    ASSERT_NE(FetCompressor::presetBlurb(i), nullptr);
    ASSERT_NE(FetCompressor::detectModeName(i), nullptr);
    ASSERT_GT(juce::String(FetCompressor::presetBlurb(i)).length(), 0);
  }
  for (int a = 0; a < FetCompressor::kNumPresets; ++a)
    for (int b = a + 1; b < FetCompressor::kNumPresets; ++b) {
      EXPECT_STRNE(FetCompressor::presetName(a), FetCompressor::presetName(b));
      EXPECT_NE(juce::String(FetCompressor::presetBlurb(a)),
                juce::String(FetCompressor::presetBlurb(b)));
    }
}

//==============================================================================
// Circuit axis (fetMode): the eight circuit variations
//==============================================================================

namespace {

// Render `in` (mono-mirrored) through a freshly prepared engine in circuit
// mode `m` at the Params defaults.
std::vector<float> renderCircuit(int m, const std::vector<float>& in) {
  FetCompressor d;
  d.prepare(kFs);
  d.setParams(FetCompressor::Params{});
  d.setCircuitMode(m);
  return render(d, in);
}

double maxAbsDiff(const std::vector<float>& a, const std::vector<float>& b) {
  double m = 0.0;
  for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
    m = std::max(m, std::fabs(static_cast<double>(a[i]) - b[i]));
  return m;
}

// A loud level step (the feedforward-vs-feedback discriminator: the feedback
// detector reads the CRUSHED level after the step, the feedforward one reads
// the raw input).
std::vector<float> levelStep(float quiet, float loud, int quietLen, int total) {
  std::vector<float> v;
  v.reserve(static_cast<size_t>(total));
  for (int i = 0; i < total; ++i)
    v.push_back(i < quietLen ? quiet : loud);
  return v;
}

}  // namespace

// The circuit-mode table: engine-truth names (APPEND-ONLY order), non-empty
// distinct blurbs, edge clamping.
TEST(FetCompressorTest, CircuitModeNamesBlurbsAndClamp) {
  const char* const expect[kFetCircuitModesPinned] = {
      "Classic", "Feed", "RMS", "Hard", "Auto", "Pre-Sat", "Clean", "Smooth"};
  for (int m = 0; m < FetCompressor::kNumCircuitModes; ++m) {
    EXPECT_STREQ(FetCompressor::circuitModeName(m), expect[m]);
    EXPECT_GT(juce::String(FetCompressor::circuitModeBlurb(m)).length(), 0);
  }
  EXPECT_EQ(FetCompressor::kNumCircuitModes, kFetCircuitModesPinned);
  // Out-of-range clamps to the ends (the save contract never renumbers).
  EXPECT_STREQ(FetCompressor::circuitModeName(-3), "Classic");
  EXPECT_STREQ(FetCompressor::circuitModeName(99), "Smooth");
  for (int a = 0; a < FetCompressor::kNumCircuitModes; ++a)
    for (int b = a + 1; b < FetCompressor::kNumCircuitModes; ++b) {
      EXPECT_STRNE(FetCompressor::circuitModeName(a), FetCompressor::circuitModeName(b));
      EXPECT_NE(juce::String(FetCompressor::circuitModeBlurb(a)),
                juce::String(FetCompressor::circuitModeBlurb(b)));
    }
  // setCircuitMode clamps too (a stray 99 lands on Smooth, -1 on Classic).
  FetCompressor d;
  d.prepare(kFs);
  d.setCircuitMode(99);
  EXPECT_EQ(d.circuitMode(), FetCompressor::kNumCircuitModes - 1);
  d.setCircuitMode(-1);
  EXPECT_EQ(d.circuitMode(), 0);
}

// The Detect knob's storage quantiser and the ENGINE's quantiser are the same
// law: the UI scale snaps to k/4 and detectIndexFromNorm(lround(n*4)) reads
// detent k at exactly k/4 -- no detent is unreachable or doubled.
TEST(FetCompressorTest, DetectScaleMatchesEngineQuantiser) {
  for (int i = 0; i < FetCompressor::kNumDetect; ++i) {
    const double detent = i / 4.0;
    EXPECT_EQ(FetCompressor::detectIndexFromNorm(detent), i);
    EXPECT_DOUBLE_EQ(t3k::ui::knobToStored(t3k::ui::scales::fetDetect(), detent),
                     detent)
        << "detent " << i;
    EXPECT_EQ(FetCompressor::detectIndexFromNorm(
                  t3k::ui::knobToStored(t3k::ui::scales::fetDetect(), detent + 0.05)),
              i)
        << "a nudge inside the detent must not cross it (" << i << ")";
  }
}

// Pairwise distinctness on designed stimuli: every non-Classic circuit
// produces measurably different output from Classic, and Smooth differs from
// Clean (its release law is the only difference between them).
//   Hard  vs Classic: a steady over-threshold tone (the hard knee's GR =
//     over*(1-1/R) sits ABOVE the soft knee's (over-K/2)*(1-1/R) in the
//     linear region -- a measurable steady-state level difference);
//   Feed  vs Classic: a loud level step (the feedback tap reads the crushed
//     level, the feedforward detector reads the raw input);
//   RMS   vs Classic: a transient burst (the averaged envelope tracks lower
//     and smoother than the peak one);
//   Auto/Smooth vs Classic: a burst-then-silence release tail (the stretch
//     law lengthens the recovery at deep GR);
//   Pre-Sat/Clean/Smooth vs Classic: a hot input (the saturation order/bypass
//     and the detection tap all move).
TEST(FetCompressorTest, CircuitModesDifferFromClassic) {
  const auto classic = [&](const std::vector<float>& in) {
    return renderCircuit(FetCompressor::kCircuitClassic, in);
  };
  // Hard vs Classic: steady deep-GR tone.
  {
    const auto in = tone(0.8f, 440.0f, kBlock * 3);
    EXPECT_GT(maxAbsDiff(classic(in),
                         renderCircuit(FetCompressor::kCircuitHard, in)),
              1e-4)
        << "Hard knee must differ from the 6 dB soft knee on an over-threshold tone";
  }
  // Feed vs Classic: level step.
  {
    const auto in = levelStep(0.15f, 0.8f, kBlock, kBlock * 4);
    EXPECT_GT(maxAbsDiff(classic(in),
                         renderCircuit(FetCompressor::kCircuitFeed, in)),
              1e-4)
        << "feedforward detection must differ from the feedback tap on a level step";
  }
  // RMS vs Classic: transient burst (peak vs averaged envelope).
  {
    const auto in = burstThenSilence(0.9f, 2048, 6144);
    EXPECT_GT(maxAbsDiff(classic(in),
                         renderCircuit(FetCompressor::kCircuitRms, in)),
              1e-4)
        << "RMS detection must differ from peak detection on a burst";
  }
  // Auto vs Classic: deep-GR release tail (the stretch law).
  {
    const auto in = burstThenSilence(0.95f, 4096, 12288);
    EXPECT_GT(maxAbsDiff(classic(in),
                         renderCircuit(FetCompressor::kCircuitAuto, in)),
              1e-4)
        << "the program-dependent release must lengthen the recovery tail";
  }
  // Pre-Sat / Clean / Smooth vs Classic: hot input (saturation order/bypass).
  {
    const auto in = tone(0.95f, 440.0f, kBlock * 3);
    const auto c = classic(in);
    EXPECT_GT(maxAbsDiff(c, renderCircuit(FetCompressor::kCircuitPreSat, in)), 1e-4)
        << "input-side saturation must differ from output-side saturation on a hot signal";
    EXPECT_GT(maxAbsDiff(c, renderCircuit(FetCompressor::kCircuitClean, in)), 1e-4)
        << "Clean (sat bypassed + feedforward) must differ from Classic on a hot signal";
    EXPECT_GT(maxAbsDiff(c, renderCircuit(FetCompressor::kCircuitSmooth, in)), 1e-4)
        << "Smooth must differ from Classic on a hot signal";
  }
  // Smooth vs Clean: the ONLY difference is the release law -- it must still
  // show on a deep-GR release tail.
  {
    const auto in = burstThenSilence(0.95f, 4096, 12288);
    EXPECT_GT(maxAbsDiff(renderCircuit(FetCompressor::kCircuitClean, in),
                         renderCircuit(FetCompressor::kCircuitSmooth, in)),
              1e-4)
        << "Smooth's stretched release must differ from Clean's on the tail";
  }
}

// Mode-switch click safety: a circuit-mode change under deep compression
// re-seeds the detectors (envelope to the silence floor, applied gain to
// unity) and may move the saturation path -- the ~2 ms applied-gain glide
// (and the satMix/presatMake glides on the saturation-moving modes) must
// absorb every step: no per-sample gain change beyond a few %.
TEST(FetCompressorTest, CircuitModeSwitchIsClickSafe) {
  for (const int target : {FetCompressor::kCircuitFeed,   // detector re-seed only
                           FetCompressor::kCircuitClean,  // re-seed + sat stage off
                           FetCompressor::kCircuitPreSat}) {  // re-seed + sat moved to the input
    FetCompressor d;
    d.prepare(kFs);
    FetCompressor::Params p;
    p.ratio = 0.2;  // 4:1
    p.threshold = FetCompressor::thresholdNormFromDb(-24.0);
    p.sat = 0.5;
    d.setParams(p);
    d.setCircuitMode(FetCompressor::kCircuitClassic);
    const std::vector<float> in = tone(0.8f, 440.0f, kBlock * 4);
    juce::AudioBuffer<float> buf(2, kBlock);
    std::vector<float> out;
    out.reserve(in.size());
    auto runBlock = [&](size_t off) {
      for (int i = 0; i < kBlock; ++i)
        buf.setSample(0, i, in[off + static_cast<size_t>(i)]),
        buf.setSample(1, i, in[off + static_cast<size_t>(i)]);
      d.process(buf);
      for (int i = 0; i < kBlock; ++i)
        out.push_back(buf.getSample(0, i));
    };
    runBlock(0);
    d.setCircuitMode(target);  // the slam, mid-compression
    runBlock(static_cast<size_t>(kBlock));
    runBlock(2 * static_cast<size_t>(kBlock));
    float maxRelStep = 0.0f;
    float gPrev = 0.0f;
    size_t lastI = 0;
    bool havePrev = false;
    for (size_t i = 1; i < out.size(); ++i) {
      if (std::fabs(in[i]) < 0.02f || std::fabs(in[i - 1]) < 0.02f)
        continue;
      const float g = out[i] / in[i];
      if (havePrev && lastI + 1 == i)
        maxRelStep = std::max(maxRelStep, std::fabs(g / gPrev - 1.0f));
      gPrev = g;
      lastI = i;
      havePrev = true;
    }
    EXPECT_LT(maxRelStep, 0.05f)
        << "circuit mode " << target << ": per-sample gain steps must stay bounded";
  }
}

//==============================================================================
// Chain-level three-axis tests (the rack_reverb_tests.cpp probe template:
// TONE3000Processor + addEffectBlock + setBlockParam + the state round-trip)
//==============================================================================

namespace {

constexpr int kChainBlock = 512;
constexpr int kChainLen = 48000;  // 1 s at 48 kHz -- plenty for GR to settle

// Deterministic hot stereo probe: L/R genuinely different (the detect-mode
// test needs it), -6 dBFS white noise -- deep enough GR for every mode.
std::vector<std::array<float, 2>> makeChainProbe(int len) {
  std::vector<std::array<float, 2>> in(static_cast<size_t>(len));
  uint32_t s = 12345u;
  for (int i = 0; i < len; ++i) {
    s = s * 1664525u + 1013904223u;
    const double wl = (static_cast<double>(s) / 4294967296.0) * 2.0 - 1.0;
    s = s * 1664525u + 1013904223u;
    const double wr = (static_cast<double>(s) / 4294967296.0) * 2.0 - 1.0;
    in[static_cast<size_t>(i)] = {static_cast<float>(0.5 * wl),
                                  static_cast<float>(0.5 * wr)};
  }
  return in;
}

// Render the probe through the processor's chain (4 silent prime blocks, the
// rack template), returning {L, R} over kChainLen samples.
std::pair<std::vector<float>, std::vector<float>> renderChain(
    TONE3000Processor& proc) {
  const auto in = makeChainProbe(kChainLen);
  juce::AudioBuffer<float> buf(2, kChainBlock);
  juce::MidiBuffer midi;
  std::vector<float> l(static_cast<size_t>(kChainLen), 0.0f);
  std::vector<float> r(static_cast<size_t>(kChainLen), 0.0f);
  const int prime = 4 * kChainBlock;
  for (int off = -prime; off < kChainLen; off += kChainBlock) {
    buf.clear();
    const int base = off >= 0 ? off : 0;
    const int n = off >= 0 ? std::min(kChainBlock, kChainLen - base) : 0;
    for (int i = 0; i < n; ++i) {
      buf.setSample(0, i, in[static_cast<size_t>(base) + static_cast<size_t>(i)][0]);
      buf.setSample(1, i, in[static_cast<size_t>(base) + static_cast<size_t>(i)][1]);
    }
    proc.processBlock(buf, midi);
    for (int i = 0; i < n; ++i) {
      l[static_cast<size_t>(base) + static_cast<size_t>(i)] = buf.getSample(0, i);
      r[static_cast<size_t>(base) + static_cast<size_t>(i)] = buf.getSample(1, i);
    }
  }
  return {l, r};
}

size_t countChainMismatches(const std::vector<float>& a, const std::vector<float>& b,
                            size_t& first, double& maxAbs) {
  size_t n = 0;
  first = static_cast<size_t>(-1);
  maxAbs = 0.0;
  for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
    maxAbs = std::max(maxAbs, std::fabs(static_cast<double>(a[i]) - static_cast<double>(b[i])));
    if (a[i] != b[i]) {
      if (n == 0) first = i;
      ++n;
    }
  }
  return n;
}

// Reads one fet param off the processor's chain state (the
// chain_load_param_restore rowParamValue lane idiom; the
// .toString().getDoubleValue conversion is the effect_ui_scale paramFromState
// one -- the state var round-trips through JSON, so compare with a tolerance,
// never DOUBLE_EQ).
double fetStateParam(TONE3000Processor& proc, const char* key) {
  const auto state = proc.getChainState(-1);
  for (const auto* laneKey : {"chain", "chainRight"})
    if (const auto* lane = state[laneKey].getArray())
      for (const auto& item : *lane)
        if (item["effectKind"].toString() == "fetCompressor")
          return item["params"][key].toString().getDoubleValue();
  return -12345.0;
}

// The UI preset push (the node strip's openTypeMenu fet branch / the tile's
// pushPreset): the fetPreset label, then RATIO FIRST (the fetRatio branch
// re-bases the threshold on a detent change), THRESHOLD SECOND (so the
// preset's threshold survives the re-base), then the rest.
void pushFetPreset(TONE3000Processor& proc, const std::string& id, int p) {
  const auto pr = FetCompressor::presetForMode(p);
  proc.setBlockParam(id, "fetPreset", (double)p);
  proc.setBlockParam(id, "fetRatio", pr.ratio);
  proc.setBlockParam(id, "fetThreshold", pr.threshold);
  proc.setBlockParam(id, "fetAttack", pr.attack);
  proc.setBlockParam(id, "fetRelease", pr.release);
  proc.setBlockParam(id, "fetSag", pr.sag);
  proc.setBlockParam(id, "fetScHp", pr.scHp);
  proc.setBlockParam(id, "fetScLp", pr.scLp);
  proc.setBlockParam(id, "fetBody", pr.body);
  proc.setBlockParam(id, "fetMid", pr.mid);
  proc.setBlockParam(id, "fetPresence", pr.presence);
  proc.setBlockParam(id, "fetSat", pr.sat);
}

}  // namespace

// (a) fetMode setter -> the engine's CIRCUIT follows: fetMode=3 (Hard) vs
// 0 (Classic) render DIFFERENTLY on the probe (the hard knee's GR law sits
// above the soft knee's in the linear region), and a stray value clamps to
// kNumCircuitModes-1. The axis also survives the chain state (the row
// capture + serializeChain).
TEST(FetCompressorTest, ChainFetModeReachesEngineCircuit) {
  juce::Logger::setCurrentLogger(nullptr);
  auto renderWithMode = [](int mode) {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, kFs, kChainBlock);
    proc.prepareToPlay(kFs, kChainBlock);
    const auto id = proc.addEffectBlock(EffectKind::FetCompressor, "left", 0);
    if (id.empty() || !proc.setBlockParam(id, "fetMode", (double)mode))
      return std::pair<std::vector<float>, std::vector<float>>{};
    return renderChain(proc);
  };
  const auto [aL, aR] = renderWithMode(0);  // Classic
  const auto [bL, bR] = renderWithMode(3);  // Hard
  ASSERT_EQ(aL.size(), static_cast<size_t>(kChainLen));
  ASSERT_EQ(bL.size(), static_cast<size_t>(kChainLen));
  double maxDiff = 0.0;
  for (size_t i = 0; i < aL.size(); ++i) {
    maxDiff = std::max(maxDiff, std::fabs(static_cast<double>(aL[i]) - bL[i]));
    maxDiff = std::max(maxDiff, std::fabs(static_cast<double>(aR[i]) - bR[i]));
  }
  EXPECT_GT(maxDiff, 1e-4)
      << "fetMode=3 (Hard) must render differently from fetMode=0 (Classic) "
      << "on the probe -- the fetMode setter is not reaching the engine";
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kChainBlock);
  proc.prepareToPlay(kFs, kChainBlock);
  const auto id = proc.addEffectBlock(EffectKind::FetCompressor, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(proc.setBlockParam(id, "fetMode", 3.0));
  EXPECT_NEAR(fetStateParam(proc, "fetMode"), 3.0, 1e-12)
      << "fetMode must survive the chain state (BlockRow + serializeChain)";
  // The jlimit clamp: a stray 99 lands on the last circuit (Smooth).
  ASSERT_TRUE(proc.setBlockParam(id, "fetMode", 99.0));
  EXPECT_NEAR(fetStateParam(proc, "fetMode"),
              (double)(FetCompressor::kNumCircuitModes - 1), 1e-12)
      << "fetMode must clamp to kNumCircuitModes-1";
}

// (a2) fetDetect (the DETECT knob) -> the engine's detector wiring follows:
// fetDetect=0.75 (Mid, 0.5(L+R)) vs 0.0 (Linked, L+R) render DIFFERENTLY on
// the uncorrelated-L/R probe (the drives differ by 6 dB), the value survives
// the chain state, and a continuous write between detents quantises in the
// ENGINE (detectIndexFromNorm) without the state clamping it away.
TEST(FetCompressorTest, ChainFetDetectReachesEngineDetector) {
  juce::Logger::setCurrentLogger(nullptr);
  auto renderWithDetect = [](double det) {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, kFs, kChainBlock);
    proc.prepareToPlay(kFs, kChainBlock);
    const auto id = proc.addEffectBlock(EffectKind::FetCompressor, "left", 0);
    if (id.empty() || !proc.setBlockParam(id, "fetDetect", det))
      return std::pair<std::vector<float>, std::vector<float>>{};
    return renderChain(proc);
  };
  const auto [aL, aR] = renderWithDetect(0.0);   // Linked
  const auto [bL, bR] = renderWithDetect(0.75);  // Mid
  ASSERT_EQ(aL.size(), static_cast<size_t>(kChainLen));
  ASSERT_EQ(bL.size(), static_cast<size_t>(kChainLen));
  double maxDiff = 0.0;
  for (size_t i = 0; i < aL.size(); ++i) {
    maxDiff = std::max(maxDiff, std::fabs(static_cast<double>(aL[i]) - bL[i]));
    maxDiff = std::max(maxDiff, std::fabs(static_cast<double>(aR[i]) - bR[i]));
  }
  EXPECT_GT(maxDiff, 1e-4)
      << "fetDetect=0.75 (Mid) must render differently from 0.0 (Linked) on "
      << "a stereo probe -- the fetDetect setter is not reaching the engine";
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kChainBlock);
  proc.prepareToPlay(kFs, kChainBlock);
  const auto id = proc.addEffectBlock(EffectKind::FetCompressor, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(proc.setBlockParam(id, "fetDetect", 0.75));
  EXPECT_NEAR(fetStateParam(proc, "fetDetect"), 0.75, 1e-12)
      << "fetDetect must survive the chain state (BlockRow + serializeChain)";
  // Clamp: out-of-range writes park at the 0..1 bounds (the engine's own
  // detectIndexFromNorm quantises whatever lands inside).
  ASSERT_TRUE(proc.setBlockParam(id, "fetDetect", 1.5));
  EXPECT_NEAR(fetStateParam(proc, "fetDetect"), 1.0, 1e-12);
  ASSERT_TRUE(proc.setBlockParam(id, "fetDetect", -0.5));
  EXPECT_NEAR(fetStateParam(proc, "fetDetect"), 0.0, 1e-12);
}

// (b) The preset push (ratio-first/threshold-second) lands EVERY value of
// the row exactly. Pump (preset 4) is the discriminator: its threshold 3/9
// (-30 dB) sits below its 4:1 baseline 4/9, so a threshold-before-ratio
// order would land 4/9 instead. The reversed order's clobber is pinned as
// the hazard the order exists for.
TEST(FetCompressorTest, ChainPresetPushLandsEveryRowValue) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kChainBlock);
  proc.prepareToPlay(kFs, kChainBlock);
  const auto id = proc.addEffectBlock(EffectKind::FetCompressor, "left", 0);
  ASSERT_FALSE(id.empty());
  const struct {
    const char* key;
    double FetCompressor::Preset11::* member;
  } fields[] = {
      {"fetRatio", &FetCompressor::Preset11::ratio},
      {"fetThreshold", &FetCompressor::Preset11::threshold},
      {"fetAttack", &FetCompressor::Preset11::attack},
      {"fetRelease", &FetCompressor::Preset11::release},
      {"fetSag", &FetCompressor::Preset11::sag},
      {"fetScHp", &FetCompressor::Preset11::scHp},
      {"fetScLp", &FetCompressor::Preset11::scLp},
      {"fetBody", &FetCompressor::Preset11::body},
      {"fetMid", &FetCompressor::Preset11::mid},
      {"fetPresence", &FetCompressor::Preset11::presence},
      {"fetSat", &FetCompressor::Preset11::sat},
  };
  for (int p = 0; p < FetCompressor::kNumPresets; ++p) {
    const auto pr = FetCompressor::presetForMode(p);
    pushFetPreset(proc, id, p);
    EXPECT_NEAR(fetStateParam(proc, "fetPreset"), (double)p, 1e-12) << "preset " << p;
    for (const auto& f : fields)
      EXPECT_NEAR(fetStateParam(proc, f.key), pr.*(f.member), 1e-12)
          << "preset " << p << " key " << f.key
          << " -- the value must land exactly (threshold: the ratio re-base "
             "must not clobber it; push order is ratio FIRST, threshold SECOND)";
  }
  // The hazard pinned: a threshold written BEFORE a detent-changing ratio
  // write IS clobbered by the re-base (8:1 parks at 5/9) -- why the UI push
  // is ratio-first.
  ASSERT_TRUE(proc.setBlockParam(id, "fetThreshold", 3.0 / 9.0));
  ASSERT_TRUE(proc.setBlockParam(id, "fetRatio", 0.4));  // 8:1 -- a detent change
  EXPECT_NEAR(fetStateParam(proc, "fetThreshold"), 5.0 / 9.0, 1e-12)
      << "the reversed order must land the 8:1 baseline (the re-base)";
}

// The factory table's row shape, pinned: presetFactoryTable("fetCompressor")
// builds each row as the fetPreset LABEL first + the 11 control keys in
// presetCapture's fetCompressor order (fetRatio FIRST -- a ratio detent
// change re-bases the threshold -- fetThreshold SECOND, then attack..sat).
// The table is static UI code with no test seam (the autowah/phaser "rows
// duplicated verbatim" pattern), so the order is pinned here as a data
// contract: the 12-key row array below mirrors the table's row.values
// order, and applying a row through the REAL setBlockParam path (the
// re-base law lives engine-side -- the testbed mock writes raw params)
// lands every value. Extends ChainPresetPushLandsEveryRowValue's spirit
// from "the push order" to "the row shape the strip's Presets menu
// applies" (the UI-side observable equivalent: the
// FetCompressorFactoryMenu SelfTest pin).
TEST(FetCompressorTest, FactoryRowsLandInRowOrder) {
  juce::Logger::setCurrentLogger(nullptr);
  // The row's key order, verbatim from presetFactoryTable's fetCompressor
  // branch (index 0 = the fetPreset label, 1..11 = the captured controls).
  static const char* kRowKeys[12] = {
      "fetPreset",   "fetRatio",     "fetThreshold", "fetAttack",
      "fetRelease",  "fetSag",       "fetScHp",      "fetScLp",
      "fetBody",     "fetMid",       "fetPresence",  "fetSat"};
  // The row names, verbatim from the engine's presetName order.
  static const char* kRowNames[6] = {"Studio", "Vocal", "Fat Bass", "SnareSnap",
                                     "Pump",   "AllFET"};
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kChainBlock);
  proc.prepareToPlay(kFs, kChainBlock);
  const auto id = proc.addEffectBlock(EffectKind::FetCompressor, "left", 0);
  ASSERT_FALSE(id.empty());
  for (int p = 0; p < FetCompressor::kNumPresets; ++p) {
    EXPECT_EQ(std::string(FetCompressor::presetName(p)), kRowNames[p])
        << "row " << p;
    const auto pr = FetCompressor::presetForMode(p);
    const double vals[11] = {pr.ratio,   pr.threshold, pr.attack,
                             pr.release, pr.sag,       pr.scHp,
                             pr.scLp,    pr.body,      pr.mid,
                             pr.presence, pr.sat};
    // Apply the row in the table's key order through the real path.
    for (int k = 0; k < 12; ++k)
      ASSERT_TRUE(proc.setBlockParam(id, kRowKeys[k], k == 0 ? (double)p : vals[k - 1]))
          << "row " << p << " key " << kRowKeys[k];
    for (int k = 0; k < 12; ++k)
      EXPECT_NEAR(fetStateParam(proc, kRowKeys[k]), k == 0 ? (double)p : vals[k - 1],
                  1e-12)
          << "row " << p << " key " << kRowKeys[k];
    // Pump (row 4) is the re-base discriminator: its 3/9 threshold sits
    // BELOW the 4:1 baseline 4/9, so the ratio-before-threshold row order
    // is what makes it land (the reversed-order hazard is pinned by
    // ChainPresetPushLandsEveryRowValue + the rebase-safe test).
    if (p == 4) {
      EXPECT_NEAR(fetStateParam(proc, "fetRatio"), 0.2, 1e-12);
      EXPECT_NEAR(fetStateParam(proc, "fetThreshold"), 3.0 / 9.0, 1e-12)
          << "Pump's threshold must survive the ratio re-base";
    }
  }
}

// (c) Independence: a preset push never changes fetMode or fetDetect; a
// circuit-mode change never changes the eleven knobs, fetDetect, or
// fetPreset.
TEST(FetCompressorTest, ChainModeAndPresetAxesAreIndependent) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kChainBlock);
  proc.prepareToPlay(kFs, kChainBlock);
  const auto id = proc.addEffectBlock(EffectKind::FetCompressor, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(proc.setBlockParam(id, "fetMode", 7.0));    // Smooth
  ASSERT_TRUE(proc.setBlockParam(id, "fetDetect", 0.5));  // Reversed
  pushFetPreset(proc, id, 2);  // Fat Bass
  EXPECT_NEAR(fetStateParam(proc, "fetMode"), 7.0, 1e-12)
      << "the preset pick must not touch the circuit axis";
  EXPECT_NEAR(fetStateParam(proc, "fetDetect"), 0.5, 1e-12)
      << "the preset pick must not touch the Detect knob";
  // Snapshot the twelve knobs, change the mode, re-snapshot: identical.
  const char* keys[] = {"fetRatio",  "fetThreshold", "fetAttack", "fetRelease",
                        "fetSag",    "fetScHp",      "fetScLp",   "fetBody",
                        "fetMid",    "fetPresence",  "fetSat",    "fetDetect"};
  std::vector<double> before;
  for (const char* k : keys)
    before.push_back(fetStateParam(proc, k));
  ASSERT_TRUE(proc.setBlockParam(id, "fetMode", 1.0));  // Feed
  for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i)
    EXPECT_NEAR(fetStateParam(proc, keys[i]), before[i], 1e-12) << keys[i];
  EXPECT_NEAR(fetStateParam(proc, "fetMode"), 1.0, 1e-12);
  EXPECT_NEAR(fetStateParam(proc, "fetPreset"), 2.0, 1e-12);
}

// (d) StateRoundTrip non-latching: circuit mode + Detect + preset + a free
// knob survive a save/restore into a FRESH processor and the restored rig
// renders BIT-identically (the rack_reverb StateRoundTrip template). Pump
// (preset 4): no All/bypass detent crossing anywhere in the push, so the
// restore cannot diverge through a re-seed edge -- and thrSmoothDb_ is not
// seeded by setParams (it ramps in process()), so the multi-push src and the
// single bulk-restore dst start from identical engine state (both circuits
// re-seed exactly once on the mode pick, pre-audio).
TEST(FetCompressorTest, StateRoundTripModePresetNonLatching) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kChainBlock);
  src.prepareToPlay(kFs, kChainBlock);
  const auto id = src.addEffectBlock(EffectKind::FetCompressor, "left", 0);
  ASSERT_FALSE(id.empty());
  // All three axes FIRST, then the preset push, then a free knob off the
  // preset row.
  ASSERT_TRUE(src.setBlockParam(id, "fetMode", 7.0));    // Smooth
  ASSERT_TRUE(src.setBlockParam(id, "fetDetect", 0.75)); // Mid
  pushFetPreset(src, id, 4);                             // Pump
  ASSERT_TRUE(src.setBlockParam(id, "fetScHp", 0.6));    // the free knob

  juce::MemoryBlock blob;
  src.getStateInformation(blob);
  ASSERT_GT(blob.getSize(), 0);

  TONE3000Processor dst;
  dst.setPlayConfigDetails(2, 2, kFs, kChainBlock);
  dst.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
  dst.prepareToPlay(kFs, kChainBlock);

  // The axes + the free knob survive the round-trip.
  EXPECT_NEAR(fetStateParam(dst, "fetMode"), 7.0, 1e-12);
  EXPECT_NEAR(fetStateParam(dst, "fetDetect"), 0.75, 1e-12);
  EXPECT_NEAR(fetStateParam(dst, "fetPreset"), 4.0, 1e-12);
  EXPECT_NEAR(fetStateParam(dst, "fetScHp"), 0.6, 1e-12);
  EXPECT_NEAR(fetStateParam(dst, "fetThreshold"), 3.0 / 9.0, 1e-12);

  const auto [sL, sR] = renderChain(src);
  const auto [dL, dR] = renderChain(dst);
  size_t firstL = 0, firstR = 0;
  double maxL = 0.0, maxR = 0.0;
  const size_t mismL = countChainMismatches(sL, dL, firstL, maxL);
  const size_t mismR = countChainMismatches(sR, dR, firstR, maxR);
  EXPECT_EQ(mismL, 0u) << "L mismatch (first=" << firstL << " maxAbs=" << maxL
                       << ") -- the restore diverged from the saved rig";
  EXPECT_EQ(mismR, 0u) << "R mismatch (first=" << firstR << " maxAbs=" << maxR
                       << ") -- the restore diverged from the saved rig";
  // Sanity: not silently dry.
  double peak = 0.0;
  for (size_t i = 0; i < sL.size(); ++i)
    peak = std::max(peak, std::fabs(static_cast<double>(sL[i])));
  EXPECT_GT(peak, 1e-4);
}
