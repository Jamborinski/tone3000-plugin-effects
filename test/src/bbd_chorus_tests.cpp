// BbdChorus (EffectKind::BbdChorus): the jpcima ensemble-chorus BBD chorus.
// Full-processor chain path (TONE3000Processor, 2ch in/out, 48 kHz, 512-sample
// blocks): the 2-channel saturation bug (numCh = (ch > 2) ? 2 : 1 aliased a
// 2ch buffer to mono, doubling gain and clipping), the 13-knob sweep (every
// bbdChorus* param must move the sound at 0 vs 1, with no clipping at either
// position), and the stereo guard (a genuine L != R input must come out
// different on both channels, with the effect audible on BOTH). The block is
// driven in MONO chain mode (setStereoMode(false)) so the single chain feeds
// it a real 2ch buffer -- the only path where the block's M/S width stage
// (numCh == 2) runs; stereo chain mode splits each lane to 1ch and the width
// knob dies. The BBD line is even-symmetric, so an anti-phase (L=+x, R=-x)
// input collapses to mono at the engine; the tests therefore use a
// non-anti-phase stereo pair (L=+x, R=0.3x) that keeps a real side.

#include "ChainBlock.h"
#include "Processor.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

constexpr int kBlock = 512;

// The 13 block params (ChainBlock field names == setBlockParam names).
const char* const kKnobNames[13] = {
    "bbdChorusMix", "bbdChorusDelay", "bbdChorusRegen", "bbdChorusStages",
    "bbdChorusWave", "bbdChorusSlowRate", "bbdChorusFastRate", "bbdChorusDepth",
    "bbdChorusDetune", "bbdChorusAA", "bbdChorusLpfFreq", "bbdChorusLpfQ",
    "bbdChorusWidth"};

auto disableGate = [](TONE3000Processor& proc) {
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;
};

// Arm `proc` with a single BbdChorus block at the left end of lane 0
// (NO setBlockParam: addEffectBlock's prepareChainBlock is the only arming the
// engine gets). Returns the block id.
std::string makeProc(TONE3000Processor& proc) {
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  disableGate(proc);
  // Mono chain mode: the single chain feeds the block a real 2ch buffer, which
  // is the only path where the block's M/S width stage (numCh == 2) runs.
  // Stereo chain mode would split each lane to 1ch and the width knob dies.
  proc.setStereoMode(false);
  return proc.addEffectBlock(EffectKind::BbdChorus, "left", 0);
}

// Push a stereo `inL`/`inR` through the real processor the way the host audio
// thread does: 512-sample blocks through processBlock. Returns BOTH output
// channels (the stereo test compares L and R of the wet output).
std::pair<std::vector<float>, std::vector<float>>
pipe(TONE3000Processor& proc, const std::vector<float>& inL,
     const std::vector<float>& inR) {
  std::vector<float> outL, outR;
  outL.reserve(inL.size());
  outR.reserve(inR.size());
  juce::AudioBuffer<float> buf(2, kBlock);
  juce::MidiBuffer midi;
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= inL.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      buf.setSample(0, i, inL[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, inR[off + static_cast<size_t>(i)]);
    }
    proc.processBlock(buf, midi);
    for (int i = 0; i < kBlock; ++i) {
      outL.push_back(buf.getSample(0, i));
      outR.push_back(buf.getSample(1, i));
    }
  }
  return {outL, outR};
}

double rms(const std::vector<float>& v) {
  double s = 0.0;
  for (float x : v)
    s += static_cast<double>(x) * x;
  return std::sqrt(s / static_cast<double>(v.size()));
}

float peak(const std::vector<float>& v) {
  float p = 0.0f;
  for (float x : v)
    p = std::max(p, std::abs(x));
  return p;
}

float maxAbsDiff(const std::vector<float>& a, const std::vector<float>& b) {
  float d = 0.0f;
  for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
    d = std::max(d, std::abs(a[i] - b[i]));
  return d;
}

// Signed sample correlation of `a` with `b` (1.0 == identical shape).
double correlation(const std::vector<float>& a, const std::vector<float>& b) {
  double sab = 0.0, saa = 0.0, sbb = 0.0;
  for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
    const double x = a[i], y = b[i];
    sab += x * y;
    saa += x * x;
    sbb += y * y;
  }
  return sab / std::sqrt(saa * sbb);
}

// The 2 s / 0.5-amplitude 440 Hz tone the sweep feeds (both channels).
std::vector<float> testTone() { return makeSine(2 * kFs, 440.0, 0.5f); }

// A scaled copy of `v` -- the R-channel companion that gives the block a real
// (non-anti-phase) side so the M/S width stage has something to widen.
std::vector<float> scaled(const std::vector<float>& v, float f) {
  std::vector<float> o(v.size());
  for (size_t i = 0; i < v.size(); ++i)
    o[i] = f * v[i];
  return o;
}

// Render 2 s of the 440 Hz tone with one knob at `value` (fresh processor per
// render: no LFO / delay-line state leaks between sweep positions).
std::vector<float> renderKnob(const char* knob, double value) {
  TONE3000Processor proc;
  const auto id = makeProc(proc);
  EXPECT_FALSE(id.empty());
  EXPECT_TRUE(proc.setBlockParam(id, knob, value));
  const auto in = testTone();
  auto [outL, outR] = pipe(proc, in, scaled(in, 0.3f));
  return outL;
}

// Same with broadband noise: a 440 Hz tone has no high-band material, so the
// filter knobs (AA / LpfQ) are only audible against noise.
std::vector<float> renderKnobNoise(const char* knob, double value) {
  TONE3000Processor proc;
  const auto id = makeProc(proc);
  EXPECT_FALSE(id.empty());
  EXPECT_TRUE(proc.setBlockParam(id, knob, value));
  const auto in = makeNoise(2 * kFs, 0x5EEDu, 0.2f);
  auto [outL, outR] = pipe(proc, in, scaled(in, 0.3f));
  return outL;
}

}  // namespace

// The 2-channel saturation bug: with the old numCh = (ch > 2) ? 2 : 1 the 2ch
// buffer was aliased to mono, so the 3-line sum landed on ONE channel (2x
// gain) and clipped. At the defaults the 2ch output must stay in range.
TEST(BbdChorusTest, NoClippingAtDefaults) {
  TONE3000Processor proc;
  const auto id = makeProc(proc);
  ASSERT_FALSE(id.empty());
  const auto in = testTone();
  auto [outL, outR] = pipe(proc, in, in);

  for (float s : outL)
    EXPECT_TRUE(std::isfinite(s)) << "non-finite output sample";

  const float pkL = peak(outL), pkR = peak(outR);
  const double rL = rms(outL), rR = rms(outR);
  const double corr = correlation(outL, in);
  std::cout << "  [no-clipping] peakL=" << pkL << " peakR=" << pkR
            << " rmsL=" << rL << " rmsR=" << rR << " corr(dry)=" << corr
            << std::endl;
  EXPECT_LT(pkL, 0.99f) << "L output clips at the defaults (the numCh bug)";
  EXPECT_LT(pkR, 0.99f) << "R output clips at the defaults (the numCh bug)";
  EXPECT_GT(rL, 0.02) << "L output silent";
  EXPECT_LT(rL, 0.6) << "L output far above the input level";
  EXPECT_GT(rR, 0.02) << "R output silent";
  EXPECT_LT(rR, 0.6) << "R output far above the input level";
  // The effect is ACTIVE: the output is not a dry passthrough.
  EXPECT_LT(corr, 0.999) << "output is the dry input -- chorus not applied";
}

// The 12-knob sweep: every param, 0.0 vs 1.0, must change the 2 s 440 Hz
// output (RMS shift OR a sample-level difference above 1e-4), and must NOT
// clip at either position. Filter-only knobs (AA / LpfQ) that a 440 Hz tone
// cannot hear are additionally probed with broadband noise. The per-knob
// table is printed so the sweep is visible in the test log.
TEST(BbdChorusTest, EveryKnobMovesTheSound) {
  for (const char* knob : kKnobNames) {
    const auto out0 = renderKnob(knob, 0.0);
    const auto out1 = renderKnob(knob, 1.0);
    const float pk0 = peak(out0), pk1 = peak(out1);
    const double r0 = rms(out0), r1 = rms(out1);
    double diff = std::max(static_cast<double>(maxAbsDiff(out0, out1)),
                           std::abs(r0 - r1));
    double noiseDiff = -1.0;
    if (diff < 1e-4) {
      const auto n0 = renderKnobNoise(knob, 0.0);
      const auto n1 = renderKnobNoise(knob, 1.0);
      noiseDiff = std::max(static_cast<double>(maxAbsDiff(n0, n1)),
                           std::abs(rms(n0) - rms(n1)));
    }
    const bool pass = (diff > 1e-4) || (noiseDiff > 1e-4);
    std::cout << "  [sweep] " << knob << " rms0=" << r0 << " rms1=" << r1
              << " peak0=" << pk0 << " peak1=" << pk1
              << " diff=" << diff;
    if (noiseDiff >= 0.0)
      std::cout << " noiseDiff=" << noiseDiff;
    std::cout << " " << (pass ? "PASS" : "FAIL") << std::endl;
    EXPECT_LT(pk0, 1.0f) << knob << " clips at 0.0";
    EXPECT_LT(pk1, 1.0f) << knob << " clips at 1.0";
    EXPECT_TRUE(pass)
        << knob << " produces (near-)identical output at 0 vs 1";
  }
}

// Single-line boundedness: at depth 0 and regen 0 the LFO clock modulation
// and the feedback path are OFF, so only the always-on shaper/compressor/
// reconstruction path runs. A 1 s, 0.1-amplitude 440 Hz tone must stay
// bounded (|out| < 1) — this is the cheap bisect that separates the BBD line
// core from the LFO clock path.
TEST(BbdChorusTest, SingleLineBounded) {
  TONE3000Processor proc;
  const auto id = makeProc(proc);
  ASSERT_FALSE(id.empty());
  EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusDepth", 0.0));
  EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusRegen", 0.0));
  EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusMix", 1.0));
  const auto in = makeSine(kFs, 440.0, 0.1f);
  auto [outL, outR] = pipe(proc, in, in);

  for (float s : outL)
    EXPECT_TRUE(std::isfinite(s)) << "non-finite output sample";
  for (float s : outR)
    EXPECT_TRUE(std::isfinite(s)) << "non-finite output sample";
  EXPECT_LT(peak(outL), 1.0f) << "BBD line core diverges without LFO/regen";
  EXPECT_LT(peak(outR), 1.0f) << "BBD line core diverges without LFO/regen";
}

// The stereo guard: a genuine L != R input (L = +x, R = 0.3x) must come out
// different on both channels (L != R), and the effect must reach the R channel
// (R is not the dry input). The old mono-alias fed R the L path, so R came out
// as a copy of L and never as its own processed 0.3x.
TEST(BbdChorusTest, StereoNotAliased) {
  TONE3000Processor proc;
  const auto id = makeProc(proc);
  ASSERT_FALSE(id.empty());
  const auto x = testTone();
  const auto r3 = scaled(x, 0.3f);
  auto [outL, outR] = pipe(proc, x, r3);

  const float lrDiff = maxAbsDiff(outL, outR);
  const float rVsDry = maxAbsDiff(outR, r3);  // the effect must reach R
  EXPECT_LT(peak(outL), 1.0f) << "L clips on the stereo pair";
  EXPECT_LT(peak(outR), 1.0f) << "R clips on the stereo pair";
  EXPECT_GT(lrDiff, 1e-3f)
      << "L == R: the 2ch buffer was mono-aliased";
  EXPECT_GT(rVsDry, 1e-3f)
      << "R came out dry (0.3x): the effect never processed the R channel";
}

// The width curve (the JuneChorus M/S side-gain on the wet): 0.5 = stock
// (unity side, the pre-width default), 0 = mono collapse (L == R on the wet),
// 1 = extended (the side is scaled 2x the stock). Measured on a non-anti-phase
// stereo pair (L=+x, R=0.3x) so the wet has a real side to widen;
// maxAbsDiff(outL, outR) is the L-R spread.
TEST(BbdChorusTest, WidthCurve) {
  const auto x = testTone();
  const auto r3 = scaled(x, 0.3f);

  auto renderWidth = [&](double width) {
    TONE3000Processor proc;
    const auto id = makeProc(proc);
    EXPECT_FALSE(id.empty());
    EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusWidth", width));
    auto [outL, outR] = pipe(proc, x, r3);
    return std::make_pair(outL, outR);
  };

  // 0.5 == stock (unity side): the M/S stage is g = 2*width, so the L-R spread
  // is exactly linear in width. The engine wet (and its side S) is identical
  // across these fresh procs -- the width knob only touches the post-engine
  // M/S stage -- so width 1.0 (g=2) must give exactly twice the L-R spread of
  // width 0.5 (g=1). That pins 0.5 to the unity point, i.e. the pre-width
  // (12-param) sound. (A "no setBlockParam vs setBlockParam" comparison is
  // unusable: setBlockParam runs the chain-edit fade, which desyncs the LFO
  // phase relative to a proc that never touched a param.)
  {
    auto [aL, aR] = renderWidth(0.5);
    auto [cL, cR] = renderWidth(1.0);
    const double spread05 = maxAbsDiff(aL, aR);
    const double spread1 = maxAbsDiff(cL, cR);
    std::cout << "  [width] stock-linearity spread05=" << spread05
              << " spread1=" << spread1 << " 2x-diff="
              << std::abs(2.0 * spread05 - spread1) << std::endl;
    EXPECT_LT(std::abs(2.0 * spread05 - spread1), 1e-4)
        << "width 0.5 is not the exact unity (stock) point of the M/S curve";
  }

  auto [l0, r0] = renderWidth(0.0);   // mono collapse
  auto [l5, r5] = renderWidth(0.5);   // stock
  auto [l1, r1] = renderWidth(1.0);   // extended

  const double lrDiff0 = maxAbsDiff(l0, r0);
  const double lrDiff5 = maxAbsDiff(l5, r5);
  const double lrDiff1 = maxAbsDiff(l1, r1);
  std::cout << "  [width] lrDiff0=" << lrDiff0 << " lrDiff05=" << lrDiff5
            << " lrDiff1=" << lrDiff1 << std::endl;

  // 0 = mono collapse: the wet's L == R.
  EXPECT_LT(lrDiff0, 1e-4) << "width 0 did not collapse the wet to mono";
  // The stock width is a real (non-mono) image...
  EXPECT_GT(lrDiff5, 1e-3) << "stock width produced a mono-ish wet";
  // ...and 1 widens past the stock.
  EXPECT_GT(lrDiff1, lrDiff5) << "width 1 is not wider than the 0.5 stock";
}
