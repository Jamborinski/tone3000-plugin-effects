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
// The engine's sample-count constants (base delay, density comb, delay
// capacity) are specified at 48 kHz and scaled by sampleRate_/48000 in
// prepare()/setParams(), so the block stays time-correct at any prepared
// rate -- the chain prepares it at 48000 x the oversample factor.

#include "ChainBlock.h"
#include "SpringReverb.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <set>
#include <string>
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

// Width: an M/S reshape of the wet stereo sum. Character-pass law (item 9a):
// g = 2*width up to unity at width=0.5 (bit-identical passthrough), then
// g = 1 + (width - 0.5) beyond -- 0 = mono, 0.5 = unity, 1 = 1.5x extended
// (the old g=2 law over-extended the top end). Render the same input at
// width=0.5 (unity) and verify the other runs are the exact M/S transforms
// of it: width=0 gives L=R=(L0+R0)/2; width=0.25 halves the side
// (L=M+0.5*S); width=1 gives g=1.5 (L=M+1.5*S).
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
  const auto quarter = renderStereo(0.25);
  const auto wide = renderStereo(1.0);
  ASSERT_EQ(unity.first.size(), mono.first.size());
  ASSERT_EQ(unity.first.size(), quarter.first.size());
  ASSERT_EQ(unity.first.size(), wide.first.size());
  for (size_t i = 0; i < unity.first.size(); ++i) {
    const float l0 = unity.first[i], r0 = unity.second[i];
    const float mid = 0.5f * (l0 + r0);
    const float side = 0.5f * (l0 - r0);
    EXPECT_NEAR(mono.first[i], mid + 0.0f * side, 1e-6f) << "mono L i=" << i;
    EXPECT_NEAR(mono.second[i], mid - 0.0f * side, 1e-6f) << "mono R i=" << i;
    // width=0.25 -> g=0.5: the side is halved (pins the lower piecewise leg).
    EXPECT_NEAR(quarter.first[i], mid + 0.5f * side, 1e-5f) << "quarter L i=" << i;
    EXPECT_NEAR(quarter.second[i], mid - 0.5f * side, 1e-5f) << "quarter R i=" << i;
    // width=1.0 -> g=1.5 (NOT the old g=2): L = M + 1.5*S = (5*L0-R0)/4.
    EXPECT_NEAR(wide.first[i], mid + 1.5f * side, 1e-5f) << "wide L i=" << i;
    EXPECT_NEAR(wide.second[i], mid - 1.5f * side, 1e-5f) << "wide R i=" << i;
  }
}

// Lane coil assignment (item 9b): in a 1-channel (stereo-chain lane) buffer
// the lane hint must select the coil group the lane RENDERS -- lane 0 the
// even coils, lane 1 the odd coils -- so two identically-seeded lanes fed
// the same mono signal produce meaningfully different outputs. (Pre-fix both
// lanes summed ALL coils; with coupling=0 they were bit-identical, which is
// exactly what this test pins: the diff must be large.)
TEST(SpringReverbTest, MonoLaneSplitsCoilGroups) {
  auto renderMonoLane = [](int lane) {
    SpringReverb d;
    d.prepare(kFs);
    d.reseedSprings(0x5eed1234u);  // identical tanks across the two lanes
    d.setLane(lane);
    SpringReverb::Params p;
    p.coils = 0.5;      // 4 coils: lane 0 renders {0,2}, lane 1 renders {1,3}
    p.size = 0.6;
    p.resonance = 0.8;
    p.damping = 0.3;
    p.coupling = 0.0;   // NO coupling: pre-fix the lanes differ by nothing
    p.modDepth = 0.0;   // no LFO to confound the comparison
    d.setParams(p);

    const std::vector<float> in = burstThenSilence(0.9f, 1024, 16384);
    juce::AudioBuffer<float> buf(1, 1024);
    std::vector<float> out;
    out.reserve(in.size());
    for (size_t off = 0; off < in.size(); off += 1024) {
      const int n = static_cast<int>(std::min<size_t>(1024, in.size() - off));
      buf.clear();
      for (int i = 0; i < n; ++i)
        buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
      d.process(buf);
      for (int i = 0; i < n; ++i)
        out.push_back(buf.getSample(0, i));
    }
    return out;
  };

  const std::vector<float> a = renderMonoLane(0);
  const std::vector<float> b = renderMonoLane(1);
  ASSERT_EQ(a.size(), b.size());
  // Both lanes must ring (each owns a non-empty coil group).
  EXPECT_GT(peak(a), 1e-3f) << "lane 0 must render its coil group";
  EXPECT_GT(peak(b), 1e-3f) << "lane 1 must render its coil group";
  // ...and the two groups must differ meaningfully (disjoint coils with
  // independent randomized coefficients -> near-uncorrelated sums).
  double diff = 0.0, energyA = 0.0;
  for (size_t i = 0; i < a.size(); ++i) {
    const double dAB = static_cast<double>(a[i] - b[i]);
    diff += dAB * dAB;
    energyA += static_cast<double>(a[i]) * a[i];
  }
  const double rmsDiff = std::sqrt(diff / static_cast<double>(a.size()));
  const double rmsA = std::sqrt(energyA / static_cast<double>(a.size()));
  EXPECT_GT(rmsDiff, 0.5 * rmsA)
      << "the two mono lanes must render DIFFERENT coil groups (rmsDiff="
      << rmsDiff << " rmsA=" << rmsA << ")";
  for (float s : a)
    EXPECT_TRUE(std::isfinite(s));
  for (float s : b)
    EXPECT_TRUE(std::isfinite(s));
}

// Reviewer P2-iii: with ONE coil, lane 1's group {(c%2)==1} is empty; both
// mono lanes must fall back to summing that coil -- equal, audible, finite.
TEST(SpringReverbTest, MonoLaneSingleCoilFallsBackToAllCoils) {
  auto renderMonoLane = [](int lane) {
    SpringReverb d;
    d.prepare(kFs);
    d.reseedSprings(0x5eed1234u);  // identical tanks across the two lanes
    d.setLane(lane);
    SpringReverb::Params p;
    p.coils = 0.0;      // 1 coil: lane 1's group would be empty (P2-iii)
    p.size = 0.6;
    p.resonance = 0.8;
    p.damping = 0.3;
    p.coupling = 0.0;   // no cross-couple: the lanes must match exactly
    p.modDepth = 0.0;   // no LFO to confound the comparison
    d.setParams(p);

    const std::vector<float> in = burstThenSilence(0.9f, 1024, 16384);
    juce::AudioBuffer<float> buf(1, 1024);
    std::vector<float> out;
    out.reserve(in.size());
    for (size_t off = 0; off < in.size(); off += 1024) {
      const int n = static_cast<int>(std::min<size_t>(1024, in.size() - off));
      buf.clear();
      for (int i = 0; i < n; ++i)
        buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
      d.process(buf);
      for (int i = 0; i < n; ++i)
        out.push_back(buf.getSample(0, i));
    }
    return out;
  };

  const std::vector<float> a = renderMonoLane(0);
  const std::vector<float> b = renderMonoLane(1);
  ASSERT_EQ(a.size(), b.size());
  // Both lanes must ring (the empty-group lane falls back to all coils).
  EXPECT_GT(peak(a), 1e-3f) << "lane 0 must render the single coil";
  EXPECT_GT(peak(b), 1e-3f) << "lane 1 must fall back to the single coil";
  // Same tank + coupling 0 -> the fallback renders are bit-identical.
  for (size_t i = 0; i < a.size(); ++i)
    EXPECT_EQ(a[i], b[i])
        << "single-coil fallback must render BOTH lanes identically";
  for (float s : a)
    EXPECT_TRUE(std::isfinite(s));
  for (float s : b)
    EXPECT_TRUE(std::isfinite(s));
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

// Regression (user-reported, Windows build): a freshly inserted block renders
// from the engine's DEFAULT params until its first setParams -- prepare()
// ends in setParams(params_), so the Params NSDMI IS the fresh-insert sound.
// The UI default is ModRate 0% (ChainBlock springModRate = 0.0), so the
// engine NSDMI must be 0 too: the old 0.05 default made every new block
// warble at 0.25 Hz while ModRate read 0%, until touching any knob pushed
// the displayed 0.0 ("moving a knob fixes it").
TEST(SpringReverbTest, DefaultParamsAreLfoOff) {
  SpringReverb fresh;
  fresh.prepare(kFs);  // no setParams: prepare() seeds from the Params NSDMI
  EXPECT_DOUBLE_EQ(fresh.params().modRate, 0.0)
      << "engine default must equal the UI default (ModRate 0%)";
  EXPECT_FLOAT_EQ(fresh.derivedLfoRateHz(), 0.0f)
      << "a default-prepared engine must have zero LFO motion";

  // The fresh-insert render (prepare only, no setParams) must be
  // bit-identical to an engine explicitly set to the same defaults.
  const std::vector<float> in = burstThenSilence(0.8f, 1024, 16384);
  SpringReverb a, b;
  a.prepare(kFs);
  b.prepare(kFs);
  a.reseedSprings(0xC0FFEEu);
  b.reseedSprings(0xC0FFEEu);
  b.setParams(SpringReverb::Params{});
  const std::vector<float> ra = render(a, in);
  const std::vector<float> rb = render(b, in);
  ASSERT_EQ(ra.size(), rb.size());
  for (size_t i = 0; i < ra.size(); ++i)
    ASSERT_EQ(ra[i], rb[i]) << "fresh-insert render diverges at sample " << i;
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

// ---------------------------------------------------------------------------
// Audit-fix tests (spring reverb audit wave)
// ---------------------------------------------------------------------------

// Fix 1 (rate scaling): the same Size knob at 48k and 96k must produce an
// EQUAL-DURATION (not equal-sample-count) tail. The feedback decay time is a
// property of the tank; the sample-count constants scale by rate/48000. With
// unscaled constants the 96k tail would last the same SAMPLE COUNT (double
// the seconds) -- this test fails on that regression.
TEST(SpringReverbTest, RateScalingEqualDuration) {
  auto tailEndSec = [](double sr) -> double {
    SpringReverb d;
    d.prepare(sr);
    d.reseedSprings(0x5eed1234u);
    SpringReverb::Params p;
    p.size = 1.0;
    p.resonance = 0.8;  // decaying tail (feedback < 1)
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

// Fix 7 (NaN guard): a non-finite host sample must not poison the feedback
// loop permanently -- the output recovers to finite and stays responsive.
TEST(SpringReverbTest, NonFiniteInputRecovers) {
  SpringReverb d;
  d.prepare(kFs);
  d.reseedSprings(0x5eed1234u);
  d.setParams(SpringReverb::Params{});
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
  EXPECT_GT(peak(out2, 512), 1e-3f) << "the tank must still ring after poison";
  for (float s : out2)
    EXPECT_TRUE(std::isfinite(s));
}

// Fix 3 (reseed refresh): reseedSprings() ALONE (no following setParams) must
// change the output -- it refreshes the cached per-coil coeffs, not just the
// master coefficient bank.
TEST(SpringReverbTest, ReseedAloneChangesOutput) {
  const std::vector<float> in = burstThenSilence(0.9f, 512, 8192);
  SpringReverb d;
  d.prepare(kFs);
  d.reseedSprings(0x1111u);
  // modDepth=0: with the LFO flat, a re-draw cannot change the output via
  // phase/detune alone -- the diff must come from the refreshed coeff cache
  // (fix 3's actual path).
  SpringReverb::Params p;
  p.modDepth = 0.0;
  d.setParams(p);
  const std::vector<float> o1 = render(d, in);
  // reseedSprings() alone -- the cached coeffs must be refreshed.
  d.reseedSprings(0x9999u);
  const std::vector<float> o2 = render(d, in);
  ASSERT_EQ(o1.size(), o2.size());
  double diff = 0.0;
  for (size_t i = 0; i < o1.size(); ++i)
    diff += std::abs(static_cast<double>(o1[i] - o2[i]));
  EXPECT_GT(diff, 1e-3) << "reseedSprings() alone must not be a no-op";
}

// Fix 5 (LFO decorrelation): coils carry seeded phase offsets and a small
// rate detune (no lockstep), and the whole character stays deterministic via
// reseedSprings().
TEST(SpringReverbTest, CoilsNotLfoPhaseLocked) {
  SpringReverb d;
  d.prepare(kFs);
  d.reseedSprings(0xC0115u);
  SpringReverb::Params p;
  p.coils = 1.0;  // 7 coils: every line active
  p.modDepth = 1.0;
  p.modRate = 0.5;
  d.setParams(p);

  // Every coil's phase offset is distinct (drawn from one Random stream).
  std::set<float> offsets;
  std::set<float> detunes;
  for (int c = 0; c < d.derivedCoils(); ++c) {
    offsets.insert(d.derivedLfoPhaseOffset(c));
    const float dt = d.derivedLfoRateDetune(c);
    detunes.insert(dt);
    // Standard (default mode): the retuned span is +-1% (raw +-4% draw x
    // 0.25); Classic keeps the full +-4% (964db018 bit-identity gated --
    // pinned by ModulationRetuneAppliesToStandardLushOnly below).
    EXPECT_GT(dt, 0.9899f) << "coil " << c << " detune below -1%";
    EXPECT_LT(dt, 1.0101f) << "coil " << c << " detune above +1%";
  }
  EXPECT_EQ(offsets.size(), static_cast<size_t>(d.derivedCoils()));
  EXPECT_EQ(detunes.size(), static_cast<size_t>(d.derivedCoils()));

  // Determinism: the same seed reproduces the same offsets exactly; a
  // different seed redraws them.
  SpringReverb e;
  e.prepare(kFs);
  e.reseedSprings(0xC0115u);
  e.setParams(p);
  for (int c = 0; c < d.derivedCoils(); ++c) {
    EXPECT_EQ(d.derivedLfoPhaseOffset(c), e.derivedLfoPhaseOffset(c))
        << "coil " << c << " same seed must give the same offset";
    EXPECT_EQ(d.derivedLfoRateDetune(c), e.derivedLfoRateDetune(c));
  }
  SpringReverb f;
  f.prepare(kFs);
  f.reseedSprings(0xDEADBEEFu);
  f.setParams(p);
  bool anyDifferent = false;
  for (int c = 0; c < d.derivedCoils(); ++c)
    anyDifferent = anyDifferent ||
                   d.derivedLfoPhaseOffset(c) != f.derivedLfoPhaseOffset(c);
  EXPECT_TRUE(anyDifferent) << "a different seed must redraw the offsets";
}

// Modulation retune (user-reported "wonky/random" wobble): Standard/Lush
// get the musical law -- rate norm^2 * 8 Hz (the full dial inside the
// 0.08-8 Hz spring-drift band) and the LFO tap travel capped at a few ms --
// while Classic keeps the 964db018 legacy law verbatim (the bit-identity
// goldens include modRate > 0 sets, so the vintage tremolo top end is a
// gated quirk, not fixed here). Tape mode forces the LFO off (pre-existing).
TEST(SpringReverbTest, ModulationRetuneAppliesToStandardLushOnly) {
  SpringReverb d;
  d.prepare(kFs);
  auto rateAt = [&](int mode, double norm) {
    SpringReverb::Params p;
    p.mode = mode;
    p.modRate = norm;
    d.setParams(p);
    return d.derivedLfoRateHz();
  };
  // Standard: the musical band (norm^2 * 8 Hz).
  EXPECT_FLOAT_EQ(rateAt(SpringReverb::kStandard, 0.10), 0.08f);
  EXPECT_FLOAT_EQ(rateAt(SpringReverb::kStandard, 0.25), 0.5f);
  EXPECT_FLOAT_EQ(rateAt(SpringReverb::kStandard, 0.50), 2.0f);
  EXPECT_FLOAT_EQ(rateAt(SpringReverb::kStandard, 0.75), 4.5f);
  EXPECT_FLOAT_EQ(rateAt(SpringReverb::kStandard, 1.00), 8.0f);
  // Lush shares the retuned law.
  EXPECT_FLOAT_EQ(rateAt(SpringReverb::kLush, 0.50), 2.0f);
  // Classic: the legacy law verbatim (norm^2 * 100 Hz) -- gated quirk.
  EXPECT_FLOAT_EQ(rateAt(SpringReverb::kClassic, 0.50), 25.0f);
  // Tape: the LFO is forced off regardless of the knob.
  EXPECT_FLOAT_EQ(rateAt(SpringReverb::kTape, 1.00), 0.0f);

  // Depth: the ~2 ms travel cap (96 smp at the default size, 48k) applies in
  // setParams ONLY when the LFO is moving (modRate > 0) and only to
  // Standard/Lush -- at rate 0 the frozen per-coil offset is static character,
  // and capping it would perturb prepare()'s default-param glide snap, which
  // the Classic 964db018 goldens bake into their startup transients (measured:
  // every golden digest diverged) and would shorten the measured tail time
  // (RateScalingEqualDuration). Behaviourally (all renders below run at
  // modRate 0.5, so the cap is live): Standard depths whose travel exceeds
  // the cap are travel-limited and render bit-identically; a depth below the
  // cap stays linear; Classic is uncapped (legacy), so its depths render
  // differently.
  SpringReverb::Params p;  // defaults: size 0.5, pitch 0.5 (unity), Standard
  p.modDepth = 1.0;
  d.setParams(p);
  // p.modRate == 0 -> the cap is gated off -> the legacy fraction stands.
  EXPECT_FLOAT_EQ(d.derivedLfoDepthFraction(), 0.5f);

  auto renderDepth = [&](int mode, double modDepth) {
    SpringReverb fx;
    fx.prepare(kFs);
    fx.reseedSprings(0x5EED1234u);
    SpringReverb::Params q;
    q.mode = mode;
    q.modDepth = modDepth;
    q.modRate = 0.5;
    fx.setParams(q);
    return render(fx, burstThenSilence(0.9f, 1024, 8192));
  };
  auto maxDiff = [](const std::vector<float>& a, const std::vector<float>& b,
                    int from, int len) {
    float dd = 0.0f;
    for (int i = from; i < from + len && i < static_cast<int>(a.size()); ++i)
      dd = std::max(dd, std::abs(a[static_cast<size_t>(i)] - b[static_cast<size_t>(i)]));
    return dd;
  };
  const int n = 9216;  // burstThenSilence(0.9, 1024, 8192)
  const auto stdHi = renderDepth(SpringReverb::kStandard, 1.0);   // 1012 smp
  const auto stdMid = renderDepth(SpringReverb::kStandard, 0.5);  // 506 smp
  const auto stdLow = renderDepth(SpringReverb::kStandard, 0.05);  // 50.6 smp
  const auto clsHi = renderDepth(SpringReverb::kClassic, 1.0);
  const auto clsMid = renderDepth(SpringReverb::kClassic, 0.5);
  // Both Standard depths exceed the cap -> travel-limited to 96 smp ->
  // bit-identical renders.
  EXPECT_FLOAT_EQ(maxDiff(stdHi, stdMid, 0, n), 0.0f);
  // 0.05 stays below the cap (linear travel) -> differs in the settled half.
  EXPECT_GT(maxDiff(stdHi, stdLow, n / 2, n / 2), 1e-3f);
  // Classic: legacy uncapped travel -> the two depths differ.
  EXPECT_GT(maxDiff(clsHi, clsMid, 0, n), 1e-3f);

  // Per-coil detune span: +-1% on the retuned modes, +-4% retained on
  // Classic (the raw draw is mode-independent; setParams scales it).
  d.reseedSprings(0x5EED1234u);
  p.mode = SpringReverb::kStandard;
  p.modDepth = 1.0;
  p.modRate = 0.5;
  d.setParams(p);
  for (int c = 0; c < d.derivedCoils(); ++c) {
    EXPECT_GT(d.derivedLfoRateDetune(c), 0.9899f);
    EXPECT_LT(d.derivedLfoRateDetune(c), 1.0101f);
  }
  p.mode = SpringReverb::kClassic;
  d.setParams(p);
  for (int c = 0; c < d.derivedCoils(); ++c) {
    EXPECT_GT(d.derivedLfoRateDetune(c), 0.9599f);
    EXPECT_LT(d.derivedLfoRateDetune(c), 1.0401f);
  }
}

// Fix 4 (stable identity across re-prepares): re-preparing (e.g. an
// oversample toggle) must NOT redraw the random spring character; only
// reseedSprings() forces a re-draw.
TEST(SpringReverbTest, RePrepareKeepsCharacter) {
  SpringReverb d;
  d.prepare(kFs);
  d.reseedSprings(0x4242u);
  d.setParams(SpringReverb::Params{});
  const float offBefore = d.derivedLfoPhaseOffset(0);
  const float detuneBefore = d.derivedLfoRateDetune(0);

  d.prepare(kFs);  // a re-prepare: same sizes -> contents + character kept
  d.setParams(SpringReverb::Params{});
  EXPECT_EQ(d.derivedLfoPhaseOffset(0), offBefore)
      << "re-prepare must not redraw the random character";
  EXPECT_EQ(d.derivedLfoRateDetune(0), detuneBefore);

  d.reseedSprings(0x4343u);  // an explicit re-seed DOES redraw
  EXPECT_NE(d.derivedLfoPhaseOffset(0), offBefore)
      << "reseedSprings() must force a re-draw";
}

// Fix 2 (parameter smoothing): a step change in Size must not produce a
// single-sample discontinuity. Driven with a slow 20 Hz sine (max per-sample
// slope ~1.3e-3 at 48k), an UNSMOOTHED size step 0.1 -> 0.9 jumps the coil
// delay ~3160 samples -- an arbitrary sine phase, delta up to ~1.0. Smoothed
// (~35 ms tau), the read pointer moves <= ~2 samples/sample at most, so the
// output stays a gently time-compressed sine (delta < ~4e-3). Bound: 0.02,
// >5x margin over the smoothed case, >25x below the unsmoothed jump.
TEST(SpringReverbTest, SizeStepIsSmoothed) {
  SpringReverb d;
  d.prepare(kFs);
  d.reseedSprings(0x5eed1234u);
  SpringReverb::Params p;
  p.size = 0.1;
  p.modDepth = 0.0;    // no LFO modulation to confound the bound
  p.modRate = 0.0;
  p.resonance = 0.3;   // gentle feedback
  p.damping = 0.5;
  p.coils = 0.0;       // 1 coil: a single clean path
  p.stages = 0.0;      // 1 stage
  d.setParams(p);

  constexpr int kN = 24000;  // 0.5 s
  constexpr int kStep = 12000;
  std::vector<float> out;
  out.reserve(static_cast<size_t>(kN));
  juce::AudioBuffer<float> buf(1, 1024);
  for (int off = 0; off < kN; off += 1024) {
    const int len = std::min(1024, kN - off);
    buf.clear();
    for (int i = 0; i < len; ++i) {
      const double t = static_cast<double>(off + i);
      buf.setSample(0, i, 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 20.0 * t / kFs)));
    }
    if (off == kStep) {
      SpringReverb::Params p2 = p;
      p2.size = 0.9;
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
      maxBefore = std::max(maxBefore, delta);          // steady state
    else if (i < kStep + 4800)
      maxDuring = std::max(maxDuring, delta);          // the glide window
  }
  EXPECT_GT(maxBefore, 0.0f);
  EXPECT_LT(maxBefore, 0.02f) << "sanity: the steady-state drive is smooth";
  EXPECT_LT(maxDuring, 0.02f)
      << "the Size step must glide, not jump (max per-sample delta in the "
      << "glide window)";
}

// Reviewer P2-1 (tape round trip): the retired-coil clear must run AFTER the
// tape-mode clamp, so entering Tape (7 coils -> clamped 3) clears lines 3-6
// immediately; returning to Standard must not burst their stale tails.
// Control: the same tank without the Tape detour keeps all 7 coils' tails, so
// its silence-window peak is measurably louder.
// OBSERVATION LANE: the engine runs on a 1-channel buffer, so (character
// pass item 9b) the lane hint selects the rendered coil group. Lane 1 renders
// {1,3,5} -- two of THREE rendered coils are retired by the Tape entry, so
// the control/viaTape ratio directly measures the clear. (Lane 0 renders
// {0,2,4,6}, of which only two are retired -- the ratio floor rises to
// ~0.8 and the 0.75 threshold loses its margin; the clear semantics are
// lane-independent, so observing from lane 1 keeps the threshold unchanged.)
TEST(SpringReverbTest, TapeRoundTripDoesNotBurstStaleTails) {
  auto silencePeakAfter = [](bool viaTape) {
    SpringReverb d;
    d.prepare(kFs);
    d.reseedSprings(0x5eed1234u);
    d.setLane(1);  // observe the coil group that contains the retired lines
    SpringReverb::Params p;
    p.coils = 1.0;      // 7 coils
    p.size = 1.0;
    p.resonance = 0.9;  // long but decaying tail (feedback < 1)
    p.damping = 0.0;
    p.modDepth = 0.0;   // no LFO to confound the comparison
    d.setParams(p);

    juce::AudioBuffer<float> buf(1, 1024);
    std::vector<float> tail;
    auto run = [&](const std::vector<float>& sig) {
      for (size_t off = 0; off < sig.size(); off += 1024) {
        const int n = static_cast<int>(std::min<size_t>(1024, sig.size() - off));
        buf.clear();
        for (int i = 0; i < n; ++i)
          buf.setSample(0, i, sig[off + static_cast<size_t>(i)]);
        d.process(buf);
        for (int i = 0; i < n; ++i)
          tail.push_back(buf.getSample(0, i));
      }
    };

    const std::vector<float> in = burstThenSilence(0.9f, 1024, 8192);
    run(in);  // fill the tank
    if (viaTape) {
      SpringReverb::Params tape = p;
      tape.mode = 1;  // entering Tape retires coils 3-6 (clear AFTER clamp)
      d.setParams(tape);
      d.setParams(p);  // back to Standard: 7 coils, 3-6 must be empty
    }
    const int inLen = static_cast<int>(in.size());
    std::vector<float> silence(8192, 0.0f);
    run(silence);
    return peak(tail, inLen);
  };

  const float control = silencePeakAfter(false);
  const float viaTape = silencePeakAfter(true);
  std::cerr << "[tape-roundtrip] control=" << control
            << " viaTape=" << viaTape << " ratio=" << (viaTape / control)
            << std::endl;
  EXPECT_GT(control, 1e-3f) << "sanity: the 7-coil tail must ring";
  EXPECT_LT(viaTape, 0.75f * control)
      << "entering Tape must clear the retired coils' tails (no stale burst "
      << "on return to Standard)";
}

// Tape mode's own default (the public block path -- ChainBlock never sets the
// engine-internal window fields, so they read 0/0) maps Size LINEARLY across
// the real-tank window [kTapeTankWindowMin/MaxSmp] TapeEcho requests:
// 1500-4000 smp = 31.25-83.33 ms at 48 kHz, live end to end (the legacy
// 964db018 clamp saturated at 800 smp above size ~0.49 and left the top half
// of the dial dead). The kClassic+tapeClamps request with the window UNSET
// keeps the legacy recipe (that equivalence is what the 964db018 gates pin).
TEST(SpringReverbTest, TapeModeSizeMapsLiveAcrossRealTankWindow) {
  SpringReverb d;
  d.prepare(kFs);

  SpringReverb::Params p;
  p.mode = SpringReverb::kTape;
  // Window fields stay at their 0/0 defaults: the mode-1 own-window branch.

  // Size extremes + default land exactly on the window law:
  // tankSmp = min + size * (max - min), rate-scaled.
  p.size = 0.0;
  d.setParams(p);
  EXPECT_DOUBLE_EQ(d.derivedDelaySamples(), SpringReverb::kTapeTankWindowMinSmp);
  p.size = 0.5;
  d.setParams(p);
  EXPECT_DOUBLE_EQ(d.derivedDelaySamples(),
                   (SpringReverb::kTapeTankWindowMinSmp + 0.5 *
                        (SpringReverb::kTapeTankWindowMaxSmp -
                         SpringReverb::kTapeTankWindowMinSmp)));
  p.size = 1.0;
  d.setParams(p);
  EXPECT_DOUBLE_EQ(d.derivedDelaySamples(), SpringReverb::kTapeTankWindowMaxSmp);

  // No dead zone: a 101-point sweep is strictly increasing with a constant
  // +25 smp per 1% of dial (every step of Size moves the tank).
  double prev = -1.0;
  const double step =
      (SpringReverb::kTapeTankWindowMaxSmp - SpringReverb::kTapeTankWindowMinSmp) /
      100.0;
  for (int i = 0; i <= 100; ++i) {
    p.size = static_cast<double>(i) / 100.0;
    d.setParams(p);
    const double smp = d.derivedDelaySamples();
    EXPECT_GT(smp, prev) << "Size must be live at every position (dead zone at "
                         << p.size << ")";
    if (i > 0)
      EXPECT_NEAR(smp - prev, step, 1e-9);
    prev = smp;
  }

  // Rate scaling: 96 kHz doubles the sample counts (equal TIME, the block's
  // documented rate law).
  {
    SpringReverb d96;
    d96.prepare(2.0 * kFs);
    SpringReverb::Params q;
    q.mode = SpringReverb::kTape;
    q.size = 0.5;
    d96.setParams(q);
    EXPECT_DOUBLE_EQ(d96.derivedDelaySamples(), 2.0 * 2750.0);
  }

  // The tape CHARACTER clamps are unchanged by the length fix: feedback
  // stays inside [0.70, 0.88], coils 2-3, stages <= 24, LFO forced off.
  SpringReverb::Params hot;
  hot.mode = SpringReverb::kTape;
  hot.resonance = 1.0;
  hot.coupling = 0.0;
  hot.coils = 1.0;
  hot.stages = 1.0;
  hot.modRate = 1.0;
  hot.modDepth = 1.0;
  d.setParams(hot);
  EXPECT_GE(d.derivedFeedback(), t3k::spring::kTapeFeedbackMin);
  EXPECT_LE(d.derivedFeedback(), t3k::spring::kTapeFeedbackMax);
  EXPECT_EQ(d.derivedCoils(), 3);
  EXPECT_EQ(d.derivedStages(), 24);
  EXPECT_FLOAT_EQ(d.derivedLfoRateHz(), 0.0f);
  EXPECT_FLOAT_EQ(d.derivedLfoDepthFraction(), 0.0f);
  SpringReverb::Params cold;
  cold.mode = SpringReverb::kTape;
  cold.resonance = 0.0;
  cold.coils = 0.0;
  d.setParams(cold);
  EXPECT_FLOAT_EQ(d.derivedFeedback(),
                  static_cast<float>(t3k::spring::kTapeFeedbackMin));
  EXPECT_EQ(d.derivedCoils(), 2);

  // The legacy recipe stays pinned on the kClassic+tapeClamps request with
  // the window UNSET: size 0.5 -> clamp(0.40 * 2025, 400, 800) = 800 smp.
  SpringReverb::Params legacy;
  legacy.mode = SpringReverb::kClassic;
  legacy.tapeClamps = true;
  legacy.size = 0.5;
  d.setParams(legacy);
  EXPECT_DOUBLE_EQ(d.derivedDelaySamples(),
                   t3k::spring::tapeBaseDelay(t3k::spring::sizeToSamples(0.5), 1.0));
  EXPECT_DOUBLE_EQ(d.derivedDelaySamples(), 800.0);

  // kStandard is untouched by the tape law.
  SpringReverb::Params std0;
  std0.size = 0.5;
  d.setParams(std0);
  EXPECT_DOUBLE_EQ(d.derivedDelaySamples(), t3k::spring::sizeToSamples(0.5));
}

// End-to-end: the block's Tape mode now rings like a REAL tank -- its late
// tail energy vastly exceeds the LEGACY LOOP LENGTH under the SAME law
// (kTape with an explicit [400, 800] window: the window branch clamps
// sizeToSamples(0.5) = 2025 to 800 smp = 16.7 ms, the 964db018 tape loop the
// user reported as "still sounds really weak", T60 0.1-0.6 s). Everything
// else (feedback clamp, coils, stages, damping, seed) is identical, so the
// ratio isolates LENGTH -- the thing the fix changes. Modeled on TapeEcho's
// DefaultTankDecaysForSecondsNotMilliseconds (rack_delay_tests.cpp): the
// spring must decay over SECONDS, not milliseconds.
TEST(SpringReverbTest, TapeModeTankRingsForSecondsNotMilliseconds) {
  auto lateTailRms = [](double windowMinSmp, double windowMaxSmp) {
    SpringReverb d;
    d.prepare(kFs);
    d.reseedSprings(0x5EED1234u);
    SpringReverb::Params p;
    p.size = 0.5;  // default: 57.3 ms loop with the real-tank window (or the
                   // 800 smp legacy clamp with the [400, 800] window)
    p.mode = SpringReverb::kTape;
    if (windowMinSmp > 0.0) {
      p.tapeDelayWindowMinSmp = windowMinSmp;
      p.tapeDelayWindowMaxSmp = windowMaxSmp;
    }
    d.setParams(p);
    const std::vector<float> in = burstThenSilence(0.9f, 1024, 76800);  // 1.6 s
    const std::vector<float> out = render(d, in);
    // Late window 0.3-0.5 s after the burst: the legacy 16.7 ms loop has
    // already collapsed to its smear floor there (T60 0.1-0.6 s, and the
    // 0.70-clamped feedback crashes it further), while the 57.3 ms real
    // tank is still ringing (~T60 0.9 s). Chosen from the measured decay
    // envelopes: the ratio peaks ~16x here and both sides stay far from
    // the burst transient and the numerical floor.
    return rms(out, 14400, 9600);
  };

  const float realTank = lateTailRms(0.0, 0.0);      // mode-1 own window
  const float legacyLoop = lateTailRms(400.0, 800.0);  // the old clamp length
  std::cerr << "[tape-tank-length] realTank=" << realTank
            << " legacyLoop=" << legacyLoop
            << " ratio=" << (realTank / std::max(legacyLoop, 1e-12f))
            << std::endl;
  EXPECT_GT(realTank, 1e-4f)
      << "sanity: the Tape-mode tank must still ring at 0.3-0.5 s";
  EXPECT_GT(realTank, 8.0f * legacyLoop)
      << "Tape mode must decay over seconds like TapeEcho's spring, not the "
         "legacy 0.1-0.6 s clamp";
}

// ---------------------------------------------------------------------------
// Mode selector (kNumModes = 4): the Classic bit-identity gate against
// 964db018, mode distinctness, the Lush tank, and the factory seed presets.
// ---------------------------------------------------------------------------

namespace {

// --- Classic bit-identity gate ---------------------------------------------
//
// The goldens below were produced by rendering THIS EXACT spec through
// 964db018's SpringReverb -- the commit that predates the character pass --
// in a temporary git worktree (since removed), compiled with DspTests' exact
// flags (-O2 -g -fsigned-char -DNDEBUG -std=gnu++20, same JUCE checkout), and
// re-rendered through HEAD's mode 2 (Classic): all digests (3 param sets x
// L/R) matched bit-for-bit, for both the plain Classic law and the tapeClamps
// request (== 964's mode 1 -- the ENGINE law TapeEcho USED to pin; its
// spring=1 now additionally requests a real-tank delay window, see
// TapeEcho.cpp -- that equivalence is deliberately retired, the gate pins
// the shared recipe with the window unset).
//
// Gate scope: impulse + LCG noise-burst renders at three param sets spanning
// size/resonance/damping/coupling/spread/pitch/coils/stages/modRate/modDepth/
// width. Params are set EXPLICITLY on both sides: 964's NSDMI modRate was
// 0.05 and HEAD's is 0.0 -- the LAW must match, not the defaults.
// Stereo in/out only: the character pass added the mono lane-group coil
// split (a post-964 correctness change the task keeps in Classic); the
// stereo path is the shared law.
constexpr int kGateSamples = 96000;  // 2 s
constexpr uint32_t kGateSeed = 0xC1A51Cu;

struct GateParamSet {
  const char* name;
  double size, resonance, damping, coupling, spread, pitch;
  double coils, stages, modRate, modDepth, width;
};

// Three corners of the param space: mid, hot/large, small/damped.
const GateParamSet kGateSets[] = {
    {"A", 0.55, 0.72, 0.45, 0.30, 0.25, 0.50, 0.50, 0.40, 0.05, 0.40, 0.50},
    {"B", 0.80, 0.85, 0.20, 0.55, 0.40, 0.25, 0.30, 0.65, 0.30, 0.15, 0.75},
    {"C", 0.35, 0.50, 0.70, 0.10, 0.10, 0.75, 0.70, 0.20, 0.00, 0.60, 0.30},
};

struct GateGolden {
  const char* set;
  uint64_t digestL, digestR;
};

// 964db018 mode 0 (Standard) == HEAD mode 2 (Classic).
const GateGolden kClassicGoldens[] = {
    {"A", 0xC25EF00409A4DB4Dull, 0x714B922DFF029879ull},
    {"B", 0x0B49A06BBE1BC9E9ull, 0x21EEF078B659C136ull},
    {"C", 0x63183A88A80E7153ull, 0x598EFD5E0F759B24ull},
};

// 964db018 mode 1 (Tape) == HEAD mode 2 + tapeClamps with the DEFAULT
// (unset) delay window. TapeEcho's spring=1 no longer rides this exact law
// (it requests the [1500, 4000] real-tank window -- see TapeEcho.cpp); the
// ENGINE law stays gated.
const GateGolden kClampedGoldens[] = {
    {"A", 0x4B48E2C2D31224B9ull, 0x5507C5362D65E370ull},
    {"B", 0xAEB815758FA82A6Dull, 0x40263C4CD0E5A046ull},
    {"C", 0x32F6D9360DA542C6ull, 0xE99099F09F064753ull},
};

// The gate probe's LCG (not juce::Random): both sides of the gate drew the
// same input stream by construction.
struct GateLcg {
  uint64_t s = 0x0123456789ABCDEFull;
  float next() {
    s = s * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<float>(static_cast<int32_t>(s >> 33)) / 2147483648.0f;
  }
};

uint64_t gateFnv1a(const float* data, int n) {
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

SpringReverb::Params gateParams(const GateParamSet& ps, int mode,
                                bool tapeClamps) {
  SpringReverb::Params p;
  p.size = ps.size;
  p.resonance = ps.resonance;
  p.damping = ps.damping;
  p.coupling = ps.coupling;
  p.spread = ps.spread;
  p.pitch = ps.pitch;
  p.coils = ps.coils;
  p.stages = ps.stages;
  p.modRate = ps.modRate;
  p.modDepth = ps.modDepth;
  p.width = ps.width;
  p.mode = mode;
  p.tapeClamps = tapeClamps;
  return p;
}

const GateParamSet* gateSetFor(const char* name) {
  for (const auto& s : kGateSets)
    if (std::strcmp(s.name, name) == 0)
      return &s;
  return nullptr;
}

// Fill + render the gate spec in ONE process call: every per-block engine
// coefficient depends on the sample rate only, so the block size cannot
// change the output (the 964 probe and this test agree by construction).
void runGateRender(SpringReverb& fx, juce::AudioBuffer<float>& buf) {
  GateLcg lcg;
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

// The Classic law (mode 2) must reproduce 964db018's render sample-for-sample
// at every swept corner: fixed 223/307 density combs, one-pole damping,
// symmetric tanh, g = 2*width law, no boom/splash/envelope/glideDensity.
TEST(SpringReverbTest, ClassicModeIsBitIdenticalTo964db018) {
  for (const auto& g : kClassicGoldens) {
    const GateParamSet* ps = gateSetFor(g.set);
    ASSERT_NE(ps, nullptr) << "unknown golden set " << g.set;
    SpringReverb fx;
    fx.prepare(kFs);
    fx.reseedSprings(kGateSeed);
    fx.setParams(gateParams(*ps, SpringReverb::kClassic, false));
    juce::AudioBuffer<float> buf(2, kGateSamples);
    runGateRender(fx, buf);
    EXPECT_EQ(gateFnv1a(buf.getReadPointer(0), kGateSamples), g.digestL)
        << "set " << g.set << " L diverges from the 964db018 render";
    EXPECT_EQ(gateFnv1a(buf.getReadPointer(1), kGateSamples), g.digestR)
        << "set " << g.set << " R diverges from the 964db018 render";
  }
}

// The engine's Classic + tapeClamps law (mode 2 + the engine-internal
// tapeClamps request, DEFAULT delay window) must reproduce 964db018's
// TAPE-mode render sample-for-sample. NOTE: TapeEcho's spring=1 pin is
// deliberately retired -- it now requests a real-reverb delay window
// (TapeEcho.cpp); this gate pins the ENGINE law, which mode 1 (Tape) and
// the 964db018 goldens still use.
TEST(SpringReverbTest, ClassicTapeClampsIsBitIdenticalTo964TapeMode) {
  for (const auto& g : kClampedGoldens) {
    const GateParamSet* ps = gateSetFor(g.set);
    ASSERT_NE(ps, nullptr) << "unknown golden set " << g.set;
    SpringReverb fx;
    fx.prepare(kFs);
    fx.reseedSprings(kGateSeed);
    fx.setParams(gateParams(*ps, SpringReverb::kClassic, true));
    juce::AudioBuffer<float> buf(2, kGateSamples);
    runGateRender(fx, buf);
    EXPECT_EQ(gateFnv1a(buf.getReadPointer(0), kGateSamples), g.digestL)
        << "set " << g.set << " L diverges from the 964db018 Tape render";
    EXPECT_EQ(gateFnv1a(buf.getReadPointer(1), kGateSamples), g.digestR)
        << "set " << g.set << " R diverges from the 964db018 Tape render";
  }
}

namespace {

// maxdiff over v[a .. a+len) -- the sweep's pairwise-audibility law.
float spanMaxDiff(const std::vector<float>& a, const std::vector<float>& b,
                  int from, int len) {
  float d = 0.0f;
  for (size_t i = static_cast<size_t>(from);
       i < a.size() && i < static_cast<size_t>(from) + static_cast<size_t>(len);
       ++i)
    d = std::max(d, std::abs(a[i] - b[i]));
  return d;
}

// A seeded engine at `mode` over the shared Lush-test params: a fast-decaying
// spring (resonance 0.35) so anything sustained in the tail is the tank.
std::vector<float> renderSeededMode(int mode, const std::vector<float>& in,
                                    double resonance = 0.35) {
  SpringReverb fx;
  fx.prepare(kFs);
  fx.reseedSprings(0x5EED1234u);
  SpringReverb::Params p;
  p.size = 0.55;
  p.resonance = resonance;
  p.damping = 0.5;
  p.modRate = 0.0;
  p.mode = mode;
  fx.setParams(p);
  return render(fx, in);
}

}  // namespace

// Every mode must render audibly distinct from every other (the sweep's
// mode-axis law, pinned here directly: springReverbMode is not a paramsFor
// knob, so the aggregate sweep never renders the modes).
TEST(SpringReverbTest, AllFourModesRenderDistinctly) {
  const std::vector<float> in = burstThenSilence(0.9f, 1024, 8192);
  auto renderMode = [&](int mode) {
    SpringReverb fx;
    fx.prepare(kFs);
    fx.reseedSprings(0x5EED1234u);
    SpringReverb::Params p;
    p.size = 0.6;
    p.resonance = 0.5;
    p.damping = 0.5;
    p.coupling = 0.3;
    p.spread = 0.25;
    p.coils = 0.5;
    p.stages = 0.4;
    p.modRate = 0.2;
    p.modDepth = 0.4;
    p.width = 0.6;
    p.mode = mode;
    fx.setParams(p);
    return render(fx, in);
  };
  const std::vector<std::vector<float>> outs = {
      renderMode(SpringReverb::kStandard), renderMode(SpringReverb::kTape),
      renderMode(SpringReverb::kClassic), renderMode(SpringReverb::kLush)};
  for (int i = 0; i < SpringReverb::kNumModes; ++i)
    for (int j = i + 1; j < SpringReverb::kNumModes; ++j) {
      ASSERT_EQ(outs[i].size(), outs[j].size());
      const float d = spanMaxDiff(outs[i], outs[j], 0,
                                  static_cast<int>(outs[i].size()));
      EXPECT_GT(d, 1e-4f) << "modes " << i << "/" << j
                          << " render within the liveness floor (maxdiff "
                          << d << ")";
    }
}

// Lush (mode 3) mixes a tank UNDER the spring sum. Modes 0 and 3 share the
// spring law bit-for-bit (the tank is a parallel stage fed from the dry
// input), so their render diff IS the tank: silent until the tank's shortest
// line (97 ms) completes a lap, then audible and sustained past the spring's
// own fast decay -- and its level GLIDES up from zero (no jump at mode
// entry).
TEST(SpringReverbTest, LushTankIsAudibleUnderSpring) {
  const std::vector<float> in = burstThenSilence(0.9f, 1024, 16384);
  const std::vector<float> std0 = renderSeededMode(SpringReverb::kStandard, in);
  const std::vector<float> lush = renderSeededMode(SpringReverb::kLush, in);
  ASSERT_EQ(std0.size(), lush.size());

  // 1. Nothing before the first tank lap can complete (97 ms = 4656 samples
  //    at 48 kHz; the window ends at 4624): the tank level glides up from 0
  //    and its lines start cleared, so the early diff is exactly zero.
  EXPECT_EQ(spanMaxDiff(lush, std0, 1024, 3600), 0.0f)
      << "the tank must be silent until its shortest line completes a lap";
  // 2. Audible once the laps start landing (128-213 ms window).
  const float audible = spanMaxDiff(lush, std0, 6144, 4096);
  EXPECT_GT(audible, 1e-3f) << "the Lush tank must be audible under the spring";
  // 3. Sustained: at 256-341 ms the fast-decaying spring (resonance 0.35)
  //    has nearly died while the tank (loop 0.78) still rings -- the Lush
  //    tail must be the louder one.
  EXPECT_GT(rms(lush, 12288, 4096), rms(std0, 12288, 4096))
      << "the tank tail must outlast the spring's own decay";
  for (float s : lush)
    EXPECT_TRUE(std::isfinite(s)) << "the Lush render must stay finite";
}

// Fix-6 regression: the tank's push sources must feed the L-fed pair
// (lines 0, 2) from L and the R-fed pair (lines 1, 3) from R, matching the
// decode (outL = d0+d2, outR = d1+d3) -- lines 2/3 used to be crossed, which
// collapsed the first-pass stereo image toward mono. With an L-ONLY burst the
// tank contribution (Lush - Standard; the spring law is shared bit-for-bit
// across modes) must be:
//   (a) audible on L in the first lap (97-127 ms: line 0, L-fed);
//   (b) EXACTLY zero on R until the Hadamard feedback can bleed across --
//       the first nonzero R-fed reads are line 1 at 224 ms (97+127) and
//       line 3 at 308 ms (97+211), so 127-224 ms is bit-zero. Pre-fix the
//       crossed line 3 was L-fed and put a DIRECT L first lap (211 ms) on
//       R, making this window nonzero.
TEST(SpringReverbTest, LushTankPreservesInputImage) {
  // L-only burst: ch0 = the pluck, ch1 = silence.
  const std::vector<float> burst = burstThenSilence(0.9f, 1024, 16384);
  const size_t total = burst.size();

  auto renderStereoMode = [&](int mode) {
    SpringReverb fx;
    fx.prepare(kFs);
    fx.reseedSprings(0x5EED1234u);
    SpringReverb::Params p;
    p.size = 0.55;
    p.resonance = 0.35;
    p.damping = 0.5;
    p.modRate = 0.0;
    p.mode = mode;
    fx.setParams(p);
    std::vector<float> outL, outR;
    outL.reserve(total);
    outR.reserve(total);
    juce::AudioBuffer<float> buf(2, kBlock);
    for (size_t off = 0; off < total; off += static_cast<size_t>(kBlock)) {
      const int n = static_cast<int>(std::min<size_t>(kBlock, total - off));
      buf.clear();
      for (int i = 0; i < n; ++i) {
        buf.setSample(0, i, burst[off + static_cast<size_t>(i)]);
        buf.setSample(1, i, 0.0f);
      }
      fx.process(buf);
      for (int i = 0; i < n; ++i) {
        outL.push_back(buf.getSample(0, i));
        outR.push_back(buf.getSample(1, i));
      }
    }
    return std::make_pair(std::move(outL), std::move(outR));
  };

  const auto [stdL, stdR] = renderStereoMode(SpringReverb::kStandard);
  const auto [lushL, lushR] = renderStereoMode(SpringReverb::kLush);
  ASSERT_EQ(stdL.size(), lushL.size());
  std::vector<float> diffL(total), diffR(total);
  for (size_t i = 0; i < total; ++i) {
    diffL[i] = lushL[i] - stdL[i];
    diffR[i] = lushR[i] - stdR[i];
  }

  // 97 ms = 4656, 127 ms = 6096, 224 ms = 10752, 308 ms = 14784 @ 48 kHz.
  constexpr int kFirstLap = 4656;
  constexpr int kBleedStart = 10752;  // 97 + 127 ms: line 1's first feedback read
  // (a) the L-fed first lap is audible on L ...
  EXPECT_GT(peak(diffL, kFirstLap), 1e-3f)
      << "the tank's L-fed first lap must be audible on L";
  // ... and (b) R stays bit-exactly zero until the feedback bleed.
  float maxR = 0.0f;
  for (int i = kFirstLap; i < kBleedStart; ++i)
    maxR = std::max(maxR, std::abs(diffR[static_cast<size_t>(i)]));
  EXPECT_EQ(maxR, 0.0f)
      << "the R decode picked up L-fed content before the Hadamard bleed -- "
      << "the tank push/decode pair is crossed";
  // Sanity: past the bleed the tank IS live on R too (the window above is
  // not a dead tank).
  EXPECT_GT(peak(diffR, 14784), 0.0f);
}

// The tank level GLIDES on a mode switch (RackReverb's morph-coef class),
// never jumps: B (mode 0, switched to Lush mid-burst at sample 512) must be
// bit-identical to A (mode 0 throughout) across the switch -- the tank's
// first lap cannot complete for 97 ms and the spring law is shared -- then
// end up audibly lusher than A, with its tank contribution (the B-vs-A diff)
// ramping in rather than stepping.
//
// All three runs share ONE chunk-split structure (a flip at 512 splits the
// first chunk): the engine's fb glide is a per-call local restarting from
// fbGlide_ (SpringReverb.cpp process()), so mixed chunk sizes would inject a
// spring-path difference into every pair. Identical boundaries cancel it --
// the diffs below are pure tank.
TEST(SpringReverbTest, LushLevelGlidesOnModeSwitch) {
  const std::vector<float> in = burstThenSilence(0.9f, 1024, 16384);
  const int kSwitch = 512;
  // The first tank lap after the switch: 512 + 4656 = 5168 samples.
  const int kFirstLap = kSwitch + 4656;

  auto baseParams = [] {
    SpringReverb::Params p;
    p.size = 0.55;
    p.resonance = 0.35;
    p.damping = 0.5;
    p.modRate = 0.0;
    return p;
  };
  auto processChunk = [](SpringReverb& fx, const std::vector<float>& in,
                         size_t off, size_t n, std::vector<float>& out) {
    juce::AudioBuffer<float> buf(2, static_cast<int>(n));
    for (size_t i = 0; i < n; ++i) {
      buf.setSample(0, static_cast<int>(i), in[off + i]);
      buf.setSample(1, static_cast<int>(i), in[off + i]);
    }
    fx.process(buf);
    for (size_t i = 0; i < n; ++i)
      out.push_back(buf.getSample(0, static_cast<int>(i)));
  };
  // initialMode: the mode from sample 0. switchAt: the sample at which the
  // chunk is split and the mode flips to switchToMode. EVERY run uses the
  // same split (A flips 0 -> 0: a state-wise no-op that keeps the chunk
  // boundaries identical, so the fb-glide restart cancels in the diffs).
  auto renderRun = [&](int initialMode, int switchAt, int switchToMode) {
    SpringReverb fx;
    fx.prepare(kFs);
    fx.reseedSprings(0x5EED1234u);
    SpringReverb::Params p = baseParams();
    p.mode = initialMode;
    fx.setParams(p);
    std::vector<float> out;
    out.reserve(in.size());
    size_t off = 0;
    bool flipped = false;
    while (off < in.size()) {
      const size_t n = std::min<size_t>(static_cast<size_t>(kBlock),
                                        in.size() - off);
      if (switchAt >= 0 && !flipped &&
          off + n > static_cast<size_t>(switchAt)) {
        processChunk(fx, in, off, static_cast<size_t>(switchAt) - off, out);
        off += static_cast<size_t>(switchAt) - off;
        SpringReverb::Params p3 = baseParams();
        p3.mode = switchToMode;
        fx.setParams(p3);
        flipped = true;
        continue;
      }
      processChunk(fx, in, off, n, out);
      off += n;
    }
    return out;
  };

  const std::vector<float> a =
      renderRun(SpringReverb::kStandard, kSwitch, SpringReverb::kStandard);
  const std::vector<float> b =
      renderRun(SpringReverb::kStandard, kSwitch, SpringReverb::kLush);
  ASSERT_EQ(a.size(), b.size());

  // 1. No pre-jump: B is bit-identical to A up to the switch...
  EXPECT_EQ(spanMaxDiff(b, a, 0, kSwitch), 0.0f)
      << "samples before the mode switch must be bit-identical";
  // 2. ...and across the switch until the tank's first lap can complete: the
  //    mode change itself is click-free (shared spring law + silent tank).
  EXPECT_EQ(spanMaxDiff(b, a, kSwitch, kFirstLap - kSwitch - 32), 0.0f)
      << "the switch must not jump the output before the tank's first lap";
  // 3. The glide reaches its target: B's late tail (256-341 ms) is louder
  //    than A's (the tank, fed by the burst's second half, still rings).
  EXPECT_GT(rms(b, 12288, 4096), rms(a, 12288, 4096))
      << "the glided-in tank must end up audible";
  // 4. Ramp, not step: the tank contribution's peak envelope in the first
  //    1024 samples after the first lap is below the envelope a lap later --
  //    the level is still gliding up (and the lines still filling), so the
  //    entry grows instead of jumping to full level.
  auto envPeak = [&](const std::vector<float>& d, int from, int len) {
    float p = 0.0f;
    for (size_t i = static_cast<size_t>(from);
         i < d.size() && i < static_cast<size_t>(from) + static_cast<size_t>(len);
         ++i)
      p = std::max(p, std::abs(d[i]));
    return p;
  };
  std::vector<float> d(a.size());
  for (size_t i = 0; i < a.size(); ++i)
    d[i] = b[i] - a[i];
  const float early = envPeak(d, kFirstLap, 1024);
  const float later = envPeak(d, kFirstLap + 1024, 3072);
  std::cout << "[lush-glide] earlyEnv=" << early << " laterEnv=" << later
            << std::endl;
  EXPECT_LT(early, later)
      << "the tank contribution must RAMP in after the first lap (the level "
         "would be jumping to full if not)";
  for (float s : b)
    EXPECT_TRUE(std::isfinite(s));
}

// The Lush tank is NaN-gated like the spring: poison the input, the render
// stays finite and recovers (a clean burst afterwards still rings).
TEST(SpringReverbTest, LushFiniteUnderNaNInput) {
  SpringReverb fx;
  fx.prepare(kFs);
  fx.reseedSprings(0x5EED1234u);
  SpringReverb::Params p;
  p.mode = SpringReverb::kLush;
  fx.setParams(p);
  std::vector<float> in = burstThenSilence(0.9f, 512, 8192);
  in[200] = std::numeric_limits<float>::quiet_NaN();
  in[300] = std::numeric_limits<float>::infinity();
  in[350] = -std::numeric_limits<float>::infinity();
  const std::vector<float> out = render(fx, in);
  for (size_t i = 450; i < out.size(); ++i)
    EXPECT_TRUE(std::isfinite(out[i])) << "sample " << i
                                       << " must recover after the poison";
  const std::vector<float> in2 = burstThenSilence(0.9f, 512, 16384);
  const std::vector<float> out2 = render(fx, in2);
  EXPECT_GT(peak(out2, 512), 1e-3f) << "the tank must still ring after poison";
  for (float s : out2)
    EXPECT_TRUE(std::isfinite(s));
}

// The 6 factory spring rows (NodeView.cpp's presetFactoryTable
// springReverb branch -- the rows are duplicated here; the table is static UI
// code with no test seam): Default (the EXACT fresh-insert NSDMI, the
// 2026-12-15 default-preset law) + the 5 characters. Applied through the
// exact struct the UI's apply path produces (ChainBlock::springReverbParams()),
// each seed must reach the engine at its pinned mode and render a finite,
// audible spring.
TEST(SpringReverbTest, FactoryPresetSeedsApplyAndRender) {
  struct Seed {
    const char* name;
    int mode;
    double size, resonance, damping, coupling, spread, pitch;
    double coils, stages, modRate, width, modDepth;
  };
  const Seed seeds[] = {
      {"Default",      0, 0.50, 0.65, 0.40, 0.20, 0.20, 0.50, 0.167, 0.12, 0.00, 0.50, 0.40},
      {"Tape Spring",  1, 0.50, 0.70, 0.75, 0.30, 0.20, 0.45, 0.25, 0.50, 0.00, 0.50, 0.40},
      {"Classic '63",  2, 0.55, 0.72, 0.55, 0.25, 0.25, 0.50, 0.30, 0.30, 0.15, 0.50, 0.35},
      {"Lush Tank",    3, 0.60, 0.78, 0.45, 0.40, 0.35, 0.42, 0.45, 0.35, 0.20, 0.60, 0.40},
      {"Studio Boing", 0, 0.45, 0.80, 0.35, 0.35, 0.30, 0.55, 0.60, 0.25, 0.30, 0.55, 0.50},
      // Console Bed: seed raised 0.05 -> 0.18 with the NodeView table so the
      // retuned musical law still lands at ~0.26 Hz (the old 0.05 seed gave
      // 0.25 Hz under the legacy 0..100 Hz law) -- meaning-preserving.
      {"Console Bed",  0, 0.70, 0.85, 0.70, 0.15, 0.15, 0.35, 0.35, 0.50, 0.18, 0.45, 0.25},
  };
  for (const auto& s : seeds) {
    SCOPED_TRACE(s.name);
    ChainBlock blk(std::string(s.name), ChainBlockType::EFFECT);
    blk.springSize = s.size;
    blk.springResonance = s.resonance;
    blk.springDamping = s.damping;
    blk.springCoupling = s.coupling;
    blk.springSpread = s.spread;
    blk.springPitch = s.pitch;
    blk.springCoils = s.coils;
    blk.springStages = s.stages;
    blk.springModRate = s.modRate;
    blk.springWidth = s.width;
    blk.springModDepth = s.modDepth;
    blk.springReverbMode = s.mode;
    blk.springReverb.prepare(kFs);
    blk.springReverb.reseedSprings(0x5EED1234u);
    blk.springReverb.setParams(blk.springReverbParams());
    EXPECT_EQ(blk.springReverb.params().mode, s.mode)
        << "the seed's pinned mode did not reach the engine";
    const std::vector<float> out =
        render(blk.springReverb, burstThenSilence(0.9f, 1024, 8192));
    for (float v : out)
      EXPECT_TRUE(std::isfinite(v)) << "the seed render must stay finite";
    EXPECT_GT(peak(out, 1024), 1e-3f) << "the seed must render an audible tail";
  }
}
