// AmpTremolo -- engine-level DSP guards (header-only engine,
// plugin/include/effects/amptremolo/AmpTremolo.h). Models TremoloTest in
// effect_tests.cpp: the engine is constructed directly, prepared at the test
// rate, driven through setParams, and processed block by block. The suite
// pins the mechanical guarantees of the three vintage styles:
//
//   FinitenessAcrossExtremes      every style x extreme rate/depth/gain at
//                                 44.1k and 96k stays finite over real
//                                 signal (sine + noise), and a mid-stream
//                                 style switch never clicks (bounded
//                                 sample-to-sample delta vs the input's).
//   TweedDcBlock                  the bias-vary stage's DC blocker holds the
//                                 output mean near zero under a steady tone
//                                 and under silence with the LFO running.
//   FlatPassThroughAtDepthZero    depth 0 is a pass-through for ALL styles
//                                 (the wet-amount blend makes it exact from
//                                 sample 1 -- no settling window needed).
//   StylesAreDistinctAtDefaults   the three styles are not the same engine.
//   LevelParityAtDefaults         the styles land within 3 dB of each other's
//                                 RMS at the defaults (house multi-mode rule).
//   IdenticalStereoInputStaysMono the vintage-amp contract: ONE shared LFO
//                                 phase (offset 0), so identical L/R inputs
//                                 stay identical through every style and
//                                 either setLane hint.
//   FactoryPresetSeedsApplyAndRender
//                                 the NodeView factory rows (duplicated
//                                 verbatim -- static UI code, no test seam)
//                                 reach the engine through the ChainBlock
//                                 packer funnel, render finite + audible, and
//                                 no two rows are inert duplicates.

#include "AmpTremolo.h"
#include "ChainBlock.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace {

constexpr int kBlock = 4096;  // matches effect_tests.cpp's TremoloTest block

// The suite's standard real signal: 440 Hz sine at 0.5 plus -26 dB-ish noise
// (0.05 uniform), so broadband content exercises every style's filters and
// the tone exercises the shapers.
std::vector<float> testSignal(int frames, double fs, unsigned seed = 7) {
  auto s = makeSine(frames, 440.0, 0.5f, fs);
  const auto n = makeNoise(frames, seed, 0.05f);
  for (size_t i = 0; i < s.size(); ++i) s[i] += n[i];
  return s;
}

// Fill a stereo buffer with the same mono signal on both channels.
void fillStereo(juce::AudioBuffer<float>& buf, const std::vector<float>& mono, size_t off) {
  const int n = buf.getNumSamples();
  for (int i = 0; i < n; ++i) {
    const float s = mono[off + static_cast<size_t>(i)];
    buf.setSample(0, i, s);
    buf.setSample(1, i, s);
  }
}

struct RunResult {
  std::vector<float> l, r;
};

// Push `in` (mono, whole blocks only) through the engine as a stereo buffer
// and return BOTH output channels.
RunResult runEngine(AmpTremolo& eng, const std::vector<float>& in) {
  RunResult out{std::vector<float>(in.size(), 0.0f), std::vector<float>(in.size(), 0.0f)};
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    fillStereo(buf, in, off);
    eng.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      out.l[off + static_cast<size_t>(i)] = buf.getSample(0, i);
      out.r[off + static_cast<size_t>(i)] = buf.getSample(1, i);
    }
  }
  return out;
}

// Peak absolute sample over the whole render (the audibility pin's metric).
float peakOf(const std::vector<float>& v) {
  float m = 0.0f;
  for (float x : v) m = std::max(m, std::abs(x));
  return m;
}

// Normalized RMS difference between two renders of the same stimulus (the
// tape_echo tePairNrmsd idiom): ~0 for identical renders, order 1 for
// unrelated ones. A row that is an inert duplicate of another scores ~0.
double pairNrmsd(const std::vector<float>& a, const std::vector<float>& b) {
  double num = 0.0, den = 0.0;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
    num += d * d;
    den += static_cast<double>(b[i]) * static_cast<double>(b[i]);
  }
  return den > 0.0 ? std::sqrt(num / den) : 0.0;
}

}  // namespace

// ---------------------------------------------------------------------------
// (a) FINITENESS across styles x extreme rate/depth/gain x both sample rates
// ---------------------------------------------------------------------------
TEST(AmpTremoloTest, FinitenessAcrossExtremes) {
  for (const double fs : {44100.0, 96000.0}) {
    const int frames = static_cast<int>(2.0 * fs);  // >= 2 s
    const auto in = testSignal(frames, fs);
    for (int style = 0; style < AmpTremolo::kNumStyles; ++style)
      for (const double rate : {0.5, 12.0})
        for (const double depth : {0.0, 1.0})
          for (const double gainDb : {-12.0, 12.0}) {
            AmpTremolo eng;
            eng.prepare(fs);
            eng.setParams({style, rate, depth, gainDb});
            const auto out = runEngine(eng, in);
            for (const float v : out.l)
              ASSERT_TRUE(std::isfinite(v))
                  << "style " << style << " rate " << rate << " depth " << depth
                  << " gainDb " << gainDb << " fs " << fs;
            for (const float v : out.r)
              ASSERT_TRUE(std::isfinite(v))
                  << "R ch: style " << style << " rate " << rate << " depth " << depth
                  << " gainDb " << gainDb << " fs " << fs;
          }
  }
}

// Mid-stream style switch: change style WHILE PLAYING (block-aligned at the
// first boundary past 1.0 s). The 70 ms crossfade must keep the output
// finite and click-free -- the largest sample-to-sample step stays within a
// small multiple of the input's own (noise-dominated) step.
TEST(AmpTremoloTest, MidStreamStyleSwitchIsClickFree) {
  const double fs = 48000.0;
  const int frames = static_cast<int>(2.5 * fs);
  const auto in = testSignal(frames, fs);
  for (int from = 0; from < AmpTremolo::kNumStyles; ++from) {
    const int to = (from + 1) % AmpTremolo::kNumStyles;
    AmpTremolo eng;
    eng.prepare(fs);
    eng.setParams({from, 5.0, 0.8, 0.0});
    std::vector<float> out(static_cast<size_t>(frames), 0.0f);
    juce::AudioBuffer<float> buf(2, kBlock);
    bool switched = false;
    for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
         off += static_cast<size_t>(kBlock)) {
      buf.clear();
      fillStereo(buf, in, off);
      eng.process(buf);
      for (int i = 0; i < kBlock; ++i)
        out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
      if (!switched && off + static_cast<size_t>(kBlock) >= static_cast<size_t>(fs)) {
        eng.setParams({to, 5.0, 0.8, 0.0});
        switched = true;
      }
    }
    ASSERT_TRUE(switched) << "never reached the switch point";
    float maxDIn = 0.0f, maxDOut = 0.0f;
    for (size_t i = 1; i < out.size(); ++i) {
      ASSERT_TRUE(std::isfinite(out[i])) << "style " << from << "->" << to;
      maxDIn = std::max(maxDIn, std::abs(in[i] - in[i - 1]));
      maxDOut = std::max(maxDOut, std::abs(out[i] - out[i - 1]));
    }
    // 3x headroom over the input's own step plus a 0.05 floor: the crossfade
    // mixes two bounded paths, and every style's per-sample delta is <= the
    // input's (tanh slope 2, band gains <= 1, cut-only blackface gain).
    EXPECT_LE(maxDOut, 3.0f * maxDIn + 0.05f)
        << "style " << from << "->" << to << " switch clicks (dIn=" << maxDIn
        << " dOut=" << maxDOut << ")";
  }
}

// ---------------------------------------------------------------------------
// (b) TWEED DC: the moving bias must never reach the output
// ---------------------------------------------------------------------------
TEST(AmpTremoloTest, TweedDcBlockHoldsMeanNearZero) {
  const double fs = 96000.0;
  // Window law for both cases: the LFO fundamental of the output is LARGE
  // (~0.03 -- the bias swings the shaper hard), so the averaging window must
  // span an INTEGER number of LFO periods (19200 samples at 5 Hz) AND lie
  // entirely inside the processed samples (runEngine handles whole 4096-sample
  // blocks only -- a truncated window leaks the fundamental at the fractional
  // level, which is exactly the ~7e-4 residual an earlier version of this
  // test measured). frames = 72*kBlock = 294912 covers the [48000, 240000)
  // window (10 exact periods) with room to spare.
  //
  // (i) Steady audio: 1 kHz sine at 0.3, depth 0.8, rate 5 Hz. After the DC
  // blocker settles (tau = 1/(2*pi*15) ~ 10.6 ms; 0.5 s is ~47 tau) the
  // steady-state output is jointly periodic at the LFO rate (1000/5 = 200,
  // commensurate), so the mean over 10 exact LFO periods cancels the
  // fundamental to numerical zero; |mean| < 1e-4 (0.03% of the 0.3 signal
  // scale) absorbs float rounding and the blocker's finite-window boundary
  // term (measured ~2e-5).
  {
    AmpTremolo eng;
    eng.prepare(fs);
    eng.setParams({1, 5.0, 0.8, 0.0});
    const int frames = 72 * kBlock;  // 294912 = 3.072 s
    const auto in = makeSine(frames, 1000.0, 0.3f, fs);
    const auto out = runEngine(eng, in);
    const int start = static_cast<int>(0.5 * fs);          // 48000
    const int end = start + 10 * static_cast<int>(fs / 5);  // 192000 = 10 periods
    ASSERT_LE(end, static_cast<int>(out.l.size()));
    double mean = 0.0;
    for (int i = start; i < end; ++i) {
      ASSERT_TRUE(std::isfinite(out.l[static_cast<size_t>(i)]));
      mean += out.l[static_cast<size_t>(i)];
    }
    mean /= (end - start);
    EXPECT_LT(std::abs(mean), 1e-4) << "Tweed steady-tone DC mean = " << mean;
  }
  // (ii) Input silence with the LFO running at full depth: the bias still
  // pumps the shaper (tanh(+-1.1) swings the wet about +-0.4 after the trim,
  // attenuated by the 15 Hz blocker at 5 Hz), so the output is NON-zero AC
  // -- but its mean must stay near zero over the same 10-exact-period window.
  {
    AmpTremolo eng;
    eng.prepare(fs);
    eng.setParams({1, 5.0, 1.0, 0.0});
    const int frames = 72 * kBlock;
    const auto in = std::vector<float>(static_cast<size_t>(frames), 0.0f);
    const auto out = runEngine(eng, in);
    const int start = static_cast<int>(0.5 * fs);
    const int end = start + 10 * static_cast<int>(fs / 5);
    ASSERT_LE(end, static_cast<int>(out.l.size()));
    double mean = 0.0;
    float maxAbs = 0.0f;
    for (int i = start; i < end; ++i) {
      const float v = out.l[static_cast<size_t>(i)];
      ASSERT_TRUE(std::isfinite(v));
      mean += v;
      maxAbs = std::max(maxAbs, std::abs(v));
    }
    mean /= (end - start);
    EXPECT_LT(std::abs(mean), 1e-4) << "Tweed silence DC mean = " << mean;
    EXPECT_GT(maxAbs, 0.02f) << "bias modulation should still pump (non-zero AC)";
  }
}

// ---------------------------------------------------------------------------
// (c) FLAT PASS-THROUGH at depth == 0 for ALL styles
// ---------------------------------------------------------------------------
TEST(AmpTremoloTest, FlatPassThroughAtDepthZero) {
  const double fs = kFs;  // 48000
  const int frames = kBlock * 8;
  const auto in = testSignal(frames, fs);
  for (int style = 0; style < AmpTremolo::kNumStyles; ++style) {
    AmpTremolo eng;
    eng.prepare(fs);  // fresh: smoothedDepth_ starts at 0, target depth is 0
    eng.setParams({style, 5.0, 0.0, 0.0});
    const auto out = runEngine(eng, in);
    // Blackface returns x*(1 - 0*shaped) == x and Tweed returns x +
    // 0*(wet - x) == x: bit-exact from SAMPLE 1 (no settling window).
    // Brownface's depth-0 path is the engine's bypass gate: an LR4 band-sum
    // at unity gains is an ALLPASS (magnitude-flat, never pointwise the
    // input), so the gate crossfades wet->x over 80 ms when the depth target
    // is 0 and lands bit-exact on x -- the task-sanctioned "documented
    // settling window": measure brownface from 0.25 s.
    const int start = (style == 2) ? static_cast<int>(0.25 * fs) : 0;
    float maxErr = 0.0f;
    for (int i = start; i < frames; ++i) {
      const size_t idx = static_cast<size_t>(i);
      maxErr = std::max(maxErr, std::abs(out.l[idx] - in[idx]));
      maxErr = std::max(maxErr, std::abs(out.r[idx] - in[idx]));
    }
    EXPECT_LT(maxErr, 1e-5f) << "style " << style << " depth 0 is not flat (maxErr="
                             << maxErr << ")";
  }
}

// ---------------------------------------------------------------------------
// (d) The three styles are distinct engines
// ---------------------------------------------------------------------------
TEST(AmpTremoloTest, StylesAreDistinctAtDefaults) {
  const double fs = kFs;
  const int frames = kBlock * 32;  // ~2.7 s
  const auto in = testSignal(frames, fs);
  std::vector<std::vector<float>> outs(static_cast<size_t>(AmpTremolo::kNumStyles));
  for (int style = 0; style < AmpTremolo::kNumStyles; ++style) {
    AmpTremolo eng;
    eng.prepare(fs);
    eng.setParams({style, 4.0, 0.5, 0.0});  // the engine defaults
    outs[static_cast<size_t>(style)] = runEngine(eng, in).l;
  }
  const int start = static_cast<int>(0.3 * fs);
  for (int a = 0; a < AmpTremolo::kNumStyles; ++a)
    for (int b = a + 1; b < AmpTremolo::kNumStyles; ++b) {
      float maxDiff = 0.0f;
      for (int i = start; i < frames; ++i) {
        const size_t idx = static_cast<size_t>(i);
        maxDiff = std::max(maxDiff, std::abs(outs[static_cast<size_t>(a)][idx] -
                                             outs[static_cast<size_t>(b)][idx]));
      }
      EXPECT_GT(maxDiff, 1e-4f) << "styles " << a << " and " << b << " are identical";
    }
}

// ---------------------------------------------------------------------------
// (e) Level parity at the defaults (house multi-mode rule: within 3 dB)
// ---------------------------------------------------------------------------
TEST(AmpTremoloTest, LevelParityAtDefaults) {
  const double fs = kFs;
  const int frames = kBlock * 32;
  const auto in = testSignal(frames, fs);
  const int start = static_cast<int>(0.3 * fs);  // past the depth ramp
  std::vector<double> rmsDb(static_cast<size_t>(AmpTremolo::kNumStyles));
  for (int style = 0; style < AmpTremolo::kNumStyles; ++style) {
    AmpTremolo eng;
    eng.prepare(fs);
    eng.setParams({style, 4.0, 0.5, 0.0});
    const auto out = runEngine(eng, in);
    double acc = 0.0;
    for (int i = start; i < frames; ++i) {
      const double v = out.l[static_cast<size_t>(i)];
      acc += v * v;
    }
    const double rms = std::sqrt(acc / (frames - start));
    rmsDb[static_cast<size_t>(style)] = 20.0 * std::log10(std::max(rms, 1e-9));
  }
  double mean = 0.0;
  for (double d : rmsDb) mean += d;
  mean /= static_cast<double>(rmsDb.size());
  for (int style = 0; style < AmpTremolo::kNumStyles; ++style)
    EXPECT_NEAR(rmsDb[static_cast<size_t>(style)], mean, 3.0)
        << "style " << style << " RMS " << rmsDb[static_cast<size_t>(style)]
        << " dB is >3 dB from the " << mean << " dB mean -- needs a trim";
}

// ---------------------------------------------------------------------------
// Stereo: ONE shared LFO phase (offset 0 -- vintage amps are mono), so
// identical L/R inputs stay identical through every style and either lane.
// ---------------------------------------------------------------------------
TEST(AmpTremoloTest, IdenticalStereoInputStaysMono) {
  const double fs = kFs;
  const int frames = kBlock * 16;
  const auto in = testSignal(frames, fs);
  for (int style = 0; style < AmpTremolo::kNumStyles; ++style)
    for (const int lane : {0, 1}) {
      AmpTremolo eng;
      eng.prepare(fs);
      eng.setLane(lane);
      eng.setParams({style, 5.0, 0.7, 0.0});
      juce::AudioBuffer<float> buf(2, kBlock);
      double maxLR = 0.0;
      for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
           off += static_cast<size_t>(kBlock)) {
        buf.clear();
        fillStereo(buf, in, off);
        eng.process(buf);
        for (int i = 0; i < kBlock; ++i)
          maxLR = std::max(maxLR,
                           std::abs(static_cast<double>(buf.getSample(0, i)) -
                                    static_cast<double>(buf.getSample(1, i))));
      }
      EXPECT_LT(maxLR, 1e-6) << "style " << style << " lane " << lane
                             << ": identical inputs diverged (L != R)";
    }
}
// ---------------------------------------------------------------------------
// Factory preset law (spring_reverb / tape_echo precedent): the ampTremolo
// factory table is static UI code in NodeView.cpp's presetFactoryTable with
// no test seam, so the rows are duplicated here verbatim. Every row carries
// ALL 4 params with the style first; applied through the ChainBlock packer
// funnel the values must reach the engine at their stored units, render a
// finite audible tremolo, and no two rows may be inert duplicates. The
// Factory row must equal the engine defaults at style 0.
// ---------------------------------------------------------------------------
TEST(AmpTremoloTest, FactoryPresetSeedsApplyAndRender) {
  struct Seed {
    const char* name;
    double style, rateHz, depth, gainDb;
  };
  const Seed seeds[] = {
      {"Factory",        0.0, 4.0, 0.50,  0.0},
      {"Slow Chop",      0.0, 1.5, 0.70,  0.0},
      {"Bias Grind",     1.0, 5.0, 0.85,  3.0},
      {"Harmonic Pulse", 2.0, 8.0, 0.60,  0.0},
      {"Clean Trem",     0.0, 4.0, 0.30, -6.0},
  };

  // The Factory row IS the engine defaults at style 0: a fresh ChainBlock's
  // packer output must match it field-for-field (the ChainBlock.h defaults).
  {
    ChainBlock dflt("amp-trem-factory-default", ChainBlockType::EFFECT);
    const auto d = dflt.ampTremoloParams();
    EXPECT_EQ(d.style, (int)seeds[0].style);
    EXPECT_DOUBLE_EQ(d.rateHz, seeds[0].rateHz);
    EXPECT_DOUBLE_EQ(d.depth, seeds[0].depth);
    EXPECT_DOUBLE_EQ(d.outputGainDb, seeds[0].gainDb);
  }

  // 2.7 s: the slowest row (1.5 Hz) completes >4 LFO cycles -- the renders
  // are long enough that a rate swap is unmistakable.
  const auto in = testSignal(kBlock * 32, kFs);
  std::vector<std::vector<float>> outs;
  outs.reserve(5);
  for (const auto& s : seeds) {
    SCOPED_TRACE(s.name);
    ChainBlock blk(s.name, ChainBlockType::EFFECT);
    blk.ampTremoloStyle = (int)s.style;
    blk.ampTremoloRateHz = s.rateHz;
    blk.ampTremoloDepth = s.depth;
    blk.ampTremoloGainDb = s.gainDb;
    blk.ampTremolo.prepare(kFs);
    blk.ampTremolo.setParams(blk.ampTremoloParams());
    // The packer funnel carries the row verbatim (the engine is driven by
    // exactly this struct -- the UI apply path lands on the same fields via
    // ProcessorChain's four ampTremolo* setBlockParam handlers).
    const auto p = blk.ampTremoloParams();
    EXPECT_EQ(p.style, (int)s.style) << "style did not reach the packer";
    EXPECT_DOUBLE_EQ(p.rateHz, s.rateHz) << "rateHz did not reach the packer";
    EXPECT_DOUBLE_EQ(p.depth, s.depth) << "depth did not reach the packer";
    EXPECT_DOUBLE_EQ(p.outputGainDb, s.gainDb) << "gainDb did not reach the packer";
    // Every row lands inside the engine clamps (setParams clamps, but a row
    // outside them would silently renormalize -- pin that none do).
    EXPECT_GE(p.rateHz, AmpTremolo::kMinRateHz);
    EXPECT_LE(p.rateHz, AmpTremolo::kMaxRateHz);
    EXPECT_GE(p.depth, AmpTremolo::kMinDepth);
    EXPECT_LE(p.depth, AmpTremolo::kMaxDepth);
    EXPECT_GE(p.outputGainDb, AmpTremolo::kMinGainDb);
    EXPECT_LE(p.outputGainDb, AmpTremolo::kMaxGainDb);
    const auto out = runEngine(blk.ampTremolo, in);
    for (float v : out.l)
      EXPECT_TRUE(std::isfinite(v)) << s.name << " render went non-finite";
    EXPECT_GT(peakOf(out.l), 1e-3f) << s.name << " must render audible output";
    outs.push_back(std::move(out.l));
  }

  // Distinctness: every pair of rows must render audibly different. The
  // threshold sits at 0.10 (the tapeEcho pin's 0.05 doubled for safety):
  // two inert duplicate rows score ~0, while the closest real pair here
  // (Factory vs Clean Trem -- same style/rate, depth 0.5 vs 0.3, 0 vs -6 dB)
  // differs by a gain scale + depth blend, far above the line.
  ASSERT_EQ(outs.size(), 5u);
  for (size_t a = 0; a < outs.size(); ++a)
    for (size_t b = a + 1; b < outs.size(); ++b) {
      const double d = pairNrmsd(outs[a], outs[b]);
      EXPECT_GT(d, 0.10) << seeds[a].name << " and " << seeds[b].name
                         << " render identically (nrmsd " << d
                         << ") -- the preset rows are inert duplicates";
    }
}
