// OceanReverb (EffectKind::OceanReverb): a wide FDN reverb cloned from the
// open-source "Aquaton" FDN reverb (aquanode-plugins) -- input allpass
// diffusion -> 16 delay lines mixed through a signed orthonormal Hadamard
// matrix -> per-line [LFO-modulated delay + allpass tank + 2-pole LP + 1-pole
// HP + tanh soft-clip] -> bloom-weighted even/odd line panning + M/S width.
//
// Exercises the engine directly, the way spring_reverb_effect_tests.cpp drives
// SpringReverb: the params clamp, zero latency, the derived per-block
// constants, boundedness/finite over a full knob sweep, the tail
// audibility (ui-wiring NEW-KNOB GATE: a block with a tail must produce a
// wash peak measurably above the noise floor at its max settings), and the
// OceanReverb audit-wave-A regression gates (loop-gain cap, 48 kHz rate
// scaling, M/S width landmarks, bloom decorrelation, NaN recovery,
// same-rate re-prepare preservation, determinism).
//
// The engine runs at its native 48 kHz (the house 48k chain domain); at any
// other rate the block is not prepared and process() passes the dry through
// untouched.

#include "OceanReverb.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <utility>
#include <vector>

namespace {

constexpr int kBlock = 4096;

// Render `in` (per-sample mono, pushed identically to both channels) through
// the engine in kBlock-sized blocks, returning channel 0 in order. The engine
// replaces the buffer with the WET FDN sum, so this is the tail signal.
std::vector<float> render(OceanReverb& d, const std::vector<float>& in) {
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

// A decaying noise burst (a "pluck") followed by `tailLen` samples of silence.
// The FDN wash lives in the tail.
std::vector<float> burstThenSilence(float amp, int burstLen, int tailLen) {
  std::vector<float> v;
  v.reserve(static_cast<size_t>(burstLen + tailLen));
  uint32_t seed = 0x87654321u;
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

// RMS of v[from..from+len] -- the tail's energy.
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

}  // namespace

// ---------------------------------------------------------------------------
// OceanReverb
// ---------------------------------------------------------------------------

// P0: every stored param clamps to [0,1].
TEST(OceanReverbTest, ParamsClamp) {
  OceanReverb d;
  d.prepare(kFs);
  OceanReverb::Params p;
  p.size = 9.0;
  p.feedback = -1.0;
  p.damping = 9.0;
  p.loCut = -1.0;
  p.preDiffuse = 9.0;
  p.tankDiffuse = -1.0;
  p.modRate = 9.0;
  p.modDepth = -1.0;
  p.spread = 9.0;
  p.bloom = -1.0;
  d.setParams(p);

  const OceanReverb::Params& q = d.params();
  EXPECT_DOUBLE_EQ(q.size, 1.0);
  EXPECT_DOUBLE_EQ(q.feedback, 0.0);
  EXPECT_DOUBLE_EQ(q.damping, 1.0);
  EXPECT_DOUBLE_EQ(q.loCut, 0.0);
  EXPECT_DOUBLE_EQ(q.preDiffuse, 1.0);
  EXPECT_DOUBLE_EQ(q.tankDiffuse, 0.0);
  EXPECT_DOUBLE_EQ(q.modRate, 1.0);
  EXPECT_DOUBLE_EQ(q.modDepth, 0.0);
  EXPECT_DOUBLE_EQ(q.spread, 1.0);
  EXPECT_DOUBLE_EQ(q.bloom, 0.0);
}

// Zero latency: the whole FDN is causal.
TEST(OceanReverbTest, ZeroLatency) {
  OceanReverb d;
  d.prepare(kFs);
  EXPECT_EQ(d.latencySamples(), 0);
}

// The stored 0..1 knobs derive the real units inside setParams.
// GATE RE-RECORDED (audit F2): the old gate asserted feedback=1 derives a
// loop gain > 1.0 (the sqrt(32/16) matrix scale rode on the feedback path ->
// a saturated distortion oscillator above dial ~0.589). The loop-gain cap law
// now hard-caps the derived feedback at kMaxLoopGain for EVERY dial value;
// the sqrt(2) level compensation moved to the output normalisation.
TEST(OceanReverbTest, DerivedConstants) {
  OceanReverb d;
  d.prepare(kFs);

  // size=1 -> kMaxSizeScale (4.0); size=0 -> 0.1 (the documented floor).
  OceanReverb::Params hi;
  hi.size = 1.0;
  d.setParams(hi);
  EXPECT_DOUBLE_EQ(d.derivedSizeScale(), static_cast<double>(OceanReverb::kMaxSizeScale));
  OceanReverb::Params lo;
  lo.size = 0.0;
  d.setParams(lo);
  EXPECT_NEAR(d.derivedSizeScale(), 0.1, 1e-6);  // float-stored scale

  // feedback=1 -> the loop gain sits AT the cap (0.9995), never above; the
  // default dial 0.58 derives 0.58*1.2 = 0.696, below the cap.
  OceanReverb::Params hiFb;
  hiFb.feedback = 1.0;
  d.setParams(hiFb);
  EXPECT_NEAR(d.derivedFeedback(), OceanReverb::kMaxLoopGain, 1e-6);
  EXPECT_LE(d.derivedFeedback(), OceanReverb::kMaxLoopGain + 1e-9);
  OceanReverb::Params defFb;
  defFb.feedback = 0.58;
  d.setParams(defFb);
  EXPECT_NEAR(d.derivedFeedback(), 0.696, 1e-5);
  OceanReverb::Params loFb;
  loFb.feedback = 0.0;
  d.setParams(loFb);
  EXPECT_DOUBLE_EQ(d.derivedFeedback(), 0.0);
}

// P0: every knob, swept alone across its 0..1 range (with the others at the
// same value), keeps the output finite and bounded.
TEST(OceanReverbTest, AllKnobsBoundedFinite) {
  const std::vector<float> in = burstThenSilence(0.8f, 2048, 16384);
  const double grid[7] = {0.0, 0.1, 0.25, 0.5, 0.75, 0.9, 1.0};
  for (double v : grid) {
    OceanReverb d;
    d.prepare(kFs);
    OceanReverb::Params p;
    p.size = v;
    p.feedback = v;
    p.damping = v;
    p.loCut = v;
    p.preDiffuse = v;
    p.tankDiffuse = v;
    p.modRate = v;
    p.modDepth = v;
    p.spread = v;
    p.bloom = v;
    d.setParams(p);
    const std::vector<float> out = render(d, in);
    for (float s : out)
      EXPECT_TRUE(std::isfinite(s)) << "v=" << v;
    // feedback=1 (max) is the only self-oscillation headroom; the tanh
    // soft-clip keeps the sum well inside float range.
    EXPECT_LT(peak(out), 100.0f) << "v=" << v;
  }
}

// NEW-KNOB GATE: an FDN reverb must have a TAIL. Feed a short burst and
// measure the wash in the silence that follows, at the max tail settings
// (feedback=1, size=1, light damping). The wash peak must be well above the
// noise floor.
TEST(OceanReverbTest, TailIsAudible) {
  OceanReverb d;
  d.prepare(kFs);
  OceanReverb::Params p;
  p.feedback = 1.0;
  p.size = 1.0;
  p.damping = 0.0;  // keep the high end alive for a loud wash
  d.setParams(p);

  const std::vector<float> in = burstThenSilence(0.9f, 1024, 32768);
  const std::vector<float> out = render(d, in);
  // The wash lives in the tail (after the 1024-sample burst).
  const float washPeak = peak(out, 1024);
  EXPECT_GT(washPeak, 1e-3) << "the FDN tail must be audibly above the floor";
  EXPECT_LT(washPeak, 100.0f);
}

// Higher feedback = more loop gain = a louder, longer tail.
TEST(OceanReverbTest, FeedbackIncreasesTail) {
  auto renderTailRms = [](double feedback) {
    OceanReverb d;
    d.prepare(kFs);
    OceanReverb::Params p;
    p.feedback = feedback;
    d.setParams(p);
    const std::vector<float> in = burstThenSilence(0.9f, 1024, 32768);
    const std::vector<float> out = render(d, in);
    return rms(out, 4096, 8192);
  };
  const float lo = renderTailRms(0.1);
  const float hi = renderTailRms(1.0);
  EXPECT_GT(hi, lo) << "feedback=1 must keep the tail louder than feedback=0.1";
}

// Larger size = longer base delays = a measurably different (longer, darker)
// response.
TEST(OceanReverbTest, SizeChangesResponse) {
  auto renderForSize = [](double sizeNorm) {
    OceanReverb d;
    d.prepare(kFs);
    OceanReverb::Params p;
    p.size = sizeNorm;
    d.setParams(p);
    const std::vector<float> in = burstThenSilence(0.9f, 1024, 32768);
    return render(d, in);
  };
  const std::vector<float> a = renderForSize(0.0);
  const std::vector<float> b = renderForSize(1.0);
  ASSERT_EQ(a.size(), b.size());
  double diff = 0.0;
  for (size_t i = 0; i < a.size(); ++i)
    diff += std::abs(static_cast<double>(a[i] - b[i]));
  EXPECT_GT(diff, 1e-3) << "size must measurably change the response";
  for (float s : b)
    EXPECT_TRUE(std::isfinite(s));
}

// Modulation (depth + rate) must be live: modDepth=1 changes the response vs
// modDepth=0.
TEST(OceanReverbTest, ModIsLive) {
  auto renderForDepth = [](double depth) {
    OceanReverb d;
    d.prepare(kFs);
    OceanReverb::Params p;
    p.modDepth = depth;
    p.modRate = 0.5;
    d.setParams(p);
    const std::vector<float> in = burstThenSilence(0.9f, 1024, 32768);
    return render(d, in);
  };
  const std::vector<float> a = renderForDepth(0.0);
  const std::vector<float> b = renderForDepth(1.0);
  ASSERT_EQ(a.size(), b.size());
  double diff = 0.0;
  for (size_t i = 0; i < a.size(); ++i)
    diff += std::abs(static_cast<double>(a[i] - b[i]));
  EXPECT_GT(diff, 1e-4) << "modDepth=1 must measurably change the response";
  for (float s : b)
    EXPECT_TRUE(std::isfinite(s));
}

// A fresh engine must process a full-scale block without NaN/inf.
TEST(OceanReverbTest, FullScaleBlockIsFinite) {
  OceanReverb d;
  d.prepare(kFs);
  d.setParams(OceanReverb::Params{});
  juce::AudioBuffer<float> buf(2, kBlock);
  for (int i = 0; i < kBlock; ++i) {
    buf.setSample(0, i, 0.9f);
    buf.setSample(1, i, -0.9f);
  }
  d.process(buf);
  for (int ch = 0; ch < 2; ++ch)
    for (int i = 0; i < kBlock; ++i)
      EXPECT_TRUE(std::isfinite(buf.getSample(ch, i)));
}

// ---------------------------------------------------------------------------
// Audit-wave-A regression tests (OceanReverb treatment, same wave Spring got)
// ---------------------------------------------------------------------------

// F2 (loop-gain cap law): the derived feedback is <= kMaxLoopGain for EVERY
// dial value, and a max-feedback render stays bounded (the old engine's
// sqrt(32/16) matrix scale pushed the loop to 1.413 -> a saturated
// distortion oscillator above dial ~0.589).
TEST(OceanReverbTest, LoopGainCappedForEveryDial) {
  const double grid[] = {0.0, 0.1, 0.25, 0.49, 0.58, 0.589, 0.6, 0.75, 0.9, 1.0};
  for (double v : grid) {
    OceanReverb d;
    d.prepare(kFs);
    OceanReverb::Params p;
    p.feedback = v;
    d.setParams(p);
    EXPECT_LE(d.derivedFeedback(), OceanReverb::kMaxLoopGain + 1e-9)
        << "dial=" << v;
    EXPECT_GE(d.derivedFeedback(), 0.0) << "dial=" << v;
  }

  // Bounded oscillation at the worst case: feedback=1, size=1, no damping --
  // a long render must stay finite and well inside float range (the tanh
  // soft-clip + the 0.9995 cap bound it; the sweep gate uses < 100).
  OceanReverb d;
  d.prepare(kFs);
  OceanReverb::Params p;
  p.feedback = 1.0;
  p.size = 1.0;
  p.damping = 0.0;
  d.setParams(p);
  const std::vector<float> in = burstThenSilence(0.9f, 1024, 48000);
  const std::vector<float> out = render(d, in);
  for (float s : out)
    EXPECT_TRUE(std::isfinite(s));
  EXPECT_LT(peak(out), 100.0f);
}

// F3 (48 kHz scaling law): the same Size knob at 48k and 96k must produce an
// EQUAL-DURATION (not equal-sample-count) tail. The base-delay table, the mod
// depth and the delay-line capacity are specified at 48 kHz and scaled by
// rate/48000; with unscaled constants the 96k tail would last the same SAMPLE
// COUNT (double the seconds) -- this test fails on that regression.
TEST(OceanReverbTest, RateScalingEqualDuration) {
  auto tailEndSec = [](double sr) -> double {
    OceanReverb d;
    d.prepare(sr);
    OceanReverb::Params p;
    p.size = 0.7;
    p.feedback = 0.5;  // loop 0.6: a clearly decaying tail
    p.damping = 0.3;
    d.setParams(p);
    // Equal-DURATION stimulus at both rates (20 ms burst, 1 s total).
    const int burstLen = static_cast<int>(sr * 0.02);
    const int total = static_cast<int>(sr);
    const std::vector<float> in =
        burstThenSilence(0.9f, burstLen, total - burstLen);
    const std::vector<float> out = render(d, in);
    // Windowed RMS envelope over the tail; the end is the last window above
    // 1% of the peak wash level.
    constexpr int kWin = 2048;
    std::vector<float> env;
    for (int s0 = burstLen; s0 + kWin <= static_cast<int>(out.size()); s0 += kWin)
      env.push_back(rms(out, s0, kWin));
    // ASSERT_* would need a bare `return;` on failure (void); in a value-
    // returning lambda use ADD_FAILURE + a sentinel instead.
    if (env.empty()) {
      ADD_FAILURE() << "sr=" << sr << " no tail windows";
      return -1.0;
    }
    const float peakEnv = *std::max_element(env.begin(), env.end());
    if (!(peakEnv > 1e-4f)) {
      ADD_FAILURE() << "sr=" << sr << " the tail must be audible";
      return -1.0;
    }
    const float thr = peakEnv * 0.01f;
    int last = -1;
    for (int i = 0; i < static_cast<int>(env.size()); ++i)
      if (env[i] > thr)
        last = i;
    if (last < 0) {
      ADD_FAILURE() << "sr=" << sr << " tail never crosses the threshold";
      return -1.0;
    }
    return (static_cast<double>(burstLen) + static_cast<double>(last) * kWin) /
           sr;
  };
  const double t48 = tailEndSec(48000.0);
  const double t96 = tailEndSec(96000.0);
  ASSERT_GT(t48, 0.0);
  ASSERT_GT(t96, 0.0);
  EXPECT_GT(t48, 0.05) << "sanity: the 48k tail must last";
  EXPECT_NEAR(t96, t48, 0.25 * t48)
      << "the 96k tail must last the same TIME as the 48k tail (equal-duration, "
      << "not equal-sample-count)";
}

// F4 (M/S width landmark law): spread is the M/S WIDTH knob with Spring's
// tapered piecewise law -- g = 2w below unity (w <= 0.5), g = 1 + (w - 0.5)
// above. Landmarks: 0 = mono (L == R), 0.5 = unity (bit-transparent, the
// reshape is skipped), 1 = extended (g = 1.5). The FDN drive does not depend
// on spread, so every run shares the same pre-reshape wet; the runs must be
// the exact M/S transforms of the unity run. Bloom is pinned at its default
// so the wet carries side energy (the old spread*bloom product law made the
// default output mono and left spread inert).
TEST(OceanReverbTest, WidthIsMSReshape) {
  auto renderStereo = [](double spread) {
    OceanReverb d;
    d.prepare(kFs);
    OceanReverb::Params p;
    p.spread = spread;  // bloom stays at the 0.5 default
    d.setParams(p);
    const std::vector<float> in = burstThenSilence(0.9f, 1024, 16384);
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
    return std::make_pair(l, r);
  };

  const auto unity = renderStereo(0.5);
  const auto mono = renderStereo(0.0);
  const auto quarter = renderStereo(0.25);
  const auto wide = renderStereo(1.0);
  ASSERT_EQ(unity.first.size(), mono.first.size());
  ASSERT_EQ(unity.first.size(), quarter.first.size());
  ASSERT_EQ(unity.first.size(), wide.first.size());
  // The unity run must actually carry side energy, or the landmarks below are
  // vacuous (this is what the old spread*bloom=0 default broke).
  float sidePeak = 0.0f;
  for (size_t i = 0; i < unity.first.size(); ++i)
    sidePeak = std::max(sidePeak, std::abs(unity.first[i] - unity.second[i]));
  EXPECT_GT(sidePeak, 1e-3f) << "the default-bloom wet must be stereo";
  for (size_t i = 0; i < unity.first.size(); ++i) {
    const float l0 = unity.first[i], r0 = unity.second[i];
    const float mid = 0.5f * (l0 + r0);
    const float side = 0.5f * (l0 - r0);
    // spread=0 -> g=0: mono (L == R == mid), bit-exact.
    EXPECT_FLOAT_EQ(mono.first[i], mid) << "mono L i=" << i;
    EXPECT_FLOAT_EQ(mono.second[i], mid) << "mono R i=" << i;
    // spread=0.25 -> g=0.5: the side is halved (pins the lower piecewise leg).
    EXPECT_NEAR(quarter.first[i], mid + 0.5f * side, 1e-5f) << "quarter L i=" << i;
    EXPECT_NEAR(quarter.second[i], mid - 0.5f * side, 1e-5f) << "quarter R i=" << i;
    // spread=1 -> g=1.5 (NOT the old inert law): L = M + 1.5*S.
    EXPECT_NEAR(wide.first[i], mid + 1.5f * side, 1e-5f) << "wide L i=" << i;
    EXPECT_NEAR(wide.second[i], mid - 1.5f * side, 1e-5f) << "wide R i=" << i;
  }
}

// F4 (bloom law): bloom is an INDEPENDENT decorrelation amount -- it scales
// the even/odd line parity panning and is NOT multiplied with spread. At
// bloom=0 the wet is mono (L == R); at bloom=1 the parity pan splits the
// lines hard and the wet is strongly stereo; at the DEFAULTS (spread 0.5,
// bloom 0.5) the output is live stereo (the old spread*bloom=0.3*0=0 default
// rendered mono).
TEST(OceanReverbTest, BloomIsLiveDecorrelation) {
  auto renderStereo = [](double bloom) {
    OceanReverb d;
    d.prepare(kFs);
    OceanReverb::Params p;
    p.bloom = bloom;  // spread stays at the 0.5 unity default
    d.setParams(p);
    const std::vector<float> in = burstThenSilence(0.9f, 1024, 16384);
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
    return std::make_pair(l, r);
  };

  const auto zero = renderStereo(0.0);
  const auto full = renderStereo(1.0);
  const auto def = renderStereo(0.5);
  ASSERT_EQ(zero.first.size(), full.first.size());
  ASSERT_EQ(zero.first.size(), def.first.size());
  for (size_t i = 0; i < zero.first.size(); ++i) {
    // bloom=0: parity pan collapses -> the wet is mono (L == R), bit-exact.
    EXPECT_FLOAT_EQ(zero.first[i], zero.second[i]) << "i=" << i;
    // bloom=1: hard parity split -> the channels must differ once the wet is
    // audible. Before the shortest line delay (~1013 samples) plus the
    // second-shortest parity partner, BOTH sides are still exactly the
    // silent tail (the per-line outputs have not arrived yet), so the
    // bit-exact check only applies from 8192 on; the aggregate side-energy
    // checks below cover the whole render.
    if (i >= 8192)
      EXPECT_GT(std::abs(full.first[i] - full.second[i]), 1e-9f) << "i=" << i;
  }
  float zeroSide = 0.0f, fullSide = 0.0f, defSide = 0.0f;
  for (size_t i = 0; i < zero.first.size(); ++i) {
    zeroSide = std::max(zeroSide, std::abs(zero.first[i] - zero.second[i]));
    fullSide = std::max(fullSide, std::abs(full.first[i] - full.second[i]));
    defSide = std::max(defSide, std::abs(def.first[i] - def.second[i]));
  }
  EXPECT_LT(zeroSide, 1e-6f) << "bloom=0 must be mono";
  EXPECT_GT(fullSide, 10.0f * zeroSide) << "bloom=1 must be far wider than bloom=0";
  EXPECT_GT(defSide, 1e-3f) << "the default bloom (0.5) must render live stereo";
}

// F1 (NaN-recovery law): a non-finite host sample must not poison the FDN
// feedback loop permanently -- the engine gate treats it as silence, the line
// guard clears the signal state, and the output recovers to finite and stays
// responsive.
TEST(OceanReverbTest, NonFiniteInputRecovers) {
  OceanReverb d;
  d.prepare(kFs);
  d.setParams(OceanReverb::Params{});
  std::vector<float> in = burstThenSilence(0.9f, 512, 8192);
  in[2000] = std::numeric_limits<float>::quiet_NaN();
  in[2500] = std::numeric_limits<float>::infinity();
  in[2600] = -std::numeric_limits<float>::infinity();
  const std::vector<float> out = render(d, in);
  for (size_t i = 2700; i < out.size(); ++i)
    EXPECT_TRUE(std::isfinite(out[i])) << "sample " << i
                                       << " must recover after the poison";
  // Recovery is real, not muted: a clean burst afterwards still rings.
  const std::vector<float> in2 = burstThenSilence(0.9f, 512, 16384);
  const std::vector<float> out2 = render(d, in2);
  EXPECT_GT(peak(out2, 512), 1e-3f) << "the FDN must still ring after poison";
  for (float s : out2)
    EXPECT_TRUE(std::isfinite(s));
}

// F7 (same-rate re-prepare preservation): a re-prepare with unchanged rate
// keeps the line contents -- rendering through a mid-stream re-prepare must
// be BIT-IDENTICAL to one continuous render (the oversample-toggle gate).
// A different-rate re-prepare is a full rebuild and must NOT preserve.
TEST(OceanReverbTest, SameRateRepreparePreservesTail) {
  auto renderInBlocks = [](OceanReverb& d, const std::vector<float>& in,
                           int upto, int from = 0) {
    std::vector<float> out;
    out.reserve(static_cast<size_t>(upto - from));
    juce::AudioBuffer<float> buf(2, kBlock);
    for (int off = from; off < upto; off += kBlock) {
      const int n = std::min(kBlock, upto - off);
      buf.clear();
      for (int i = 0; i < n; ++i) {
        const float s = in[static_cast<size_t>(off) + static_cast<size_t>(i)];
        buf.setSample(0, i, s);
        buf.setSample(1, i, s);
      }
      d.process(buf);
      for (int i = 0; i < n; ++i)
        out.push_back(buf.getSample(0, i));
    }
    return out;
  };

  const std::vector<float> in = burstThenSilence(0.9f, 1024, 32768);
  const int split = 8192;

  // Reference: one continuous render.
  OceanReverb ref;
  ref.prepare(kFs);
  ref.setParams(OceanReverb::Params{});
  const std::vector<float> whole = renderInBlocks(ref, in, static_cast<int>(in.size()));

  // Preserved: same-rate re-prepare mid-stream.
  OceanReverb kept;
  kept.prepare(kFs);
  kept.setParams(OceanReverb::Params{});
  const std::vector<float> first = renderInBlocks(kept, in, split);
  kept.prepare(kFs);  // F7: must keep the contents.
  const std::vector<float> rest =
      renderInBlocks(kept, in, static_cast<int>(in.size()), split);
  std::vector<float> stitched = first;
  stitched.insert(stitched.end(), rest.begin(), rest.end());
  ASSERT_EQ(stitched.size(), whole.size());
  for (size_t i = static_cast<size_t>(split); i < whole.size(); ++i)
    EXPECT_FLOAT_EQ(stitched[i], whole[i])
        << "sample " << i << ": the tail must survive a same-rate re-prepare";

  // Not preserved: a different-rate re-prepare is a full rebuild.
  OceanReverb reset;
  reset.prepare(kFs);
  reset.setParams(OceanReverb::Params{});
  renderInBlocks(reset, in, split);
  reset.prepare(96000.0);  // rate change -> rebuild.
  const std::vector<float> restReset =
      renderInBlocks(reset, in, static_cast<int>(in.size()), split);
  double diff = 0.0;
  for (size_t i = 0; i < restReset.size(); ++i)
    diff += std::abs(static_cast<double>(restReset[i] - whole[split + i]));
  EXPECT_GT(diff, 1e-3)
      << "a different-rate re-prepare must reset the lines (full rebuild)";
}

// F11 (determinism gate): the per-stage allpass spread factors are a
// deterministic golden-angle walk -- no Random stream. Two fresh engines with
// identical params must render BIT-IDENTICAL output.
TEST(OceanReverbTest, DeterminismBitIdentical) {
  auto renderOnce = [] {
    OceanReverb d;
    d.prepare(kFs);
    OceanReverb::Params p;
    p.tankDiffuse = 0.7;
    p.preDiffuse = 0.6;
    p.modRate = 0.5;
    d.setParams(p);
    return render(d, burstThenSilence(0.9f, 1024, 16384));
  };
  const std::vector<float> a = renderOnce();
  const std::vector<float> b = renderOnce();
  ASSERT_EQ(a.size(), b.size());
  for (size_t i = 0; i < a.size(); ++i)
    EXPECT_FLOAT_EQ(a[i], b[i]) << "sample " << i
                                << ": identical params must render bit-identically";
}

// Wave D (Spring-gap item a): a step change in Size must GLIDE, not jump.
// Ocean's size smoother is a per-sample SmoothedValue (kSmoothTimeSec 20 ms,
// OceanReverb.cpp smSize) driving the per-sample base-delay rewrite law; an
// UNSMOOTHED size 0->1 step would jump every line's read tap by up to
// (4.0-0.1) x 3061 ~ 12k samples -- an arbitrary wash phase, per-sample delta
// up to the wash amplitude. Mirrors SpringReverbTest.SizeStepIsSmoothed:
// slow 20 Hz sine drive, step mid-render, bound the per-sample delta in the
// glide window against the steady-state delta.
TEST(OceanReverbTest, SizeStepIsSmoothed) {
  OceanReverb d;
  d.prepare(kFs);
  OceanReverb::Params p;
  p.size = 0.0;      // step target: 1.0 (the full 0.1x -> 4x delay scale)
  p.modDepth = 0.0;  // no LFO modulation to confound the bound
  p.modRate = 0.0;
  p.feedback = 0.2;  // gentle tail: the output stays drive-dominated
  p.damping = 0.5;
  d.setParams(p);

  constexpr int kN = 24000;     // 0.5 s
  constexpr int kStep = 12000;  // the step at 0.25 s
  constexpr int kBlk = 1024;
  std::vector<float> out;
  out.reserve(static_cast<size_t>(kN));
  juce::AudioBuffer<float> buf(2, kBlk);
  for (int off = 0; off < kN; off += kBlk) {
    const int len = std::min(kBlk, kN - off);
    buf.clear();
    for (int i = 0; i < len; ++i) {
      const double t = static_cast<double>(off + i);
      const float s =
          0.5f * static_cast<float>(std::sin(2.0 * M_PI * 20.0 * t / kFs));
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    if (off == kStep) {
      OceanReverb::Params p2 = p;
      p2.size = 1.0;
      d.setParams(p2);  // the step (message-thread contract: between blocks)
    }
    d.process(buf);
    for (int i = 0; i < len; ++i)
      out.push_back(buf.getSample(0, i));
  }

  float maxBefore = 0.0f, maxDuring = 0.0f;
  for (int i = 1; i < kN; ++i) {
    const float delta = std::abs(out[static_cast<size_t>(i)] -
                                 out[static_cast<size_t>(i - 1)]);
    if (i < kStep - 4800)
      maxBefore = std::max(maxBefore, delta);   // steady state
    else if (i < kStep + 4800)
      maxDuring = std::max(maxDuring, delta);   // the glide window
  }
  std::cerr << "[ocean-size-step] maxBefore=" << maxBefore
            << " maxDuring=" << maxDuring << std::endl;
  EXPECT_GT(maxBefore, 0.0f);
  EXPECT_LT(maxBefore, 0.02f) << "sanity: the steady-state drive is smooth";
  EXPECT_LT(maxDuring, 0.02f)  // measured glide 0.00286: 7x margin; the
      // unsmoothed ~12k-sample tap jump would delta at the wash amplitude
      << "the Size step must glide, not jump (max per-sample delta in the "
         "glide window)";
}

// Wave D (Spring-gap item b): at the MAX-TAIL settings (feedback=1 at the
// kMaxLoopGain cap, size=1, damping=0) the wash must ring over SECONDS --
// modeled on SpringReverbTest.TapeModeTankRingsForSecondsNotMilliseconds.
// HOUSE LAW (openwiki/systems/spring-reverb.md, reverb-families.md): the
// decay-law guards assert the decay LAW, never a silence floor -- a min-
// decay/short-tail setting is still a reverb, and nothing here asserts
// silence. A click would be gone within milliseconds; the FDN wash at the
// loop-gain cap must still be clearly alive ~1.8 s after the burst, and the
// late/early decay ratio must stay far above a click's collapse-to-zero.
TEST(OceanReverbTest, MaxTailRingsForSeconds) {
  OceanReverb d;
  d.prepare(kFs);
  OceanReverb::Params p;
  p.feedback = 1.0;  // loop gain at the kMaxLoopGain (0.9995) cap
  p.size = 1.0;      // the longest 4x-scaled base delays
  p.damping = 0.0;   // least HF absorption -- the loudest, longest tail
  d.setParams(p);

  // 1024-sample burst + 2 s of silence (the wash lives in the tail).
  const std::vector<float> in = burstThenSilence(0.9f, 1024, 96000);
  const std::vector<float> out = render(d, in);
  const float early = rms(out, 2048, 8192);    // just after the burst
  const float late = rms(out, 88000, 8192);    // ~1.83 s after the burst
  std::cerr << "[ocean-decay-law] early=" << early << " late=" << late
            << " ratio=" << (late / std::max(early, 1e-12f)) << std::endl;
  EXPECT_GT(late, 1e-4f)
      << "sanity: the max-tail wash must still ring at ~1.8 s";
  // Measured 2026-12-12: early=0.0748, late=0.0544 at ~1.83 s (the 0.9995
  // loop cap barely decays), ratio 0.73 -- the 0.25 ratio bound has ~3x
  // margin and a click's collapse-to-zero is orders of magnitude below it.
  EXPECT_GT(late, 0.25f * early)
      << "the tail must decay over seconds like a reverb, not collapse to a "
         "click (late/early RMS ratio)";
}

// Wave D (Spring-gap item c): the damping dial must stay LIVE across its
// range even after wave B's squared-law recentering compressed the lower
// half (damping 0.0-0.4 sound similar). Gate: the late-tail high-band
// content (first-difference RMS -- the standard HF proxy for a one-pole
// per-sample metric) at damping=0 must measurably exceed damping=1, and the
// three-point ordering 0 > 0.5 > 1 must hold. Deterministic engine, fixed
// stimulus, generous margins.
TEST(OceanReverbTest, DampingIsLiveAcrossRange) {
  auto lateHfRms = [](double damping) {
    OceanReverb d;
    d.prepare(kFs);
    OceanReverb::Params p;
    p.feedback = 1.0;  // max tail: the damping difference must survive the loop
    p.size = 1.0;
    p.damping = damping;
    d.setParams(p);
    const std::vector<float> out = render(d, burstThenSilence(0.9f, 1024, 32768));
    // HF proxy: RMS of the first difference over the late tail.
    double sum = 0.0;
    int n = 0;
    for (size_t i = 4096 + 1; i < out.size() && n < 8192; ++i, ++n) {
      const float dv = out[i] - out[i - 1];
      sum += static_cast<double>(dv) * dv;
    }
    return static_cast<float>(std::sqrt(sum / static_cast<double>(n)));
  };
  const float bright = lateHfRms(0.0);
  const float mid = lateHfRms(0.5);
  const float dark = lateHfRms(1.0);
  std::cerr << "[ocean-damping-live] hf(0)=" << bright << " hf(0.5)=" << mid
            << " hf(1)=" << dark << std::endl;
  // Measured 2026-12-12: hf(0)=0.0918, hf(0.5)=0.0321, hf(1)=0.000253 --
  // bright/dark = 364x, so the 4x bound has ~90x margin and the ordering is
  // unambiguous despite the wave-B squared-law compression of the lower half.
  EXPECT_GT(bright, 1e-3f)
      << "sanity: the bright tail must carry real high-band energy";
  EXPECT_GT(bright, 4.0f * dark)
      << "damping=0 tail HF must measurably exceed damping=1 (the squared "
         "law compressed the lower half but must not kill the dial)";
  EXPECT_GE(bright, mid);
  EXPECT_GE(mid, dark);
}

// Wave D (pin Wave B's squared damping LAW -- reviewer nit): the squared law
// lpHzFromNorm(n) = 20000 * (200/20000)^(n*n) (OceanReverb.cpp) maps the
// default dial 0.3 to a ~13 kHz LP; a revert to LINEAR (n) would sit it at
// ~5 kHz and gut the tail's upper bands (Wave B bed-relative measurements:
// post-tuning 2k -7.6 / 8k -7.0 / 12k -16.0 dB vs pre-recentering linear
// -13.5 / -17.5 / -29.3 dB). Gate: the SAME stimulus at max-tail settings
// rendered at damping 0.3 (the recentering point) vs damping 0.0 -- the one
// dial where both laws agree (20 kHz LP) -- and the per-band Goertzel energy
// deltas must stay above the documented floors. Measured 2026-12-12 (this
// machine): squared law 8k -1.9 dB / 12k -1.3 dB; revert-to-linear 8k -11.5
// dB / 12k -10.9 dB. The -6 dB floors sit ~4 dB from BOTH sides: a
// revert-to-linear FAILS them, today passes with margin. The 2 kHz band is
// printed but NOT asserted -- it does not discriminate the law under this
// stimulus (both laws land the LP corner above 2 kHz: +0.2 dB squared, +1.4
// dB linear). HOUSE LAW: this asserts the band-shape LAW, never a silence
// floor.
TEST(OceanReverbTest, DampingLawSquaredBandShape) {
  auto tailBandPowers = [](double damping) {
    OceanReverb d;
    d.prepare(kFs);
    OceanReverb::Params p;
    p.feedback = 1.0;  // max tail: the band shape must survive the loop
    p.size = 1.0;
    p.damping = damping;
    d.setParams(p);
    const std::vector<float> out =
        render(d, burstThenSilence(0.9f, 1024, 32768));
    // The late tail (the wash), not the burst.
    const std::vector<float> tail(out.begin() + 4096,
                                  out.begin() + 4096 + 8192);
    std::array<double, 3> pw{};
    const double freqs[3] = {2000.0, 8000.0, 12000.0};
    for (int b = 0; b < 3; ++b) pw[b] = goertzelPower(tail, freqs[b]);
    return pw;
  };
  const std::array<double, 3> d03 = tailBandPowers(0.3);  // default dial
  const std::array<double, 3> d00 = tailBandPowers(0.0);  // laws agree: 20 kHz
  const char* names[3] = {"2k", "8k", "12k"};
  for (int b = 0; b < 3; ++b)
    std::cerr << "[ocean-damping-law] " << names[b]
              << " delta-db=" << db(d03[b]) - db(d00[b]) << std::endl;
  EXPECT_GT(db(d03[1]) - db(d00[1]), -6.0) << "8 kHz band delta (linear-law "
                                              "revert measures -11.5)";
  EXPECT_GT(db(d03[2]) - db(d00[2]), -6.0) << "12 kHz band delta (linear-law "
                                              "revert measures -10.9)";
}

// ---------------------------------------------------------------------------
// Mode axis (OceanReverb::Mode): the kHall bit-identity golden gate.
//
// GOLDEN METHODOLOGY (Spring's ClassicModeIsBitIdenticalTo964db018 pattern):
// the digests below were recorded by rendering THIS EXACT spec through the
// PRE-mode-axis engine (the commit immediately before the mode plumbing
// landed) with DspTests' exact flags, and must keep matching bit-for-bit for
// every later mode wave: kHall (mode 0) is the save-compat contract, so any
// golden divergence means a mode wave changed mode-0 behavior and is wrong.
//
// Gate scope: impulse + LCG noise-burst renders (2 s, ONE process call --
// every per-block engine coefficient depends on the sample rate only, so the
// block size cannot change the output) at four knob sets spanning the ten
// 0..1 params: Default (the NSDMI values, set EXPLICITLY on both sides),
// A mid, B hot/large (max tail + widest M/S), C small/damped/mono.
// OceanReverb is fully deterministic (no Random stream; the golden-angle
// spread tables), so no reseed hook is needed.
// ---------------------------------------------------------------------------

namespace {

constexpr int kGateSamples = 96000;  // 2 s

struct OceanGateParamSet {
  const char* name;
  double size, feedback, damping, loCut, preDiffuse, tankDiffuse;
  double modRate, modDepth, spread, bloom;
};

const OceanGateParamSet kOceanGateSets[] = {
    {"Default", 0.50, 0.58, 0.30, 0.10, 0.65, 0.53, 0.48, 0.08, 0.50, 0.50},
    {"A",       0.55, 0.62, 0.45, 0.15, 0.60, 0.55, 0.40, 0.10, 0.30, 0.65},
    {"B",       0.90, 0.85, 0.20, 0.05, 0.75, 0.60, 0.60, 0.30, 0.75, 0.90},
    {"C",       0.25, 0.30, 0.75, 0.40, 0.35, 0.30, 0.20, 0.02, 0.00, 0.00},
};

// The gate's LCG stimulus (not juce::Random): both sides of the gate drew the
// same input stream by construction (Spring's GateLcg constants).
struct OceanGateLcg {
  uint64_t s = 0x0123456789ABCDEFull;
  float next() {
    s = s * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<float>(static_cast<int32_t>(s >> 33)) / 2147483648.0f;
  }
};

uint64_t oceanGateFnv1a(const float* data, int n) {
  uint64_t h = 1469598103934665603ull;
  for (int i = 0; i < n; ++i) {
    uint32_t bits = 0;
    std::memcpy(&bits, &data[i], 4);
    for (int b = 0; b < 4; ++b) {
      h ^= static_cast<uint64_t>((bits >> (b * 8)) & 0xFF);
      h *= 1099511628211ull;
    }
  }
  return h;
}

OceanReverb::Params oceanGateParams(const OceanGateParamSet& ps) {
  OceanReverb::Params p;
  p.size = ps.size;
  p.feedback = ps.feedback;
  p.damping = ps.damping;
  p.loCut = ps.loCut;
  p.preDiffuse = ps.preDiffuse;
  p.tankDiffuse = ps.tankDiffuse;
  p.modRate = ps.modRate;
  p.modDepth = ps.modDepth;
  p.spread = ps.spread;
  p.bloom = ps.bloom;
  return p;
}

void runOceanGateRender(OceanReverb& fx, juce::AudioBuffer<float>& buf) {
  OceanGateLcg lcg;
  for (int s = 0; s < kGateSamples; ++s) {
    float inL = 0.0f, inR = 0.0f;
    if (s == 256) {
      inL = 1.0f;
      inR = -0.6f;
    } else if (s >= 512 && s < 512 + 14400) {
      inL = 0.5f * lcg.next();
      inR = 0.5f * lcg.next();
    }
    buf.setSample(0, s, inL);
    buf.setSample(1, s, inR);
  }
  fx.process(buf);
}

}  // namespace

// The recorded digests (FNV-1a over each channel of the 2 s render, float
// bits): pre-mode-axis engine at 176ae957, DspTests' exact flags. Set C is
// mono by construction (spread 0 + bloom 0), so its L/R digests are equal.
const struct OceanGateGolden {
  const char* set;
  uint64_t digestL, digestR;
} kHallGoldens[] = {
    {"Default", 0x3123F5F6ED79F1BFull, 0x17EF76B5E3C9C926ull},
    {"A", 0x3F1158F0922F518Eull, 0xD76603EB1F2A1366ull},
    {"B", 0x17F54E64BE7F3909ull, 0x186587475B9C1607ull},
    {"C", 0xFAC4D5DE0A8DF679ull, 0xFAC4D5DE0A8DF679ull},
};

TEST(OceanReverbTest, HallModeIsBitIdenticalToPreModeAxisGolden) {
  for (const auto& g : kHallGoldens) {
    const OceanGateParamSet* ps = nullptr;
    for (const auto& s : kOceanGateSets)
      if (std::strcmp(s.name, g.set) == 0)
        ps = &s;
    ASSERT_NE(ps, nullptr) << "unknown golden set " << g.set;
    OceanReverb fx;
    fx.prepare(kFs);
    fx.setParams(oceanGateParams(*ps));
    juce::AudioBuffer<float> buf(2, kGateSamples);
    runOceanGateRender(fx, buf);
    EXPECT_EQ(oceanGateFnv1a(buf.getReadPointer(0), kGateSamples), g.digestL)
        << "set " << g.set << " L diverges from the pre-mode-axis render";
    EXPECT_EQ(oceanGateFnv1a(buf.getReadPointer(1), kGateSamples), g.digestR)
        << "set " << g.set << " R diverges from the pre-mode-axis render";
  }
}

// Mode-axis plumbing gates (M0): the engine clamps the stored mode into the
// enum and the product names are the save/UI contract.
TEST(OceanReverbTest, ModeClampAndNames) {
  EXPECT_EQ(OceanReverb::kNumModes, 4);
  EXPECT_STREQ(OceanReverb::modeName(0), "Hall");
  EXPECT_STREQ(OceanReverb::modeName(1), "Tape");
  EXPECT_STREQ(OceanReverb::modeName(2), "Gated");
  EXPECT_STREQ(OceanReverb::modeName(3), "Shimmer");
  // Out-of-range indices clamp into the enum (the save contract: nothing
  // escapes 0..kNumModes-1).
  EXPECT_STREQ(OceanReverb::modeName(7), "Shimmer");
  EXPECT_STREQ(OceanReverb::modeName(-3), "Hall");

  // The engine clamps the stored param like every other knob.
  OceanReverb d;
  d.prepare(kFs);
  OceanReverb::Params p;
  p.mode = 9.0;
  d.setParams(p);
  EXPECT_DOUBLE_EQ(d.params().mode, OceanReverb::kNumModes - 1);
  OceanReverb::Params lo;
  lo.mode = -4.0;
  d.setParams(lo);
  EXPECT_DOUBLE_EQ(d.params().mode, 0);
  // The default (NSDMI) is the save-contract mode 0 (kHall).
  EXPECT_DOUBLE_EQ(OceanReverb::Params{}.mode, 0);
}
