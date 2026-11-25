// FetCompressor (EffectKind::FetCompressor): a FET-class FET feedback
// compressor cloned from the Comp FET compressor RE analysis (see FetCompressor.h).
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

#include "FetCompressor.h"
#include "KnobScale.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace {

constexpr int kBlock = 4096;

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
}

// Zero latency: the detector's Sag delays the DETECTOR'S READING, not
// the output -- the host latency is 0 samples.
TEST(FetCompressorTest, ZeroLatency) {
  FetCompressor d;
  d.prepare(kFs);
  EXPECT_EQ(d.latencySamples(), 0);
}

// The ratio-tied GR law: the FET compressor has NO threshold control -- the
// threshold is tied to the ratio button and RISES with it (-24 / -18 /
// -12 / -6 dB for 4:1 / 8:1 / 12:1 / 20:1). So at a fixed signal level the
// LOW ratio compresses hardest (its knee is deepest below the level) and the
// output RMS RISES as the ratio button rises -- the opposite of a
// standard FET with an independent threshold knob.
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
  all.ratio = 1.0;  // detent 4 = All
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
// so a hard transient sees LESS instantaneous gain reduction at max warp than
// at zero (the reading has not caught up). The output stays in range either
// way (zero host latency).
TEST(FetCompressorTest, SagLetsTransientsEscape) {
  auto burstRms = [](double warp) {
    FetCompressor d;
    d.prepare(kFs);
    FetCompressor::Params p;
    p.ratio = 0.75;  // 20:1 (the deepest GR)
    p.sag = warp;
    d.setParams(p);
    const std::vector<float> out = render(d, burstThenSilence(0.9f, 512, 4096));
    // The first sample sees GR = 1 in both cases (the env has not developed),
    // so the whole-buffer peak is identical; the escape is in the burst body
    // (samples ~10-300), where the direct detector has caught up and the
    // warped one has not.
    return rms(out, 0, 512);
  };
  const float direct = burstRms(0.0);
  const float warped = burstRms(1.0);
  EXPECT_GT(warped, direct) << "max Sag must let the transient body through";
  EXPECT_LT(warped, 1.2f) << "the FET gain must stay bounded";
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
    // The gain is always <= 1 outside All mode's soft-clip (which is itself
    // bounded by its 0.75/0.25 law). The corners can ADD gain: All-mode drive
    // (x3.98 at max Sat, -12..+12 dB) + +8 dB Body + +8 dB Presence on top of
    // the 0.9 burst, so the cap is the bounded-drive ceiling, not the unity hair.
    EXPECT_LT(peak(out), 11.0f) << "v=" << v;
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
      {&t3k::ui::scales::fetDetect(), 4},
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
  FetCompressor d;
  d.prepare(kFs);
  FetCompressor::Params p;
  p.ratio = 0.75;  // 20:1
  p.threshold = 7.0 / 9.0;  // 20:1 baseline (-6 dB): 0.2 amp is below the knee -> no GR
  d.setParams(p);
  const std::vector<float> in = tone(0.2f, 500.0f, 9216);
  const std::vector<float> out = render(d, in);
  EXPECT_NEAR(rms(out, 0, 9216), rms(in, 0, 9216), 1e-3f)
      << "Sat at noon must be transparent in non-All modes";
}

TEST(FetCompressorTest, SatDrivesHarder) {
  // All mode: max Sat pushes ~2x into the 0.75/0.85 soft-clip, so the peak
  // rises well above noon while staying finite and in range.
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
  // Max Sat (+12 dB = x3.98) on the 0.6 tone -> ~3.3 post-soft-clip; the cap
  // is the bounded-drive ceiling for the wider -12..+12 range.
  EXPECT_LT(peak(hot), 4.0f) << "the soft-clip must stay in range";
}

