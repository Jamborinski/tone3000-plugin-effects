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
#include <cmath>
#include <cstdint>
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
      EXPECT_GT(std::abs(full.first[i] - full.second[i]), 0.0f) << "i=" << i;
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
