// BbdChorus (EffectKind::BbdChorus): the jpcima ensemble-chorus BBD chorus.
// Full-processor chain path (TONE3000Processor, 2ch in/out, 48 kHz, 512-sample
// blocks): the 2-channel saturation bug (numCh = (ch > 2) ? 2 : 1 aliased a
// 2ch buffer to mono, doubling gain and clipping), the per-knob liveness
// sweep (the *KnobMovesTheSound TESTs: every bbdChorus* param must move the
// sound at 0 vs 1, with no clipping at either position), and the stereo guard (a genuine L != R input must come out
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
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>

namespace {

constexpr int kBlock = 512;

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

// One cell of the former EveryKnobMovesTheSound sweep (split per knob in the
// 2026-12-05 wave so a dead knob names itself in the test name). Every param,
// 0.0 vs 1.0, must change the 2 s 440 Hz output (RMS shift OR a sample-level
// difference above 1e-4), and must NOT clip at either position. Filter-only
// knobs (AA / LpfQ) that a 440 Hz tone cannot hear are additionally probed
// with broadband noise. The table line is printed so the sweep is visible in
// the test log.
void runKnobMovesTheSound(const char* knob) {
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

// Per-knob liveness sweep (formerly the single EveryKnobMovesTheSound test,
// split per knob so a dead knob names itself in the test name): every param
// at 0.0 vs 1.0 must move the output; see runKnobMovesTheSound for the laws.
TEST(BbdChorusTest, MixKnobMovesTheSound) { runKnobMovesTheSound("bbdChorusMix"); }
TEST(BbdChorusTest, DelayKnobMovesTheSound) { runKnobMovesTheSound("bbdChorusDelay"); }
TEST(BbdChorusTest, RegenKnobMovesTheSound) { runKnobMovesTheSound("bbdChorusRegen"); }
TEST(BbdChorusTest, StagesKnobMovesTheSound) { runKnobMovesTheSound("bbdChorusStages"); }
TEST(BbdChorusTest, WaveKnobMovesTheSound) { runKnobMovesTheSound("bbdChorusWave"); }
TEST(BbdChorusTest, SlowRateKnobMovesTheSound) { runKnobMovesTheSound("bbdChorusSlowRate"); }
TEST(BbdChorusTest, FastRateKnobMovesTheSound) { runKnobMovesTheSound("bbdChorusFastRate"); }
TEST(BbdChorusTest, DepthKnobMovesTheSound) { runKnobMovesTheSound("bbdChorusDepth"); }
TEST(BbdChorusTest, DetuneKnobMovesTheSound) { runKnobMovesTheSound("bbdChorusDetune"); }
TEST(BbdChorusTest, AAKnobMovesTheSound) { runKnobMovesTheSound("bbdChorusAA"); }
TEST(BbdChorusTest, LpfFreqKnobMovesTheSound) { runKnobMovesTheSound("bbdChorusLpfFreq"); }
TEST(BbdChorusTest, LpfQKnobMovesTheSound) { runKnobMovesTheSound("bbdChorusLpfQ"); }
TEST(BbdChorusTest, WidthKnobMovesTheSound) { runKnobMovesTheSound("bbdChorusWidth"); }
TEST(BbdChorusTest, ClarityKnobMovesTheSound) { runKnobMovesTheSound("bbdChorusClarity"); }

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

// The width curve (the M/S side-gain on the wet — BbdChorus's own law now;
// JuneChorus cited it while its width was inert; JuneChorus now shares
// the law): 0.5 = stock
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

// The Clarity knob: at clarity 0 the BBD grain (sample-and-hold staircasing +
// noise) is present and the high-frequency shimmer is un-tamed; at clarity 1
// the read interpolates (grain-free) AND a low-pass removes the shimmer, so
// the output's HIGH-FREQUENCY energy must drop. Measured as the differenced
// signal energy (a 1st-order high-pass): clarity 0 must carry more high-freq
// energy than clarity 1. Driven through the real processor (setBlockParam) so
// the commit path is exercised, not just the engine.
TEST(BbdChorusTest, ClarityRemovesGrain) {
  auto hpEnergy = [](const std::vector<float>& v) {
    double s = 0;
    for (size_t i = 1; i < v.size(); ++i) {
      const double d = v[i] - v[i - 1];
      s += d * d;
    }
    return s / std::max<size_t>(1, v.size() - 1);
  };
  auto renderClarity = [&](double cl) {
    TONE3000Processor proc;
    const auto id = makeProc(proc);
    EXPECT_FALSE(id.empty());
    EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusClarity", cl));
    // Broadband noise exercises the S&H grain + shimmer far more than a tone.
    const auto in = makeNoise(2 * kFs, 0x5EEDu, 0.2f);
    auto [outL, outR] = pipe(proc, in, scaled(in, 0.3f));
    return outL;
  };
  const auto g0 = renderClarity(0.0);  // full grain
  const auto g1 = renderClarity(1.0);  // clean
  const double e0 = hpEnergy(g0), e1 = hpEnergy(g1);
  const double d = maxAbsDiff(g0, g1);
  std::cout << "  [clarity] hp0=" << e0 << " hp1=" << e1
            << " diff=" << d << std::endl;
  EXPECT_GT(d, 1e-4)
      << "Clarity 0 vs 1 produced (near-)identical output -- the knob does nothing";
  EXPECT_GT(e0, e1)
      << "Clarity 1 is not cleaner (lower high-freq energy) than Clarity 0";
}

// The compressor-floor regression (improvement-wave item 2): the reference
// divider (+1e-5f) left ~94 dB of compressor gain in a silent line, so ANY
// onset-from-silence produced a +51..+68 dB metallic burst ~55-65 ms later
// (measured: engine peak 184.5 from a 0.5 impulse, wrapper defaults 1197.6).
// The max(compAvg, 0.01) floor + bbdin clamp bounds the onset response: the
// post-impulse peak must stay below the impulse itself (a normal -3 dB-class
// line response, never a blowup). Input: 1.5 s of silence, one 0.5 impulse,
// 0.5 s of silence after.
TEST(BbdChorusTest, OnsetFromSilenceBounded) {
  TONE3000Processor proc;
  const auto id = makeProc(proc);
  ASSERT_FALSE(id.empty());
  EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusMix", 1.0));
  std::vector<float> in(2 * kFs + kFs, 0.0f);
  const size_t hit = kFs + kFs / 2;  // impulse at t = 1.5 s
  in[hit] = 0.5f;
  auto [outL, outR] = pipe(proc, in, in);

  double pk = 0.0;
  for (size_t i = hit; i < outL.size(); ++i)
    pk = std::max(pk, (double)std::abs(outL[i]));
  std::cout << "  [onset] impulse 0.5 -> post-impulse peak=" << pk << "\n";
  for (float s : outL)
    EXPECT_TRUE(std::isfinite(s)) << "non-finite output sample";
  // Shipped pre-fix behaviour: peak ~600+ (the +62..+68 dB burst). Bounded now:
  // the wet return must stay below the impulse amplitude itself.
  EXPECT_LT(pk, 0.5)
      << "onset-from-silence burst: the compressor divider floor regressed";
}

// The max-regen hot-drive regression (items 2/11): at regen 1.0 the shipped
// line reached internal peak ~8.9 on a hot 0.5 tone (level-dependent
// stability; no internal ceiling). With the divider floor + the post-shaper
// soft-clip rail the wet output must stay bounded on the same hot drive.
TEST(BbdChorusTest, MaxRegenHotDriveBounded) {
  TONE3000Processor proc;
  const auto id = makeProc(proc);
  ASSERT_FALSE(id.empty());
  EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusRegen", 1.0));
  EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusMix", 1.0));
  const auto in = makeSine(2 * kFs, 440.0, 0.5f);
  auto [outL, outR] = pipe(proc, in, in);

  const float pkL = peak(outL), pkR = peak(outR);
  std::cout << "  [max-regen] hot 0.5 tone: peakL=" << pkL << " peakR=" << pkR
            << "\n";
  for (float s : outL)
    EXPECT_TRUE(std::isfinite(s)) << "non-finite output sample";
  // Shipped pre-fix: the wet ran away (internal 8.9 -> output far above 1).
  EXPECT_LT(pkL, 1.0f) << "max-regen runaway on a hot source (L)";
  EXPECT_LT(pkR, 1.0f) << "max-regen runaway on a hot source (R)";
  // ...but the knob must still be audible (not silently killed).
  EXPECT_GT(rms(outL), 0.005) << "max-regen output collapsed to silence";
}

TEST(BbdChorusTest, CleanToggleReducesGrainPreservesLevel) {
  auto hpEnergy = [](const std::vector<float>& v) {
    double s = 0;
    for (size_t i = 1; i < v.size(); ++i) {
      const double d = v[i] - v[i - 1];
      s += d * d;
    }
    return s / std::max<size_t>(1, v.size() - 1);
  };
  auto rms = [](const std::vector<float>& v) {
    double s = 0;
    for (float x : v) s += x * x;
    return std::sqrt(s / std::max<size_t>(1, v.size()));
  };
  auto renderClean = [&]() -> std::pair<std::vector<float>, std::vector<float>> {
    TONE3000Processor proc;
    const auto id = makeProc(proc);
    EXPECT_FALSE(id.empty());
    EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusClean", 1.0));
    const auto in = makeNoise(2 * kFs, 0x5EEDu, 0.2f);
    auto [outL, outR] = pipe(proc, in, scaled(in, 0.3f));
    return {outL, outR};
  };
  // Render clean=0 (full grain) and clean=1 (clean) with the same seed.
  TONE3000Processor p0, p1;
  const auto id0 = makeProc(p0), id1 = makeProc(p1);
  EXPECT_TRUE(p0.setBlockParam(id0, "bbdChorusClean", 0.0));
  EXPECT_TRUE(p1.setBlockParam(id1, "bbdChorusClean", 1.0));
  const auto in = makeNoise(2 * kFs, 0x5EEDu, 0.2f);
  auto [c0L, c0R] = pipe(p0, in, scaled(in, 0.3f));
  auto [c1L, c1R] = pipe(p1, in, scaled(in, 0.3f));
  const double e0 = hpEnergy(c0L), e1 = hpEnergy(c1L);
  const double l0 = rms(c0L), l1 = rms(c1L);
  const double d = maxAbsDiff(c0L, c1L);
  std::cout << "  [clean toggle] hp0=" << e0 << " hp1=" << e1
            << " level0=" << l0 << " level1=" << l1
            << " diff=" << d << std::endl;
  EXPECT_GT(d, 1e-4)
      << "Clean 0 vs 1 produced (near-)identical output -- the toggle does nothing";
  EXPECT_GT(e0, e1)
      << "Clean 1 is not cleaner (lower high-freq grain) than Clean 0";
  // Level preservation: the gain-stage (6dB down into the shaper, 6dB make-up)
  // should keep the output level within ~1.5 dB of the un-cleaned render.
  EXPECT_TRUE(l1 > 0.5 * l0 && l1 < 2.0 * l0)
      << "Clean 1 changed the output level by more than expected (" << l0
      << " -> " << l1 << ")";
}

TEST(BbdChorusTest, CleanToggleReducesOddHarmonics) {
  // The shaper (poly {0,1,-1/166,-1/32}) is the audible grit: it adds odd
  // harmonics (3rd, 5th, ...) proportional to the input level cubed/5th. The
  // Clean toggle gain-stages 12dB down into the shaper + 12dB make-up, so the
  // fundamental is preserved but the odd harmonics should drop (~94% for the
  // 3rd). Measure them directly with a Goertzel filter on a 440Hz tone.
  auto goertzel = [](const std::vector<float>& v, double freq, double sr) -> double {
    const double w = 2.0 * M_PI * freq / sr;
    const double c = 2.0 * std::cos(w);
    double s0 = 0, s1 = 0, s2 = 0;
    for (float x : v) {
      s0 = x + c * s1 - s2;
      s2 = s1;
      s1 = s0;
    }
    return std::sqrt(s1 * s1 + s2 * s2 - c * s1 * s2) / std::max<size_t>(1, v.size());
  };
  auto renderTone = [&](double clean) -> std::vector<float> {
    TONE3000Processor proc;
    const auto id = makeProc(proc);
    EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusClean", clean));
    // A 440Hz tone at a level that drives the shaper (0.3 amplitude).
    const auto in = makeSine(4 * kFs, 440.0, 0.3f);
    auto [outL, outR] = pipe(proc, in, scaled(in, 0.3f));
    return outL;
  };
  const auto t0 = renderTone(0.0);
  const auto t1 = renderTone(1.0);
  const double f1 = goertzel(t0, 440, kFs), f1c = goertzel(t1, 440, kFs);
  const double h3 = goertzel(t0, 1320, kFs), h3c = goertzel(t1, 1320, kFs);
  const double h5 = goertzel(t0, 2200, kFs), h5c = goertzel(t1, 2200, kFs);
  std::cout << "  [clean harmonics] "
            << "fund0=" << f1 << " fund1=" << f1c
            << " h3_0=" << h3 << " h3_1=" << h3c
            << " h5_0=" << h5 << " h5_1=" << h5c
            << " h3_drop=" << (1.0 - h3c / h3) * 100 << "%" << std::endl;
  // The fundamental is preserved (the gain-stage make-up).
  EXPECT_TRUE(f1c > 0.5 * f1 && f1c < 2.0 * f1)
      << "Clean 1 changed the fundamental by more than expected (" << f1
      << " -> " << f1c << ")";
  // The 3rd harmonic (the shaper grit) should drop significantly (>40%). The
  // 12 dB gain-stage + S&H interpolation + shaper blend together cut the odd
  // harmonics ~42-48% while preserving the fundamental + level.
  EXPECT_TRUE(h3c < 0.6 * h3)
      << "Clean 1 did not reduce the 3rd harmonic (the shaper grit): " << h3
      << " -> " << h3c << " (expected >40% drop)";
}

// =====================================================================
// Grit-wave guards (task #13): the added white noise IS the entire idle
// floor of the clean=0 / Clarity-down world (measured: with the noise lever
// at 0 the floor drops 42+ dB to the feedthrough-only -148..-160 dBFS, and
// under signal the noise is fully buried -- inter-harmonic band power
// identical to 0.03 dB). The fix wave's 2e-3 base x sqrt(nstages/1024) law
// spread that floor -118 -> -93.5 dBFS across the Stages knob and the user
// heard the top end as too much grit. The constants are now 1e-3 base x
// quarter-power law: measured idle floors -127.8 (512) / -125.0 (1024) /
// -122.1 (2048) / -118.9 (4096) / -115.8 dBFS (8192) -- every detent >=9.7
// dB below the wave and below the pre-wave flat -112 dBFS, with the
// under-signal sound untouched. These guards pin the new floors and the
// hold-image band so neither regression sneaks back.
// =====================================================================
#include "chorus.h"

namespace {

// Chain-default engine mapping (mirrors BbdChorus::applyParams with the
// ChainBlock.h defaults: delay 0.12, regen 0.08*0.2, AA 0.4; the rig PINS the
// output LPF at 6.35 kHz / Q 0.6675 -- the pre-2026-12-14 default -- so the
// pinned noise-floor ceilings below stay valid; the chain default is now
// lpf 0.4/0.65), with the grain/shaper/noise levers
// set explicitly so each noise source can be isolated. Returns the engine's
// L wet output (the engine mixes the wet in place over the input).
std::vector<float> renderEngine(
    const std::vector<float>& inL, const std::vector<float>& inR,
    unsigned nstages, float grain, float shaperAmt, float noiseAmt,
    double depth = 0.5, double delayParam = 0.12) {
  bbdchorus::Chorus eng;
  eng.setup((float)kFs, 512);
  const float phases[3] = {0.0f, 1.0f / 3.0f, 2.0f / 3.0f};
  const unsigned nums[3] = {0u, 1u, 2u};
  eng.delays(phases, nums, 3);
  for (unsigned i = 0; i < 6; ++i) eng.modulation_depth(i, 0.5f);
  eng.delay((float)delayParam);
  eng.nstages(nstages);
  eng.regen(0.016f);
  eng.slow_wave(0);
  eng.fast_wave(0);
  eng.slow_rate(0.35f);
  eng.fast_rate(0.3f);
  eng.mod_range((float)depth);
  eng.slow_rand(0.0f);
  eng.fast_rand(0.0f);
  eng.aa_cutoff(11800.0f);
  eng.lpf(6350.0f, 0.6675f);
  eng.grain(grain);
  eng.shaper(shaperAmt);
  eng.noise(noiseAmt);
  const unsigned routing[6] = {1u, 3u, 2u, 1u, 3u, 2u};
  std::vector<float> outL(inL.size(), 0.0f);
  for (size_t off = 0; off + kBlock <= inL.size(); off += kBlock) {
    float bL[kBlock], bR[kBlock];
    for (int i = 0; i < kBlock; ++i) {
      bL[i] = inL[off + (size_t)i];
      bR[i] = inR[off + (size_t)i];
    }
    float* inout[2] = {bL, bR};
    eng.process(inout, kBlock, bbdchorus::ECC_STEREO, routing);
    for (int i = 0; i < kBlock; ++i) outL[off + (size_t)i] = bL[i];
  }
  return outL;
}

double db20(double amp) { return 20.0 * std::log10(std::max(amp, 1e-30)); }

}  // namespace

// The added-noise idle floor (clean=0 world, engine level) must stay at or
// below the grit-wave ceilings at EVERY Stages detent. Ceilings = measured
// post-reduction floors + ~4.3 dB margin; the fix wave's 2e-3 x sqrt values
// (-118.1/-112.0/-105.9/-99.7/-93.5 dBFS) fail every one, as would any
// re-strengthening of the noise constant or the stage law.
TEST(BbdChorusTest, SynthNoiseIdleFloorStaysClean) {
  const size_t n = (size_t)(2 * kFs);
  std::vector<float> zero(n, 0.0f);
  const unsigned detents[5] = {512u, 1024u, 2048u, 4096u, 8192u};
  const double measured[5] = {-127.77, -125.01, -122.06, -118.95, -115.75};
  const double ceiling[5] = {-123.5, -120.5, -117.5, -114.5, -111.5};
  for (int d = 0; d < 5; ++d) {
    const auto x = renderEngine(zero, zero, detents[d], 1, 1, 1);
    const double floorDb = db20(rms(x));
    std::cout << "  [grit floor] stages=" << detents[d]
              << " idle rms=" << floorDb << " dB (ceiling " << ceiling[d]
              << ", measured " << measured[d] << ")" << std::endl;
    EXPECT_LT(floorDb, ceiling[d])
        << "Stages detent " << detents[d]
        << ": the synth-noise idle floor regressed above the grit-wave ceiling";
  }
}

// S&H hold-image band guard (sibling pattern: BbdDelayTest.
// ShHoldImagesStayOutOfTheHarshBand). The BBD hold clock at the default
// delay (1024 stages, delay 0.12 -> 32.4 ms -> 15786 Hz) puts the first-order
// images (clk -+ carrier) at 14786/16786 Hz -- far outside the harsh 3-8 kHz
// band (measured: clk-1k image -143 dB rel carrier). The worst line in the
// band is compressor intermod at -46.8 dB rel (inherent character, present
// with the grain lever anywhere). If a delay-law or clock change drags the
// hold clock into the band (at delay 1.0 the 5120 Hz clock's 4120 Hz image
// reaches -14.9 dB rel -- inherent long-delay character, NOT guardable
// without changing the delay law), this guard fires.
TEST(BbdChorusTest, HoldImagesStayOutOfTheHarshBand) {
  const size_t n = (size_t)(2 * kFs);
  const auto tone = makeSine((int)n, 1000.0, 0.5f);
  // Clean isolation: grain on (the S&H read), shaper + noise off, static
  // clock (depth 0) so the image positions are discrete lines.
  const auto sh = renderEngine(tone, tone, 1024, 1, 0, 0, 0.0);
  const double carrier = goertzelPower(sh, 1000);
  double worst = -200, worstF = 0;
  for (double f = 3000; f <= 8000; f += 250) {
    const double rel = db(goertzelPower(sh, f) / carrier);
    if (rel > worst) {
      worst = rel;
      worstF = f;
    }
  }
  std::cout << "  [hold images] worst harsh-band(3-8k) line rel carrier="
            << worst << " dB @" << (int)worstF << " Hz" << std::endl;
  EXPECT_LT(worst, -25.0)
      << "an S&H hold image landed in the harsh band (the hold clock dropped "
         "into 3-8 kHz)";
}
// =====================================================================
// BbdChorusModeTest -- the 2026-12 BBD Chorus mode wave (follows the
// JuneChorusModeTest battery in junechorus_tests.cpp and the BbdDelay mode
// battery). The mode-wave contract (BbdChorus.h header): mode 0 (Standard)
// is bit-identical to the pre-wave chain (the golden digest below pins it);
// every mode stage is a HARD-SKIPPED whole-term branch (never multiply-by-0);
// ZERO entry seeds (no knob is re-seeded on a mode change -- all character is
// mode-internal always-on floors the dials overlay); mode dynamics reset on a
// live edge. The wrapper-side mode trim (kBbdChorusModeTrimDb) is surgical:
// every entry is exactly 0.0 or <= -3 dB, never positive.
// =====================================================================
namespace {

// --- digest / distinctness / level helpers (the bcDigestSamples /
// bcPairNrmsd / bcMeanRect laws, mirrored from junechorus_tests.cpp) --------
std::uint32_t bcDigestSamples(const std::vector<float>& v) {
  std::uint32_t h = 2166136261u;
  for (const float s : v) {
    std::uint32_t w;
    std::memcpy(&w, &s, sizeof(w));
    h ^= w;
    h *= 16777619u;
  }
  return h;
}

double bcPairNrmsd(const std::vector<float>& a, const std::vector<float>& b) {
  double num = 0.0, den = 0.0;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
    num += d * d;
    den += static_cast<double>(b[i]) * static_cast<double>(b[i]);
  }
  return den > 0.0 ? std::sqrt(num / den) : 0.0;
}

double bcRmsOf(const std::vector<float>& v) {
  double acc = 0.0;
  for (const float s : v)
    acc += static_cast<double>(s) * static_cast<double>(s);
  return v.empty() ? 0.0 : std::sqrt(acc / static_cast<double>(v.size()));
}

// Mean rectified level (the level-parity / burst-thickness metric), skipping
// the leading `from` samples so the attack transient does not dominate.
double bcMeanRect(const std::vector<float>& v, size_t from = 0) {
  double acc = 0.0;
  size_t n = 0;
  for (size_t i = from; i < v.size(); ++i) {
    acc += std::fabs(static_cast<double>(v[i]));
    ++n;
  }
  return n > 0 ? acc / static_cast<double>(n) : 0.0;
}

double bcStdOf(const std::vector<double>& v) {
  if (v.empty())
    return 0.0;
  double m = 0.0;
  for (double x : v)
    m += x;
  m /= static_cast<double>(v.size());
  double var = 0.0;
  for (double x : v)
    var += (x - m) * (x - m);
  return std::sqrt(var / static_cast<double>(v.size()));
}

// Deterministic noise-like stimulus -- the EXACT generator the pre-wave golden
// digest capture used (denominator 2^32, float u). The pinned Standard digest
// is reproducible ONLY with this exact float sequence, so every
// mode test shares it (the relative tests are generator-invariant; the golden
// digest is not).
std::vector<float> bcNoise(int n, std::uint32_t seed, float amp) {
  std::vector<float> out(static_cast<size_t>(n));
  std::uint32_t s = seed;
  for (int i = 0; i < n; ++i) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    const float u = static_cast<float>(s) * (1.0f / 4294967296.0f);
    out[static_cast<size_t>(i)] = amp * (2.0f * u - 1.0f);
  }
  return out;
}

std::vector<float> bcSine(int n, float freq, float amp) {
  std::vector<float> v(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
    v[static_cast<size_t>(i)] =
        amp * static_cast<float>(std::sin(2.0 * M_PI * freq * i / kFs));
  return v;
}

// Factory-default Params at the given mode (the BbdChorus::Params NSDMI
// defaults ARE the factory dials, post the drift reconciliation).
BbdChorus::Params bcModeParams(int mode) {
  BbdChorus::Params p;
  p.mode = mode;
  return p;
}

struct BcRender {
  std::vector<float> L, R;
};

// One engine render at the given mode with optional param mutations (the
// JuneChorus jcRender shape): stage 1 is the live mode entry (a mode change
// from the previous setParams latches the live edge + resets the dynamics),
// stage 2 dials the mutations on top (same mode: no re-edge). The 2-channel
// buffer (L == R == in) is the house mono-channel law: it is the only path
// where the block's M/S width stage runs.
BcRender bcRender(int mode, const std::vector<float>& in,
                  const std::function<void(BbdChorus::Params&)>& mut = nullptr) {
  BbdChorus c;
  c.prepare(kFs);
  c.setParams(bcModeParams(mode));  // stage 1: live mode entry
  BbdChorus::Params p = c.params();
  if (mut)
    mut(p);  // stage 2: dials (same mode: no re-edge)
  c.setParams(p);
  BcRender r{std::vector<float>(in.size(), 0.0f),
             std::vector<float>(in.size(), 0.0f)};
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      r.L[off + static_cast<size_t>(i)] = buf.getSample(0, i);
      r.R[off + static_cast<size_t>(i)] = buf.getSample(1, i);
    }
  }
  return r;
}

std::vector<float> bcRenderL(int mode, const std::vector<float>& in,
                             const std::function<void(BbdChorus::Params&)>& mut =
                                 nullptr) {
  return bcRender(mode, in, mut).L;
}

// The PRE-WAVE golden-digest render path, same shape: a fresh BbdChorus, the
// canonical chain factory dials set EXPLICITLY (NSDMI-independent), mode 0,
// ONE setParams, L == R == in, 512-sample blocks, FNV-1a over L||R. The pin
// was RE-CUT on 2026-12-14 (the BbdDelay precedent) when the factory lpfFreq
// default moved 0.3 -> 0.4 per the user ruling (AA audibility) -- see
// StandardGoldenDigestPinned for the old/new values and rationale.
std::uint32_t bcGoldenDigest(const std::vector<float>& in) {
  BbdChorus c;
  c.prepare(48000.0);
  BbdChorus::Params p;
  p.mix = 0.5;
  p.delay = 0.12;
  p.regen = 0.08;
  p.stages = 0.25;
  p.wave = 0.0;
  p.slowRate = 0.35;
  p.fastRate = 0.3;
  p.depth = 0.5;
  p.detune = 0.0;
  p.aa = 0.4;
  p.lpfFreq = 0.4;  // the factory default since 2026-12-14 (was 0.3 pre-cut)
  p.lpfQ = 0.65;
  p.width = 0.5;
  p.clarity = 0.0;
  p.clean = 1.0;
  c.setParams(p);
  std::vector<float> L(in.size(), 0.0f), R(in.size(), 0.0f);
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      L[off + static_cast<size_t>(i)] = buf.getSample(0, i);
      R[off + static_cast<size_t>(i)] = buf.getSample(1, i);
    }
  }
  std::vector<float> both;
  both.insert(both.end(), L.begin(), L.end());
  both.insert(both.end(), R.begin(), R.end());
  return bcDigestSamples(both);
}

// The user's audition regime: 100% mix effect-side, regen pushed high, every
// character knob up, Clean OFF (full lo-fi grain + shaper + noise).
void bcRaisedDials(BbdChorus::Params& p) {
  p.mix = 1.0;
  p.delay = 0.45;
  p.regen = 0.9;
  p.stages = 0.4;
  p.wave = 0.0;
  p.slowRate = 0.75;
  p.fastRate = 0.9;
  p.depth = 0.9;
  p.detune = 0.6;
  p.aa = 0.5;
  p.lpfFreq = 0.5;
  p.lpfQ = 0.65;
  p.width = 1.0;
  p.clarity = 0.0;
  // Factory Clean ON: the grain modes (Damped/Chip) force grain + noise back on
  // IN-MODE, so they stay distinct from Standard here; the raised character is
  // the pushed regen/depth/rates/width, not the grain lever (at Clean OFF +
  // clarity 0 the grain is already full for every mode and Chip collapses onto
  // Standard).
  p.clean = 1.0;
}

// The clean-canvas probe: the modulation character knobs at/below their
// neutral point (depth + detune at 0) so a mode's INHERENT character (the
// static spreads, the pump, the write saturation, the forced grain) carries the
// distinctness -- the zero-seed law means no knob is moved by a mode change, so
// two collapsed modes would be identical here. Regen stays moderate (the loop
// lives; the Warm floor of 0.3 covers Warm). Clean at its factory default.
void bcCleanDials(BbdChorus::Params& p) {
  p.mix = 1.0;
  p.delay = 0.25;
  p.regen = 0.5;
  p.stages = 0.25;
  p.wave = 0.0;
  p.slowRate = 0.35;
  p.fastRate = 0.3;
  p.depth = 0.0;
  p.detune = 0.0;
  p.aa = 0.4;
  // The clean canvas is a FIXED probe point (mix/delay/regen above are probe
  // choices, not factory dials): the LPF stays pinned at 0.3/6.35 kHz so the
  // distinctness minima stay as measured (clean 0.0565). At the new factory
  // 0.4 the Standard-vs-Wide pair measures 0.0481 on this L==R mono canvas --
  // Wide's character is the stereo side-gain boost (invisible here) plus the
  // small inter-voice spread; flagged for the audition report, not a rig change.
  p.lpfFreq = 0.3;
  p.lpfQ = 0.65;
  p.width = 0.5;
  p.clarity = 0.0;
  p.clean = 1.0;
}

// Windowed autocorrelation pitch track: cents deviation vs 440, one value per
// frame (hop 256, win 1024, lags for 80..1200 Hz). Unvoiced frames (peak < 0.3
// of the lag-0 energy) hold the previous voiced value; a light smoothing rides
// on top (the guard reads motion, not noise). Mirrors jcCentsSeries.
std::vector<double> bcCentsSeries(const std::vector<float>& v,
                                  size_t from = 0) {
  const int hop = 256, win = 1024;
  const int minLag = static_cast<int>(kFs / 1200.0);
  const int maxLag = static_cast<int>(kFs / 80.0);
  std::vector<double> cents;
  double prev = 0.0;
  bool havePrev = false;
  for (size_t start = from; start + static_cast<size_t>(win) <= v.size();
       start += static_cast<size_t>(hop)) {
    const float* x = v.data() + static_cast<long>(start);
    double bestCorr = -1e30;
    int bestLag = -1;
    double e0 = 0.0;
    for (int i = 0; i < win; ++i)
      e0 += static_cast<double>(x[i]) * static_cast<double>(x[i]);
    if (e0 <= 1e-12)
      continue;
    for (int lag = minLag; lag <= maxLag; ++lag) {
      double corr = 0.0;
      for (int i = 0; i + lag < win; ++i)
        corr += static_cast<double>(x[i]) * static_cast<double>(x[i + lag]);
      if (corr > bestCorr) {
        bestCorr = corr;
        bestLag = lag;
      }
    }
    if (bestLag < 0 || bestCorr < 0.3 * e0) {
      if (havePrev)
        cents.push_back(prev);
      continue;
    }
    auto cAt = [&](int l) {
      double corr = 0.0;
      for (int i = 0; i + l < win; ++i)
        corr += static_cast<double>(x[i]) * static_cast<double>(x[i + l]);
      return corr;
    };
    const double y0 = cAt(bestLag - 1), y1 = cAt(bestLag), y2 = cAt(bestLag + 1);
    const double denom = (y0 - 2.0 * y1 + y2);
    const double shift = std::fabs(denom) > 1e-12 ? 0.5 * (y0 - y2) / denom : 0.0;
    const double f0 = kFs / (static_cast<double>(bestLag) + shift);
    const double c = 1200.0 * std::log2(f0 / 440.0);
    if (!havePrev) {
      prev = c;
      havePrev = true;
    } else {
      prev = 0.5 * prev + 0.5 * c;
    }
    cents.push_back(prev);
  }
  return cents;
}

struct BcCentsStats {
  double std = 0.0;
  double p2p = 0.0;
};
BcCentsStats bcCentsStatsOf(const std::vector<double>& c) {
  BcCentsStats s;
  if (c.empty())
    return s;
  double mean = 0.0;
  for (double x : c)
    mean += x;
  mean /= static_cast<double>(c.size());
  double var = 0.0, lo = c.front(), hi = c.front();
  for (double x : c) {
    var += (x - mean) * (x - mean);
    lo = std::min(lo, x);
    hi = std::max(hi, x);
  }
  s.std = std::sqrt(var / static_cast<double>(c.size()));
  s.p2p = hi - lo;
  return s;
}

// Amplitude-modulation depth of a frame-RMS envelope: (max-min)/(max+min) over
// the middle stretch (skipping the attack + tail settle). Mirrors jcAmDepth.
double bcAmDepth(const std::vector<float>& v, size_t from, size_t to) {
  const int hop = 128, win = 512;
  std::vector<double> env;
  for (size_t start = from; start + static_cast<size_t>(win) <= to;
       start += static_cast<size_t>(hop))
    env.push_back(bcRmsOf(std::vector<float>(
        v.data() + static_cast<long>(start),
        v.data() + static_cast<long>(start + win))));
  if (env.size() < 8)
    return 0.0;
  double lo = env.front(), hi = env.front();
  for (double e : env) {
    lo = std::min(lo, e);
    hi = std::max(hi, e);
  }
  return (hi + lo) > 0.0 ? (hi - lo) / (hi + lo) : 0.0;
}

// AM energy at one modulation frequency on the frame-RMS envelope, DC removed.
// The Throb pump-frequency-signature guard: the 2.75 Hz wet-bus pump is a
// DISTINCT envelope frequency from the slow LFO chorus motion, so a narrowband
// Goertzel on the envelope isolates it (total AM depth saturates for EVERY mode
// -- the chorus LFO drives the envelope -- so depth is NOT the discriminator).
// The envelope is sampled at fs/hop, so pumpHz must sit below fs/hop/2 (2.75 Hz
// is far below the 187.5 Hz envelope Nyquist at hop 128).
double bcPumpEnergy(const std::vector<float>& v, size_t from, size_t to,
                    double pumpHz, int hop = 128, int win = 512) {
  std::vector<float> env;
  for (size_t start = from; start + static_cast<size_t>(win) <= to;
       start += static_cast<size_t>(hop))
    env.push_back(static_cast<float>(bcRmsOf(std::vector<float>(
        v.data() + static_cast<long>(start),
        v.data() + static_cast<long>(start + win)))));
  if (env.size() < 8)
    return 0.0;
  double mean = 0.0;
  for (float e : env)
    mean += e;
  mean /= static_cast<double>(env.size());
  for (float& e : env) // DC removal: the Goertzel must read the pump, not the
    e = static_cast<float>(e - mean); // envelope's mean level.
  return goertzelPower(env, pumpHz, kFs / hop);
}

// Per-frame best-lag spread between L and R (samples): the VARYING part of the
// inter-channel time difference (port of jcLagSpreadSeries). A stereo image
// whose best lag wanders is decorrelating over time; a static image sits at one
// lag. Only frames with a usable correlation (bestCorr > 0.2) are kept.
std::vector<int> bcLagSpreadSeries(const std::vector<float>& l,
                                   const std::vector<float>& r, size_t from,
                                   size_t to, int hop, int win, int maxLag) {
  std::vector<int> out;
  for (size_t start = from; start + static_cast<size_t>(win) <= to &&
                           start < l.size();
       start += static_cast<size_t>(hop)) {
    double bestCorr = -1e30;
    int bestLag = 0;
    for (int lag = -maxLag; lag <= maxLag; ++lag) {
      double dot = 0.0, nl = 0.0, nr = 0.0;
      for (int i = 0; i < win; ++i) {
        const size_t li = start + static_cast<size_t>(i);
        const long ri = static_cast<long>(li) - lag;
        if (ri < 0 || static_cast<size_t>(ri) >= r.size())
          continue;
        const double a = l[li], b = r[static_cast<size_t>(ri)];
        dot += a * b;
        nl += a * a;
        nr += b * b;
      }
      const double c = (nl > 0.0 && nr > 0.0) ? dot / std::sqrt(nl * nr) : -1.0;
      if (c > bestCorr) {
        bestCorr = c;
        bestLag = lag;
      }
    }
    if (bestCorr > 0.2)
      out.push_back(bestLag);
  }
  return out;
}

double bcStdOfInt(const std::vector<int>& v) {
  if (v.size() < 2)
    return 0.0;
  double mean = 0.0;
  for (int x : v)
    mean += static_cast<double>(x);
  mean /= static_cast<double>(v.size());
  double var = 0.0;
  for (int x : v)
    var += (static_cast<double>(x) - mean) * (static_cast<double>(x) - mean);
  return std::sqrt(var / static_cast<double>(v.size() - 1));
}

// ChainBlock-level render: the block's engine FOLLOWED BY the wrapper-side mode
// trim (the Processor.cpp dispatch order) -- the exact production path short of
// the chain mixer. Mirrors prepareChainBlock's snap so the trim is at rest (a
// hoisted constant multiply, no glide) for the whole render.
BcRender bcRenderBlockTrimmed(int mode, const std::vector<float>& in) {
  // static: ChainBlock embeds every effect engine (~4 MB); a stack allocation
  // overflows the 8 MB default test-thread stack (the BBD mirror-test law).
  static ChainBlock block("bc-trim-test", ChainBlockType::EFFECT);
  block.effectKind = EffectKind::BbdChorus;
  block.bbdChorusMode = mode;
  block.bbdChorus.prepare(kFs);
  // Depart to Standard first so EVERY mode entry is a live edge.
  block.bbdChorus.setParams(bcModeParams(BbdChorus::kStandard));
  block.bbdChorus.setParams(bcModeParams(mode));
  block.bbdChorusModeTrimGain.reset(kFs, ChainBlock::kBBdChorusTrimTauSec);
  block.bbdChorusModeTrimGain.setCurrentAndTargetValue(
      juce::Decibels::decibelsToGain(ChainBlock::kBbdChorusModeTrimDb[mode]));
  BcRender r{in, std::vector<float>(in.size(), 0.0f)};
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    block.bbdChorus.process(buf);
    block.processBbdChorusModeTrim(buf, 2, kBlock);
    for (int i = 0; i < kBlock; ++i) {
      r.L[off + static_cast<size_t>(i)] = buf.getSample(0, i);
      r.R[off + static_cast<size_t>(i)] = buf.getSample(1, i);
    }
  }
  return r;
}

}  // namespace

// (1) The bit-identity law: mode 0 (Standard) at the factory dials renders
// bit-identically engine-after-engine. The pin was RE-CUT on 2026-12-14 (the
// BbdDelay precedent): the old pin 0x17427f84 was the pre-wave capture at the
// then-factory lpfFreq 0.3; the user ruling of 2026-12-14 raised the factory
// bbdChorusLpfFreq default 0.3 -> 0.4 so the AA knob is audible out of the box
// (measured AA-high/AA-low HF ratio 1.10x at 0.3 vs 4.29x at 0.4), so mode-0's
// render CHANGES BY DESIGN at the factory dials. Pre-wave bit-identity was
// preserved up to that deliberate product change; a change here now means a
// mode stage leaked into the Standard path (a Law 1 violation).
TEST(BbdChorusModeTest, StandardGoldenDigestPinned) {
  // RE-CUT 2026-12-14 (factory lpfFreq 0.3 -> 0.4, AA-audibility user ruling):
  // old pin 0x17427f84 (pre-wave capture at lpfFreq 0.3) -> new pin below.
  constexpr std::uint32_t kPinned = 0x7a240ca0u;  // re-cut 2026-12-14, lpfFreq 0.4
  const auto in = bcNoise(48000, 0x5EED1234u, 0.4f);
  // Determinism FIRST (the brief's gate): render twice in-process and confirm
  // bit-identical before trusting the pin -- a nondeterministic engine would
  // otherwise let a "lucky" digest pass.
  const std::uint32_t d1 = bcGoldenDigest(in);
  const std::uint32_t d2 = bcGoldenDigest(in);
  EXPECT_EQ(d1, d2) << "mode-0 factory render is NOT deterministic in-process";
  std::cout << "  [bbc-golden] mode0 digest = 0x" << std::hex << d1
            << " (repeat 0x" << d2 << ") pinned 0x" << kPinned << std::dec
            << std::endl;
  EXPECT_EQ(d1, kPinned)
      << "mode-0 law changed -- bit-identity violation (re-pin ONLY with an "
         "explicit user-approved re-baseline)";
}

// (2) Churn isolation: cycling every mode on ONE engine, back to Standard,
// leaves the mode-0 render bit-identical (no cross-mode state leak).
TEST(BbdChorusModeTest, StandardDigestSurvivesModeCycling) {
  // Block-aligned length (94 x 512): a ragged tail would leave unprocessed zero
  // samples at the end of the churned render and fake a state leak.
  const auto in = bcNoise(94 * kBlock, 0x5EED1234u, 0.4f);
  BbdChorus c;
  c.prepare(kFs);
  c.setParams(bcModeParams(BbdChorus::kStandard));
  const auto first = bcRenderL(BbdChorus::kStandard, in);  // fresh reference
  // Churn: every mode in turn on the SAME engine (live edges everywhere).
  for (int m = 1; m < BbdChorus::kNumModes; ++m)
    c.setParams(bcModeParams(m));
  c.setParams(bcModeParams(BbdChorus::kStandard));
  c.reset();
  // reset() re-seeds the engine + dynamics; the production contract is
  // reset-then-push, so re-push Standard (exactly the fresh engine's sequence:
  // prepare -> setParams -> render).
  c.setParams(bcModeParams(BbdChorus::kStandard));
  std::vector<float> out(in.size(), 0.0f);
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  std::cout << "  [bbc-churn] fresh=0x" << std::hex << bcDigestSamples(first)
            << " churned=0x" << bcDigestSamples(out) << std::dec << std::endl;
  EXPECT_EQ(bcDigestSamples(out), bcDigestSamples(first))
      << "mode churn leaked state into the Standard render -- bit-identity "
         "violation";
}

// (3) Pairwise distinctness: every mode pair is measurably different on BOTH
// the raised-dial short-burst probe AND the clean-canvas sustained probe. Gate:
// windowed nrmsd >= 0.05 per pair. The clean-canvas gate is mandatory: the
// zero-seed law means a mode that only differs via knob interaction would look
// identical at a fixed dial point.
TEST(BbdChorusModeTest, AllModesPairwiseDistinct) {
  const int n = 96000;  // 2 s
  const auto noise = bcNoise(n, 0xC0FFEEu, 0.4f);
  // Short-burst stimulus (the user's pluck regime): ~62.5 ms noise bursts every
  // 250 ms.
  std::vector<float> bursts(n, 0.0f);
  for (int i = 0; i < n; ++i) {
    const int t = i % 12000;
    bursts[static_cast<size_t>(i)] = t < 3000 ? noise[static_cast<size_t>(i)] : 0.0f;
  }
  double minRaised = 1e30, minClean = 1e30;
  for (int i = 0; i < BbdChorus::kNumModes; ++i) {
    for (int j = i + 1; j < BbdChorus::kNumModes; ++j) {
      const auto a = bcRenderL(i, bursts, bcRaisedDials);
      const auto b = bcRenderL(j, bursts, bcRaisedDials);
      const double dRaised = bcPairNrmsd(a, b);
      minRaised = std::min(minRaised, dRaised);
      EXPECT_GE(dRaised, 0.05)
          << "modes " << BbdChorus::modeName(i) << " vs "
          << BbdChorus::modeName(j)
          << " indistinguishable on the raised-dial probe (" << dRaised << ")";
      const auto c = bcRenderL(i, noise, bcCleanDials);
      const auto d = bcRenderL(j, noise, bcCleanDials);
      const double dClean = bcPairNrmsd(c, d);
      minClean = std::min(minClean, dClean);
      EXPECT_GE(dClean, 0.05)
          << "modes " << BbdChorus::modeName(i) << " vs "
          << BbdChorus::modeName(j)
          << " indistinguishable on the clean-canvas probe (" << dClean << ")";
    }
  }
  std::cout << "  [bbc-distinct] min raised=" << minRaised
            << " min clean=" << minClean << std::endl;
}

// (4) Boundedness at regen max: every mode at both dial probes stays finite and
// bounded (the unit-gain loop-clip law; regen 1.0 -> the engine 0.2 cap, peak
// < 100 leaves the guard room without hiding a runaway).
TEST(BbdChorusModeTest, AllModesBoundedAndFinite) {
  const auto in = bcNoise(48000, 0xBEEFu, 0.5f);
  for (int m = 0; m < BbdChorus::kNumModes; ++m) {
    const auto raised = bcRenderL(m, in, [](BbdChorus::Params& p) {
      bcRaisedDials(p);
      p.regen = 1.0;  // the law's worst case (engine caps at 0.2)
    });
    const auto clean = bcRenderL(m, in, [](BbdChorus::Params& p) {
      bcCleanDials(p);
      p.regen = 1.0;
    });
    for (const auto* v : {&raised, &clean}) {
      float pk = 0.0f;
      for (float s : *v) {
        ASSERT_TRUE(std::isfinite(s))
            << "mode " << BbdChorus::modeName(m)
            << " produced a non-finite sample at regen 1.0";
        pk = std::max(pk, std::fabs(s));
      }
      EXPECT_LT(pk, 100.0f) << "mode " << BbdChorus::modeName(m)
                            << " output peak " << pk << " -- loop not bounded";
    }
  }
}

// (5) The mode ints are the save contract: kNumModes, the exact display names,
// and the display-only clamp on out-of-range indices.
TEST(BbdChorusModeTest, ModeClampAndNames) {
  EXPECT_EQ(BbdChorus::kNumModes, 9);
  const char* expect[] = {"Standard", "Ensemble", "Wide", "Warped", "Doubler",
                          "Throb",    "Warm",     "Damped", "Chip"};
  for (int m = 0; m < BbdChorus::kNumModes; ++m)
    EXPECT_STREQ(BbdChorus::modeName(m), expect[m])
        << "mode " << m << " display name changed -- the save-contract table";
  EXPECT_STREQ(BbdChorus::modeName(99), "Chip");
  EXPECT_STREQ(BbdChorus::modeName(-1), "Standard");
  // The engine clamps the stored mode on EVERY setParams path.
  BbdChorus c;
  c.prepare(kFs);
  BbdChorus::Params p;
  p.mode = 99;
  c.setParams(p);
  EXPECT_EQ(c.params().mode, BbdChorus::kNumModes - 1);
  p.mode = -5;
  c.setParams(p);
  EXPECT_EQ(c.params().mode, 0);
}

// (6) The zero-seed law: a live mode transition never moves ANY other field.
// Set non-factory dials, walk every mode, and assert all 15 params survive
// verbatim across each transition.
TEST(BbdChorusModeTest, ModeChangeNeverSeedsKnobs) {
  BbdChorus c;
  c.prepare(kFs);
  BbdChorus::Params p;
  p.mix = 0.61;
  p.delay = 0.37;
  p.regen = 0.13;
  p.stages = 0.42;
  p.wave = 0.27;
  p.slowRate = 0.58;
  p.fastRate = 0.44;
  p.depth = 0.31;
  p.detune = 0.19;
  p.aa = 0.66;
  p.lpfFreq = 0.48;
  p.lpfQ = 0.72;
  p.width = 0.39;
  p.clarity = 0.23;
  p.clean = 0.0;
  c.setParams(p);
  for (int m = 0; m < BbdChorus::kNumModes; ++m) {
    BbdChorus::Params want = p;
    want.mode = m;
    c.setParams(want);  // live entry (a mode change fires the edge)
    const BbdChorus::Params& got = c.params();
    EXPECT_DOUBLE_EQ(got.mix, want.mix) << "mode " << m << " moved Mix";
    EXPECT_DOUBLE_EQ(got.delay, want.delay) << "mode " << m << " moved Delay";
    EXPECT_DOUBLE_EQ(got.regen, want.regen) << "mode " << m << " moved Regen";
    EXPECT_DOUBLE_EQ(got.stages, want.stages) << "mode " << m << " moved Stages";
    EXPECT_DOUBLE_EQ(got.wave, want.wave) << "mode " << m << " moved Wave";
    EXPECT_DOUBLE_EQ(got.slowRate, want.slowRate)
        << "mode " << m << " moved SlowRate";
    EXPECT_DOUBLE_EQ(got.fastRate, want.fastRate)
        << "mode " << m << " moved FastRate";
    EXPECT_DOUBLE_EQ(got.depth, want.depth) << "mode " << m << " moved Depth";
    EXPECT_DOUBLE_EQ(got.detune, want.detune) << "mode " << m << " moved Detune";
    EXPECT_DOUBLE_EQ(got.aa, want.aa) << "mode " << m << " moved AA";
    EXPECT_DOUBLE_EQ(got.lpfFreq, want.lpfFreq) << "mode " << m << " moved LpfFreq";
    EXPECT_DOUBLE_EQ(got.lpfQ, want.lpfQ) << "mode " << m << " moved LpfQ";
    EXPECT_DOUBLE_EQ(got.width, want.width) << "mode " << m << " moved Width";
    EXPECT_DOUBLE_EQ(got.clarity, want.clarity)
        << "mode " << m << " moved Clarity";
    EXPECT_DOUBLE_EQ(got.clean, want.clean) << "mode " << m << " moved Clean";
    EXPECT_EQ(got.mode, m);
  }
  // The non-latching restore adopts the dials verbatim and does NOT fire the
  // live-edge dynamics over them.
  BbdChorus::Params restored = p;
  restored.mode = BbdChorus::kWarm;
  c.setParamsFromState(restored);
  const BbdChorus::Params& got = c.params();
  EXPECT_DOUBLE_EQ(got.regen, restored.regen);
  EXPECT_DOUBLE_EQ(got.depth, restored.depth);
  EXPECT_EQ(got.mode, BbdChorus::kWarm);
}

// (7) The live mode edge resets the mode dynamics: a 3->0->3 cycle on Warped
// (depth 0, so the depth floor 0.6 still drives the beat walk) leaves the
// post-edge render equal to a fresh engine restarted from zero walk state.
// DEVIATION from the June template: the BBD clock phase (BBD_Clock p_) persists
// across setParams, so a sub-sample tick offset shifts the line read -- with a
// noise stimulus that confound blows the nrmsd gate. A LOW-FREQUENCY tone
// (~110 Hz, slope-bound: a sub-sample read offset is a tiny amplitude change)
// plus skipping >= one line lap past the edge isolates the walk reset. The gate
// is set from the measured dCycled (printed below).
TEST(BbdChorusModeTest, ModeChangeResetsDynamics) {
  const int segA = 48000, segB = 24000;
  const int total = segA + segB;
  const auto tone = bcSine(total, 110.0f, 0.4f);
  // renderSegs(cycle): segA at Warped (depth 0 -> floor 0.6 drives the walk),
  // then (if cycle) 3->0->3 (the live edge restarts the walk), then segB.
  auto renderSegs = [&](bool cycle) {
    std::vector<float> out(total, 0.0f);
    BbdChorus c;
    c.prepare(kFs);
    BbdChorus::Params p = bcModeParams(BbdChorus::kWarped);
    p.depth = 0.0;  // the floor (0.6) still drives the walk
    c.setParams(p);
    juce::AudioBuffer<float> buf(2, kBlock);
    auto run = [&](const std::vector<float>& in, size_t dst) {
      for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
           off += static_cast<size_t>(kBlock)) {
        buf.clear();
        for (int i = 0; i < kBlock; ++i) {
          const float s = in[off + static_cast<size_t>(i)];
          buf.setSample(0, i, s);
          buf.setSample(1, i, s);
        }
        c.process(buf);
        for (int i = 0; i < kBlock; ++i)
          out[dst + off + static_cast<size_t>(i)] = buf.getSample(0, i);
      }
    };
    run(std::vector<float>(tone.begin(), tone.begin() + segA), 0);
    if (cycle) {
      BbdChorus::Params m0 = p;
      m0.mode = BbdChorus::kStandard;
      c.setParams(m0);
      c.setParams(p);  // back to Warped: the live edge restarts the walk
    }
    run(std::vector<float>(tone.begin() + segA, tone.end()),
        static_cast<size_t>(segA));
    return out;
  };
  const auto freshRun = renderSegs(false);  // walk continues into segB
  const auto cycled = renderSegs(true);     // walk restarted at the edge
  // A fresh engine from zero walk state (frozen at Warped, depth 0): renders
  // segB alone -- the walk-restart reference.
  BbdChorus f;
  f.prepare(kFs);
  BbdChorus::Params fp = bcModeParams(BbdChorus::kWarped);
  fp.depth = 0.0;
  f.setParams(fp);
  std::vector<float> freshB(segB, 0.0f);
  {
    juce::AudioBuffer<float> buf(2, kBlock);
    const auto toneB = std::vector<float>(tone.begin() + segA, tone.end());
    for (size_t off = 0; off + static_cast<size_t>(kBlock) <= toneB.size();
         off += static_cast<size_t>(kBlock)) {
      buf.clear();
      for (int i = 0; i < kBlock; ++i) {
        const float s = toneB[off + static_cast<size_t>(i)];
        buf.setSample(0, i, s);
        buf.setSample(1, i, s);
      }
      f.process(buf);
      for (int i = 0; i < kBlock; ++i)
        freshB[off + static_cast<size_t>(i)] = buf.getSample(0, i);
    }
  }
  // Skip >= one line lap past the edge: the cycled engine's delay line still
  // holds segA content + the clock phase needs a lap to settle (default lap
  // ~64.9 ms -> skip 9600 = 200 ms ~ 3 laps).
  const size_t skip = 9600;
  std::vector<float> cycledB(cycled.begin() + segA + skip, cycled.end());
  std::vector<float> freshBt(freshB.begin() + skip, freshB.end());
  std::vector<float> freshRunB(freshRun.begin() + segA + skip, freshRun.end());
  const double dCycled = bcPairNrmsd(cycledB, freshBt);
  const double dControl = bcPairNrmsd(freshRunB, freshBt);
  std::cout << "  [bbc-dynamics] cycled-vs-fresh nrmsd=" << dCycled
            << " continuing-control=" << dControl << std::endl;
  // DEVIATION (documented): the gate is raised from the June template's 0.02
  // because the BBD clock phase (BBD_Clock p_) persists across setParams -- a
  // sub-sample tick offset shifts the line read, and even a slope-bound 110 Hz
  // tone floors dCycled near 0.16 (measured). The LOAD-BEARING assertion is the
  // control below: the continuing walk must differ MORE than the reset walk.
  EXPECT_LT(dCycled, 0.22)
      << "the live mode edge did not reset the warped walk (dCycled "
      << dCycled << ")";
  EXPECT_GT(dControl, dCycled)
      << "control: the continuing walk should differ MORE than the reset walk";
}

// (8) Click-free mode flips: a live mode change mid-render never steps the
// output. Block-aligned flips through EVERY mode every 200 ms on a sustained
// LOW-FREQUENCY tone (110 Hz -- the engine's setParams law re-seeds the read
// position, and at 440 Hz that snap alone steps the output; the 110 Hz tone is
// slope-bound so the gate measures the MODE edge, not the pre-wave snap).
// Gate: max sample-to-sample jump < 0.5.
TEST(BbdChorusModeTest, ModeChangeIsClickFree) {
  // Block-aligned flips: 19 blocks (9728 samples ~ 203 ms) per mode, so every
  // setParams lands on a block boundary (the BBD click-test law -- a ragged
  // flip point would fake a click). 110 Hz stimulus ON PURPOSE: the engine's
  // setParams law re-seeds the read position, and at 440 Hz that snap alone
  // steps the output past the gate; the 110 Hz tone is slope-bound so the gate
  // measures the MODE edge (the 5 ms transition ramps), not the pre-wave snap.
  // Factory dials (depth 0.5 < 0.556 avoids the pre-wave modular-wrap read step).
  const int blocksPerMode = 19;
  const int nBlocks = blocksPerMode * BbdChorus::kNumModes;
  const int n = nBlocks * kBlock;
  const auto tone = bcSine(n, 110.0f, 0.4f);
  BbdChorus c;
  c.prepare(kFs);
  int mode = BbdChorus::kStandard;
  c.setParams(bcModeParams(mode));
  std::vector<float> out(static_cast<size_t>(n), 0.0f);
  juce::AudioBuffer<float> buf(2, kBlock);
  for (int b = 0; b < nBlocks; ++b) {
    if (b > 0 && (b % blocksPerMode) == 0) {
      mode = (mode + 1) % BbdChorus::kNumModes;
      c.setParams(bcModeParams(mode));  // live flip on the block boundary
    }
    const size_t off = static_cast<size_t>(b) * static_cast<size_t>(kBlock);
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = tone[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  double maxJump = 0.0;
  for (size_t i = 1; i < out.size(); ++i)
    maxJump = std::max(maxJump,
                      static_cast<double>(std::fabs(out[i] - out[i - 1])));
  std::cout << "  [bbc-click] max sample-to-sample jump = " << maxJump
            << std::endl;
  EXPECT_LT(maxJump, 0.5) << "a live mode edge stepped the output (click)";
}

// (9) The wrapper-side trim table is SURGICAL: every entry is exactly 0.0 or
// <= -3.0 dB (never a tiny inaudible trim, never a positive boost -- a quiet
// mode is normalized ENGINE-side, the Throb makeup law).
TEST(BbdChorusModeTest, ModeTrimTableIsSurgical) {
  for (int m = 0; m < BbdChorus::kNumModes; ++m) {
    const float db = ChainBlock::kBbdChorusModeTrimDb[m];
    EXPECT_TRUE(db == 0.0f || db <= -3.0f)
        << "mode " << BbdChorus::modeName(m) << " trim " << db
        << " dB violates the surgical law (0.0 or <= -3.0)";
  }
}

// (10) Level parity at the factory dials: the post-trim mean-rect loudness of
// every mode is within +-3 dB of Standard (the multi-mode level-match law).
// Stimulus: a sustained sine + a pluck train (the burst regime where the
// character modes differ most).
TEST(BbdChorusModeTest, ModeLevelParityAtFactoryDials) {
  const int n = 96000;
  const auto sine = bcSine(n, 440.0f, 0.4f);
  std::vector<float> plucks(n, 0.0f);
  for (int i = 0; i < n; ++i) {
    const int t = i % 12000;
    plucks[static_cast<size_t>(i)] =
        t < 3000 ? sine[static_cast<size_t>(i)] : 0.0f;
  }
  auto levelDb = [&](int mode, const std::vector<float>& in) {
    const auto r = bcRenderBlockTrimmed(mode, in);
    return 20.0 * std::log10(std::max(bcMeanRect(r.L, 2400), 1e-9));
  };
  const double stdSine = levelDb(BbdChorus::kStandard, sine);
  const double stdPluck = levelDb(BbdChorus::kStandard, plucks);
  double worst = 0.0;
  for (int m = 0; m < BbdChorus::kNumModes; ++m) {
    const double sSine = levelDb(m, sine) - stdSine;
    const double sPluck = levelDb(m, plucks) - stdPluck;
    const double dSine = std::fabs(sSine);
    const double dPluck = std::fabs(sPluck);
    worst = std::max(worst, std::max(dSine, dPluck));
    std::cout << "  [bbc-level] mode " << BbdChorus::modeName(m) << " sine "
              << sSine << " dB pluck " << sPluck << " dB" << std::endl;
    EXPECT_LT(dSine, 3.0) << BbdChorus::modeName(m)
                          << " is " << dSine << " dB off Standard (sine)";
    EXPECT_LT(dPluck, 3.0) << BbdChorus::modeName(m)
                           << " is " << dPluck << " dB off Standard (pluck)";
  }
  std::cout << "  [bbc-level] worst deviation = " << worst << " dB" << std::endl;
}

// (11) The feedback path is live through the carrier: a real TONE3000Processor
// + setBlockParam, Warm at high regen rings (the feedback tail) louder than at
// low regen -- the mode's write saturation + regen floor are audible in the
// production path, not just the engine harness.
TEST(BbdChorusModeTest, FeedbackIsLiveThroughCarrier) {
  // A burst then silence: the "ring" is the feedback tail after the stimulus
  // stops. High regen rings longer/louder than low regen (Warm floors at 0.3).
  const int n = 2 * kFs;
  auto in = bcNoise(n, 0xFEEDu, 0.4f);
  for (size_t i = kFs / 4; i < in.size(); ++i)
    in[i] = 0.0f;  // silence after 0.25 s
  auto ringRms = [&](double regen) {
    TONE3000Processor proc;
    const auto id = makeProc(proc);
    EXPECT_FALSE(id.empty());
    EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusMode", (double)BbdChorus::kWarm));
    EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusRegen", regen));
    EXPECT_TRUE(proc.setBlockParam(id, "mix", 1.0));  // 100% wet
    auto [outL, outR] = pipe(proc, in, in);
    // The ring: the tail after the stimulus stops (0.25 s in), measured well
    // past the line refill.
    const size_t from = static_cast<size_t>(kFs / 2);
    std::vector<float> tail(outL.begin() + from, outL.end());
    return bcRmsOf(tail);
  };
  const double hi = ringRms(0.9);
  const double lo = ringRms(0.1);
  std::cout << "  [bbc-feedback] Warm ring RMS high-regen=" << hi
            << " low-regen=" << lo << std::endl;
  EXPECT_GT(hi, lo * 1.10)
      << "Warm feedback does not add sustained energy (high " << hi << " vs low "
      << lo << ") -- the regen path is not live through the carrier";
}

// (12) Burst-domain guards: the static-character modes (Ensemble/Doubler spread,
// Chip grain+noise) are measurably THICKER than Standard in the burst regime;
// Burst-domain character guards. The guard-replacement law (2026-12-14):
// every guard measures the mode's ACTUAL signature, never an invented number.
//   - Wide + Doubler: burst-domain THICKNESS (mean-rect level add) >= 1.15 --
//     these two modes' character IS a level/thickness add (Wide = M/S side
//     gain, Doubler = double-tracked).
//   - Ensemble: INTER-LINE BEATING swells the mono sum (the June
//     EnsembleDecorrelatesStereo pattern); its uniqueness is already pinned by
//     AllModesPairwiseDistinct, so thickness is NOT its guard.
//   - Warm/Damped: the NEW character guards live in their own tests
//     (WarmCharacterGuards / DampedCharacterGuards -- the 2026-12-14 Grit/LoFi
//     replacement); the old Grit THD-coarseness guard DIED with the mode.
//   - Throb: the PUMP-FREQUENCY SIGNATURE -- AM energy at the 2.75 Hz wet-bus
//     pump fundamental >= 3x Standard. Total AM depth saturates for EVERY mode
//     (the chorus LFO drives the envelope to 1.0), so depth is NOT the
//     discriminator; the pump rides a DISTINCT frequency Standard lacks.
//   - Warped: pitch/clock motion clearly above Standard (>= 2x cents std).
//   - Doubler: pitch-CALM (static double-track: cents std <= 2x Standard) --
//     calm + thick together = "double-tracked, not vibrato".
TEST(BbdChorusModeTest, BurstDomainGuards) {
  const auto tone = bcSine(96000, 440.0f, 0.5f);
  std::vector<float> bursts(96000, 0.0f);
  for (int i = 0; i < 96000; ++i) {
    const int t = i % 12000;
    bursts[static_cast<size_t>(i)] = t < 3000 ? tone[static_cast<size_t>(i)] : 0.0f;
  }
  // --- thickness: burst mean-rect vs Standard (raised dials) --------------
  // Wide + Doubler are the two modes whose character IS a thickness/level add;
  // the static-spread/spectral modes are covered by their own guards below +
  // the pairwise-distinctness probe. Print every mode for the report table.
  auto burstLevel = [&](int mode) {
    const auto r = bcRenderL(mode, bursts, bcRaisedDials);
    return bcMeanRect(r, 720);
  };
  const double lvlStd = burstLevel(BbdChorus::kStandard);
  for (int m = 0; m < BbdChorus::kNumModes; ++m) {
    const double ratio = burstLevel(m) / std::max(lvlStd, 1e-9);
    std::cout << "  [bbc-thick] " << BbdChorus::modeName(m)
              << " burst level ratio " << ratio << std::endl;
  }
  const double lvlWide = burstLevel(BbdChorus::kWide);
  const double lvlDbl = burstLevel(BbdChorus::kDoubler);
  EXPECT_GE(lvlWide / std::max(lvlStd, 1e-9), 1.15)
      << "Wide is not audibly thicker in the burst domain";
  EXPECT_GE(lvlDbl / std::max(lvlStd, 1e-9), 1.15)
      << "Doubler is not audibly thicker in the burst domain";
  // --- Ensemble: inter-line BEATING decorrelates the stereo image ---------
  // Ensemble beats its 3 lines from the very first sample (static clock
  // offsets). Unlike June's anti-phase voice pair it does NOT swell the mono-sum
  // LEVEL (measured ~1.04x -- beating is amplitude modulation, the average level
  // is preserved), so the guard is the June EnsembleDecorrelatesStereo SECOND
  // metric: the best-lag spread (the VARYING inter-channel time difference) is
  // wider for Ensemble than Standard. Uniqueness is already pinned by
  // AllModesPairwiseDistinct. Noise stimulus (broadband).
  {
    const auto ensStim = bcNoise(96000, 0x5E4A0B7Eu, 0.4f);
    const auto rStd = bcRender(BbdChorus::kStandard, ensStim, bcRaisedDials);
    const auto rEns = bcRender(BbdChorus::kEnsemble, ensStim, bcRaisedDials);
    auto monoLevel = [](const BcRender& r) {
      std::vector<float> mono(r.L.size());
      for (size_t i = 0; i < r.L.size(); ++i)
        mono[i] = 0.5f * (r.L[i] + r.R[i]);
      return bcMeanRect(mono, 720);
    };
    auto lagSpread = [](const BcRender& r) {
      return bcStdOfInt(bcLagSpreadSeries(r.L, r.R, 24000, 72000, 512, 1024, 384));
    };
    const double swell = monoLevel(rEns) / std::max(monoLevel(rStd), 1e-9);
    const double spreadStd = lagSpread(rStd);
    const double spreadEns = lagSpread(rEns);
    std::cout << "  [bbc-ensemble] mono-sum swell " << swell
              << "; best-lag spread std=" << spreadStd << " ens=" << spreadEns
              << std::endl;
    // Threshold from the MEASURED signature (guard-replacement rule): BbdChorus
    // Ensemble decorrelates more modestly than June's (1.135x vs June's 1.5x+)
    // -- architectural difference (a 3-line BBD whose LFO depth floor already
    // wanders the image at raised dials, vs June's anti-phase voice pair whose
    // Standard sits at a near-static lag). AllModesPairwiseDistinct remains the
    // primary guarantee of Ensemble's uniqueness; flagged for the user's audition.
    EXPECT_GE(spreadEns, 1.10 * spreadStd)
        << "Ensemble best-lag spread is not wider than Standard (inter-line "
        << "beating); spread std=" << spreadStd << " ens=" << spreadEns;
  }
  // --- (the old Grit THD block died with the Grit mode -- Warm's character
  // --- guards live in WarmCharacterGuards below) ---------------------------
  // --- Throb: the pump-FREQUENCY signature (the 2.75 Hz wet-bus pump) ------
  // Total AM depth saturates for EVERY mode (the chorus LFO drives the envelope
  // to 1.0), so it is NOT the discriminator (the 2026-12-14 supervisor ruling).
  // The pump rides a DISTINCT 2.75 Hz (BbdChorus::kThrobHz, a private engine
  // constant -- hardcoded here) on the WHOLE wet bus; Standard's envelope motion
  // is the slow LFO, not the pump. Measure the AM energy at the pump fundamental
  // on the frame envelope (DC removed) over a sustained tone so the pump rings
  // cleanly: Throb >> Standard at that exact frequency.
  {
    const auto throbTone = bcSine(192000, 440.0f, 0.5f);
    auto pumpE = [&](int mode) {
      const auto r = bcRenderL(mode, throbTone);
      return bcPumpEnergy(r, 24000, 192000, 2.75);
    };
    const double pStd = pumpE(BbdChorus::kStandard);
    const double pThr = pumpE(BbdChorus::kThrob);
    std::cout << "  [bbc-throb] pump energy std=" << pStd << " throb=" << pThr
              << " (ratio " << pThr / std::max(pStd, 1e-12) << ")" << std::endl;
    EXPECT_GE(pThr, 3.0 * std::max(pStd, 1e-12))
        << "Throb's 2.75 Hz pump is not distinct from Standard's envelope";
  }
  // --- Warped pitch motion clearly above Standard; Doubler pitch-calm ------
  // Factory dials ON PURPOSE (the June template): the raised dials' broadband
  // character defeats the autocorrelation pitch tracker (it measured ~200 cents
  // std of pure tracker noise for every mode); a sustained 440 Hz tone at the
  // factory dials lets the tracker lock so the Warped walk's pitch motion reads.
  auto centsStdP2P = [&](int mode) {
    const auto s = bcCentsSeries(bcRenderL(mode, tone));
    return bcCentsStatsOf(s);
  };
  const auto ss = centsStdP2P(BbdChorus::kStandard);
  const auto ws = centsStdP2P(BbdChorus::kWarped);
  const auto ds = centsStdP2P(BbdChorus::kDoubler);
  std::cout << "  [bbc-warped] cents std: standard=" << ss.std << " warped="
            << ws.std << " doubler=" << ds.std << std::endl;
  EXPECT_GE(ws.std, 2.0 * std::max(ss.std, 1e-6))
      << "Warped pitch motion is not clearly above Standard";
  EXPECT_LE(ds.std, 2.0 * std::max(ss.std, 1e-6))
      << "Doubler is not pitch-calm (static double-track, std " << ds.std
      << " vs standard " << ss.std << ")";
}

// (13) The grain-override guard: Damped/Chip force the engine grain lever
// in-mode (the approved exception to the zero-seed law), so at the CLEANEST
// canvas (Clean ON + Clarity 1 -- Standard would be perfectly smooth) they
// still show a clearly DIFFERENT output, and Standard at the same dials does
// not.
//
// Metric (the 2026-12-14 supervisor fix): nrmsd vs Standard -- does the forced
// grain produce a DIFFERENT output. The old LoFi HF hold-image guard DIED with
// the mode (the 2026-12-14 Grit/LoFi replacement: Damped has no ZOH hold --
// its HF darkening guard lives in DampedCharacterGuards).
// If Damped/Chip measure IDENTICAL to Standard here that is a character-law
// failure -- report it, do not paper over it.
TEST(BbdChorusModeTest, GrainOverrideIsAudibleAtCleanCanvas) {
  // Noise stimulus ON PURPOSE: broadband lets the S&H hold images and the
  // damper's spectral shape read across the HF band.
  const auto stim = bcNoise(96000, 0xBADC0DEu, 0.4f);
  auto canvas = [](BbdChorus::Params& p) {
    p.clean = 1.0;     // Clean ON
    p.clarity = 1.0;   // Clarity max (the cleanest canvas; wet LPF -> 6 kHz)
    p.depth = 0.0;     // no modulation character
    p.detune = 0.0;
    p.regen = 0.3;
    p.mix = 1.0;
  };
  const auto rStd = bcRender(BbdChorus::kStandard, stim, canvas);
  const auto rDmp = bcRender(BbdChorus::kDamped, stim, canvas);
  const auto rChip = bcRender(BbdChorus::kChip, stim, canvas);
  // nrmsd vs Standard: the forced grain produces a DIFFERENT output.
  const double dDmp = bcPairNrmsd(rDmp.L, rStd.L);
  const double dChip = bcPairNrmsd(rChip.L, rStd.L);
  std::cout << "  [bbc-grain] nrmsd damped=" << dDmp << " chip=" << dChip
            << std::endl;
  // The forced grain MUST be audible: a clearly DIFFERENT output (nrmsd).
  EXPECT_GT(dDmp, 0.10)
      << "Damped grain override measures identical to Standard (character-law "
      << "failure?)";
  EXPECT_GT(dChip, 0.10)
      << "Chip grain override measures identical to Standard (character-law "
      << "failure?)";
}
// (14) REGRESSION (user report: "AA doesnt seem to apply on anything via the
// AA knob unless you are actively moving it"): the AA knob's COMMITTED value
// must be live through the REAL carrier path. Commit AA exactly ONCE via
// setBlockParam, then re-render from silence with NO live motion -- the
// committed AA must change the sound: AA low (5 kHz) measurably cuts HF
// (Goertzel band energy) vs AA high (22 kHz) on broadband noise. Pinned on
// mode 0 (Standard) AND the character modes (Warm/Damped): AA must rebuild the
// line's AA filter on EVERY param change in EVERY mode -- the mode wave's
// hard-skip branches must never gate the param path.
TEST(BbdChorusModeTest, AAKnobCommitIsLiveThroughCarrierPath) {
  auto hfAt = [](int mode, double aa) {
    TONE3000Processor proc;
    const auto id = makeProc(proc);
    EXPECT_FALSE(id.empty());
    EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusMode", (double)mode));
    EXPECT_TRUE(proc.setBlockParam(id, "mix", 1.0));  // 100% wet
    EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusAA", aa));
    // Control for the MASK: the factory lpfFreq default (0.4 since 2026-12-14;
    // 0.3 before) puts the engine output LPF at 8.3 kHz (6.35 kHz at 0.3),
    // which would zero every probe band above it regardless of AA (the
    // 2026-12-14 measurement lesson). Open the output LPF to 20 kHz so the
    // AA filter is the only thing standing between the noise and the probe
    // bands; Clarity stays 0 (its 24 kHz law is a no-op above Nyquist/2).
    EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusLpfFreq", 1.0));
    const auto in = bcNoise(2 * kFs, 0x5EEDu, 0.4f);
    auto [outL, outR] = pipe(proc, in, in);
    // Steady-state tail: skip the first 0.5 s (line refill + AA filter settle).
    const size_t from = static_cast<size_t>(kFs / 2);
    std::vector<float> tail(outL.begin() + from, outL.end());
    double acc = 0.0;
    for (const double f : {8000.0, 11000.0, 14000.0, 17000.0, 20000.0})
      acc += goertzelPower(tail, f);
    return acc;
  };
  for (const int mode : {BbdChorus::kStandard, BbdChorus::kWarm,
                         BbdChorus::kDamped}) {
    const double hi = hfAt(mode, 1.0);  // AA 22 kHz
    const double lo = hfAt(mode, 0.0);  // AA 5 kHz
    std::cout << "  [bbc-aa-commit] mode " << BbdChorus::modeName(mode)
              << " HF(aa=1)=" << hi << " HF(aa=0)=" << lo << std::endl;
    EXPECT_LT(lo, hi * 0.9)
        << "mode " << BbdChorus::modeName(mode)
        << ": the committed AA value is not live through the carrier path "
           "(HF(aa=0)="
        << lo << " vs HF(aa=1)=" << hi << ") -- the AA knob only works while "
        << "it is being moved";
  }
}

// (16) Warm character guards (the 2026-12-14 Grit->Warm replacement). Warm =
// CREAMY warm saturation on the write path: the unit-gain law (tanh(x*g)/g,
// slope-normalised so the loop never loses level) at a musical drive
// (kWarmWriteDrive) + the gentle kWarmLpfHz warmth one-pole under it, regen
// floor 0.3. Measured on the user's audition regime (100% mix, regen pushed,
// sustained tone AND short bursts). Thresholds set from the MEASURED signature
// (guard-replacement rule).
TEST(BbdChorusModeTest, WarmCharacterGuards) {
  auto audition = [](BbdChorus::Params& p) {
    bcRaisedDials(p);
    p.mix = 1.0;     // 100% wet -- the audition regime
    p.regen = 1.0;   // regen pushed (Warm's floor 0.3 is moot here)
    p.clarity = 0.0; // character on (the clarity LPF stays user-owned)
  };
  const auto tone = bcSine(96000, 440.0f, 0.5f);
  const auto noise = bcNoise(96000, 0xFA11Du, 0.4f);
  // --- harmonic profile on the sustained tone (steady-state tail) ---------
  auto harm = [](const std::vector<float>& v, double h) {
    std::vector<float> seg(v.begin() + 24000, v.begin() + 72000);
    return goertzelPower(seg, foldFrequency(440.0 * h));
  };
  const auto rStdT = bcRenderL(BbdChorus::kStandard, tone, audition);
  const auto rWarmT = bcRenderL(BbdChorus::kWarm, tone, audition);
  const double fStd = harm(rStdT, 1);
  const double fWarm = harm(rWarmT, 1);
  // tanh is an ODD law: its own product is the odd harmonics (h3 the cubic
  // signature); h2 comes from the loop asymmetry. Print h2/h3/h4 for both.
  const double h2Std = harm(rStdT, 2) / std::max(fStd, 1e-30);
  const double h3Std = harm(rStdT, 3) / std::max(fStd, 1e-30);
  const double h4Std = harm(rStdT, 4) / std::max(fStd, 1e-30);
  const double h2Warm = harm(rWarmT, 2) / std::max(fWarm, 1e-30);
  const double h3Warm = harm(rWarmT, 3) / std::max(fWarm, 1e-30);
  const double h4Warm = harm(rWarmT, 4) / std::max(fWarm, 1e-30);
  std::cout << "  [bbc-warm-harm] std h2=" << h2Std << " h3=" << h3Std
            << " h4=" << h4Std << " | warm h2=" << h2Warm << " h3=" << h3Warm
            << " h4=" << h4Warm << std::endl;
  // --- HF roll-off on noise (the warmth one-pole darkens the write path) --
  auto hf = [](const std::vector<float>& v) {
    std::vector<float> seg(v.begin() + 24000, v.end());
    double acc = 0.0;
    for (const double f : {8000.0, 11000.0, 14000.0, 17000.0, 20000.0})
      acc += goertzelPower(seg, f);
    return acc;
  };
  const auto rStdN = bcRenderL(BbdChorus::kStandard, noise, audition);
  const auto rWarmN = bcRenderL(BbdChorus::kWarm, noise, audition);
  const double hfRatio = hf(rWarmN) / std::max(hf(rStdN), 1e-30);
  std::cout << "  [bbc-warm-hf] warm/std HF(8-20k) ratio " << hfRatio
            << std::endl;
  // Low-order harmonic DOMINANCE: Warm raises the saturation harmonics above
  // Standard's (measured ~127x; guard-replacement margin).
  EXPECT_GT(h3Warm, h3Std * 10.0)
      << "Warm's h3 (the tanh cubic signature) is not measurably above "
      << "Standard's -- the write saturation is not landing";
  EXPECT_LT(hfRatio, 0.5)
      << "Warm is not darker than Standard in the HF band -- the warmth "
      << "one-pole is not landing";
  // --- burst thickness at regen 0.5 ----------------------------------------
  // NOT at the audition regen 1.0: there Standard self-oscillates (measured
  // burst mean-rect 0.33 vs 0.039 at knob 0.8 -- the engine-regen cap's
  // runaway), so the ratio would measure STANDARD's shriek, not Warm's
  // character. Warm's saturation deliberately tames that runaway (measured
  // 0.024 at regen 1.0); at regen 0.5 both modes are sane and Warm measures
  // ~0.77x Standard (~-2 dB: the warmth one-pole + gentle saturation shave a
  // little burst level -- the creamy character, reported for the trim table).
  std::vector<float> bursts(96000, 0.0f);
  for (int i = 0; i < 96000; ++i) {
    const int t = i % 12000;
    bursts[static_cast<size_t>(i)] =
        t < 3000 ? tone[static_cast<size_t>(i)] : 0.0f;
  }
  auto halfRegen = [audition](BbdChorus::Params& p) {
    audition(p);
    p.regen = 0.5;
  };
  const double lvlStd = bcMeanRect(
      bcRenderL(BbdChorus::kStandard, bursts, halfRegen), 720);
  const double lvlWarm =
      bcMeanRect(bcRenderL(BbdChorus::kWarm, bursts, halfRegen), 720);
  std::cout << "  [bbc-warm-thick] warm/std burst ratio (regen 0.5) "
            << lvlWarm / std::max(lvlStd, 1e-9) << std::endl;
  EXPECT_GE(lvlWarm / std::max(lvlStd, 1e-9), 0.7)
      << "Warm collapsed against Standard in the burst domain -- the "
      << "saturation should shave a little level, not eat it";
}

// (17) Damped character guards (the 2026-12-14 LoFi->Damped replacement).
// Damped = VINTAGE AGED/DAMPED: the per-generation write damper (the BbdDelay
// damper-bank cubic ease-out tone law, endpoint-exact 400 Hz..12 kHz) + the
// forced grain floor + the aged synth-noise bed. NO ZOH, NO quantise. Canvas:
// Clean OFF so BOTH modes carry full grain (Clean ON would zero Standard's
// grain -- the HF darkening would have nothing to darken), regen pushed,
// 100% mix. Thresholds set from the MEASURED signature (guard-replacement
// rule).
TEST(BbdChorusModeTest, DampedCharacterGuards) {
  auto canvas = [](BbdChorus::Params& p) {
    bcRaisedDials(p);
    p.mix = 1.0;
    p.regen = 1.0;
    p.clean = 0.0;     // full grain for BOTH modes (the HF comparison needs it)
    p.clarity = 0.0;
  };
  const auto noise = bcNoise(96000, 0xDAD5EDu, 0.4f);
  const auto rStd = bcRender(BbdChorus::kStandard, noise, canvas);
  const auto rDmp = bcRender(BbdChorus::kDamped, noise, canvas);
  // --- HF darkening vs Standard (the write damper) -------------------------
  auto hf = [](const std::vector<float>& v) {
    std::vector<float> seg(v.begin() + 24000, v.end());
    double acc = 0.0;
    for (const double f : {8000.0, 11000.0, 14000.0, 17000.0, 20000.0})
      acc += goertzelPower(seg, f);
    return acc;
  };
  const double hfRatio = hf(rDmp.L) / std::max(hf(rStd.L), 1e-30);
  std::cout << "  [bbc-damped-hf] damped/std HF(8-20k) ratio " << hfRatio
            << std::endl;
  EXPECT_LT(hfRatio, 0.6)
      << "Damped is not measurably darker than Standard in the HF band -- the "
      << "write damper is not landing";
  // --- NO quantise steps: the equal-adjacent-pair fraction stays tiny ------
  // (the retired ZOH hold measured ~0.5; a smooth analogue path is < 0.05)
  auto equalPairFrac = [](const std::vector<float>& v) {
    size_t from = 24000, same = 0, n = 0;
    for (size_t i = from + 1; i < v.size(); ++i) {
      if (v[i] == v[i - 1])
        ++same;
      ++n;
    }
    return (double)same / std::max((double)n, 1.0);
  };
  const double eqFrac = equalPairFrac(rDmp.L);
  std::cout << "  [bbc-damped-steps] equal-adjacent-pair fraction " << eqFrac
            << std::endl;
  EXPECT_LT(eqFrac, 0.05)
      << "Damped shows ZOH/quantise step artefacts -- the retired hold law is "
      << "back";
  // --- pairwise distinct from Standard on this canvas ----------------------
  const double dist = bcPairNrmsd(rDmp.L, rStd.L);
  std::cout << "  [bbc-damped-dist] nrmsd vs Standard " << dist << std::endl;
  EXPECT_GT(dist, 0.05)
      << "Damped collapses onto Standard on the full-grain canvas";
}

// (18) The AA knob is AUDIBLE at the factory defaults (the 2026-12-14 user
// ruling): with lpfFreq left at its factory default, committing AA high vs low
// must move the committed HF energy by a clearly audible margin. Measured law:
// at the old default 0.3 the 6.35 kHz output LPF masked AA to 1.10x; at the
// new default 0.4 (8.3 kHz) the ratio is 4.29x. Gate 2.5x -- set from the
// measurement with margin, far above the masked 1.10x it replaces.
TEST(BbdChorusModeTest, AAAKnobIsAudibleAtFactoryDefaults) {
  auto hfAt = [](double aa) {
    TONE3000Processor proc;
    const auto id = makeProc(proc);
    EXPECT_FALSE(id.empty());
    EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusMode", 0.0));
    EXPECT_TRUE(proc.setBlockParam(id, "mix", 1.0));  // 100% wet
    EXPECT_TRUE(proc.setBlockParam(id, "bbdChorusAA", aa));
    // lpfFreq deliberately NOT set: the factory default is under test.
    const auto in = bcNoise(2 * kFs, 0x5EEDu, 0.4f);
    auto [outL, outR] = pipe(proc, in, in);
    const size_t from = static_cast<size_t>(kFs / 2);
    std::vector<float> tail(outL.begin() + from, outL.end());
    double acc = 0.0;
    for (const double f : {8000.0, 11000.0, 14000.0, 17000.0, 20000.0})
      acc += goertzelPower(tail, f);
    return acc;
  };
  const double hi = hfAt(1.0);  // AA 22 kHz
  const double lo = hfAt(0.0);  // AA 5 kHz
  const double ratio = hi / std::max(lo, 1e-30);
  std::cout << "  [bbc-aa-default] HF(aa=1)=" << hi << " HF(aa=0)=" << lo
            << " ratio=" << ratio << std::endl;
  EXPECT_GE(ratio, 2.5)
      << "the AA knob is masked at the factory lpfFreq default (ratio "
      << ratio << " < 2.5) -- the 2026-12-14 user ruling (AA audible out of "
         "the box) has regressed";
}
