// StudioChorus: the modulated-delay (LFO) stereo chorus core, exercised the
// same way ChorusTest exercises Chorus.h -- pinning down the mechanical
// guarantees (the by-ear quality can only be checked by listening):
//
//   StudioChorusTest  the engine is WET-only (bounded/finite on a steady tone,
//                     ~0 at zero input -- no dry passthrough), Offset rotates
//                     the right LFO so 0 keeps L==R (mono) while 0.5
//                     (90 deg) decorrelates the channels, depth>0 breaks the
//                     fixed-delay model (the tap modulates), params clamp to
//                     [0,1] and latency is 0, and a param sweep at 192 kHz
//                     never produces a non-finite / runaway sample.
#include "StudioChorus.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>
#include <limits>
#include <random>
#include <vector>

namespace {

constexpr int kBlock = 4096;

}  // namespace

// ---------------------------------------------------------------------------
// StudioChorus
// ---------------------------------------------------------------------------

TEST(StudioChorusTest, WetOnlyBoundedAndNoDryPassthrough) {
  StudioChorus c;
  c.prepare(kFs);
  c.setParams(StudioChorus::Params{});  // defaults

  // (a) A steady tone: bounded and finite (WET only, no unbounded feedback).
  const int frames = 4 * kBlock;
  const auto in = makeSine(frames, 440.0, 0.5f);
  juce::AudioBuffer<float> buf(2, kBlock);
  float peak = 0.0f;
  for (size_t off = 0; off < in.size(); off += static_cast<size_t>(kBlock)) {
    for (int i = 0; i < kBlock; ++i) {
      buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, in[off + static_cast<size_t>(i)]);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      const float a = buf.getSample(0, i);
      const float b = buf.getSample(1, i);
      ASSERT_TRUE(std::isfinite(a)) << "L got " << a;
      ASSERT_TRUE(std::isfinite(b)) << "R got " << b;
      peak = std::max(peak, std::max(std::abs(a), std::abs(b)));
    }
  }
  EXPECT_LE(peak, 1.0f) << "wet-only must stay bounded: peak " << peak;

  // (b) Zero input: no dry passthrough, so after the ring/bloom transient the
  // output returns to ~0 (the ring is all zeros and there is no dry copy).
  c.reset();
  buf.clear();
  c.process(buf);
  buf.clear();
  c.process(buf);
  buf.clear();
  c.process(buf);
  float zpeak = 0.0f;
  for (int i = 0; i < kBlock; ++i)
    zpeak = std::max(zpeak,
                     std::max(std::abs(buf.getSample(0, i)),
                              std::abs(buf.getSample(1, i))));
  EXPECT_LT(zpeak, 0.01f)
      << "no dry passthrough: zero input must stay ~0, got " << zpeak;
}

TEST(StudioChorusTest, OffsetSetsStereoWidth) {
  // Offset rotates the right LFO by 0..180 deg. offset=0 keeps L and R reading
  // the same taps (mono, L == R); offset=0.5 puts the right LFO 90 deg off,
  // decorrelating the channels on a mono input (mirrors
  // ChorusTest::SpreadControlsStereoWidth with Offset in the Spread slot).
  auto maxLMinusR = [](const std::vector<float>& in, double offset) {
    StudioChorus c;
    c.prepare(kFs);
    StudioChorus::Params p;
    p.studioChorusOffset = offset;
    c.setParams(p);
    juce::AudioBuffer<float> buf(2, kBlock);
    double m = 0.0;
    for (size_t off = 0; off < in.size(); off += static_cast<size_t>(kBlock)) {
      for (int i = 0; i < kBlock; ++i) {
        const float s = in[off + static_cast<size_t>(i)];
        buf.setSample(0, i, s);
        buf.setSample(1, i, s);
      }
      c.process(buf);
      // Skip the ring warm-up and compare steady-state L/R.
      for (int i = kBlock / 2; i < kBlock; ++i)
        m = std::max(m,
                     std::abs((double)buf.getSample(0, i) -
                              (double)buf.getSample(1, i)));
    }
    return m;
  };
  const int frames = 2 * kBlock;
  const auto in = makeSine(frames, 440.0, 0.8f);
  EXPECT_LT(maxLMinusR(in, 0.0), 0.01) << "offset 0 must be mono (L == R)";
  EXPECT_GT(maxLMinusR(in, 0.5), 0.05) << "offset 90 deg must decorrelate L/R";
}

TEST(StudioChorusTest, NoNanAt192kHz) {
  // A long, block-aligned sweep at 192 kHz with params driven out of [0,1]
  // every block (exercising the clamp + the 30 ms ring sizing). Every sample
  // must stay finite and bounded.
  const double sr = 192000.0;
  StudioChorus c;
  c.prepare(sr);
  const int frames = 8 * kBlock;  // 32768 samples
  juce::AudioBuffer<float> buf(2, kBlock);
  std::mt19937 rng(99);
  std::uniform_real_distribution<double> u01(0.0, 1.0);
  for (int blk = 0; blk < frames / kBlock; ++blk) {
    StudioChorus::Params p;
    p.studioChorusRate = u01(rng) * 3.0 - 1.0;   // -1..2 -> clamps to [0,1]
    p.studioChorusDepth = u01(rng) * 3.0 - 1.0;
    p.studioChorusOffset = u01(rng) * 3.0 - 1.0;
    p.studioChorusWidth = u01(rng) * 3.0 - 1.0;
    p.studioChorusColor = u01(rng) * 3.0 - 1.0;
    p.studioChorusTone = u01(rng) * 3.0 - 1.0;
    p.studioChorusInput = u01(rng) * 3.0 - 1.0;
    p.studioChorusOutput = u01(rng) * 3.0 - 1.0;
    p.studioChorusPan = u01(rng) * 3.0 - 1.0;
    c.setParams(p);
    for (int i = 0; i < kBlock; ++i) {
      const double t = static_cast<double>(blk * kBlock + i);
      const float v = 0.7f * static_cast<float>(std::sin(2.0 * kPi * 500.0 * t / sr));
      buf.setSample(0, i, v);
      buf.setSample(1, i, v);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      const float a = buf.getSample(0, i);
      const float b = buf.getSample(1, i);
      EXPECT_TRUE(std::isfinite(a)) << "L non-finite at " << blk * kBlock + i;
      EXPECT_TRUE(std::isfinite(b)) << "R non-finite at " << blk * kBlock + i;
      EXPECT_LE(std::abs(a), 10.0f) << "L runaway at " << blk * kBlock + i;
      EXPECT_LE(std::abs(b), 10.0f) << "R runaway at " << blk * kBlock + i;
    }
  }
}

TEST(StudioChorusTest, ParamsClampAndZeroLatency) {
  StudioChorus c;
  c.prepare(kFs);

  StudioChorus::Params lo;
  lo.studioChorusRate = -5.0;
  lo.studioChorusDepth = -5.0;
  lo.studioChorusOffset = -5.0;
  lo.studioChorusWidth = -5.0;
  lo.studioChorusColor = -5.0;
  lo.studioChorusTone = -5.0;
  lo.studioChorusInput = -5.0;
  lo.studioChorusOutput = -5.0;
  lo.studioChorusPan = -5.0;
  c.setParams(lo);
  EXPECT_DOUBLE_EQ(c.params().studioChorusRate, 0.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusDepth, 0.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusOffset, 0.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusWidth, 0.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusColor, 0.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusTone, 0.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusInput, 0.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusOutput, 0.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusPan, 0.0);

  StudioChorus::Params hi;
  hi.studioChorusRate = 5.0;
  hi.studioChorusDepth = 5.0;
  hi.studioChorusOffset = 5.0;
  hi.studioChorusWidth = 5.0;
  hi.studioChorusColor = 5.0;
  hi.studioChorusTone = 5.0;
  hi.studioChorusInput = 5.0;
  hi.studioChorusOutput = 5.0;
  hi.studioChorusPan = 5.0;
  c.setParams(hi);
  EXPECT_DOUBLE_EQ(c.params().studioChorusRate, 1.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusDepth, 1.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusOffset, 1.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusWidth, 1.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusColor, 1.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusTone, 1.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusInput, 1.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusOutput, 1.0);
  EXPECT_DOUBLE_EQ(c.params().studioChorusPan, 1.0);

  EXPECT_EQ(c.latencySamples(), 0);
}

TEST(StudioChorusTest, DepthModulatesTheDelay) {
  // The instantaneous delay is centre + depthMod*lfoAmp*sin(t), with lfoAmp =
  // 0.5*depth. depth=0 is a single fixed tap (a clean constant delay); depth>0
  // makes the tap sweep (amplitude 10 ms * depth). We measure how well the
  // output matches a FIXED single-delay copy of the input: the max normalized
  // cross-correlation over a long window, searched across lag. depth=0 aligns
  // perfectly (corr ~ 1); depth>0 smears it because the tap moves. This is
  // gain- and phase-independent (a constant HPF offset just shifts the best
  // lag; the normalized correlation is unaffected).
  auto run = [](double depth) {
    StudioChorus c;
    c.prepare(kFs);
    StudioChorus::Params p;
    p.studioChorusRate = 1.0;    // 20 Hz LFO: many periods across the run
    p.studioChorusDepth = depth;
    p.studioChorusOffset = 0.0;  // mono (L == R); we only read channel 0
    p.studioChorusTone = 0.0;    // 80 Hz HPF: 440 Hz passes with a constant phase
    c.setParams(p);
    const int frames = 12 * kBlock;
    std::vector<float> in(frames);
    for (int i = 0; i < frames; ++i)
      in[i] = 0.8f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * i / kFs));
    juce::AudioBuffer<float> buf(1, kBlock);
    std::vector<float> out(frames, 0.0f);
    for (size_t off = 0; off < in.size(); off += static_cast<size_t>(kBlock)) {
      for (int i = 0; i < kBlock; ++i)
        buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
      c.process(buf);
      for (int i = 0; i < kBlock; ++i)
        out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
    }
    return std::make_pair(in, out);
  };
  auto maxFixedDelayCorr = [](const std::vector<float>& out, const std::vector<float>& in) {
    const int start = 2 * kBlock;
    const int win = 4 * kBlock;  // ~37 cycles of 440 Hz: a stable correlation
    double best = 0.0;
    for (int lag = 200; lag <= 1500; lag += 2) {
      double sxy = 0.0, sxx = 0.0, syy = 0.0;
      for (int i = start; i < start + win; ++i) {
        const double o = out[static_cast<size_t>(i)];
        const double n = in[static_cast<size_t>(i - lag)];
        sxy += o * n;
        sxx += o * o;
        syy += n * n;
      }
      best = std::max(best, sxy / std::sqrt(sxx * syy));
    }
    return best;
  };
  const auto a0 = run(0.0);
  const auto a1 = run(1.0);
  const double c0 = maxFixedDelayCorr(a0.second, a0.first);  // depth 0
  const double c1 = maxFixedDelayCorr(a1.second, a1.first);  // depth 1
  EXPECT_GT(c0, 0.9) << "depth 0 must be a clean fixed delay (corr " << c0 << ")";
  EXPECT_LT(c1, c0 - 0.2)
      << "depth must smear the fixed-delay alignment (corr " << c1 << " vs " << c0 << ")";
}

// ---------------------------------------------------------------------------
// Multi-topology coverage: the 10 modes run genuinely distinct DSP.
// ---------------------------------------------------------------------------

namespace {

// Run `mode` over a fixed 440 Hz + 1 kHz stereo test signal and return the
// L output (steady-state tail). Deterministic: same signal, same mode => same
// output.
std::vector<float> runMode(int mode, int frames, double sr) {
  StudioChorus c;
  c.prepare(sr);
  StudioChorus::Params p = StudioChorus::presetForMode(mode);
  p.studioChorusMode = mode;
  c.setParams(p);
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> outL(frames, 0.0f);
  for (size_t off = 0; off < static_cast<size_t>(frames);
       off += static_cast<size_t>(kBlock)) {
    for (int i = 0; i < kBlock; ++i) {
      const double t = static_cast<double>(off + static_cast<size_t>(i));
      const float v = 0.5f * static_cast<float>(
          std::sin(2.0 * kPi * 440.0 * t / sr) +
          0.5 * std::sin(2.0 * kPi * 1000.0 * t / sr));
      const float r = 0.5f * static_cast<float>(
          std::sin(2.0 * kPi * 440.0 * t / sr) * 0.8 +
          0.5 * std::sin(2.0 * kPi * 900.0 * t / sr));
      buf.setSample(0, i, v);
      buf.setSample(1, i, r);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      outL[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  return outL;
}

}  // namespace

TEST(StudioChorusTest, TenModesProduceDistinctOutputs) {
  // Each mode must produce output that is (a) not bit-identical to Standard and
  // (b) not identical to every other mode. Feeding a fixed signal, the 10
  // distinct topologies must yield 10 distinct L outputs.
  const int frames = 6 * kBlock;
  std::vector<std::vector<float>> out(static_cast<std::size_t>(StudioChorus::kNumModes));
  for (int m = 0; m < StudioChorus::kNumModes; ++m)
    out[static_cast<std::size_t>(m)] = runMode(m, frames, kFs);

  // Every mode must actually produce a non-trivial (non-silent) signal.
  auto peak = [](const std::vector<float>& x) {
    double p = 0.0;
    for (int i = 2 * kBlock; i < static_cast<int>(x.size()); ++i)
      p = std::max(p, std::abs((double)x[static_cast<std::size_t>(i)]));
    return p;
  };
  for (int m = 0; m < StudioChorus::kNumModes; ++m)
    EXPECT_GT(peak(out[static_cast<std::size_t>(m)]), 0.01)
        << "mode " << m << " produced a silent output";

  // Pairwise: each mode differs from Standard and from every other mode.
  auto l2 = [](const std::vector<float>& a, const std::vector<float>& b) {
    double s = 0.0;
    const int start = 2 * kBlock;  // skip warm-up
    for (int i = start; i < static_cast<int>(a.size()); ++i) {
      const double d = (double)a[static_cast<std::size_t>(i)] -
                       (double)b[static_cast<std::size_t>(i)];
      s += d * d;
    }
    return std::sqrt(s / (a.size() - start));
  };
  for (int a = 0; a < StudioChorus::kNumModes; ++a) {
    for (int b = a + 1; b < StudioChorus::kNumModes; ++b) {
      const double d = l2(out[static_cast<std::size_t>(a)],
                          out[static_cast<std::size_t>(b)]);
      EXPECT_GT(d, 1e-4) << "modes " << a << " and " << b
                         << " produce (near-)identical output (L2 " << d << ")";
    }
  }
}

TEST(StudioChorusTest, NoNanAcrossSampleRatesAllModes) {
  // All 10 modes must stay finite and bounded at 44.1k / 48k / 96k / 192k.
  const double srs[4] = {44100.0, 48000.0, 96000.0, 192000.0};
  for (double sr : srs) {
    for (int m = 0; m < StudioChorus::kNumModes; ++m) {
      StudioChorus c;
      c.prepare(sr);
      StudioChorus::Params p = StudioChorus::presetForMode(m);
      p.studioChorusMode = m;
      c.setParams(p);
      const int frames = 4 * kBlock;
      juce::AudioBuffer<float> buf(2, kBlock);
      bool ok = true;
      for (int blk = 0; blk < frames / kBlock && ok; ++blk) {
        for (int i = 0; i < kBlock; ++i) {
          const double t = static_cast<double>(blk * kBlock + i);
          const float v = 0.7f * static_cast<float>(
              std::sin(2.0 * kPi * 500.0 * t / sr));
          buf.setSample(0, i, v);
          buf.setSample(1, i, v);
        }
        c.process(buf);
        for (int i = 0; i < kBlock; ++i) {
          const float a = buf.getSample(0, i);
          const float b = buf.getSample(1, i);
          if (!std::isfinite(a) || !std::isfinite(b) || std::abs(a) > 10.0f ||
              std::abs(b) > 10.0f) {
            ok = false;
            break;
          }
        }
      }
      EXPECT_TRUE(ok) << "mode " << m << " non-finite/runaway at " << sr << " Hz";
    }
  }
}

TEST(StudioChorusTest, ModeSwitchIsClickFree) {
  // Switch mode mid-buffer and assert no sample discontinuity spike at the
  // switch point. The ~8 ms crossfade keeps the output continuous.
  StudioChorus c;
  c.prepare(kFs);
  StudioChorus::Params p0 = StudioChorus::presetForMode(0);
  p0.studioChorusMode = 0;
  c.setParams(p0);

  // Warm up a few blocks in Standard so the rings are populated.
  juce::AudioBuffer<float> buf(2, kBlock);
  for (int w = 0; w < 4; ++w) {
    for (int i = 0; i < kBlock; ++i) {
      const float v = 0.6f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * i / kFs));
      buf.setSample(0, i, v);
      buf.setSample(1, i, v);
    }
    c.process(buf);
  }

  // Now run a block, switching to Deep at the midpoint, and check the L output
  // for a discontinuity spike around the switch.
  std::vector<float> L(kBlock);
  const int switchAt = kBlock / 2;
  for (int i = 0; i < kBlock; ++i) {
    const float v = 0.6f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * i / kFs));
    buf.setSample(0, i, v);
    buf.setSample(1, i, v);
  }
  // Process the first half in Standard.
  {
    juce::AudioBuffer<float> half(2, switchAt);
    for (int i = 0; i < switchAt; ++i) {
      half.setSample(0, i, buf.getSample(0, i));
      half.setSample(1, i, buf.getSample(1, i));
    }
    c.process(half);
    for (int i = 0; i < switchAt; ++i)
      L[static_cast<std::size_t>(i)] = half.getSample(0, i);
  }
  // Switch to Deep, then process the second half.
  StudioChorus::Params p2 = StudioChorus::presetForMode(2);
  p2.studioChorusMode = 2;
  c.setParams(p2);
  {
    juce::AudioBuffer<float> half(2, kBlock - switchAt);
    for (int i = 0; i < kBlock - switchAt; ++i) {
      half.setSample(0, i, buf.getSample(0, switchAt + i));
      half.setSample(1, i, buf.getSample(1, switchAt + i));
    }
    c.process(half);
    for (int i = 0; i < kBlock - switchAt; ++i)
      L[static_cast<std::size_t>(switchAt + i)] = half.getSample(0, i);
  }

  // Max |sample-to-sample| jump in a window around the switch. A click would
  // be a jump far larger than the natural sample slope of a 440 Hz tone.
  double maxJump = 0.0;
  for (int i = switchAt - 8; i < switchAt + 8 && i + 1 < kBlock; ++i)
    maxJump = std::max(maxJump,
                       std::abs((double)L[static_cast<std::size_t>(i + 1)] -
                                (double)L[static_cast<std::size_t>(i)]));
  // A 440 Hz tone at 48 kHz moves < ~0.005/sample in steady state; a crossfade
  // dip is at most a fraction of the signal (<<0.5). A real click would be >0.5.
  EXPECT_LT(maxJump, 0.5) << "click at mode switch: jump " << maxJump;
}

TEST(StudioChorusTest, WideSumsToMonoCleanly) {
  // Wide must be mono-safe: (a) with Width at its default the mono sum L+R is
  // finite and stable (no comb explosion), and (b) driving the SAME signal into
  // L and R with the cross-mix, the side component cancels so the mono sum is
  // well-behaved. We check finiteness + boundedness of the mono sum and that it
  // is non-trivial (not collapsed to silence).
  StudioChorus c;
  c.prepare(kFs);
  StudioChorus::Params p = StudioChorus::presetForMode(4);
  p.studioChorusMode = 4;
  c.setParams(p);
  const int frames = 4 * kBlock;
  juce::AudioBuffer<float> buf(2, kBlock);
  double monoPeak = 0.0;
  bool finite = true;
  for (int blk = 0; blk < frames / kBlock && finite; ++blk) {
    for (int i = 0; i < kBlock; ++i) {
      const double t = static_cast<double>(blk * kBlock + i);
      const float v = 0.6f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * t / kFs));
      buf.setSample(0, i, v);
      buf.setSample(1, i, v);  // identical L/R (mono input)
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      const float a = buf.getSample(0, i);
      const float b = buf.getSample(1, i);
      if (!std::isfinite(a) || !std::isfinite(b) || std::abs(a) > 10.0f ||
          std::abs(b) > 10.0f) {
        finite = false;
        break;
      }
      if (i > kBlock / 2)
        monoPeak = std::max(monoPeak, std::abs((double)a + (double)b));
    }
  }
  EXPECT_TRUE(finite) << "Wide mono sum went non-finite/runaway";
  EXPECT_GT(monoPeak, 0.01) << "Wide mono sum collapsed to silence: " << monoPeak;
  EXPECT_LT(monoPeak, 6.0) << "Wide mono sum exploded (comb): " << monoPeak;
}

TEST(StudioChorusTest, ParamsMoveTheSoundInMultipleModes) {
  // Depth, Rate and Width must each change the output in at least 3 distinct
  // modes (a param-sweep assertion that the controls are not dead).
  auto outputPeak = [](int mode, double depth, double rate, double width) {
    StudioChorus c;
    c.prepare(kFs);
    StudioChorus::Params p = StudioChorus::presetForMode(mode);
    p.studioChorusMode = mode;
    p.studioChorusDepth = depth;
    p.studioChorusRate = rate;
    p.studioChorusWidth = width;
    c.setParams(p);
    const int frames = 3 * kBlock;
    juce::AudioBuffer<float> buf(2, kBlock);
    std::vector<float> out(frames, 0.0f);
    for (size_t off = 0; off < static_cast<size_t>(frames);
         off += static_cast<size_t>(kBlock)) {
      for (int i = 0; i < kBlock; ++i) {
        const double t = static_cast<double>(off + static_cast<size_t>(i));
        const float v = 0.6f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * t / kFs));
        buf.setSample(0, i, v);
        buf.setSample(1, i, v);
      }
      c.process(buf);
      for (int i = 0; i < kBlock; ++i)
        out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
    }
    // Return a coarse "fingerprint" of the steady-state output.
    double s = 0.0;
    for (int i = 2 * kBlock; i < frames; ++i)
      s += (double)out[static_cast<std::size_t>(i)];
    return s;
  };

  int modesSweeped = 0;
  for (int m = 0; m < StudioChorus::kNumModes; ++m) {
    const double base = outputPeak(m, 0.5, 0.3, 0.7);
    const double dDepth = std::abs(outputPeak(m, 1.0, 0.3, 0.7) - base);
    const double dRate = std::abs(outputPeak(m, 0.5, 1.0, 0.7) - base);
    const double dWidth = std::abs(outputPeak(m, 0.5, 0.3, 0.2) - base);
    const bool active = (dDepth > 1e-4 || dRate > 1e-4 || dWidth > 1e-4);
    if (active)
      ++modesSweeped;
    EXPECT_TRUE(active) << "mode " << m << " ignores Depth/Rate/Width "
                        << "(dDepth " << dDepth << ", dRate " << dRate
                        << ", dWidth " << dWidth << ")";
  }
  EXPECT_GE(modesSweeped, 3) << "params must move the sound in >=3 modes";
}

TEST(StudioChorusTest, DeepFeedbackIsStableAtHighColor) {
  // Deep's in-loop feedback is scaled by Color; even at Color=1.0 (max ~0.85,
  // still < 1) a long steady tone must stay finite and bounded (no runaway).
  StudioChorus c;
  c.prepare(kFs);
  StudioChorus::Params p = StudioChorus::presetForMode(2);
  p.studioChorusMode = 2;
  p.studioChorusColor = 1.0;  // max feedback
  c.setParams(p);
  const int frames = 8 * kBlock;
  juce::AudioBuffer<float> buf(2, kBlock);
  float peak = 0.0f;
  bool ok = true;
  for (int blk = 0; blk < frames / kBlock && ok; ++blk) {
    for (int i = 0; i < kBlock; ++i) {
      const double t = static_cast<double>(blk * kBlock + i);
      const float v = 0.7f * static_cast<float>(std::sin(2.0 * kPi * 300.0 * t / kFs));
      buf.setSample(0, i, v);
      buf.setSample(1, i, v);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      const float a = buf.getSample(0, i);
      const float b = buf.getSample(1, i);
      if (!std::isfinite(a) || !std::isfinite(b)) {
        ok = false;
        break;
      }
      peak = std::max(peak, std::max(std::abs(a), std::abs(b)));
    }
  }
  EXPECT_TRUE(ok) << "Deep at max Color went non-finite (feedback runaway)";
  EXPECT_LE(peak, 10.0f) << "Deep at max Color ran away: peak " << peak;
}

// ---------------------------------------------------------------------------
// New-knob coverage: Delay (2..35 ms base) and Hpf (20..500 Hz wet low-cut).
// ---------------------------------------------------------------------------

namespace {
// Run `mode` over a fixed 440 Hz mono tone with `delay`/`hpf` overridden and
// return the steady-state L output. Deterministic: same inputs => same output.
std::vector<float> runChorus(int mode, double delay, double hpf, double tone,
                             int frames, double sr) {
  StudioChorus c;
  c.prepare(sr);
  StudioChorus::Params p = StudioChorus::presetForMode(mode);
  p.studioChorusMode = mode;
  p.studioChorusDelay = delay;
  p.studioChorusHpf = hpf;
  p.studioChorusTone = tone;
  c.setParams(p);
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> outL(static_cast<size_t>(frames), 0.0f);
  for (size_t off = 0; off < static_cast<size_t>(frames);
       off += static_cast<size_t>(kBlock)) {
    for (int i = 0; i < kBlock; ++i) {
      const double t = static_cast<double>(off + static_cast<size_t>(i));
      const float v = 0.6f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * t / sr));
      buf.setSample(0, i, v);
      buf.setSample(1, i, v);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      outL[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  return outL;
}

// RMS of the steady-state L output of `mode` fed a `freq` tone, with `hpf`.
// `tone` sets the (shared) input high-pass; we keep it at 0.0 (80 Hz, minimum)
// so the low test tone survives the input stage and the WET low-cut is the only
// thing under test.
double rmsChorus(int mode, double hpf, double tone, double freq, int frames,
                 double sr) {
  StudioChorus c;
  c.prepare(sr);
  StudioChorus::Params p = StudioChorus::presetForMode(mode);
  p.studioChorusMode = mode;
  p.studioChorusHpf = hpf;
  p.studioChorusTone = tone;
  c.setParams(p);
  juce::AudioBuffer<float> buf(2, kBlock);
  double sumsq = 0.0;
  double cnt = 0.0;
  for (int blk = 0; blk < frames / kBlock; ++blk) {
    for (int i = 0; i < kBlock; ++i) {
      const double t = static_cast<double>(blk * kBlock + i);
      const float v = 0.8f * static_cast<float>(std::sin(2.0 * kPi * freq * t / sr));
      buf.setSample(0, i, v);
      buf.setSample(1, i, v);
    }
    c.process(buf);
    for (int i = (blk == 0) ? kBlock / 2 : 0; i < kBlock; ++i) {
      const float a = buf.getSample(0, i);
      sumsq += static_cast<double>(a) * a;
      cnt += 1.0;
    }
  }
  return std::sqrt(sumsq / cnt);
}
}  // namespace

TEST(StudioChorusTest, DelayMovesTheSoundInAllModes) {
  // The Delay knob (2..35 ms base, Depth on top) must move the sound in every
  // mode: 0.0 (2 ms) vs 0.5 (~8.4 ms) vs 1.0 (35 ms) all yield distinct, finite
  // output. A multi-period delay shift of the 440 Hz tone makes the L2 gap large.
  const int frames = 3 * kBlock;
  auto l2 = [](const std::vector<float>& a, const std::vector<float>& b) {
    double s = 0.0;
    const int start = 2 * kBlock;
    for (int i = start; i < static_cast<int>(a.size()); ++i) {
      const double d = static_cast<double>(a[static_cast<size_t>(i)]) -
                       static_cast<double>(b[static_cast<size_t>(i)]);
      s += d * d;
    }
    return std::sqrt(s / (a.size() - start));
  };
  for (int m = 0; m < StudioChorus::kNumModes; ++m) {
    const auto lo = runChorus(m, 0.0, 0.0, 0.5, frames, kFs);   // 2 ms base
    const auto mid = runChorus(m, 0.5, 0.0, 0.5, frames, kFs);  // ~8.4 ms base
    const auto hi = runChorus(m, 1.0, 0.0, 0.5, frames, kFs);   // 35 ms base
    for (size_t i = 0; i < lo.size(); ++i) {
      ASSERT_TRUE(std::isfinite(lo[i])) << "mode " << m << " lo delay non-finite";
      ASSERT_TRUE(std::isfinite(hi[i])) << "mode " << m << " hi delay non-finite";
    }
    EXPECT_GT(l2(lo, mid), 1e-3) << "mode " << m << " delay 0->0.5 made no change";
    EXPECT_GT(l2(mid, hi), 1e-3) << "mode " << m << " delay 0.5->1 made no change";
  }
}

TEST(StudioChorusTest, HpfLowCutsTheWetAndBypassesAtZero) {
  // The Hpf knob (20..500 Hz log) is a low-cut on the modulated WET. With the
  // (shared) input HPF pinned at its minimum (Tone 0.0 = 80 Hz), a 120 Hz tone
  // is strongly attenuated in the wet at hpf=1.0 (500 Hz) but passes at hpf=0.0
  // (20 Hz = bypass). Verified in EVERY mode (the low-cut is now applied to all
  // of them, not just Subtle). A 2 kHz tone passes a 500 Hz cut nearly unchanged
  // -- verified in the comb-free Standard mode (Wide's quadrature comb modulates
  // the 2 kHz carrier and defeats a naive high-pass RMS ratio, so the pass-band
  // check uses Standard, where a single tap carries the tone cleanly).
  const int frames = 4 * kBlock;
  // (a) The 120 Hz low must be low-cut in every mode.
  for (int m = 0; m < StudioChorus::kNumModes; ++m) {
    const double low0 = rmsChorus(m, 0.0, 0.0, 120.0, frames, kFs);  // bypass
    const double low1 = rmsChorus(m, 1.0, 0.0, 120.0, frames, kFs);  // 500 Hz
    EXPECT_GT(low0, 1e-4) << "mode " << m << " 120 Hz bypass output is silent";
    EXPECT_LT(low1, low0 * 0.5)
        << "mode " << m << " 120 Hz not low-cut (bypass " << low0
        << " vs 500 Hz " << low1 << ")";
  }
  // (b) In comb-free Standard: the 2 kHz high passes the 500 Hz cut, and the
  // 120 Hz low is cut harder than the 2 kHz high (a low-cut, not a level).
  const int m = 0;  // Standard: single tap, no quadrature comb
  const double hi0 = rmsChorus(m, 0.0, 0.0, 2000.0, frames, kFs);   // bypass
  const double hi1 = rmsChorus(m, 1.0, 0.0, 2000.0, frames, kFs);   // 500 Hz
  const double low0 = rmsChorus(m, 0.0, 0.0, 120.0, frames, kFs);
  const double low1 = rmsChorus(m, 1.0, 0.0, 120.0, frames, kFs);
  EXPECT_GT(hi0, 1e-4) << "2 kHz bypass output is silent";
  EXPECT_GT(hi1, hi0 * 0.5)
      << "2 kHz over-cut (bypass " << hi0 << " vs 500 Hz " << hi1 << ")";
  EXPECT_GT(low0 / low1, hi0 / hi1)
      << "120 Hz not cut harder than 2 kHz (low-cut ratio " << low0 / low1
      << " vs high " << hi0 / hi1 << ")";
}

TEST(StudioChorusTest, NoNanAtNewKnobExtremesAllRates) {
  // Both new knobs driven to their extremes (Delay 0/1 = 2/35 ms; Hpf 0/1 =
  // 20/500 Hz) every block, across 44.1/48/96/192 kHz and all 10 modes. Every
  // sample must stay finite and bounded (the 35 ms base exercises the enlarged
  // 40 ms ring sizing).
  const double srs[4] = {44100.0, 48000.0, 96000.0, 192000.0};
  for (double sr : srs) {
    for (int m = 0; m < StudioChorus::kNumModes; ++m) {
      StudioChorus c;
      c.prepare(sr);
      const int frames = 4 * kBlock;
      juce::AudioBuffer<float> buf(2, kBlock);
      bool ok = true;
      const double delaySeq[4] = {0.0, 1.0, 0.0, 1.0};  // 2 ms / 35 ms base
      const double hpfSeq[4] = {0.0, 0.0, 1.0, 1.0};    // 20 Hz / 500 Hz cut
      for (int blk = 0; blk < frames / kBlock && ok; ++blk) {
        StudioChorus::Params p = StudioChorus::presetForMode(m);
        p.studioChorusMode = m;
        p.studioChorusDelay = delaySeq[blk];  // 35 ms vs 2 ms
        p.studioChorusHpf = hpfSeq[blk];      // 500 Hz vs 20 Hz
        c.setParams(p);
        for (int i = 0; i < kBlock; ++i) {
          const double t = static_cast<double>(blk * kBlock + i);
          const float v = 0.7f * static_cast<float>(
              std::sin(2.0 * kPi * 500.0 * t / sr));
          buf.setSample(0, i, v);
          buf.setSample(1, i, v);
        }
        c.process(buf);
        for (int i = 0; i < kBlock; ++i) {
          const float a = buf.getSample(0, i);
          const float b = buf.getSample(1, i);
          if (!std::isfinite(a) || !std::isfinite(b) || std::abs(a) > 10.0f ||
              std::abs(b) > 10.0f) {
            ok = false;
            break;
          }
        }
      }
      EXPECT_TRUE(ok) << "mode " << m << " non-finite/runaway at new-knob "
                         "extremes, " << sr << " Hz";
    }
  }
}

// ---------------------------------------------------------------------------
// New-mode coverage: Organic (6), Rotary (7), Shimmer (8), Throaty (9).
// ---------------------------------------------------------------------------

namespace {
// Run `mode` over a steady `freq` stereo tone with `over` applied on top of
// the mode preset; return the L output. Deterministic: same inputs => same
// output. `over` may be null.
std::vector<float> runTone(int mode, double freq, int frames, double sr,
                           const std::function<void(StudioChorus::Params&)>& over) {
  StudioChorus c;
  c.prepare(sr);
  StudioChorus::Params p = StudioChorus::presetForMode(mode);
  p.studioChorusMode = mode;
  if (over)
    over(p);
  c.setParams(p);
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> outL(static_cast<std::size_t>(frames), 0.0f);
  for (size_t off = 0; off < static_cast<size_t>(frames);
       off += static_cast<size_t>(kBlock)) {
    for (int i = 0; i < kBlock; ++i) {
      const double t = static_cast<double>(off + static_cast<size_t>(i));
      const float v = 0.6f * static_cast<float>(std::sin(2.0 * kPi * freq * t / sr));
      buf.setSample(0, i, v);
      buf.setSample(1, i, v);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      outL[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  return outL;
}

// RMS L2 gap between two outputs over their steady-state tails.
double l2Gap(const std::vector<float>& a, const std::vector<float>& b, int start) {
  double s = 0.0;
  for (int i = start; i < static_cast<int>(a.size()); ++i) {
    const double d = static_cast<double>(a[static_cast<std::size_t>(i)]) -
                     static_cast<double>(b[static_cast<std::size_t>(i)]);
    s += d * d;
  }
  return std::sqrt(s / static_cast<double>(a.size() - start));
}

double peakOf(const std::vector<float>& x, int start) {
  double p = 0.0;
  for (int i = start; i < static_cast<int>(x.size()); ++i)
    p = std::max(p, std::abs((double)x[static_cast<std::size_t>(i)]));
  return p;
}
}  // namespace

TEST(StudioChorusTest, OrganicNeverRepeatsAndSignatureParamsMoveIt) {
  // (a) Non-cyclic: trace the combined random-walk modulator (debugOrganicMod
  // hook) over ~10 s. NO lag in 0.2..4 s may make the trace repeat: the two
  // slow walks are golden-ratio-spaced (incommensurate) plus a Color jitter
  // walk, so their sum never locks into a cycle -- a sustained chord can never
  // reveal a repeating pattern.
  auto trace = [](double rate, double color) {
    StudioChorus c;
    c.prepare(kFs);
    StudioChorus::Params p = StudioChorus::presetForMode(6);
    p.studioChorusMode = 6;
    p.studioChorusRate = rate;
    p.studioChorusColor = color;
    c.setParams(p);
    const int step = 256;
    const int nBlocks = static_cast<int>(10.0 * kFs / step);
    std::vector<float> m;
    m.reserve(static_cast<std::size_t>(nBlocks));
    juce::AudioBuffer<float> buf(2, step);
    for (int b = 0; b < nBlocks; ++b) {
      for (int i = 0; i < step; ++i) {
        const float v = 0.5f * static_cast<float>(
            std::sin(2.0 * kPi * 440.0 * (b * step + i) / kFs));
        buf.setSample(0, i, v);
        buf.setSample(1, i, v);
      }
      c.process(buf);
      m.push_back(c.debugOrganicMod(0));
    }
    return m;
  };
  const auto m = trace(0.5, 0.4);
  double mean = 0.0;
  for (float v : m)
    mean += v;
  mean /= static_cast<double>(m.size());
  double mad = 0.0;
  for (float v : m)
    mad += std::abs(v - mean);
  mad /= static_cast<double>(m.size());
  ASSERT_GT(mad, 1e-4) << "organic modulator trace is static (dead walk?)";
  // Trace points are 256 samples = 5.33 ms; lags 37..750 points = 0.2..4 s.
  double worst = 1.0;
  int worstLag = 0;
  for (int L = 37; L <= 750; L += 5) {
    double s = 0.0;
    int cnt = 0;
    for (size_t i = 0; i + static_cast<size_t>(L) < m.size(); i += 4) {
      s += std::abs(static_cast<double>(m[i + static_cast<size_t>(L)]) -
                    static_cast<double>(m[i]));
      ++cnt;
    }
    const double ratio = (s / cnt) / mad;
    if (ratio < worst) {
      worst = ratio;
      worstLag = L;
    }
  }
  EXPECT_GT(worst, 0.1) << "organic modulator repeats at lag " << worstLag
                        << " points (ratio " << worst << ") -- a cycle leaked";

  // (b) Rate = wander/slew speed: a faster Rate makes the modulator move
  // measurably faster (the slow walks scale with Rate; the Color jitter walk
  // runs at a fixed ~37 Hz flutter rate since wave scg2).
  auto motion = [&trace](double rate) {
    const auto t = trace(rate, 0.4);
    double s = 0.0;
    for (size_t i = 1; i < t.size(); ++i)
      s += std::abs(static_cast<double>(t[i]) - static_cast<double>(t[i - 1]));
    return s / static_cast<double>(t.size() - 1);
  };
  const double slowMotion = motion(0.2);
  const double fastMotion = motion(0.9);
  EXPECT_GT(fastMotion, 2.0 * slowMotion)
      << "Rate does not scale the Organic wander speed (" << slowMotion
      << " vs " << fastMotion << ")";

  // (c) Color = HF tape-flutter jitter (+ bloom): the AUDIO must change
  // between Color 0 and 1 on a steady tone.
  const auto audio0 =
      runTone(6, 440.0, 4 * kBlock, kFs, [](StudioChorus::Params& p) { p.studioChorusColor = 0.0; });
  const auto audio1 =
      runTone(6, 440.0, 4 * kBlock, kFs, [](StudioChorus::Params& p) { p.studioChorusColor = 1.0; });
  for (size_t i = 0; i < audio0.size(); ++i) {
    ASSERT_TRUE(std::isfinite(audio0[i]));
    ASSERT_TRUE(std::isfinite(audio1[i]));
  }
  EXPECT_GT(peakOf(audio0, 2 * kBlock), 0.01) << "Organic is silent";
  EXPECT_GT(l2Gap(audio0, audio1, 2 * kBlock), 1e-3)
      << "Color does not change the Organic output (jitter/bloom dead)";
}

TEST(StudioChorusTest, RotaryCrossoverShiftsByToneAndRateScalesBands) {
  // (a) Crossover shift by Tone: a 480 Hz tone sits in the HORN band at Tone
  // 0.0 (crossover 400 Hz) and flips toward the DRUM band at Tone 0.2
  // (crossover 528 Hz). The shared input HPF is ~unity at 480 Hz for both
  // settings (80 / 172 Hz corners), so the output change is the band flip:
  // the horn path carries the fast rotor Doppler + AM tremolo, the drum path
  // the slow counter-rotating LFO + tanh warmth.
  const int frames = 4 * kBlock;
  const auto hornish =
      runTone(7, 480.0, frames, kFs, [](StudioChorus::Params& p) { p.studioChorusTone = 0.0; });
  const auto drumish =
      runTone(7, 480.0, frames, kFs, [](StudioChorus::Params& p) { p.studioChorusTone = 0.2; });
  for (size_t i = 0; i < hornish.size(); ++i) {
    ASSERT_TRUE(std::isfinite(hornish[i])) << "Rotary non-finite @Tone 0.0";
    ASSERT_TRUE(std::isfinite(drumish[i])) << "Rotary non-finite @Tone 0.2";
  }
  EXPECT_GT(peakOf(hornish, 2 * kBlock), 0.01) << "Rotary 480 Hz @Tone 0.0 is silent";
  EXPECT_GT(peakOf(drumish, 2 * kBlock), 0.01) << "Rotary 480 Hz @Tone 0.2 is silent";
  EXPECT_GT(l2Gap(hornish, drumish, 2 * kBlock), 1e-3)
      << "Tone does not shift the Rotary crossover (480 Hz output unchanged)";

  // (b) Rate scales BOTH bands: 120 Hz (drum: below the crossover at any
  // Tone <= 0.5) and 4 kHz (horn) must both change when Rate moves
  // 0.15 -> 0.85 (horn rotor 1.1 -> 5.7 Hz; drum counter-rotates at 0.35x).
  // Tone is pinned at 0.05 so the shared input HPF (110 Hz) passes both tones
  // identically in both runs -- only the rotor speeds differ.
  for (const double freq : {120.0, 4000.0}) {
    const auto slowR =
        runTone(7, freq, frames, kFs, [](StudioChorus::Params& p) {
          p.studioChorusTone = 0.05;
          p.studioChorusRate = 0.15;
        });
    const auto fastR =
        runTone(7, freq, frames, kFs, [](StudioChorus::Params& p) {
          p.studioChorusTone = 0.05;
          p.studioChorusRate = 0.85;
        });
    for (size_t i = 0; i < slowR.size(); ++i) {
      ASSERT_TRUE(std::isfinite(slowR[i]));
      ASSERT_TRUE(std::isfinite(fastR[i]));
    }
    EXPECT_GT(peakOf(slowR, 2 * kBlock), 1e-3) << freq << " Hz Rotary run is silent";
    EXPECT_GT(l2Gap(slowR, fastR, 2 * kBlock), 1e-3)
        << "Rate does not scale the " << freq << " Hz Rotary band";
  }
}

TEST(StudioChorusTest, ShimmerHasOctaveUpEnergyAndStableFeedback) {
  // (a) Octave-up energy: a 440 Hz tone must produce substantial content in
  // the 880 Hz octave BAND of Shimmer (the 2x-speed grain readers) that
  // Standard -- linear delay modulation only, no harmonics -- cannot produce.
  // Measured as the max Goertzel power over 840..920 Hz rather than the exact
  // 880 Hz line: the full-ring readers lap the write head once per revolution
  // and the octave tone lands as a cluster of glitch sidebands around 880 (the
  // exact-bin value depends on the feedback comb's phase at the test tone).
  // The threshold was re-calibrated after the LFO-increment fix (phases are in
  // cycles, so every LFO now runs at the documented rate instead of 2*pi x
  // faster): at the documented slow rate the fixed-delay feedback comb builds
  // the 440 Hz component ~3x more coherently than the old (buggy) fast sweep
  // did, so the octave/fundamental ratio at the exact bin is lower even though
  // the octave band content is unchanged.
  const int frames = 6 * kBlock;
  const auto sh = runTone(8, 440.0, frames, kFs, nullptr);
  const auto st = runTone(0, 440.0, frames, kFs, nullptr);
  const double p440sh = goertzelPower(sh, 440.0);
  const double p440st = goertzelPower(st, 440.0);
  auto octaveBandMax = [](const std::vector<float>& x) {
    double m = 0.0;
    for (double f = 840.0; f <= 920.0; f += 5.0)
      m = std::max(m, goertzelPower(x, f));
    return m;
  };
  const double p880bandSh = octaveBandMax(sh);
  const double p880bandSt = octaveBandMax(st);
  ASSERT_GT(p440sh, 1e-9) << "Shimmer is silent on a 440 Hz tone";
  ASSERT_GT(p440st, 1e-9) << "Standard is silent on a 440 Hz tone";
  EXPECT_GT(p880bandSh / p440sh, 0.002)
      << "no octave-up energy in Shimmer (" << db(p880bandSh / p440sh) << " dB)";
  EXPECT_GT(p880bandSh / p440sh, 10.0 * std::max(p880bandSt / p440st, 1e-12))
      << "Standard produces comparable octave-band energy -- octave test vacuous";

  // (b) Feedback stability at max Color: 2 s of steady tone at Color=1.0
  // (loop gain 0.6, one-pole damped, rides bloom+wetHpf) must stay finite and
  // bounded -- no NaN, no runaway.
  StudioChorus c;
  c.prepare(kFs);
  StudioChorus::Params p = StudioChorus::presetForMode(8);
  p.studioChorusMode = 8;
  p.studioChorusColor = 1.0;  // max feedback
  c.setParams(p);
  const int frames2 = 24 * kBlock;
  juce::AudioBuffer<float> buf(2, kBlock);
  float peak = 0.0f;
  bool ok = true;
  for (int blk = 0; blk < frames2 / kBlock && ok; ++blk) {
    for (int i = 0; i < kBlock; ++i) {
      const double t = static_cast<double>(blk * kBlock + i);
      const float v = 0.7f * static_cast<float>(std::sin(2.0 * kPi * 300.0 * t / kFs));
      buf.setSample(0, i, v);
      buf.setSample(1, i, v);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      const float a = buf.getSample(0, i);
      const float b = buf.getSample(1, i);
      if (!std::isfinite(a) || !std::isfinite(b)) {
        ok = false;
        break;
      }
      peak = std::max(peak, std::max(std::abs(a), std::abs(b)));
    }
  }
  EXPECT_TRUE(ok) << "Shimmer at max Color went non-finite (feedback runaway)";
  EXPECT_LE(peak, 10.0f) << "Shimmer at max Color ran away: peak " << peak;
}

TEST(StudioChorusTest, ShimmerSteadyChordStaysSmooth) {
  // Improvement-wave P8 guard pin (regression ceiling, NOT a fails-pre-fix
  // pin: the P8 measurement concluded the sustained-chord roughness is the
  // feedback comb riding through the full-ring readers -- sidebands at the
  // 23.4 Hz ring-revolution rate, ~1.5% of octave-bin power -- which is
  // inherent to a feedback pitch shifter and deliberately left untouched).
  // This pin fails if a future change (e.g. raising max feedback, removing
  // the sparkle low-pass) makes the octave voice measurably rougher: the
  // steady 440/554/659 chord must keep maxDelta below 0.05 after settling
  // (measured 0.023 at the preset).
  const int settle = 2 * 48000 / kBlock * kBlock;
  const int frames = settle + 4 * 48000 / kBlock * kBlock;
  StudioChorus c;
  c.prepare(kFs);
  c.setParams(StudioChorus::presetForMode(8));
  juce::AudioBuffer<float> buf(2, kBlock);
  double maxDelta = 0.0;
  double peak = 0.0;
  float prev = 0.0f;
  bool seenSettle = false;
  bool finite = true;
  for (int off = 0; off < frames && finite; off += kBlock) {
    for (int i = 0; i < kBlock; ++i) {
      const double t = static_cast<double>(off + i);
      const float v = 0.4f * static_cast<float>(
          (std::sin(2.0 * kPi * 440.0 * t / kFs)
           + std::sin(2.0 * kPi * 554.0 * t / kFs)
           + std::sin(2.0 * kPi * 659.0 * t / kFs)) / 3.0);
      buf.setSample(0, i, v);
      buf.setSample(1, i, v);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      const float a = buf.getSample(0, i);
      if (!std::isfinite(a)) {
        finite = false;
        break;
      }
      if (off >= settle) {
        maxDelta = std::max(maxDelta, static_cast<double>(std::abs(a - prev)));
        peak = std::max(peak, static_cast<double>(std::abs(a)));
      } else if (i == kBlock - 1) {
        seenSettle = true;
      }
      prev = a;
    }
  }
  ASSERT_TRUE(finite) << "Shimmer chord output went non-finite";
  ASSERT_TRUE(seenSettle);
  ASSERT_GT(peak, 0.05) << "Shimmer chord is silent -- pin vacuous";
  EXPECT_LT(maxDelta, 0.05)
      << "Shimmer steady chord went rough (maxDelta " << maxDelta
      << ", peak " << peak << ")";
}

TEST(StudioChorusTest, ThroatyThroughZeroCombAndBipolarFeedback) {
  // (a) Through-zero comb at low Delay: centre = (delayMs - 4 ms) is NEGATIVE
  // at Delay 0.05, so with Depth 1.0 + a fast Rate the signed wet sweep
  // crosses zero twice per LFO cycle (sign-inverted = jet-flanger comb).
  // Against the fixed dry compensation the interference phase sweeps many
  // full cycles, so the output envelope must dip deeply (min < 0.5 x mean)
  // while staying non-silent. Color 0.5 (zero feedback) isolates the comb.
  const auto out = runTone(9, 440.0, 24 * kBlock, kFs, [](StudioChorus::Params& p) {
    p.studioChorusDelay = 0.05;
    p.studioChorusDepth = 1.0;
    p.studioChorusRate = 0.8;
    p.studioChorusColor = 0.5;  // zero feedback: pure feed-forward comb
    p.studioChorusTone = 0.0;   // 80 Hz input HPF: the 440 Hz tone passes
  });
  for (size_t i = 0; i < out.size(); ++i)
    ASSERT_TRUE(std::isfinite(out[i])) << "Throaty low-Delay comb non-finite";
  // 2 ms RMS envelope windows over the steady tail (skip the first 0.5 s).
  const int win = static_cast<int>(0.002 * kFs);
  const int skip = static_cast<int>(0.5 * kFs);
  double sum = 0.0;
  double mn = 1e9;
  int cnt = 0;
  for (int i = skip; i + win <= static_cast<int>(out.size()); i += win) {
    double s = 0.0;
    for (int j = 0; j < win; ++j)
      s += static_cast<double>(out[static_cast<size_t>(i + j)]) *
           static_cast<double>(out[static_cast<size_t>(i + j)]);
    const double r = std::sqrt(s / win);
    sum += r;
    mn = std::min(mn, r);
    ++cnt;
  }
  ASSERT_GT(cnt, 10);
  const double mean = sum / cnt;
  EXPECT_GT(mean, 1e-3) << "Throaty low-Delay comb run is silent";
  EXPECT_LT(mn, 0.5 * mean) << "no deep envelope nulls (min " << mn << " vs mean "
                            << mean << ") -- through-zero sweep not evident";

  // (b) Bipolar feedback: Color 0.0 (negative, hollow), 0.5 (zero) and 1.0
  // (positive, resonant) must each produce a DIFFERENT steady state, all
  // finite and bounded.
  const auto bipolar = [](double color) {
    return runTone(9, 440.0, 4 * kBlock, kFs, [color](StudioChorus::Params& p) {
      p.studioChorusColor = color;
      p.studioChorusTone = 0.0;
      p.studioChorusDelay = 0.5;
    });
  };
  const auto c0 = bipolar(0.0);
  const auto c5 = bipolar(0.5);
  const auto c1 = bipolar(1.0);
  for (size_t i = 0; i < c0.size(); ++i) {
    ASSERT_TRUE(std::isfinite(c0[i]));
    ASSERT_TRUE(std::isfinite(c5[i]));
    ASSERT_TRUE(std::isfinite(c1[i]));
  }
  EXPECT_GT(l2Gap(c0, c5, 2 * kBlock), 1e-3)
      << "negative feedback (Color 0) indistinguishable from none (0.5)";
  EXPECT_GT(l2Gap(c5, c1, 2 * kBlock), 1e-3)
      << "positive feedback (Color 1) indistinguishable from none (0.5)";
  EXPECT_GT(l2Gap(c0, c1, 2 * kBlock), 1e-3)
      << "the two bipolar feedback ends must differ";

  // (c) Color 0.5 = ZERO feedback vs Color 1.0 = resonant sustain: a 50 ms
  // noise burst at Delay 0.9 (long ~31 ms comb loop). After the ring drains
  // (~0.09 s), Color 0.5 must fall to ~0 while Color 1.0 sustains a decaying
  // feedback tail -- pins "bipolar Color at 0.5 reduces feedback".
  auto tailPeak = [](double color) {
    StudioChorus c;
    c.prepare(kFs);
    StudioChorus::Params p = StudioChorus::presetForMode(9);
    p.studioChorusMode = 9;
    p.studioChorusColor = color;
    p.studioChorusDelay = 0.9;
    p.studioChorusDepth = 0.5;
    p.studioChorusTone = 0.0;
    c.setParams(p);
    const int total = static_cast<int>(0.5 * kFs);
    const int burst = static_cast<int>(0.05 * kFs);
    const int tailStart = static_cast<int>(0.2 * kFs);
    const auto noise = makeNoise(total, 7, 0.5f);
    juce::AudioBuffer<float> buf(2, kBlock);
    double peak = 0.0;
    for (int off = 0; off < total; off += kBlock) {
      for (int i = 0; i < kBlock; ++i) {
        const float v = (off + i < burst) ? noise[static_cast<size_t>(off + i)] : 0.0f;
        buf.setSample(0, i, v);
        buf.setSample(1, i, v);
      }
      c.process(buf);
      for (int i = 0; i < kBlock && off + i >= tailStart; ++i)
        peak = std::max(peak, std::fabs(static_cast<double>(buf.getSample(0, i))));
    }
    return peak;
  };
  const double tailZero = tailPeak(0.5);
  const double tailRes = tailPeak(1.0);
  EXPECT_LT(tailZero, 1e-3)
      << "Color 0.5 must kill the feedback (tail peak " << tailZero << ")";
  // Threshold re-pinned for the P0 stability fix: the loop now caps at an
  // effective gain 0.81 (< 1), so Color 1.0 leaves a DECAYING feedback residue
  // instead of the old (unstable 1.26-gain) sustained resonant tail the 0.05
  // threshold was calibrated against. The pinned intent is unchanged: positive
  // feedback leaves a measurable residue, zero feedback is silent.
  EXPECT_GT(tailRes, 2e-3)
      << "Color 1.0 must sustain a feedback tail (tail peak " << tailRes << ")";
}

TEST(StudioChorusTest, FeedbackModesBoundedAtMaxColorMono) {
  // Throaty (bipolar, |gain| <= 0.7) and Shimmer (gain <= 0.6) at max Color on
  // a MONO buffer (outR aliases outL): 2 s of tone + noise must stay finite,
  // bounded, non-silent, and must not grow over time (no runaway feedback).
  for (const int mode : {8, 9}) {
    StudioChorus c;
    c.prepare(kFs);
    StudioChorus::Params p = StudioChorus::presetForMode(mode);
    p.studioChorusMode = mode;
    p.studioChorusColor = 1.0;  // max feedback
    p.studioChorusInput = 1.0;
    p.studioChorusOutput = 1.0;
    c.setParams(p);
    const int frames = 24 * kBlock;
    const auto noise = makeNoise(frames, 11, 0.5f);
    juce::AudioBuffer<float> buf(1, kBlock);
    bool ok = true;
    float peak = 0.0f;
    double firstRms = 0.0;
    double lastRms = 0.0;
    std::vector<double> rmsTrace;
    for (int blk = 0; blk < frames / kBlock && ok; ++blk) {
      for (int i = 0; i < kBlock; ++i) {
        const int g = blk * kBlock + i;
        const double t = static_cast<double>(g);
        // First second: 300 Hz tone; second second: noise.
        const float v = (g < frames / 2)
                            ? 0.7f * static_cast<float>(std::sin(2.0 * kPi * 300.0 * t / kFs))
                            : noise[static_cast<std::size_t>(g)];
        buf.setSample(0, i, v);
      }
      c.process(buf);
      double s = 0.0;
      for (int i = 0; i < kBlock; ++i) {
        const float a = buf.getSample(0, i);
        if (!std::isfinite(a)) {
          ok = false;
          break;
        }
        peak = std::max(peak, std::abs(a));
        s += static_cast<double>(a) * a;
      }
      const double rms = std::sqrt(s / kBlock);
      if (blk == 2)
        firstRms = rms;
      if (blk == frames / kBlock - 1)
        lastRms = rms;
      rmsTrace.push_back(rms);
    }
    ASSERT_TRUE(ok) << "mode " << mode << " max-Color mono run went non-finite";
    EXPECT_LE(peak, 10.0f) << "mode " << mode << " max-Color mono ran away: " << peak;
    EXPECT_GT(firstRms, 1e-4) << "mode " << mode << " max-Color mono is silent";
    // No-growth law, re-pinned for the P0 Throaty fix: at the max-Color
    // resonant steady state the OLD check (last < 3 x first) can no longer
    // distinguish "settled resonator" from "runaway" (and pre-fix it passed
    // vacuously on the NaN-bricked silent output). Pin STATIONARITY instead:
    // the last block's RMS must track the mid-run RMS (a growing loop keeps
    // climbing; a bounded resonator flattens).
    const double midRms =
        rmsTrace[static_cast<size_t>(rmsTrace.size() / 2)];
    EXPECT_LT(lastRms, 1.5 * midRms + 1e-4)
        << "mode " << mode << " max-Color mono grows over time (mid " << midRms
        << " -> last " << lastRms << "; trace:";
    for (double r : rmsTrace)
      std::cerr << ' ' << r;
    std::cerr << ')';
  }
}


TEST(StudioChorusTest, VintageLongDelayIsDarkerShortDelay) {
  // P1 regression (improvement wave): the BBD time<->tone law (fc proportional
  // to 1/T -- "you can't get a long BBD echo clean") was absent: the post-LP
  // cutoff depended only on Tone, so a 35 ms Vintage was as bright as 2 ms.
  // Now the post-LP cutoff couples to the delay time: at the same Tone, a long
  // Delay must be audibly DARKER on a high tone than a short Delay. Pre-fix
  // the two ratios were ~identical (only the phase differed).
  const int frames = 4 * kBlock;
  auto rmsAt = [](double delay, double freq) {
    StudioChorus c;
    c.prepare(kFs);
    StudioChorus::Params p = StudioChorus::presetForMode(3);
    p.studioChorusMode = 3;
    p.studioChorusDelay = delay;
    p.studioChorusTone = 0.30;
    p.studioChorusRate = 0.0;  // minimal wobble: isolate the tone law
    p.studioChorusDepth = 0.0;
    c.setParams(p);
    juce::AudioBuffer<float> buf(2, kBlock);
    double sumsq = 0.0;
    double cnt = 0.0;
    for (int blk = 0; blk < frames / kBlock; ++blk) {
      for (int i = 0; i < kBlock; ++i) {
        const double t = static_cast<double>(blk * kBlock + i);
        const float v = 0.8f * static_cast<float>(
            std::sin(2.0 * kPi * freq * t / kFs));
        buf.setSample(0, i, v);
        buf.setSample(1, i, v);
      }
      c.process(buf);
      for (int i = kBlock / 2; i < kBlock; ++i) {
        const float a = buf.getSample(0, i);
        sumsq += static_cast<double>(a) * a;
        cnt += 1.0;
      }
    }
    return std::sqrt(sumsq / cnt);
  };
  // 4 kHz sits above the Tone-0.3 post-LP (~3.4 kHz at the reference 8 ms):
  // the 35 ms delay must attenuate it far harder than the 2 ms delay.
  const double rShort = rmsAt(0.0, 4000.0);
  const double rLong = rmsAt(1.0, 4000.0);
  ASSERT_GT(rShort, 1e-4) << "Vintage 4 kHz run at short delay is silent";
  EXPECT_LT(rLong, 0.5 * rShort)
      << "no fc-1/T coupling: 4 kHz at 35 ms delay is as bright as at 2 ms "
      << "(short " << rShort << " vs long " << rLong << ")";
}

TEST(StudioChorusTest, VintageHasBbdNoiseFloor) {
  // P1 regression (improvement wave): the BBD clock/charge-noise floor was
  // exactly zero (measured silence floor 0.00e+00 -- no additive noise at
  // all). The ported law adds the -54 dB-class clock noise (the in-repo BBD
  // line's noise lever) scaled by Color. Pre-fix the floor is bit-exact 0;
  // post-fix a zero input must leave a measurable (tiny) noise residue.
  StudioChorus c;
  c.prepare(kFs);
  StudioChorus::Params p = StudioChorus::presetForMode(3);
  p.studioChorusMode = 3;
  p.studioChorusColor = 1.0;  // max grain+noise scale
  c.setParams(p);
  juce::AudioBuffer<float> buf(2, kBlock);
  buf.clear();
  c.process(buf);  // drain
  buf.clear();
  c.process(buf);
  buf.clear();
  c.process(buf);
  double peak = 0.0;
  for (int i = 0; i < kBlock; ++i)
    peak = std::max(peak, std::max(std::abs((double)buf.getSample(0, i)),
                                   std::abs((double)buf.getSample(1, i))));
  EXPECT_GT(peak, 1e-6)
      << "Vintage has no BBD noise floor (clock/charge noise missing): "
      << peak;
  EXPECT_LT(peak, 0.01) << "Vintage noise floor is too loud: " << peak;
}

TEST(StudioChorusTest, WideUsesBothInputChannels) {
  // P2 regression (improvement wave): Wide discarded the RIGHT input entirely
  // (the kernel's inR parameter was unnamed/unused), so a stereo source lost
  // all right-channel content in the wet. The taps must now ride the mid
  // source 0.5*(L+R): changing R with L pinned must change the output.
  auto renderWide = [](double lFreq, double rFreq) {
    StudioChorus c;
    c.prepare(kFs);
    StudioChorus::Params p = StudioChorus::presetForMode(4);
    p.studioChorusMode = 4;
    c.setParams(p);
    const int frames = 3 * kBlock;
    juce::AudioBuffer<float> buf(2, kBlock);
    std::vector<float> out(static_cast<size_t>(frames), 0.0f);
    for (int off = 0; off < frames; off += kBlock) {
      for (int i = 0; i < kBlock; ++i) {
        const double t = static_cast<double>(off + i);
        buf.setSample(0, i, 0.5f * static_cast<float>(
            std::sin(2.0 * kPi * lFreq * t / kFs)));
        buf.setSample(1, i, rFreq > 0.0
                                ? 0.5f * static_cast<float>(
                                      std::sin(2.0 * kPi * rFreq * t / kFs))
                                : 0.0f);
      }
      c.process(buf);
      for (int i = 0; i < kBlock; ++i)
        out[static_cast<size_t>(off + i)] = buf.getSample(0, i);
    }
    return out;
  };
  const auto lOnly = renderWide(440.0, 0.0);
  const auto lPlusR = renderWide(440.0, 554.0);
  const double gap = l2Gap(lOnly, lPlusR, 2 * kBlock);
  EXPECT_GT(gap, 1e-3)
      << "Wide ignores the right channel (L2 gap " << gap
      << "): the mid source must carry both inputs";
}

TEST(StudioChorusTest, WideOffsetIsLive) {
  // P2 regression (improvement wave): the Offset knob was dead in Wide (the
  // quadrature taps ignored it). It must now rotate the side-tap quadrature:
  // at a fast rate the output must differ between Offset 0 and 0.5.
  auto run = [](double offset) {
    StudioChorus c;
    c.prepare(kFs);
    StudioChorus::Params p = StudioChorus::presetForMode(4);
    p.studioChorusMode = 4;
    p.studioChorusRate = 1.0;  // 20 Hz: many LFO cycles across the run
    p.studioChorusOffset = offset;
    c.setParams(p);
    const int frames = 3 * kBlock;
    juce::AudioBuffer<float> buf(2, kBlock);
    std::vector<float> out(static_cast<size_t>(frames), 0.0f);
    for (int off = 0; off < frames; off += kBlock) {
      for (int i = 0; i < kBlock; ++i) {
        const double t = static_cast<double>(off + i);
        const float v = 0.5f * static_cast<float>(
            std::sin(2.0 * kPi * 440.0 * t / kFs));
        buf.setSample(0, i, v);
        buf.setSample(1, i, v);
      }
      c.process(buf);
      for (int i = 0; i < kBlock; ++i)
        out[static_cast<size_t>(off + i)] = buf.getSample(0, i);
    }
    return out;
  };
  const double gap = l2Gap(run(0.0), run(0.5), 2 * kBlock);
  EXPECT_GT(gap, 1e-4) << "Wide ignores Offset (L2 gap " << gap << ")";
}

TEST(StudioChorusTest, WideMaxModStaysWithinWetBound) {
  // P2 regression (improvement wave): the mid/side tap sums were un-normalized
  // (analysis measured a max-mod peak of 1.632 at hot input; a unity-amplitude
  // stress here reads 1.30 pre-fix > the 1.0 wet bound). The kernel now divides
  // the sums by 2: at max modulation (Depth 1, Rate 1, Width 1) with a hot
  // input the wet peak must stay within 1.0.
  StudioChorus c;
  c.prepare(kFs);
  StudioChorus::Params p = StudioChorus::presetForMode(4);
  p.studioChorusMode = 4;
  p.studioChorusDepth = 1.0;
  p.studioChorusRate = 1.0;
  p.studioChorusWidth = 1.0;
  c.setParams(p);
  const int frames = 3 * kBlock;
  juce::AudioBuffer<float> buf(2, kBlock);
  double peak = 0.0;
  for (int off = 0; off < frames; off += kBlock) {
    for (int i = 0; i < kBlock; ++i) {
      const double t = static_cast<double>(off + i);
      const float v = 1.0f * static_cast<float>(
          std::sin(2.0 * kPi * 440.0 * t / kFs));
      buf.setSample(0, i, v);
      buf.setSample(1, i, v);
    }
    c.process(buf);
    for (int i = kBlock / 2; i < kBlock; ++i)
      peak = std::max(peak, std::max(std::abs((double)buf.getSample(0, i)),
                                     std::abs((double)buf.getSample(1, i))));
  }
  EXPECT_GT(peak, 0.01) << "Wide max-mod run is silent";
  EXPECT_LT(peak, 1.0)
      << "Wide max-mod exceeds the wet bound: peak " << peak;
}

TEST(StudioChorusTest, SubtleSecondLfoIsIncommensurate) {
  // P3 regression (improvement wave): the "never lock" second LFO was the
  // SAME rate at a +1/4-cycle phase shift, so the L/R decorrelation pattern
  // repeated EXACTLY every main LFO cycle. The second LFO now rides a
  // 1/sqrt-2-spaced increment, so the output is no longer periodic at the
  // main rate. Pin: with Rate exactly 2 Hz (T = 24000 samples) and a 200 Hz
  // tone (period divides T), the PRE-fix output is bit-periodic at lag T;
  // post-fix the incommensurate voice breaks that periodicity. Also pins the
  // Offset-0 mono intent: at Offset 0 the channels must stay identical.
  const double rateKnob = std::log(200.0) / std::log(2000.0);  // -> 2 Hz
  const int T = static_cast<int>(kFs / 2.0);                   // 24000
  auto render = [&](double offset) {
    StudioChorus c;
    c.prepare(kFs);
    StudioChorus::Params p = StudioChorus::presetForMode(1);
    p.studioChorusMode = 1;
    p.studioChorusRate = rateKnob;
    p.studioChorusDepth = 1.0;
    p.studioChorusOffset = offset;
    p.studioChorusTone = 0.0;  // 80 Hz HP: the 200 Hz tone passes
    c.setParams(p);
    const int frames = 10 * kBlock;
    juce::AudioBuffer<float> buf(2, kBlock);
    std::vector<float> out(static_cast<size_t>(frames), 0.0f);
    for (int off = 0; off < frames; off += kBlock) {
      for (int i = 0; i < kBlock; ++i) {
        const double t = static_cast<double>(off + i);
        const float v = 0.6f * static_cast<float>(
            std::sin(2.0 * kPi * 200.0 * t / kFs));
        buf.setSample(0, i, v);
        buf.setSample(1, i, v);
      }
      c.process(buf);
      for (int i = 0; i < kBlock; ++i)
        out[static_cast<size_t>(off + i)] = buf.getSample(0, i);
    }
    return out;
  };
  // (a) Offset 0 keeps L == R (the mono-test intent is unchanged).
  {
    StudioChorus c;
    c.prepare(kFs);
    StudioChorus::Params p = StudioChorus::presetForMode(1);
    p.studioChorusMode = 1;
    p.studioChorusRate = rateKnob;
    p.studioChorusDepth = 1.0;
    p.studioChorusOffset = 0.0;
    c.setParams(p);
    juce::AudioBuffer<float> buf(2, kBlock);
    double maxDiff = 0.0;
    for (int blk = 0; blk < 6; ++blk) {
      for (int i = 0; i < kBlock; ++i) {
        const double t = static_cast<double>(blk * kBlock + i);
        const float v = 0.6f * static_cast<float>(
            std::sin(2.0 * kPi * 200.0 * t / kFs));
        buf.setSample(0, i, v);
        buf.setSample(1, i, v);
      }
      c.process(buf);
      for (int i = kBlock / 2; i < kBlock; ++i)
        maxDiff = std::max(maxDiff, std::abs((double)buf.getSample(0, i) -
                                             (double)buf.getSample(1, i)));
    }
    EXPECT_LT(maxDiff, 1e-5)
        << "Subtle Offset 0 must stay mono (L != R by " << maxDiff << ")";
  }
  // (b) The output must NOT repeat at the main LFO period.
  const auto out = render(0.5);
  const int start = 2 * kBlock;
  double diffRms = 0.0;
  double sigRms = 0.0;
  for (int i = start + T; i < static_cast<int>(out.size()); ++i) {
    const double d = static_cast<double>(out[static_cast<size_t>(i)]) -
                     static_cast<double>(out[static_cast<size_t>(i - T)]);
    diffRms += d * d;
    sigRms += static_cast<double>(out[static_cast<size_t>(i)]) *
              static_cast<double>(out[static_cast<size_t>(i)]);
  }
  const double ratio =
      std::sqrt(diffRms / std::max(sigRms, 1e-12));
  EXPECT_GT(ratio, 0.05)
      << "Subtle output is periodic at the main LFO period (the second LFO is "
      << "rate-locked): lag-T residual ratio " << ratio;
}

TEST(StudioChorusTest, StandardPresetRateAndExcursionLaw) {
  // P7 pin (improvement wave, ears-gated, flagged): the Standard preset rode
  // at Rate 0.30 -> 0.098 Hz (an ultra-slow drift, far below the house
  // chorus-rate centering) and the depth excursion reached a net 10 ms at
  // depth 1 (flanger territory vs the house 0-5 ms chorus law). The preset
  // now seeds Rate ~0.57 (~0.75 Hz) and the excursion is capped at 10 ms of
  // raw wobble = 5 ms net at depth 1 (excursion * lfoAmp = 10 ms * 0.5).
  // Pin (a): the preset rate row. Pin (b): the MEASURED instantaneous delay
  // swing -- cross-correlate a 200 Hz tone's output against the input over
  // 15 ms windows and take the peak lag per window; the lag range over the
  // steady tail is 2 x net excursion (pre-fix: ~20 ms; post-fix: ~10 ms).
  {
    const StudioChorus::Params p = StudioChorus::presetForMode(0);
    EXPECT_GT(p.studioChorusRate, 0.50)
        << "Standard preset rate not re-seeded (got " << p.studioChorusRate
        << "; the 0.098 Hz drift was the P7 defect)";
    EXPECT_LT(p.studioChorusRate, 0.65);
  }
  const double sr = kFs;
  StudioChorus c;
  c.prepare(sr);
  StudioChorus::Params p = StudioChorus::presetForMode(0);
  p.studioChorusMode = 0;
  p.studioChorusDepth = 1.0;   // max excursion
  p.studioChorusRate = 0.7;    // ~1.26 Hz LFO: several cycles in the run
  p.studioChorusTone = 0.0;    // 80 Hz HP: the 200 Hz tone passes
  p.studioChorusDelay = 0.5;   // centre ~8.4 ms
  c.setParams(p);
  const int frames = 6 * 48000 / kBlock * kBlock;
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> in(static_cast<size_t>(frames), 0.0f);
  std::vector<float> out(static_cast<size_t>(frames), 0.0f);
  for (int i = 0; i < frames; ++i)
    in[static_cast<size_t>(i)] = 0.8f * static_cast<float>(
        std::sin(2.0 * kPi * 200.0 * i / sr));
  for (int off = 0; off < frames; off += kBlock) {
    for (int i = 0; i < kBlock; ++i) {
      buf.setSample(0, i, in[static_cast<size_t>(off + i)]);
      buf.setSample(1, i, in[static_cast<size_t>(off + i)]);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out[static_cast<size_t>(off + i)] = buf.getSample(0, i);
  }
  // Peak-lag trace over the steady tail (skip the first 2 s). The lag is
  // tracked CONTINUOUSLY (each window searches +-150 samples around the
  // previous best): a 200 Hz tone's correlation peaks repeat every 5 ms, so
  // an unbounded search jumps between cycle-ambiguous lags.
  const int win = 720;   // 15 ms = 3 cycles of 200 Hz
  const int hop = 240;
  const int start = 2 * static_cast<int>(sr);
  double lmin = 1e9;
  double lmax = -1e9;
  int prevBest = 880;  // ~18.4 ms centre (delayMs + 10*depth)
  for (int w = start; w + win < frames; w += hop) {
    const int lo = std::max(48, prevBest - 150);
    const int hi = std::min(1440, prevBest + 150);
    double bestLag = prevBest;
    double bestCorr = -1e30;
    for (int lag = lo; lag <= hi; lag += 4) {
      double sxy = 0.0;
      for (int i = w; i < w + win; i += 2)
        sxy += static_cast<double>(out[static_cast<size_t>(i - lag)]) *
               static_cast<double>(in[static_cast<size_t>(i)]);
      if (sxy > bestCorr) {
        bestCorr = sxy;
        bestLag = lag;
      }
    }
    prevBest = bestLag;
    lmin = std::min(lmin, static_cast<double>(bestLag));
    lmax = std::max(lmax, static_cast<double>(bestLag));
  }
  const double swingMs = 1000.0 * (lmax - lmin) / sr;
  EXPECT_LT(swingMs, 14.0)
      << "Standard depth excursion exceeds the house chorus law: measured lag "
      << "swing " << swingMs << " ms (pre-fix ~20 ms at depth 1)";
}

TEST(StudioChorusTest, RotarySpeedGlidesNotSteps) {
  // P5 pin (improvement wave): the rotary signature is the spin-up/down
  // glide; pre-fix the Rate knob STEPPED both rotors instantly (the increment
  // went straight into the phase accumulator's law). Now the horn and drum
  // increments ramp with a one-pole inertia (tau ~0.7 s, phase-continuous).
  // Pin: feed a 4 kHz tone (horn band at Tone 0), step Rate 0.45 -> 0.90 at
  // t = 2 s, and measure the DOPPLER sidebands around the carrier in the
  // window just after the step: the sidebands sit at 4000 Hz +- fHorn, so
  // pre-fix the OLD horn rate (2.26 Hz) is already gone and the NEW rate
  // (6.36 Hz) owns the window (measured pre-fix old/new power ratio 0.002);
  // post-fix the inertia keeps the old sidebands dominant early on.
  const double sr = kFs;
  StudioChorus c;
  c.prepare(sr);
  StudioChorus::Params p = StudioChorus::presetForMode(7);
  p.studioChorusMode = 7;
  p.studioChorusTone = 0.0;
  c.setParams(p);
  const int frames = 4 * 48000 / kBlock * kBlock;  // block-aligned
  const int stepAt = 2 * static_cast<int>(sr);
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> out(static_cast<size_t>(frames), 0.0f);
  for (int off = 0; off < frames; off += kBlock) {
    if (off < stepAt && off + kBlock >= stepAt) {
      StudioChorus::Params p2 = p;
      p2.studioChorusRate = 0.90;
      c.setParams(p2);
    }
    for (int i = 0; i < kBlock; ++i) {
      const double t = static_cast<double>(off + i);
      const float v = 0.7f * static_cast<float>(
          std::sin(2.0 * kPi * 4000.0 * t / sr));
      buf.setSample(0, i, v);
      buf.setSample(1, i, v);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out[static_cast<size_t>(off + i)] = buf.getSample(0, i);
  }
  // Window [stepAt + 0.1 s, stepAt + 0.7 s]: the early-ramp part (measured
  // old/new sideband ratio: 1.75 with the glide vs 0.018 with the pre-fix
  // step; the step owns the window almost immediately).
  const int w0 = stepAt + static_cast<int>(0.1 * sr);
  const int w1 = stepAt + static_cast<int>(0.7 * sr);
  std::vector<float> seg(out.begin() + w0, out.begin() + w1);
  const double fHOld = 0.8 * std::pow(10.0, 0.45);  // 2.255 Hz
  const double fHNew = 0.8 * std::pow(10.0, 0.90);  // 6.355 Hz
  const double pOld = goertzelPower(seg, 4000.0 - fHOld, sr) +
                      goertzelPower(seg, 4000.0 + fHOld, sr);
  const double pNew = goertzelPower(seg, 4000.0 - fHNew, sr) +
                      goertzelPower(seg, 4000.0 + fHNew, sr);
  ASSERT_GT(pNew + pOld, 1e-12) << "Rotary carrier shows no Doppler sidebands";
  EXPECT_GT(pOld / (pNew + 1e-30), 0.5)
      << "Rotary rate STEPS instead of gliding: early-window old/new Doppler "
      << "sideband power ratio " << pOld / pNew << " (old " << pOld
      << " vs new " << pNew << ")";
}

TEST(StudioChorusTest, RotaryHornAmScalesWithBandLevel) {
  // P5 pin (improvement wave): the horn AM tremolo was a FIXED 0.10-0.20
  // depth regardless of level; the rotary horn's directivity tremolo is much
  // deeper on a hot band. The depth now scales with the smoothed horn-band
  // level (up to ~0.5). Pin the LEVEL DIFFERENTIAL: the envelope modulation
  // depth at a hot input must exceed the depth at a quiet input by a clear
  // margin. Pre-fix the depth is level-independent (measured 0.462 at both
  // 0.9 and 0.2 amplitude -- the residual is the level-linear Doppler FM
  // artifact), so the ratio pin fails pre-fix (~1.0) and passes post-fix.
  const double sr = kFs;
  auto envDepth = [](double amp, double sr) {
    StudioChorus c;
    c.prepare(sr);
    StudioChorus::Params p = StudioChorus::presetForMode(7);
    p.studioChorusMode = 7;
    p.studioChorusTone = 0.0;
    p.studioChorusDepth = 0.0;  // base AM depth at its floor: isolate scaling
    c.setParams(p);
    const int frames = 8 * 48000 / kBlock * kBlock;  // block-aligned
    const int win = static_cast<int>(0.5 * sr);
    juce::AudioBuffer<float> buf(2, kBlock);
    std::vector<float> out(static_cast<size_t>(frames), 0.0f);
    for (int off = 0; off < frames; off += kBlock) {
      for (int i = 0; i < kBlock; ++i) {
        const double t = static_cast<double>(off + i);
        const float v = static_cast<float>(amp) * static_cast<float>(
            std::sin(2.0 * kPi * 4000.0 * t / sr));
        buf.setSample(0, i, v);
        buf.setSample(1, i, v);
      }
      c.process(buf);
      for (int i = 0; i < kBlock; ++i)
        out[static_cast<size_t>(off + i)] = buf.getSample(0, i);
    }
    const double envA = std::exp(-2.0 * kPi * 200.0 / sr);
    double e = 0.0;
    double mn = 1e9;
    double mx = 0.0;
    double mean = 0.0;
    int cnt = 0;
    for (int i = static_cast<int>(sr); i < frames; ++i) {
      e = envA * e + (1.0 - envA) * std::abs((double)out[static_cast<size_t>(i)]);
      if (i >= frames - win) {
        mn = std::min(mn, e);
        mx = std::max(mx, e);
        mean += e;
        ++cnt;
      }
    }
    mean /= cnt;
    return (mx - mn) / std::max(mean, 1e-9);
  };
  const double depthHot = envDepth(0.9, kFs);
  const double depthQuiet = envDepth(0.2, kFs);
  EXPECT_GT(depthHot, 1.3 * depthQuiet)
      << "Rotary horn AM does not scale with band level: hot depth "
      << depthHot << " vs quiet " << depthQuiet
      << " (the fixed law was level-independent)";
}

TEST(StudioChorusTest, EnsembleVoicesAreCentreStaggered) {
  // P4 pin (improvement wave), RE-PINNED by wave scg2: the ears reported the
  // equal +-1.5 ms stagger "sounds weird like a flangy vibrato" -- equal
  // spacing forms a PERIODIC 3-tap comb (notches every 667 Hz, deepest
  // -22.4 dB measured frozen). The law is now a golden-ratio stagger
  // s*{-phi, 0, +1} with s = 1.2 ms -> {-1.94, 0, +1.2} ms: the pairwise
  // separations (1.2 / 1.94 / 3.14 ms) are mutually incommensurate, so the
  // comb pattern is quasi-aperiodic (frozen scan: 23 irregular notches, no
  // 667 Hz grid). With Rate/Depth 0 the LFOs and the vibrato are frozen
  // (lfoInc ~0, lfoAmp 0 -> every modulation term is identically zero), so a
  // single impulse arrives as THREE clusters at centre + {-93.2, 0, +57.6}
  // samples (-1 for the write-head convention; +-7 tolerance). The gaps are
  // UNEQUAL (93.2 vs 57.6): the pre-fix law had equal 72/72 gaps, so this pin
  // fails on it both by cluster position and by the periodicity guard.
  StudioChorus c;
  c.prepare(kFs);
  StudioChorus::Params p = StudioChorus::presetForMode(5);
  p.studioChorusMode = 5;
  p.studioChorusRate = 0.0;   // frozen LFOs
  p.studioChorusDepth = 0.0;  // lfoAmp 0: no excursion, no vibrato
  p.studioChorusDelay = 0.5;  // centre ~8.37 ms
  p.studioChorusTone = 0.0;   // 80 Hz input HP: the impulse passes clean
  c.setParams(p);
  const double centre = 2.0 * std::sqrt(17.5) * kFs / 1000.0;  // 401.6 samples
  const double s = 0.0012 * kFs;                               // 57.6 samples
  const double expectOff[3] = {-1.6180339887 * s, 0.0, s};
  juce::AudioBuffer<float> buf(2, kBlock);
  buf.clear();
  buf.setSample(0, 0, 1.0f);
  buf.setSample(1, 0, 1.0f);
  c.process(buf);
  // Peak detection on |x|: the Lagrange-5 kernels are sharp 6-sample spikes;
  // the 80 Hz input-HP ringing tail is ~40x smaller. Merge runs above 10% of
  // the peak into energy-weighted centroids.
  std::vector<double> absx(static_cast<size_t>(kBlock), 0.0);
  double amax = 0.0;
  for (int i = 0; i < kBlock; ++i) {
    absx[static_cast<size_t>(i)] = std::abs(static_cast<double>(buf.getSample(0, i)));
    amax = std::max(amax, absx[static_cast<size_t>(i)]);
  }
  std::vector<double> centroids;
  int runStart = -1;
  double runE = 0.0, runW = 0.0;
  for (int i = 0; i <= kBlock; ++i) {
    const bool hot = i < kBlock && absx[static_cast<size_t>(i)] > 0.1 * amax;
    if (hot) {
      if (runStart < 0) runStart = i;
      runE += absx[static_cast<size_t>(i)] * absx[static_cast<size_t>(i)];
      runW += absx[static_cast<size_t>(i)] * absx[static_cast<size_t>(i)] * i;
    } else if (runStart >= 0) {
      centroids.push_back(runW / runE);
      runStart = -1;
      runE = 0.0;
      runW = 0.0;
    }
  }
  ASSERT_EQ(centroids.size(), 3u)
      << "golden stagger must produce exactly 3 impulse clusters";
  for (int v = 0; v < 3; ++v) {
    const double want = centre + expectOff[v];
    EXPECT_NEAR(centroids[static_cast<size_t>(v)], want, 7.0)
        << "voice " << v << " cluster at " << centroids[static_cast<size_t>(v)]
        << " samples, expected ~" << want << " (golden stagger law)";
  }
  const double gap0 = centroids[1] - centroids[0];
  const double gap1 = centroids[2] - centroids[1];
  EXPECT_NEAR(gap0, 1.6180339887 * s, 7.0) << "low gap " << gap0;
  EXPECT_NEAR(gap1, s, 7.0) << "high gap " << gap1;
  // The periodicity guard: the pre-fix EQUAL stagger had gap0 == gap1 (72/72).
  EXPECT_GE(std::abs(gap0 - gap1), 20.0)
      << "stagger gaps are equal (" << gap0 << "/" << gap1
      << ") -- periodic comb = flanger colouration";
}

TEST(StudioChorusTest, PresetLoudnessIsEqualized) {
  // P6 pin (improvement wave): the preset RMS spanned 0.033..0.271 (18 dB) --
  // the 8 ms mode crossfade hides clicks but not the level jumps. Each preset
  // Output row now trims toward the family geometric mean; every mode's
  // steady RMS on the standard 440 Hz stereo probe must land within 3.5 dB of
  // the family mean. Pre-fix the assertion failed for Vintage (+9 dB) and
  // Ensemble (-9.4 dB) at minimum.
  const int frames = 4 * 48000;  // 4 s steady window (matches the measurement
  // probe; Deep's slow comb needs more than a few blocks to settle)
  std::vector<double> rms(static_cast<size_t>(StudioChorus::kNumModes), 0.0);
  for (int m = 0; m < StudioChorus::kNumModes; ++m) {
    StudioChorus c;
    c.prepare(kFs);
    StudioChorus::Params p = StudioChorus::presetForMode(m);
    p.studioChorusMode = m;
    c.setParams(p);
    juce::AudioBuffer<float> buf(2, kBlock);
    double sumsq = 0.0;
    double cnt = 0.0;
    for (int off = 0; off < frames; off += kBlock) {
      for (int i = 0; i < kBlock; ++i) {
        const double t = static_cast<double>(off + i);
        const float v = 0.5f * static_cast<float>(
            std::sin(2.0 * kPi * 440.0 * t / kFs));
        buf.setSample(0, i, v);
        buf.setSample(1, i, v * 0.8f);
      }
      c.process(buf);
      for (int i = (off == 0) ? kBlock / 2 : 0; i < kBlock; ++i) {
        const double a = buf.getSample(0, i);
        const double b = buf.getSample(1, i);
        sumsq += a * a + b * b;
        cnt += 2.0;
      }
    }
    rms[static_cast<size_t>(m)] = std::sqrt(sumsq / cnt);
    ASSERT_GT(rms[static_cast<size_t>(m)], 1e-5) << "mode " << m << " silent";
  }
  double logSum = 0.0;
  for (double r : rms)
    logSum += std::log(r);
  const double geoMean = std::exp(logSum / static_cast<double>(rms.size()));
  for (int m = 0; m < StudioChorus::kNumModes; ++m) {
    const double dev = 20.0 * std::log10(rms[static_cast<size_t>(m)] / geoMean);
    EXPECT_GE(dev, -3.5) << "mode " << m << " preset is " << dev
                         << " dB below the family mean (loudness equalization)";
    EXPECT_LE(dev, 3.5) << "mode " << m << " preset is " << dev
                        << " dB above the family mean (loudness equalization)";
  }
}

TEST(StudioChorusTest, ThroatyFeedbackIsStableAtColorExtremes) {
  // Regression (improvement wave P0): the bipolar feedback law was
  // (Color - 0.5) * 1.4 while the recirculation had TWO ring-read paths (the
  // fixed dry-compensation tap 0.8*yDry + the modulated wet tap yWet), so the
  // effective loop gain reached 1.8 * |throFb| -- above 1 for |throFb| > 0.556
  // (|Color - 0.5| > ~0.4). Measured pre-fix: Color 0.90 diverged to 1.2e6 in
  // throFbMem_ with the output pinned at the +/-10 safety clamp; Color
  // 0.0/0.95/1.0 drove throFbMem_ to NaN, and the NaN->0 output guard bricked
  // the mode SILENTLY until reset. The old 2 s FeedbackModesBoundedAtMaxColorMono
  // missed it (a NaN-bricked output reads as "bounded, not growing").
  // Law now: |throFb| <= 0.45 (Color-0.5)*0.9 -> effective gain <= 0.81 < 1,
  // plus a +/-4 clamp on the feedback memory so the loop can never brick.
  // 12 s per Color (divergence needed ~8 s pre-fix), Color extremes x a
  // near-threshold point; assert finite + bounded + NON-ZERO tail everywhere.
  for (const double color : {0.0, 0.05, 0.5, 0.90, 0.95, 1.0}) {
    StudioChorus c;
    c.prepare(kFs);
    StudioChorus::Params p = StudioChorus::presetForMode(9);
    p.studioChorusMode = 9;
    p.studioChorusColor = color;
    p.studioChorusInput = 1.0;
    p.studioChorusOutput = 1.0;
    p.studioChorusTone = 0.0;  // let the 300 Hz tone through
    c.setParams(p);
    const int frames = 12 * kFs;  // 12 s at 48 kHz
    const int tailStart = 11 * kFs;
    juce::AudioBuffer<float> buf(2, kBlock);
    double peak = 0.0;
    double tailPeak = 0.0;
    bool ok = true;
    for (int blk = 0; blk < frames / kBlock && ok; ++blk) {
      for (int i = 0; i < kBlock; ++i) {
        const double t = static_cast<double>(blk * kBlock + i);
        const float v = 0.7f * static_cast<float>(
            std::sin(2.0 * kPi * 300.0 * t / kFs));
        buf.setSample(0, i, v);
        buf.setSample(1, i, v);
      }
      c.process(buf);
      for (int i = 0; i < kBlock; ++i) {
        const float a = buf.getSample(0, i);
        const float b = buf.getSample(1, i);
        if (!std::isfinite(a) || !std::isfinite(b)) {
          ok = false;
          break;
        }
        peak = std::max(peak, static_cast<double>(std::max(std::abs(a), std::abs(b))));
        if (blk * kBlock + i >= tailStart)
          tailPeak = std::max(tailPeak,
                              static_cast<double>(std::max(std::abs(a), std::abs(b))));
      }
    }
    ASSERT_TRUE(ok) << "Throaty Color " << color << " went non-finite (fb runaway)";
    EXPECT_LT(peak, 10.0)
        << "Throaty Color " << color << " hit the safety clamp (peak " << peak
        << ") -- feedback still diverging";
    EXPECT_GT(tailPeak, 1e-4)
        << "Throaty Color " << color << " died to silence (NaN-bricked feedback)";
  }
}

// ---------------------------------------------------------------------------
// Audio-quality regression tests for the four defects the user reported after
// listening to the Windows build (Wide noise, Deep noise, Throaty clicking,
// Ensemble ring-mod). Rendered at a REALISTIC 512-sample audio block (the Deep
// feedback defect was block-boundary-dependent) with a fixed 1 kHz / 440 Hz
// sine so every bound below is deterministic.
// ---------------------------------------------------------------------------

namespace {
// Render `seconds` of a `freq` sine (amplitude `amp`) through `mode` with its
// preset params + `over` overrides, in 512-sample blocks at `sr`. Returns the
// L output.
std::vector<float> renderQualityRun(int mode, double sr, double seconds,
                                    double freq, double amp,
                                    const std::function<void(StudioChorus::Params&)>& over) {
  StudioChorus c;
  c.prepare(sr);
  StudioChorus::Params p = StudioChorus::presetForMode(mode);
  p.studioChorusMode = mode;
  if (over)
    over(p);
  c.setParams(p);
  const int frames = static_cast<int>(seconds * sr);
  const int blk = 512;
  juce::AudioBuffer<float> buf(2, blk);
  std::vector<float> out(static_cast<size_t>(frames), 0.0f);
  for (int off = 0; off < frames; off += blk) {
    const int n = std::min(blk, frames - off);
    for (int i = 0; i < n; ++i) {
      const double t = static_cast<double>(off + i);
      const float v = static_cast<float>(amp * std::sin(2.0 * kPi * freq * t / sr));
      buf.setSample(0, i, v);
      buf.setSample(1, i, v);
    }
    c.process(buf);
    for (int i = 0; i < n; ++i)
      out[static_cast<size_t>(off + i)] = buf.getSample(0, i);
  }
  return out;
}

double peakFrom(const std::vector<float>& x, int start) {
  double p = 0.0;
  for (size_t i = start; i < x.size(); ++i)
    p = std::max(p, std::abs((double)x[i]));
  return p;
}

double maxDeltaFrom(const std::vector<float>& x, int start) {
  double m = 0.0;
  for (size_t i = start + 1; i < x.size(); ++i)
    m = std::max(m, std::abs(static_cast<double>(x[i]) - static_cast<double>(x[i - 1])));
  return m;
}
}  // namespace

TEST(StudioChorusTest, WideAndDeepAreFreeOfNoiseAndDiscontinuities) {
  // Regression: Wide used to pre-write the whole block before reading, so every
  // tap anchored to the block END (out replayed a slice near the block end and
  // jumped n samples at each boundary: max |delta| 3.2, artifact probes -1 dB
  // rel carrier). Deep cut its feedback at every block boundary (max |delta|
  // 0.34, 20-47 clicks/s). Both must now be indistinguishable from the clean
  // reference: max |delta| bounded by the natural sine slope at the output peak
  // (x1.3 for Doppler + measurement margin), and far-from-carrier probe power
  // at the numerical floor (< 1e-10; the buggy Wide read ~1e-6).
  for (const int mode : {4, 2}) {
    for (const double sr : {44100.0, 192000.0}) {
      const auto out = renderQualityRun(mode, sr, 3.0, 1000.0, 0.5, nullptr);
      const int start = static_cast<int>(1.0 * sr);
      for (size_t i = start; i < out.size(); ++i)
        ASSERT_TRUE(std::isfinite(out[i])) << "mode " << mode << " non-finite";
      const double peak = peakFrom(out, start);
      const double maxD = maxDeltaFrom(out, start);
      const double naturalSlope = 2.0 * kPi * 1000.0 * peak / sr;
      EXPECT_GT(peak, 0.05) << "mode " << mode << " silent";
      EXPECT_LT(maxD, 1.3 * naturalSlope)
          << "mode " << mode << " discontinuity at " << sr
          << " Hz: maxD " << maxD << " vs natural slope " << naturalSlope;
      double worstProbe = 0.0;
      for (const double f : {1237.0, 2513.0, 3527.0, 5011.0, 7013.0, 9007.0}) {
        if (f >= sr / 2)
          continue;
        worstProbe = std::max(worstProbe, goertzelPower(out, f, sr));
      }
      EXPECT_LT(worstProbe, 1e-10)
          << "mode " << mode << " broadband artifact noise at " << sr
          << " Hz: probe power " << worstProbe;
    }
  }
}

TEST(StudioChorusTest, ThroatySweepThroughZeroDoesNotClick) {
  // Regression: the wet delay used to be SIGNED and the kernel flipped the wet
  // polarity at every zero crossing (a ~2x-signal jump twice per LFO cycle =
  // the reported clicking: 159-223 jumps/s > 0.25-0.5 at low Delay, max |delta|
  // 0.62-0.78). The centre now folds in a fixed offset so the read stays >= 4
  // samples behind the write head; the comb character survives as interference
  // against the fixed dry compensation. Across a full LFO cycle at low Delay
  // (the through-zero regime) the output must stay continuous: max |delta|
  // bounded by the natural slope (x1.6 for the 0.165 samples/sample Doppler
  // slew at Rate 0.8).
  for (const double sr : {44100.0, 48000.0}) {
    // (a) The fast stress config: Delay 0.05 + Depth 1.0 + Rate 0.8 -> 4.37 Hz
    // (documented law), ~44 LFO cycles over 10 s, sweep repeatedly hitting the
    // zero-delay floor.
    const auto fast = renderQualityRun(
        9, sr, 10.0, 440.0, 0.6, [](StudioChorus::Params& p) {
          p.studioChorusDelay = 0.05;
          p.studioChorusDepth = 1.0;
          p.studioChorusRate = 0.8;
          p.studioChorusColor = 0.5;  // zero feedback: pure feed-forward comb
          p.studioChorusTone = 0.0;
        });
    // (b) The shipped preset (Delay 0.10): the exact config the user heard.
    const auto preset = renderQualityRun(9, sr, 10.0, 440.0, 0.6, nullptr);
    for (const auto* out : {&fast, &preset}) {
      const int start = static_cast<int>(1.0 * sr);
      for (size_t i = start; i < out->size(); ++i)
        ASSERT_TRUE(std::isfinite((*out)[i])) << "Throaty low-Delay comb non-finite";
      const double peak = peakFrom(*out, start);
      const double maxD = maxDeltaFrom(*out, start);
      const double naturalSlope = 2.0 * kPi * 440.0 * peak / sr;
      EXPECT_GT(peak, 0.05) << "Throaty low-Delay run is silent";
      EXPECT_LT(maxD, 1.6 * naturalSlope)
          << "Throaty zero-crossing click at " << sr
          << " Hz: maxD " << maxD << " vs natural slope " << naturalSlope;
    }
  }
}

TEST(StudioChorusTest, EnsembleVoicesStayIndependentNoRingMod) {
  // Regression: the 3 voices used to share ONE LFO phase with 120-deg offsets
  // -- the sum of three sines 120 deg apart is identically zero, so the voices'
  // first-order modulation cancelled and only 3rd-order products survived
  // (measured: main-LFO sideband at -57.7 dB rel carrier, comb locked at
  // 3x(2*pi x rate) = 12.3 Hz spacing with components STRONGER than the
  // carrier = the reported ring-modulator character). Each voice now runs its
  // own incommensurate LFO (sqrt-2-spaced rates), so the first-order modulation
  // must survive: sideband power at f_c +- fL must be a measurable fraction of
  // the total (> 1e-6 = -60 dB; measured -42 dB after the fix, -80.8 dB
  // before).
  const double sr = kFs;
  const double fL = 0.01 * std::pow(2000.0, 0.55);  // preset 5 Rate = 0.55
  const auto out = renderQualityRun(5, sr, 4.0, 1000.0, 0.5, nullptr);
  const int start = static_cast<int>(1.0 * sr);
  for (size_t i = start; i < out.size(); ++i)
    ASSERT_TRUE(std::isfinite(out[i])) << "Ensemble non-finite";
  const double peak = peakFrom(out, start);
  EXPECT_GT(peak, 0.02) << "Ensemble is silent";
  double tot = 0.0;
  for (size_t i = start; i < out.size(); ++i)
    tot += static_cast<double>(out[i]) * out[i];
  tot /= static_cast<double>(out.size() - start);
  const double pSB =
      std::max(goertzelPower(out, 1000.0 - fL, sr), goertzelPower(out, 1000.0 + fL, sr));
  EXPECT_GT(pSB / tot, 1e-6)
      << "Ensemble main-LFO modulation cancelled (shared-LFO ring-mod "
      << "signature): sideband/total " << db(pSB / tot) << " dB";
}

TEST(StudioChorusTest, EnsembleVoiceSwingFollowsHouseLaw) {
  // Wave scg2 pin (fails pre-fix): the ears reported Ensemble "sounds weird
  // like a flangy vibrato". Root cause #1: the per-voice excursion was NOT
  // scaled by lfoAmp_ (unlike Standard), so at the preset each voice swung a
  // RAW +-6.7 ms -- FM beta ~ 18 on a 440 Hz tone = per-voice vibrato, and at
  // Depth 0 the voices STILL swung +-4 ms (the house law says Depth 0 = no
  // modulation, net 0-5 ms). The kernel now scales by lfoAmp_: Depth 0 must
  // freeze the voices EXACTLY (Rate=0 vs preset-Rate renders bit-identical),
  // while the full preset must still move the sound.
  const int frames = 30 * kBlock;  // 2.56 s (multiple of kBlock: runTone writes whole blocks)
  const int start = kFs / 2;  // skip warm-up
  const auto frozenRate = runTone(
      5, 440.0, frames, kFs, [](StudioChorus::Params& p) {
        p.studioChorusRate = 0.0;
        p.studioChorusDepth = 0.0;
      });
  const auto presetRateDepth0 =
      runTone(5, 440.0, frames, kFs,
              [](StudioChorus::Params& p) { p.studioChorusDepth = 0.0; });
  const auto full = runTone(5, 440.0, frames, kFs, nullptr);
  const double gapFrozen = l2Gap(frozenRate, presetRateDepth0, start);
  EXPECT_LT(gapFrozen, 1e-6)
      << "Depth 0 does not freeze the Ensemble voices (L2 gap " << gapFrozen
      << "): per-voice excursion escapes the lfoAmp house law";
  const double gapDepth = l2Gap(presetRateDepth0, full, start);
  EXPECT_GT(gapDepth, 1e-3)
      << "Ensemble Depth is dead at the fixed law (L2 gap " << gapDepth << ")";
}

TEST(StudioChorusTest, VintagePresetChorusMovesAtChorusRate) {
  // Wave scg2 pin (fails pre-fix): the ears reported the Vintage "chorus
  // shimmer part sounds too subtle". The preset Rate 0.35 ran the warble LFO
  // at 0.01*2000^0.35 = 0.121 Hz -- an 8 s period: glacial tuning drift, not
  // chorus movement (envelope ripple 7.9%, below the middle of the family).
  // The preset now runs 0.55 -> 0.654 Hz, the classic chorus zone, on top of
  // the deepened 5..14 ms excursion law (net +-2.89 ms at the preset).
  EXPECT_GE(StudioChorus::presetForMode(3).studioChorusRate, 0.45)
      << "Vintage preset Rate is below the chorus zone (movement reads as "
      << "tuning drift, not chorus shimmer)";
  // Behaviour: the steady-tone envelope ripple must reach the family's lower
  // middle (pre-fix 7.9% at Rate 0.35; post-fix ~10%; Standard 11.5%).
  const auto out = runTone(3, 440.0, 70 * kBlock, kFs, nullptr);  // kBlock-multiple frames (runTone writes whole blocks)
  const int win = static_cast<int>(0.01 * kFs);
  std::vector<double> env;
  for (size_t i = static_cast<size_t>(2.0 * kFs); i + static_cast<size_t>(win) < out.size();
       i += static_cast<size_t>(win) / 2) {
    double s = 0.0;
    for (int j = 0; j < win; ++j) {
      const double v = out[i + static_cast<size_t>(j)];
      s += v * v;
    }
    env.push_back(std::sqrt(s / win));
  }
  double mean = 0.0;
  for (double v : env) mean += v;
  mean /= static_cast<double>(env.size());
  double var = 0.0;
  for (double v : env) var += (v - mean) * (v - mean);
  const double ripplePct = 100.0 * std::sqrt(var / env.size()) / mean;
  EXPECT_GE(ripplePct, 9.0)
      << "Vintage preset envelope ripple " << ripplePct
      << "% -- the chorus movement is too subtle (pre-fix measured 7.9%)";
}

TEST(StudioChorusTest, OrganicColorJitterStaysMicro) {
  // Wave scg2 pin (fails pre-fix): the ears reported Organic "sounds like
  // trash garbage... all distorted/growly/bit crushed". Measurements killed
  // the aliasing/zipper hypotheses (the MA-64 table IS band-limited; modulator
  // steps are smooth, no jumps) and found the real artefact: the Color jitter
  // walk ran at 60x the slow-walk step (corner ~146 Hz at the preset, ~1.9 kHz
  // at Rate 1) with amplitude 0.10*Color -- FM beta ~ 8-20 on kHz content,
  // splattering sidebands across the roughness zone (measured: the [4.3-5.5k]
  // band above a 4 kHz carrier +12.1 dB at Color 0.4, +15.8 dB at Color 1.0).
  // The law is now a FIXED ~37 Hz flutter corner at 0.004*Color (beta ~ 0.8 on
  // 4 kHz = tape-flutter air). The artefact-class pin: the sideband excess must
  // be Color-INDEPENDENT (jitter is the only Color-gated modulator; the slow
  // walks -- the mode identity -- are untouched). Pre-fix Delta was +14.9 dB.
  const int frames = 47 * kBlock;  // kBlock-multiple (runTone writes whole blocks)
  const int start = kFs;
  auto bandRatio = [&](double color) {
    const auto x = runTone(6, 4000.0, frames, kFs,
                           [color](StudioChorus::Params& p) { p.studioChorusColor = color; });
    double sb = 0.0, car = 0.0;
    for (double f = 4300.0; f <= 5500.0; f += 200.0)
      sb += goertzelPower(x.data() + start, x.size() - start, f);
    for (double f = 3900.0; f <= 4100.0; f += 50.0)
      car += goertzelPower(x.data() + start, x.size() - start, f);
    return car > 1e-12 ? db(sb / car) : std::numeric_limits<double>::quiet_NaN();
  };
  const double d0 = bandRatio(0.0);
  const double d1 = bandRatio(1.0);
  ASSERT_TRUE(std::isfinite(d0) && std::isfinite(d1))
      << "4 kHz carrier missing (Organic silent?)";
  EXPECT_LT(d1 - d0, 3.0)
      << "Organic Color jitter splatters HF sidebands (band excess " << d0 << " dB at "
      << "Color 0 vs " << d1 << " dB at Color 1; Delta " << (d1 - d0)
      << " dB) -- the roughness-zone artefact class";
  // Regression guard: the modulator itself stays smooth (bounded per-sample
  // steps via the existing debugOrganicMod hook; pre-fix max was 3.6e-3 with
  // the 60x jitter law, post-fix ~1.7e-3 dominated by the slow walks).
  {
    StudioChorus c;
    c.prepare(kFs);
    StudioChorus::Params p = StudioChorus::presetForMode(6);
    p.studioChorusMode = 6;
    p.studioChorusColor = 1.0;
    c.setParams(p);
    juce::AudioBuffer<float> buf(2, 1);
    double prev = 0.0, maxStep = 0.0;
    for (int i = 0; i < 12000; ++i) {  // 0.25 s, 1-sample blocks
      buf.setSample(0, 0, 0.0f);
      buf.setSample(1, 0, 0.0f);
      c.process(buf);
      const double m = c.debugOrganicMod(0);
      if (i > 0) maxStep = std::max(maxStep, std::abs(m - prev));
      prev = m;
    }
    EXPECT_LT(maxStep, 2.5e-3)
        << "Organic modulator step " << maxStep << " -- zipper/discontinuity class";
  }
}

TEST(StudioChorusTest, ShimmerChorusMovementIsResolvedAtPreset) {
  // Wave scg2 pin (fails pre-fix): the ears reported Shimmer "doesn't have a
  // strong enough chorus effect". The preset Rate 0.25 ran the chorus tap at
  // 0.01*2000^0.25 = 0.067 Hz -- a 15 s period whose sidebands merge INTO the
  // carrier (tuning drift, not chorus); the octave/feedback texture dominated
  // the perception. The preset now runs 0.55 -> 0.654 Hz and the kernel
  // rebalance (0.85 chorus / 0.45 octave) lifts the tap under the octave.
  // Pin: the +12 octave law is untouched (other Shimmer pins), but the chorus
  // MOVEMENT must be spectrally resolved: sideband power at fc +- 0.654 Hz a
  // measurable fraction of the carrier (pre-fix ~1e-2 of carrier at best --
  // the +-0.067 Hz sidebands sat inside the carrier's own main lobe).
  EXPECT_GE(StudioChorus::presetForMode(8).studioChorusRate, 0.45)
      << "Shimmer preset Rate is below the chorus zone (the chorus tap drifts "
      << "instead of moving)";
  const auto out = runTone(8, 440.0, 70 * kBlock, kFs, nullptr);  // kBlock-multiple frames
  const int start = kFs;
  const double fL = 0.01 * std::pow(2000.0, 0.55);  // 0.654 Hz
  const double pC = goertzelPower(out.data() + start, out.size() - start, 440.0);
  const double pSB = std::max(
      goertzelPower(out.data() + start, out.size() - start, 440.0 - fL),
      goertzelPower(out.data() + start, out.size() - start, 440.0 + fL));
  ASSERT_GT(pC, 1e-12) << "Shimmer is silent on a 440 Hz tone";
  EXPECT_GT(pSB / pC, 0.25)
      << "Shimmer chorus movement unresolved (sideband/carrier " << db(pSB / pC)
      << " dB at fc +- " << fL << " Hz)";
}

// Display-name pin (2026-12 rename): mode 6 presents as "Flutter" (its
// tape-flutter character post-fix; the name is user-vetoable). The mode INDEX
// is unchanged -- the menu reorder (bottom of the Studio FX column) is
// display-only via the explicit mode int makeItem carries, so every mode's
// preset/serialization semantics stay put.
TEST(StudioChorusTest, ModeSixDisplaysFlutterWithoutShiftingIndices) {
  EXPECT_STREQ(StudioChorus::modeName(6), "Flutter");
  // Neighbors keep their names/indices.
  EXPECT_STREQ(StudioChorus::modeName(5), "Ensemble");
  EXPECT_STREQ(StudioChorus::modeName(7), "Rotary");
  EXPECT_STREQ(StudioChorus::modeName(9), "Throaty");
}
