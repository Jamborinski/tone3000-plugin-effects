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
// ChainBlock.h defaults: delay 0.12, regen 0.08*0.2, AA 0.4, lpf 0.3/0.65,
// depth 0.5, rates 0.35/0.3, detune 0), with the grain/shaper/noise levers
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
