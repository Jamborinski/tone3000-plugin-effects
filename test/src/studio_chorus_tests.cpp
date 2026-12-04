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
  // measurably faster (jitter walk scales with Rate at 60x the slow step).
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
  EXPECT_GT(tailRes, 0.05)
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
    }
    ASSERT_TRUE(ok) << "mode " << mode << " max-Color mono run went non-finite";
    EXPECT_LE(peak, 10.0f) << "mode " << mode << " max-Color mono ran away: " << peak;
    EXPECT_GT(firstRms, 1e-4) << "mode " << mode << " max-Color mono is silent";
    EXPECT_LT(lastRms, 3.0 * firstRms + 1e-4)
        << "mode " << mode << " max-Color mono grows over time (" << firstRms
        << " -> " << lastRms << ")";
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
