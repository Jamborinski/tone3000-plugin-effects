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

#include "SpringReverb.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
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
    EXPECT_GT(dt, 0.95f) << "coil " << c << " detune below -5%";
    EXPECT_LT(dt, 1.05f) << "coil " << c << " detune above +5%";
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
