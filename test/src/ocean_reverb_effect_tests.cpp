// OceanReverb (EffectKind::OceanReverb): a wide FDN reverb cloned from the
// open-source "Aquaton" FDN reverb (aquanode-plugins) -- input allpass
// diffusion -> 32 delay lines mixed through a signed normalised Hadamard
// matrix -> per-line [LFO-modulated delay + allpass tank + 2-pole LP + 1-pole
// HP + tanh soft-clip] -> bloom-weighted stereo panning.
//
// Exercises the engine directly, the way spring_reverb_effect_tests.cpp drives
// SpringReverb: the params clamp, zero latency, the derived per-block
// constants, boundedness/finite over a full knob sweep, and the tail
// audibility (ui-wiring NEW-KNOB GATE: a block with a tail must produce a
// wash peak measurably above the noise floor at its max settings).
//
// The engine runs at its native 48 kHz (the house 48k chain domain); at any
// other rate the block is not prepared and process() passes the dry through
// untouched.

#include "OceanReverb.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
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

  // feedback=1 -> the compensated loop gain exceeds 1 (the tanh soft-clip
  // bounds it); feedback=0 -> no feedback (dead tail).
  OceanReverb::Params hiFb;
  hiFb.feedback = 1.0;
  d.setParams(hiFb);
  EXPECT_GT(d.derivedFeedback(), 1.0);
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
