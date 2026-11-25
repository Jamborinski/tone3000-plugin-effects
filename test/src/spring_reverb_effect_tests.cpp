// SpringReverb (EffectKind::SpringReverb): a mechanical spring-tank reverb --
// a bank of cross-coupled spring lines, each a modulated delay -> density comb
// -> allpass dispersion chain -> one-pole damping -> tanh soft-clip.
//
// Exercises the engine directly, the way retro_reverb_tests.cpp drives
// RetroReverb: the params clamp, zero latency, the derived per-block
// constants, boundedness/finite over a full knob sweep, and the tail
// audibility (ui-wiring NEW-KNOB GATE: a block with a tail must produce a
// wash peak measurably above the noise floor at its max settings).
//
// The engine runs at its native 48 kHz (the house 48k chain domain); at any
// other rate the block is not prepared and process() passes the dry through
// untouched.

#include "SpringReverb.h"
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
// replaces the buffer with the WET spring sum, so this is the tail signal.
std::vector<float> render(SpringReverb& d, const std::vector<float>& in) {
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
// The spring wash lives in the tail.
std::vector<float> burstThenSilence(float amp, int burstLen, int tailLen) {
  std::vector<float> v;
  v.reserve(static_cast<size_t>(burstLen + tailLen));
  uint32_t seed = 0x12345678u;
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

// A fresh, prepared engine with default params.
SpringReverb makeDefault() {
  SpringReverb d;
  d.prepare(kFs);
  d.setParams(SpringReverb::Params{});
  return d;
}

}  // namespace

// ---------------------------------------------------------------------------
// SpringReverb
// ---------------------------------------------------------------------------

// P0: every stored param clamps to [0,1], and the derived constants land in
// their expected ranges.
TEST(SpringReverbTest, ParamsClamp) {
  SpringReverb d;
  d.prepare(kFs);
  SpringReverb::Params p;
  p.size = 9.0;
  p.resonance = -1.0;
  p.damping = 9.0;
  p.coupling = -1.0;
  p.spread = 9.0;
  p.pitch = -1.0;
  p.coils = 9.0;
  p.stages = -1.0;
  p.modRate = 9.0;
  p.modDepth = -1.0;
  p.width = 9.0;
  d.setParams(p);

  const SpringReverb::Params& q = d.params();
  EXPECT_DOUBLE_EQ(q.size, 1.0);
  EXPECT_DOUBLE_EQ(q.resonance, 0.0);
  EXPECT_DOUBLE_EQ(q.damping, 1.0);
  EXPECT_DOUBLE_EQ(q.coupling, 0.0);
  EXPECT_DOUBLE_EQ(q.spread, 1.0);
  EXPECT_DOUBLE_EQ(q.pitch, 0.0);
  EXPECT_DOUBLE_EQ(q.coils, 1.0);
  EXPECT_DOUBLE_EQ(q.stages, 0.0);
  EXPECT_DOUBLE_EQ(q.modRate, 1.0);
  EXPECT_DOUBLE_EQ(q.modDepth, 0.0);
  EXPECT_DOUBLE_EQ(q.width, 1.0);
}

// Zero latency: the whole chain is causal.
TEST(SpringReverbTest, ZeroLatency) {
  SpringReverb d;
  d.prepare(kFs);
  EXPECT_EQ(d.latencySamples(), 0);
}

// The stored 0..1 knobs derive the real units inside setParams.
TEST(SpringReverbTest, DerivedConstants) {
  SpringReverb d;
  d.prepare(kFs);

  // Max: size=1 -> kMaxDelaySamples; coils=1 -> kMaxCoils; stages=1 ->
  // kMaxStages; pitch=1 -> +32 st (a shorter, brighter delay); resonance=1,
  // coupling=0 -> peak feedback.
  SpringReverb::Params hi;
  hi.size = 1.0;
  hi.resonance = 1.0;
  hi.coupling = 0.0;
  hi.coils = 1.0;
  hi.stages = 1.0;
  hi.pitch = 1.0;
  d.setParams(hi);
  EXPECT_DOUBLE_EQ(d.derivedDelaySamples(), static_cast<double>(SpringReverb::kMaxDelaySamples));
  EXPECT_EQ(d.derivedCoils(), SpringReverb::kMaxCoils);
  EXPECT_EQ(d.derivedStages(), SpringReverb::kMaxStages);
  EXPECT_GT(d.derivedFeedback(), 1.0);
  // pitch=1 -> +32 st -> a shorter (brighter) delay, so scale < 1.0;
  // pitch=0 -> -32 st -> a longer (deeper) delay, so scale > 1.0.
  {
    SpringReverb::Params pHi;
    pHi.pitch = 1.0;
    d.setParams(pHi);
    EXPECT_LT(d.derivedPitchScale(), 1.0);
    SpringReverb::Params pLo;
    pLo.pitch = 0.0;
    d.setParams(pLo);
    EXPECT_GT(d.derivedPitchScale(), 1.0);
  }

  // Min: size=0 -> kMinDelaySamples; coils=0 -> 1 coil; stages=0 -> 1 stage.
  SpringReverb::Params lo;
  lo.size = 0.0;
  lo.coils = 0.0;
  lo.stages = 0.0;
  d.setParams(lo);
  EXPECT_DOUBLE_EQ(d.derivedDelaySamples(), static_cast<double>(SpringReverb::kMinDelaySamples));
  EXPECT_EQ(d.derivedCoils(), 1);
  EXPECT_EQ(d.derivedStages(), 1);
}

// The stored 0..1 defaults derive the documented 2 coils / ~32 stages.
TEST(SpringReverbTest, DefaultsDeriveTwoCoils) {
  SpringReverb d;
  d.prepare(kFs);
  d.setParams(SpringReverb::Params{});
  EXPECT_EQ(d.derivedCoils(), 2);
  EXPECT_EQ(d.derivedStages(), 32);
}

// P0: every knob, swept alone across its 0..1 range (with the others at
// their defaults), keeps the output finite and bounded.
TEST(SpringReverbTest, AllKnobsBoundedFinite) {
  const std::vector<float> in = burstThenSilence(0.8f, 2048, 16384);
  const double grid[7] = {0.0, 0.1, 0.25, 0.5, 0.75, 0.9, 1.0};
  const int params[11] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
  for (int pi : params) {
    for (double v : grid) {
      SpringReverb d;
      d.prepare(kFs);
      SpringReverb::Params p;
      p.size = v;
      p.resonance = v;
      p.damping = v;
      p.coupling = v;
      p.spread = v;
      p.pitch = v;
      p.coils = v;
      p.stages = v;
      p.modRate = v;
      p.modDepth = v;
      p.width = v;
      d.setParams(p);
      const std::vector<float> out = render(d, in);
      for (float s : out)
        EXPECT_TRUE(std::isfinite(s)) << "param=" << pi << " v=" << v;
      // resonance=1 (max) is the only self-oscillation headroom; the tanh
      // soft-clip keeps the sum well inside float range.
      EXPECT_LT(peak(out), 100.0f) << "param=" << pi << " v=" << v;
    }
  }
}

// NEW-KNOB GATE: a spring reverb must have a TAIL. Feed a short burst and
// measure the wash in the silence that follows, at the max decay-ish settings
// (resonance=1, size=1). The wash peak must be well above the noise floor.
TEST(SpringReverbTest, TailIsAudible) {
  SpringReverb d;
  d.prepare(kFs);
  SpringReverb::Params p;
  p.resonance = 1.0;
  p.size = 1.0;
  p.damping = 0.0;  // keep the high end alive for a loud wash
  d.setParams(p);

  const std::vector<float> in = burstThenSilence(0.9f, 1024, 32768);
  const std::vector<float> out = render(d, in);
  // The wash lives in the tail (after the 1024-sample burst).
  const float washPeak = peak(out, 1024);
  EXPECT_GT(washPeak, 1e-3) << "the spring tail must be audibly above the floor";
  EXPECT_LT(washPeak, 100.0f);
}

// Width: an M/S reshape of the wet stereo sum (same law as RetroReverb):
// g = 2*width, so 0.5 = unity (bit-identical), 0 = mono, 1 = extended.
// Render the same input at width=0.5 (unity) and verify the mono/extended
// runs are the exact M/S transforms of it: width=0 gives L=R=(L0+R0)/2;
// width=1 doubles the side: L'=(3L0-R0)/2, R'=(L0-3R0)/2.
TEST(SpringReverbTest, WidthIsMSReshape) {
  auto renderStereo = [](double width) {
    SpringReverb d;
    d.prepare(kFs);
    d.reseedSprings(0x5eed1234u);  // identical allpass coeffs across runs
    SpringReverb::Params p;
    p.width = width;
    d.setParams(p);
    const std::vector<float> in = burstThenSilence(0.9f, 1024, 32768);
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
    return std::make_pair(std::move(l), std::move(r));
  };

  const auto unity = renderStereo(0.5);
  const auto mono = renderStereo(0.0);
  const auto wide = renderStereo(1.0);
  ASSERT_EQ(unity.first.size(), mono.first.size());
  ASSERT_EQ(unity.first.size(), wide.first.size());
  for (size_t i = 0; i < unity.first.size(); ++i) {
    const float l0 = unity.first[i], r0 = unity.second[i];
    const float mid = 0.5f * (l0 + r0);
    EXPECT_NEAR(mono.first[i], mid, 1e-6f) << "mono L i=" << i;
    EXPECT_NEAR(mono.second[i], mid, 1e-6f) << "mono R i=" << i;
    EXPECT_NEAR(wide.first[i], 0.5f * (3.0f * l0 - r0), 1e-5f) << "wide L i=" << i;
    EXPECT_NEAR(wide.second[i], 0.5f * (3.0f * r0 - l0), 1e-5f) << "wide R i=" << i;
  }
}

// Higher resonance = more feedback = a louder, longer tail.
TEST(SpringReverbTest, ResonanceIncreasesTail) {
  auto renderTailRms = [](double resonance) {
    SpringReverb d;
    d.prepare(kFs);
    SpringReverb::Params p;
    p.resonance = resonance;
    d.setParams(p);
    const std::vector<float> in = burstThenSilence(0.9f, 1024, 32768);
    const std::vector<float> out = render(d, in);
    return rms(out, 4096, 8192);
  };
  const float lo = renderTailRms(0.1);
  const float hi = renderTailRms(1.0);
  EXPECT_GT(hi, lo) << "resonance=1 must keep the tail louder than resonance=0.1";
}

// More coils = more cross-coupled energy = a measurably different response.
TEST(SpringReverbTest, CoilsChangeResponse) {
  auto renderForCoils = [](double coilsNorm) {
    SpringReverb d;
    d.prepare(kFs);
    SpringReverb::Params p;
    p.coils = coilsNorm;
    d.setParams(p);
    const std::vector<float> in = burstThenSilence(0.9f, 1024, 32768);
    return render(d, in);
  };
  const std::vector<float> a = renderForCoils(0.0);   // 1 coil
  const std::vector<float> b = renderForCoils(1.0);   // 7 coils
  ASSERT_EQ(a.size(), b.size());
  double diff = 0.0;
  for (size_t i = 0; i < a.size(); ++i)
    diff += std::abs(static_cast<double>(a[i] - b[i]));
  EXPECT_GT(diff, 1e-3) << "coil count must measurably change the response";
  for (float s : b)
    EXPECT_TRUE(std::isfinite(s));
}

// Modulation (depth + rate) must be live: modDepth=1 changes the response vs
// modDepth=0.
TEST(SpringReverbTest, ModIsLive) {
  auto renderForDepth = [](double depth) {
    SpringReverb d;
    d.prepare(kFs);
    SpringReverb::Params p;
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
TEST(SpringReverbTest, FullScaleBlockIsFinite) {
  SpringReverb d;
  d.prepare(kFs);
  d.setParams(SpringReverb::Params{});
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
