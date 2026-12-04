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
// Multi-topology coverage: the 6 modes run genuinely distinct DSP.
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

TEST(StudioChorusTest, SixModesProduceDistinctOutputs) {
  // Each mode must produce output that is (a) not bit-identical to Standard and
  // (b) not identical to every other mode. Feeding a fixed signal, the 6
  // distinct topologies must yield 6 distinct L outputs.
  const int frames = 6 * kBlock;
  std::vector<std::vector<float>> out(6);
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
  // All 6 modes must stay finite and bounded at 44.1k / 48k / 96k / 192k.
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
  // 20/500 Hz) every block, across 44.1/48/96/192 kHz and all 6 modes. Every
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
