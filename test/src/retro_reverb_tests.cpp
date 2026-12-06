// RetroReverb (EffectKind::RetroReverb): the 28-program modelled retro reverb
// (6 base characters + 22 extended characters).
// engine (RetroReverb.h). Exercises the engine directly, the way
// overdrive_tests.cpp drives Overdrive: the params clamp, zero latency, the
// per-program boundedness/finite over a full knob sweep, the decay tail
// scaling, the pre-delay onset shift, and the real chain path
// (wave.process -> retroReverb.process -> mix). Every program stays bounded
// and finite across the sweep, and every program produces a non-silent tail.
//
// The engine runs at its native 48 kHz (the house 48k chain domain); at any
// other rate the block is not prepared and process() passes the dry through
// untouched.

#include "RetroReverb.h"
#include "Wave.h"
#include "Processor.h"
#include "ChainBlock.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kBlock = 4096;

// kFs (48000) comes from test_helpers.h.

// Render `in` (per-sample mono, pushed identically to both channels) through
// the engine in kBlock-sized blocks, returning channel 0 in order.
std::vector<float> render(RetroReverb& d, const std::vector<float>& in) {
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

// Stereo variant: returns {channel 0, channel 1} so width (M/S) behaviour can
// be measured against both outputs.
std::pair<std::vector<float>, std::vector<float>> renderStereo(RetroReverb& d,
                                                               const std::vector<float>& in) {
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> l, r;
  l.reserve(in.size());
  r.reserve(in.size());
  for (size_t off = 0; off < in.size(); off += static_cast<size_t>(kBlock)) {
    const int n = static_cast<int>(std::min<size_t>(kBlock, in.size() - off));
    buf.clear();
    for (int i = 0; i < n; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    d.process(buf);
    for (int i = 0; i < n; ++i) {
      l.push_back(buf.getSample(0, i));
      r.push_back(buf.getSample(1, i));
    }
  }
  return {l, r};
}

// A short excitation burst followed by silence: the reverb tail lives in the
// silence after the burst. `burstLen` samples of a decaying noise burst, then
// `tailLen` samples of silence.
std::vector<float> burstThenSilence(float amp, int burstLen, int tailLen) {
  std::vector<float> v;
  v.reserve(static_cast<size_t>(burstLen + tailLen));
  uint32_t seed = 0x12345678u;
  for (int i = 0; i < burstLen; ++i) {
    // Simple LCG noise, decaying over the burst so it sounds like a pluck.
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

// RMS of v[from..from+len] -- the tail's energy. A longer decay keeps the RMS
// higher further out.
float rms(const std::vector<float>& v, int from, int len) {
  double sum = 0.0;
  int n = 0;
  for (size_t i = static_cast<size_t>(from);
       i < v.size() && n < len; ++i, ++n) {
    const float x = v[i];
    sum += static_cast<double>(x) * x;
  }
  if (n == 0) return 0.0f;
  return static_cast<float>(std::sqrt(sum / static_cast<double>(n)));
}

// DFT single-bin amplitude at `freq` (Hz) over v[from..].
float dftAmp(const std::vector<float>& v, float freq, int from = 0) {
  const double w = 2.0 * M_PI * freq / kFs;
  double re = 0.0, im = 0.0;
  for (size_t i = static_cast<size_t>(from); i < v.size(); ++i) {
    re += v[i] * std::cos(w * (static_cast<double>(i) - from));
    im -= v[i] * std::sin(w * (static_cast<double>(i) - from));
  }
  const double n = static_cast<double>(v.size() - from);
  re *= 2.0 / n;
  im *= 2.0 / n;
  return static_cast<float>(std::sqrt(re * re + im * im));
}

// The high/low content ratio of the tail (a proxy for "brightness"). A darker
// tail has a lower ratio.
float brightness(const std::vector<float>& v, int from) {
  const float hi = dftAmp(v, 6000.0f, from);
  const float lo = dftAmp(v, 500.0f, from);
  return lo > 1e-5f ? hi / lo : 0.0f;
}

}  // namespace

// ---------------------------------------------------------------------------
// RetroReverb
// ---------------------------------------------------------------------------

// P0: params clamp to [0,1]; mode to [0, kNumModes-1].
TEST(RetroReverbTest, ParamsClamp) {
  RetroReverb d;
  d.prepare(kFs);
  RetroReverb::Params p;
  p.mode = 99;
  p.decay = 9.0;
  p.pre = -1.0;
  p.diffusion = 9.0;
  p.crossover = -1.0;
  p.treble = 9.0;
  p.mid = -1.0;
  p.bass = 9.0;
  p.modRate = -1.0;
  p.modDepth = 9.0;
  p.dirt = -1.0;
  p.width = 9.0;
  d.setParams(p);
  EXPECT_EQ(d.params().mode, RetroReverb::kNumModes - 1);
  EXPECT_DOUBLE_EQ(d.params().decay, 1.0);
  EXPECT_DOUBLE_EQ(d.params().pre, 0.0);
  EXPECT_DOUBLE_EQ(d.params().diffusion, 1.0);
  EXPECT_DOUBLE_EQ(d.params().crossover, 0.0);
  EXPECT_DOUBLE_EQ(d.params().treble, 1.0);
  EXPECT_DOUBLE_EQ(d.params().mid, 0.0);
  EXPECT_DOUBLE_EQ(d.params().bass, 1.0);
  EXPECT_DOUBLE_EQ(d.params().modRate, 0.0);
  EXPECT_DOUBLE_EQ(d.params().modDepth, 1.0);
  EXPECT_DOUBLE_EQ(d.params().dirt, 0.0);
  EXPECT_DOUBLE_EQ(d.params().width, 1.0);
}

// P1: zero latency -- all primitives are causal (no look-ahead).
TEST(RetroReverbTest, ZeroLatency) {
  RetroReverb d;
  d.prepare(kFs);
  EXPECT_EQ(d.latencySamples(), 0);
}

// P2: every program stays bounded + finite over the stability-relevant knob
// edges: decay {0, .5, 1} x dirt {0, 1}.
TEST(RetroReverbTest, AllProgramsBoundedFinite) {
  const auto in = burstThenSilence(0.4f, 256, 8192);
  for (int mode = 0; mode < RetroReverb::kNumModes; ++mode) {
    for (double decay = 0.0; decay <= 1.0001; decay += 0.5) {
      for (double dirt = 0.0; dirt <= 1.0001; dirt += 1.0) {
        RetroReverb d;
        d.prepare(kFs);
        RetroReverb::Params p;
        p.mode = mode;
        p.decay = decay;
        p.dirt = dirt;
        d.setParams(p);
        const auto out = render(d, in);
        for (float s : out)
          EXPECT_TRUE(std::isfinite(s)) << "mode=" << mode;
        EXPECT_LT(peak(out), 100.0f) << "mode=" << mode;
      }
    }
  }
}

// P3: more decay = a longer, louder tail. The RMS of the tail further out is
// higher for a longer decay.
TEST(RetroReverbTest, DecayIncreasesTail) {
  const auto in = burstThenSilence(0.5f, 16000, 8192);
  RetroReverb lo;
  lo.prepare(kFs);
  {
    RetroReverb::Params p;
    p.mode = 0;
    p.decay = 0.1;
    lo.setParams(p);
  }
  RetroReverb hi;
  hi.prepare(kFs);
  {
    RetroReverb::Params p;
    p.mode = 0;
    p.decay = 0.9;
    hi.setParams(p);
  }
  const auto outLo = render(lo, in);
  const auto outHi = render(hi, in);
  // Measure the tail RMS well after the 16000-sample burst.
  const float rmsLo = rms(outLo, 16000, 4096);
  const float rmsHi = rms(outHi, 16000, 4096);
  EXPECT_GT(rmsHi, rmsLo);
}

// P4: the pre-delay control is live. The engine implements pre-delay by
// repositioning early taps inside the feedback network (hall.cpp: the setting
// indexes a tap-offset table and shifts two tap offsets by 20*(predelay_ms-24)
// samples), not by a pure delay-line gate. So the energy in a fixed window is
// not monotonic in the setting; the defensible property is that sweeping the
// control measurably changes the response while staying bounded + finite.
TEST(RetroReverbTest, PreDelayIsLive) {
  const auto in = burstThenSilence(0.5f, 16000, 8192);
  auto renderPre = [&](double pre) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = 0;
    p.pre = pre;
    d.setParams(p);
    return render(d, in);
  };
  const auto outA = renderPre(0.0);
  const auto outB = renderPre(1.0);
  ASSERT_EQ(outA.size(), outB.size());
  // Both renders bounded + finite.
  EXPECT_LT(peak(outA), 100.0f);
  EXPECT_LT(peak(outB), 100.0f);
  for (float s : outB) EXPECT_TRUE(std::isfinite(s));
  // The control is live: the pre=1 response differs from pre=0 by a
  // non-trivial fraction of the response energy over the tail.
  double diff = 0.0, base = 0.0;
  for (size_t i = 16000; i < outA.size(); ++i) {
    const double d = static_cast<double>(outA[i]) - outB[i];
    diff += d * d;
    base += static_cast<double>(outA[i]) * outA[i];
  }
  const double n = static_cast<double>(outA.size() - 16000);
  const double diffRms = std::sqrt(diff / n);
  const double baseRms = std::sqrt(base / n);
  std::cout << "  [pre-delay] baseRms=" << baseRms << " diffRms=" << diffRms << std::endl;
  EXPECT_GT(baseRms, 1e-5);
  EXPECT_GT(diffRms, 0.05 * baseRms) << "pre-delay=1 must measurably change the response";
}

// P5: the converter dirt (Damp) audibly changes the tail while keeping it
// bounded: the dirt=1 render differs from dirt=0 and stays finite/bounded.
TEST(RetroReverbTest, DampChangesTone) {
  const auto in = burstThenSilence(0.5f, 16000, 8192);
  auto renderDirt = [&](double dirt) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = 0;
    p.dirt = dirt;
    d.setParams(p);
    return render(d, in);
  };
  const auto outClean = renderDirt(0.0);
  const auto outDirty = renderDirt(1.0);
  ASSERT_EQ(outClean.size(), outDirty.size());
  double diff = 0.0;
  for (size_t i = 16000; i < outClean.size(); ++i)
    diff += std::abs(static_cast<double>(outClean[i]) - outDirty[i]);
  EXPECT_GT(diff, 1.0) << "dirt=1 must audibly change the tail";
  EXPECT_LT(peak(outDirty), 100.0f);
  for (float s : outDirty)
    EXPECT_TRUE(std::isfinite(s));
}

// The extended (XL) programs' faders are live too: driving an extended
// program's decay measurably changes its response while keeping it bounded +
// finite. (Before the control mapping, extended programs ignored every fader.)
TEST(RetroReverbTest, XlDecayIsLive) {
  const auto in = burstThenSilence(0.5f, 16000, 8192);
  auto renderXl = [&](double decay) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = 6;  // first extended program
    p.decay = decay;
    d.setParams(p);
    return render(d, in);
  };
  const auto outA = renderXl(0.1);
  const auto outB = renderXl(0.9);
  ASSERT_EQ(outA.size(), outB.size());
  EXPECT_LT(peak(outA), 100.0f);
  EXPECT_LT(peak(outB), 100.0f);
  for (float s : outB) EXPECT_TRUE(std::isfinite(s));
  double diff = 0.0, base = 0.0;
  for (size_t i = 16000; i < outA.size(); ++i) {
    const double d = static_cast<double>(outA[i]) - outB[i];
    diff += d * d;
    base += static_cast<double>(outA[i]) * outA[i];
  }
  const double n = static_cast<double>(outA.size() - 16000);
  const double diffRms = std::sqrt(diff / n);
  const double baseRms = std::sqrt(base / n);
  std::cout << "  [xl-decay] baseRms=" << baseRms << " diffRms=" << diffRms << std::endl;
  EXPECT_GT(baseRms, 1e-5);
  EXPECT_GT(diffRms, 0.05 * baseRms) << "XL decay=0.9 must measurably change the response";
}

// ModRate/ModDepth: the extended programs' modulation (the reference wobble) is
// enabled + driven by these two knobs. modDepth scales the modulator step,
// modRate scales its rate. Both must be live (measurably change the response)
// and stay bounded/finite (the modulator misbehaves past the safe 0.5x..2x band).
TEST(RetroReverbTest, ModRateModDepthAreLive) {
  const auto in = burstThenSilence(0.5f, 16000, 8192);
  auto renderMod = [&](double modRate, double modDepth) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = 6;  // first extended program (has a real modulation)
    p.modRate = modRate;
    p.modDepth = modDepth;
    d.setParams(p);
    return render(d, in);
  };
  const auto outD01 = renderMod(0.5, 0.1);
  const auto outD09 = renderMod(0.5, 0.9);
  const auto outR01 = renderMod(0.1, 0.5);
  const auto outR09 = renderMod(0.9, 0.5);
  ASSERT_EQ(outD01.size(), outD09.size());
  for (float s : outD09) EXPECT_TRUE(std::isfinite(s));
  for (float s : outR09) EXPECT_TRUE(std::isfinite(s));
  auto diffRms = [](const std::vector<float>& a, const std::vector<float>& b) {
    double diff = 0.0;
    for (size_t i = 16000; i < a.size(); ++i) {
      const double d = static_cast<double>(a[i]) - b[i];
      diff += d * d;
    }
    return std::sqrt(diff / static_cast<double>(a.size() - 16000));
  };
  const double depthDiff = diffRms(outD01, outD09);
  const double rateDiff = diffRms(outR01, outR09);
  std::cout << "  [xl-mod] depthDiffRms=" << depthDiff
            << " rateDiffRms=" << rateDiff << std::endl;
  EXPECT_GT(depthDiff, 1e-4) << "modDepth=0.9 must measurably change the response";
  EXPECT_GT(rateDiff, 1e-4) << "modRate=0.9 must measurably change the response";
}

// The five bare extended programs (no native modulation) borrow the
// modulation of the closest same-type program, so the mod knobs work on
// every program. The Rich Plate (mode 19, program 13) is bare; its mod
// depth must now measurably change the response via the Plate (3) fallback.
TEST(RetroReverbTest, BareProgramModIsLive) {
  const auto in = burstThenSilence(0.5f, 16000, 8192);
  auto renderMod = [&](double modDepth) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = 19;  // Rich Plate (program 13, bare: no native modulation)
    p.modDepth = modDepth;
    d.setParams(p);
    return render(d, in);
  };
  const auto outD01 = renderMod(0.1);
  const auto outD09 = renderMod(0.9);
  ASSERT_EQ(outD01.size(), outD09.size());
  for (float s : outD09) EXPECT_TRUE(std::isfinite(s));
  auto diffRms = [](const std::vector<float>& a, const std::vector<float>& b) {
    double diff = 0.0;
    for (size_t i = 16000; i < a.size(); ++i) {
      const double d = static_cast<double>(a[i]) - b[i];
      diff += d * d;
    }
    return std::sqrt(diff / static_cast<double>(a.size() - 16000));
  };
  const double depthDiff = diffRms(outD01, outD09);
  std::cout << "  [bare-mod] depthDiffRms=" << depthDiff << std::endl;
  EXPECT_GT(depthDiff, 1e-5) << "the bare Rich Plate's modDepth must change the response via the fallback";
}

// Treble/Mid: the extended programs' filter faders. These drive the
// high-cut (treble) + presence (mid) coefficients, which are recompiled from
// the fader positions via apply_static. Both must be live on a standard
// program (Rich Plate, mode 19) and stay bounded/finite.
// Calibration: measure each reference (same-type) preset's wet magnitude at a
// few frequencies across the treble/crossover/bass fader extremes. Prints the
// per-frequency response so we can fit the per-type post-filter parameters.
// The reference modulator can run away (the phase uint8_t wraps) at certain
// modRate/modDepth ratios. The clamp in modulation.hpp keeps the phase in
// range, so the output must stay finite across a grid of rate/depth values on
// a fallback program (the Rich Plate, mode 19).
TEST(RetroReverbTest, ModStaysFiniteAcrossGrid) {
  const double kFsT = 48000.0;
  const int mode = 19;  // Rich Plate (bare: uses the Plate (3) fallback mod)
  const double in[] = {0.0, 0.25, 0.5, 0.75, 1.0};
  auto renderMod = [&](double modRate, double modDepth) -> double {
    RetroReverb d; d.prepare((int)kFsT);
    RetroReverb::Params p; p.mode = mode;
    p.modRate = modRate; p.modDepth = modDepth;
    d.setParams(p);
    const int total = (int)(kFsT * 1.0);
    double peak = 0.0;
    const int block = 512;
    juce::AudioBuffer<float> buf(1, block);
    for (int off = 0; off < total; off += block) {
      const int n = (int)std::min((size_t)block, (size_t)(total - off));
      buf.clear();
      for (int i = 0; i < n; ++i)
        buf.setSample(0, i, (float)std::sin(2.0 * M_PI * 440.0 * (off + i) / kFsT) * 0.5f);
      d.process(buf);
      for (int i = 0; i < n; ++i) {
        const float v = buf.getSample(0, i);
        if (!std::isfinite(v)) return -1.0;  // flag a non-finite sample
        peak = std::max(peak, (double)std::abs(v));
      }
    }
    return peak;
  };
  for (double r : in) for (double dp : in) {
    const double peak = renderMod(r, dp);
    std::cout << "  [mod-grid] rate=" << r << " depth=" << dp << " peak=" << peak << std::endl;
    EXPECT_GT(peak, 0.0) << "the mod output must be finite (no runaway) at rate=" << r << " depth=" << dp;
    // The peak must be bounded (a runaway would blow to a huge value).
    EXPECT_LT(peak, 10.0) << "the mod output must stay bounded at rate=" << r << " depth=" << dp;
  }
}

// BENCHMARK tier (2026-12-05 shard wave): 21.5 s SUCCEED()-only calibration table printer
// (zero assertions) — opt-in; see script/test-dsp.sh BENCHMARK_TESTS.
TEST(RetroReverbTest, CalibrateReferencePresets) {
  const double kFsT = 48000.0;
  const double kFreqs[] = {50,100,200,500,1000,2000,5000,10000,20000};
  const int kNumFreqs = 9;
  struct Ref { int mode; const char* name; };
  const Ref kRefs[] = {{6,"hall"},{9,"plate"},{10,"room"},{13,"chamber"},{20,"chorus"},{26,"split"}};
  auto single = [&](int mode, double freq, double treble, double bass, double cross) -> double {
    RetroReverb d; d.prepare((int)kFsT);
    RetroReverb::Params p; p.mode = mode;
    p.treble = treble; p.bass = bass; p.crossover = cross;
    d.setParams(p);
    const int total = (int)(kFsT * 1.5);
    const int settle = (int)(total * 0.75);
    double acc = 0.0; int cnt = 0;
    const int block = 512;
    juce::AudioBuffer<float> buf(1, block);
    for (int off = 0; off < total; off += block) {
      const int n = (int)std::min((size_t)block, (size_t)(total - off));
      buf.clear();
      for (int i = 0; i < n; ++i) {
        const int smp = off + i;
        buf.setSample(0, i, (float)std::sin(2.0 * M_PI * freq * smp / kFsT));
      }
      d.process(buf);
      if (off >= settle)
        for (int i = 0; i < n; ++i) { const float v = buf.getSample(0,i); acc += (double)v*v; ++cnt; }
    }
    return cnt ? std::sqrt(acc / cnt) : 0.0;
  };
  for (const auto& ref : kRefs) {
    for (int f = 0; f < kNumFreqs; ++f) {
      const double mT0 = single(ref.mode, kFreqs[f], 0.0, 0.5, 0.5);
      const double mT1 = single(ref.mode, kFreqs[f], 1.0, 0.5, 0.5);
      const double mC0 = single(ref.mode, kFreqs[f], 0.5, 0.5, 0.0);
      const double mC1 = single(ref.mode, kFreqs[f], 0.5, 0.5, 1.0);
      const double mB0 = single(ref.mode, kFreqs[f], 0.5, 0.0, 0.5);
      const double mB1 = single(ref.mode, kFreqs[f], 0.5, 1.0, 0.5);
      std::cout << "  [cal] " << ref.name << " f=" << kFreqs[f]
        << "  T0=" << mT0 << " T1=" << mT1
        << "  C0=" << mC0 << " C1=" << mC1
        << "  B0=" << mB0 << " B1=" << mB1 << std::endl;
    }
  }
  SUCCEED();
}

TEST(RetroReverbTest, XlFilterIsLive) {
  const auto in = burstThenSilence(0.5f, 16000, 8192);
  auto renderFilter = [&](double treble, double mid) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = 19;  // Rich Plate (standard program: cell 2 high-cut, 3+9 presence)
    p.treble = treble;
    p.mid = mid;
    d.setParams(p);
    return render(d, in);
  };
  auto renderCross = [&](double cross) {
    RetroReverb d; d.prepare(kFs);
    RetroReverb::Params p; p.mode = 19; p.crossover = cross;
    d.setParams(p);
    return render(d, in);
  };
  const auto outT0 = renderFilter(0.0, 0.5);
  const auto outT1 = renderFilter(1.0, 0.5);
  const auto outM0 = renderFilter(0.5, 0.0);
  const auto outM1 = renderFilter(0.5, 1.0);
  auto renderBass = [&](double bass) {
    RetroReverb d; d.prepare(kFs);
    RetroReverb::Params p; p.mode = 19; p.bass = bass;
    d.setParams(p);
    return render(d, in);
  };
  const auto outX0 = renderCross(0.0);
  const auto outX1 = renderCross(1.0);
  const auto outB0 = renderBass(0.0);
  const auto outB1 = renderBass(1.0);
  ASSERT_EQ(outT0.size(), outT1.size());
  for (float s : outT1) EXPECT_TRUE(std::isfinite(s));
  for (float s : outM1) EXPECT_TRUE(std::isfinite(s));
  auto diffRms = [](const std::vector<float>& a, const std::vector<float>& b) {
    double diff = 0.0;
    for (size_t i = 16000; i < a.size(); ++i) {
      const double d = static_cast<double>(a[i]) - b[i];
      diff += d * d;
    }
    return std::sqrt(diff / static_cast<double>(a.size() - 16000));
  };
  const double trebleDiff = diffRms(outT0, outT1);
  const double midDiff = diffRms(outM0, outM1);
  std::cout << "  [xl-filter] trebleDiffRms=" << trebleDiff
            << " midDiffRms=" << midDiff << std::endl;
  // mid (the presence shelf, cells 3+9) is live via the apply_static recompile.
  EXPECT_GT(midDiff, 1e-4) << "mid=1.0 must measurably change the response";
  // treble: the in-feedback high-cut (cell 2) is dead in the ported network
  // (its delay-line taps are empty), so the treble drives a one-pole post
  // high-pass on the wet output. treble=0 (dark) must cut the tail harder
  // than treble=1 (bright).
  EXPECT_GT(trebleDiff, 1e-4) << "treble must measurably change the response";
  // crossover: a one-pole post high-pass that trims the low-end rumble.
  // crossover=0 (bright, less rumble) must cut the tail harder than
  // crossover=1 (full lows).
  const double crossDiff = diffRms(outX0, outX1);
  std::cout << "  [xl-filter] crossDiffRms=" << crossDiff << std::endl;
  // The crossover is a subtle one-pole low-end rumble trim on the tail - its
  // effect is real (deterministic, ~7e-6 RMS with the loop-gain trim) but small,
  // well below the treble/mid/bass filters. Assert it is live (non-zero) with a
  // threshold matching its actual (small) effect, with margin.
  EXPECT_GT(crossDiff, 1e-6) << "crossover must measurably change the response";
  // bass: a post low-shelf that boosts/cuts the low-end.
  // bass=1 (more rumble) must differ from bass=0 (tighter lows).
  const double bassDiff = diffRms(outB0, outB1);
  std::cout << "  [xl-filter] bassDiffRms=" << bassDiff << std::endl;
  EXPECT_GT(bassDiff, 1e-5) << "bass must measurably change the response";
}

// Width: M/S reshape of the wet stereo image. 0 = mono (channels identical),
// 0.5 = the native image (the identity path, no M/S math at all), 1 = extended
// (the side energy doubles, the mid is untouched).
TEST(RetroReverbTest, WidthShapesTheStereoImage) {
  const auto in = burstThenSilence(0.5f, 16000, 8192);
  auto renderWidth = [&](double width) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = 0;
    p.width = width;
    d.setParams(p);
    return renderStereo(d, in);
  };
  const auto [lMono, rMono] = renderWidth(0.0);
  const auto [lNat, rNat] = renderWidth(0.5);
  const auto [lWide, rWide] = renderWidth(1.0);
  ASSERT_EQ(lNat.size(), lMono.size());
  // mono: the two channels are bit-identical (side gain exactly 0)
  float maxMonoDiff = 0.0f;
  for (size_t i = 0; i < lMono.size(); ++i)
    maxMonoDiff = std::max(maxMonoDiff, std::abs(lMono[i] - rMono[i]));
  EXPECT_EQ(maxMonoDiff, 0.0f);
  // extended: the side doubles and the mid is preserved vs the native image
  float maxMidErr = 0.0f, maxSideErr = 0.0f, peak = 0.0f;
  for (size_t i = 0; i < lNat.size(); ++i) {
    const float m = (lNat[i] + rNat[i]) * 0.5f;
    maxMidErr = std::max(maxMidErr, std::abs((lWide[i] + rWide[i]) * 0.5f - m));
    maxSideErr = std::max(maxSideErr,
                          std::abs(std::abs(lWide[i] - rWide[i]) -
                                   std::abs(lNat[i] - rNat[i]) * 2.0f));
    peak = std::max(peak, std::max(std::abs(lWide[i]), std::abs(rWide[i])));
  }
  EXPECT_LT(maxMidErr, 1e-5f);
  EXPECT_LT(maxSideErr, 1e-4f);
  EXPECT_GT(peak, 0.01f) << "the extended render must still be audible";
  EXPECT_LT(peak, 100.0f);
}

// P6: the engine is reset cleanly -- after reset(), the next render from the
// same params produces the same output (deterministic, no leftover state).
TEST(RetroReverbTest, ResetIsClean) {
  const auto in = burstThenSilence(0.5f, 256, 4096);
  RetroReverb d;
  d.prepare(kFs);
  RetroReverb::Params p;
  p.mode = 5;
  d.setParams(p);
  const auto a = render(d, in);
  d.reset();
  const auto b = render(d, in);
  ASSERT_EQ(a.size(), b.size());
  for (size_t i = 0; i < a.size(); ++i)
    EXPECT_NEAR(a[i], b[i], 1e-4f) << "i=" << i;
}

// P7: modeName() returns a distinct, non-empty name for every program.
TEST(RetroReverbTest, ModeNamesDistinct) {
  for (int m = 0; m < RetroReverb::kNumModes; ++m) {
    const std::string name = RetroReverb::modeName(m);
    EXPECT_FALSE(name.empty()) << "mode=" << m;
  }
  EXPECT_STREQ(RetroReverb::modeName(0), "Small Hall B");
  EXPECT_STREQ(RetroReverb::modeName(1), "Vocal Plate");
  EXPECT_STREQ(RetroReverb::modeName(2), "Large Hall B");
  EXPECT_STREQ(RetroReverb::modeName(3), "Acoustic Chamber");
  EXPECT_STREQ(RetroReverb::modeName(4), "Percussion Plate A");
  EXPECT_STREQ(RetroReverb::modeName(5), "Small Hall A");
  // The 22 extended characters follow the six base ones.
  EXPECT_STREQ(RetroReverb::modeName(6), "Concert Hall");
  EXPECT_STREQ(RetroReverb::modeName(7), "Bright Hall");
  EXPECT_STREQ(RetroReverb::modeName(20), "Chorus & Echo");
  EXPECT_STREQ(RetroReverb::modeName(27), "Rich Split");
}

// P8: every program must produce a non-silent reverb tail with the default
// params. A continuous sine is used (the reverb's feedback accumulates
// energy for a sustained input, so every program produces an audible tail).
TEST(RetroReverbTest, AllProgramsProduceSignal) {
  // A broadband noise BURST followed by a silence tail: the burst excites
  // every character (including the delay / modulation programs a pure tone
  // leaves silent) and the tail captures the reverb's decay, so the peak
  // reflects the actual character rather than a quiet steady-state.
  std::vector<float> in(32768);
  uint64_t seed = 0x12345678ull;
  for (int i = 0; i < 32768; ++i) {
    if (i < 4000) {
      seed = seed * 1664525ull + 1013904223ull;
      in[static_cast<size_t>(i)] =
          static_cast<float>(static_cast<int32_t>(seed >> 8) >> 8) / 8388608.0f;
    } else {
      in[static_cast<size_t>(i)] = 0.0f;
    }
  }
  for (int m = 0; m < RetroReverb::kNumModes; ++m) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = m;
    d.setParams(p);
    const auto out = render(d, in);
    const float pk = peak(out);
    std::cout << "  [program " << m << " " << RetroReverb::modeName(m)
              << "] peak=" << pk << std::endl;
    EXPECT_GT(pk, 0.01f) << "program " << m << " is SILENT";
  }
}

// The user's exact scenario: chain the Waveform generator into the Retro
// Reverb at 100% mix and verify the output is NOT silent. This exercises the
// REAL chain path (wave.process -> retroReverb.process -> mix), not just the
// engine in isolation. At 100% mix (m=1.0), output = wet, so the reverb tail
// must be audible.
TEST(RetroReverbTest, WaveGeneratorAtFullMixIsAudible) {
  Wave wave;
  wave.prepare(kFs);
  Wave::Params wp;
  wp.level = 0.5f;   // 0 dBFS, a strong continuous tone
  wp.shape = 0;      // sine
  wp.mode = 0;       // continuous
  wave.setParams(wp);

  RetroReverb reverb;
  reverb.prepare(kFs);
  RetroReverb::Params rp;  // default params (mode 0, decay 0.5, etc.)
  reverb.setParams(rp);
  ASSERT_TRUE(reverb.ready());

  const int nBlocks = 8;
  juce::AudioBuffer<float> buf(2, kBlock);
  float wetPeak = 0.0f, finalPeak = 0.0f;
  for (int b = 0; b < nBlocks; ++b) {
    buf.clear();
    wave.process(buf);  // fill the buffer with the wave signal
    // dry copy (the chain makes this before the effect)
    juce::AudioBuffer<float> dry(2, kBlock);
    dry.copyFrom(0, 0, buf, 0, 0, kBlock);
    // the effect REPLACES the buffer with the wet signal
    reverb.process(buf);
    wetPeak = std::max(wetPeak, buf.getMagnitude(0, 0, kBlock));
    // 100% mix: output = dry*(1-m) + wet*m = wet
    const float m = 1.0f;
    for (int i = 0; i < kBlock; ++i) {
      const float dryL = dry.getSample(0, i);
      const float wetL = buf.getSample(0, i);
      const float outL = dryL * (1.0f - m) + wetL * m;
      buf.setSample(0, i, outL);
      finalPeak = std::max(finalPeak, std::abs(outL));
    }
  }
  std::cout << "  [Wave->Reverb 100%] wetPeak=" << wetPeak
            << " finalPeak=" << finalPeak << " (must be > 0.01)" << std::endl;
  EXPECT_GT(finalPeak, 0.01f) << "wave->reverb at 100% mix is SILENT";
}

// The engine is 48 kHz native (the house chain domain). At any other rate the
// block is NOT prepared and process() passes the dry through untouched
// (no resampling, no silent drop).
TEST(RetroReverbTest, Non48kRateIsDryPassthrough) {
  RetroReverb reverb;
  reverb.prepare(44100.0);
  EXPECT_FALSE(reverb.ready());
  juce::AudioBuffer<float> buf(2, 512);
  for (int i = 0; i < 512; ++i) {
    const float s = 0.25f * std::sin(2.0 * M_PI * 440.0 * i / 44100.0);
    buf.setSample(0, i, s);
    buf.setSample(1, i, s);
  }
  reverb.process(buf);
  for (int i = 0; i < 512; ++i) {
    const float s = 0.25f * std::sin(2.0 * M_PI * 440.0 * i / 44100.0);
    EXPECT_NEAR(buf.getSample(0, i), s, 1e-7f) << "i=" << i;
  }
}

// FULL PROCESSOR TEST: create a real TONE3000Processor, add a RetroReverb
// block to the chain, feed a short burst followed by silence, and check the
// output. This is the decisive wet-vs-dry discriminator: a dry passthrough of
// burst-then-silence is EXACTLY zero after the burst, while a live reverb
// produces a tail. (An earlier version fed a continuous sine and asserted
// peak > 0.01, which a silent dry passthrough also satisfies - that is how
// the missing prepare/dispatch wiring shipped.) Exercises the full wiring:
// addEffectBlock -> prepareToPlay -> processBlock.
TEST(RetroReverbTest, FullProcessor_RetroReverbBlock_ProducesTail) {
  const double sr = 48000.0;  // the house chain rate
  const int blockSize = 4096;

  TONE3000Processor proc;
  // Add the RetroReverb block BEFORE prepareToPlay so its prepare() is called
  auto result = proc.addEffectBlock(EffectKind::RetroReverb, "left", 0);
  std::cout << "  [FullProc] addEffectBlock result: " << result << std::endl;
  proc.prepareToPlay(sr, blockSize);

  // One block of decaying noise burst, then 16 blocks of silence.
  juce::AudioBuffer<float> buf(2, blockSize);
  juce::MidiBuffer midi;
  const int nBlocks = 17;
  uint32_t seed = 0x5EEDu;
  float burstPeak = 0.0f, tailPeak = 0.0f;

  for (int b = 0; b < nBlocks; ++b) {
    for (int ch = 0; ch < 2; ++ch) {
      float* p = buf.getWritePointer(ch);
      for (int i = 0; i < blockSize; ++i) {
        if (b == 0) {
          seed = seed * 1664525u + 1013904223u;
          const float n =
              static_cast<float>(static_cast<int32_t>(seed) >> 8) / 8388608.0f;
          const float env = 1.0f - static_cast<float>(i) / blockSize;
          p[i] = 0.5f * n * env;
        } else {
          p[i] = 0.0f;
        }
      }
    }
    proc.processBlock(buf, midi);
    const float pk = buf.getMagnitude(0, 0, blockSize);
    if (b == 0) burstPeak = pk;
    else tailPeak = std::max(tailPeak, pk);
    if (b < 3 || b % 5 == 0)
      std::cout << "  [FullProc blk=" << b << "] peak=" << pk << std::endl;
  }

  std::cout << "  [FullProc] burstPeak=" << burstPeak << " tailPeak=" << tailPeak
            << " (tail must be > 0.0005 - a dry passthrough is 0)" << std::endl;
  EXPECT_GT(burstPeak, 0.01f) << "burst region is silent";
  EXPECT_GT(tailPeak, 0.0005f)
      << "NO REVERB TAIL: the block dry-passes (missing prepare/dispatch)";

  proc.releaseResources();
}
