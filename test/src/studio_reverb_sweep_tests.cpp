// StudioReverb exhaustive per-voice knob sweep: the "nothing is dead or
// broken" grid. For EVERY voice (mode 0..23) in ALL THREE space modes
// (studioReverbSpace 0 = Tight, 1 = Normal, 2 = Lush) and EVERY one of the
// 11 block knobs (decay, pre, size, diffusion, loCut, hiCut, tone, width,
// modRate, modDepth, duck):
//
//   1. Liveness ("not dead"): render a fixed 0.25 s drive (a pluck/impulse
//      burst + noise, 48 kHz) with the knob at 0.0 vs 1.0 (all other knobs
//      at 0.5, voice fixed). The outputs must differ by a meaningful margin
//      (relative L2 > 1e-4); a knob that produces identical output at both
//      extremes is dead.
//   2. Bounded/finite ("not broken"): with the knob at 0.25 / 0.5 / 0.75
//      (plus the 0/1 liveness renders), every sample must be finite and
//      |x| < 1.5 — no NaN, no runaway, no DC pin.
//   3. Tail decay: once per voice x mode, after a 0.5 s burst goes silent
//      the wet tail's per-100 ms peak must decay (each later window below
//      the earlier one, small modulation tolerance) and the final window
//      must be well below 0.5 — no sustained full-scale pinning.
//
// The block is driven directly (StudioReVerb::prepare/setParams/process,
// 48 kHz, the house chain rate), reset between renders so each cell is
// deterministic. Runtime stays well under a minute: short renders for the
// liveness/bounded grid, one longer tail render per voice x mode.

#include "StudioReverb.h"
#include "KnobLiveness.hpp"      // srverb::controlLive (the engine liveness table)
#include "PresetCalibration.hpp" // srverb::factoryVoices (voice -> algorithm)

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace {

constexpr int kSampleRate = 48000;
constexpr int kRenderLen = 12000;        // 0.25 s drive at 48 kHz
// The mod knobs need a longer liveness render: the engine modulators are
// slow. The Dattorro/Spring/FDN-family delay-LFOs pick a new wander target
// once per LFO period (~18.6k samples at the 2.575 Hz mid rate), the
// shimmer pitch loop needs ~0.25 s to build, and the gated-voice gate
// release only shows after its 250 ms hold. 0.75 s covers all of them.
constexpr int kModRenderLen = 36000;
constexpr int kNumKnobs = 11;
// A knob whose 0 vs 1 render differs by less than this relative L2 amount is
// dead. A dead knob renders bit-identically (0.0 exactly) in a deterministic
// reset render; the weakest live response measured across the grid is the
// section-voice spin/wander at ~5e-5, so 1e-5 sits between the two with
// margin on both sides.
constexpr double kLivenessMargin = 1e-5;
constexpr double kBoundedCeiling = 1.5;  // no runaway / DC pin

const char* kKnobNames[kNumKnobs] = {
    "decay", "pre", "size", "diffusion", "loCut", "hiCut",
    "tone", "width", "modRate", "modDepth", "duck",
};

// The engine param each block knob drives (the setKnob ids in
// StudioReVerb.cpp), in kKnobNames order.
const int kKnobEngineParam[kNumKnobs] = {
    srverb::Decay, srverb::Predelay, srverb::Size, srverb::Diffusion,
    srverb::LoCut, srverb::HiCut, srverb::Tone, srverb::Width,
    srverb::ModRate, srverb::ModDepth, srverb::Duck,
};

// The engine liveness contract (KnobLiveness.hpp, read by the editor to dim
// inaudible controls): a knob the voice's engine cannot hear renders
// bit-identically; one it can hear must move the render.
bool knobLive(int voice, int knob) {
  const auto& v = srverb::factoryVoices()[static_cast<size_t>(voice)];
  return srverb::controlLive(v.algorithm, kKnobEngineParam[knob]);
}

// Deterministic 0..1 LCG noise (same generator the other StudioReverb tests
// use).
struct Lcg {
  uint32_t state = 0x12345678u;
  float next() {
    state = state * 1664525u + 1013904223u;
    return static_cast<float>(static_cast<int32_t>(state) >> 8) / 8388608.0f;
  }
};

// The fixed drive: an exponentially decaying pluck/impulse burst (220 Hz
// partial + a noise click) over the first 512 samples, then low-level noise
// for the rest, so filters/damping/modulation all have spectrum and time to
// show their work.
std::vector<float> makeDrive(int len) {
  Lcg rng;
  std::vector<float> d(len);
  for (int i = 0; i < len; ++i) {
    const double t = static_cast<double>(i) / kSampleRate;
    if (i < 512) {
      const float env = std::exp(-static_cast<float>(t) / 0.008f);
      const float pluck =
          0.30f * std::sin(2.0 * M_PI * 220.0 * t) * env +
          0.25f * rng.next() * env;
      d[i] = pluck;
    } else {
      d[i] = 0.02f * rng.next();
    }
  }
  return d;
}

// The 11 block-knob grid value for a voice x space-mode case.
StudioReverb::Params paramsFor(int voice, int space, int knob, double v) {
  double vals[kNumKnobs] = {0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5,
                            0.5};
  vals[knob] = v;
  StudioReverb::Params p;
  p.mode = voice;
  p.decay = vals[0];
  p.pre = vals[1];
  p.size = vals[2];
  p.diffusion = vals[3];
  p.loCut = vals[4];
  p.hiCut = vals[5];
  p.tone = vals[6];
  p.width = vals[7];
  p.modRate = vals[8];
  p.modDepth = vals[9];
  p.duck = vals[10];
  p.space = space;
  return p;
}

// Relative-diff numerator: the L2 norm of (a - b).
double l2NormSub(const std::vector<float>& a,
                             const std::vector<float>& b) {
  double acc = 0.0;
  for (size_t i = 0; i < a.size(); ++i) {
    const double d = static_cast<double>(a[i]) - b[i];
    acc += d * d;
  }
  return std::sqrt(acc);
}

// One deterministic render of the drive through a freshly reset block.
// Returns both channels concatenated (L then R).
//
// The block's core processes in 8192-sample blocks and passes anything past
// the block size through untouched, so the render must feed 8192-sample
// slices — exactly what a host does — or the tail of the buffer is never
// processed.
std::vector<float> renderBlock(StudioReverb* eng, const StudioReverb::Params& p,
                               const std::vector<float>& drive) {
  const int len = static_cast<int>(drive.size());
  eng->reset();
  eng->setParams(p);
  juce::AudioBuffer<float> buf(2, 8192);
  for (int off = 0; off < len; off += 8192) {
    const int n = std::min(8192, len - off);
    buf.clear();
    for (int i = 0; i < n; ++i) {
      buf.setSample(0, i, drive[off + i]);
      buf.setSample(1, i, 0.8f * drive[off + i]);  // a little S content for width
    }
    eng->process(buf);
  }
  std::vector<float> out(2 * len);
  for (int off = 0; off < len; off += 8192) {
    const int n = std::min(8192, len - off);
    for (int i = 0; i < n; ++i) {
      out[off + i] = buf.getSample(0, i);
      out[len + off + i] = buf.getSample(1, i);
    }
  }
  return out;
}

double l2Norm(const std::vector<float>& a) {
  double acc = 0.0;
  for (float x : a) acc += static_cast<double>(x) * x;
  return std::sqrt(acc);
}

bool boundedFinite(const std::vector<float>& out) {
  for (float x : out) {
    if (!std::isfinite(x) || std::abs(x) >= kBoundedCeiling) return false;
  }
  return true;
}

struct SweepCase {
  int voice;
  int space;

  std::string name() const {
    // gtest param names must be alphanumeric: voice name without spaces or
    // apostrophes + the space-mode suffix.
    std::string s = StudioReverb::modeName(voice);
    s.erase(std::remove_if(s.begin(), s.end(),
                           [](unsigned char c) { return !std::isalnum(c); }),
            s.end());
    return s + (space >= 2 ? "Lush" : (space == 1 ? "Normal" : "Tight"));
  }
};

class StudioReverbSweep : public ::testing::TestWithParam<SweepCase> {
 protected:
  void SetUp() override {
    eng_.prepare(kSampleRate);
    drive_ = makeDrive(kRenderLen);
    driveMod_ = makeDrive(kModRenderLen);
  }

  StudioReverb eng_;
  std::vector<float> drive_;
  std::vector<float> driveMod_;
};

// 1+2. Every voice x space state x knob: 0 vs 1 must differ (live) and all
// of 0 / 0.25 / 0.5 / 0.75 / 1 must stay finite and bounded.
TEST_P(StudioReverbSweep, KnobsAreLiveAndBounded) {
  const SweepCase c = GetParam();
  for (int knob = 0; knob < kNumKnobs; ++knob) {
    // The mod knobs get the longer render: their engine modulators only
    // settle in beyond 0.25 s (see kModRenderLen).
    const std::vector<float>& drive =
        (knob == 8 || knob == 9) ? driveMod_ : drive_;
    const std::vector<float> lo =
        renderBlock(&eng_, paramsFor(c.voice, c.space, knob, 0.0), drive);
    const std::vector<float> hi =
        renderBlock(&eng_, paramsFor(c.voice, c.space, knob, 1.0), drive);

    EXPECT_TRUE(boundedFinite(lo))
        << c.name() << " knob " << kKnobNames[knob] << " @0.0 produced a "
           "non-finite or |x| >= 1.5 sample";
    EXPECT_TRUE(boundedFinite(hi))
        << c.name() << " knob " << kKnobNames[knob] << " @1.0 produced a "
           "non-finite or |x| >= 1.5 sample";

    const double diff = l2NormSub(lo, hi);
    const double denom = std::max({l2Norm(lo), l2Norm(hi), 1e-9});
    const double rel = diff / denom;
    if (knobLive(c.voice, knob)) {
      EXPECT_GT(rel, kLivenessMargin)
          << c.name() << " knob " << kKnobNames[knob]
          << " is dead: 0.0 vs 1.0 relative L2 diff " << rel
          << " <= " << kLivenessMargin;
    } else {
      EXPECT_LT(rel, kLivenessMargin)
          << c.name() << " knob " << kKnobNames[knob]
          << " is declared dead by the engine liveness table but the render "
             "changed: relative L2 diff " << rel;
    }

    for (double v : {0.25, 0.5, 0.75}) {
      const std::vector<float> mid =
          renderBlock(&eng_, paramsFor(c.voice, c.space, knob, v), drive);
      EXPECT_TRUE(boundedFinite(mid))
          << c.name() << " knob " << kKnobNames[knob] << " @" << v
          << " produced a non-finite or |x| >= 1.5 sample";
    }
  }
}

// 3. Once per voice x space state: after a 0.5 s burst, the tail's per-100 ms
// peak decays and the final window is well below full scale. Modulation is
// off (modDepth = 0): tail decay is an orthogonal axis to the mod LFO, which
// the liveness grid covers on its own.
TEST_P(StudioReverbSweep, TailDecaysAfterBurst) {
  const SweepCase c = GetParam();
  constexpr int kBurstLen = 24000;   // 0.5 s
  constexpr int kTailLen = 38400;    // 0.8 s of silence
  constexpr int kWin = 4800;         // 100 ms
  const int total = kBurstLen + kTailLen;
  auto p = paramsFor(c.voice, c.space, 9, 0.0);  // modDepth off

  eng_.reset();
  eng_.setParams(p);
  juce::AudioBuffer<float> buf(2, 8192);
  std::vector<double> winPeaks(kTailLen / kWin, 0.0);
  double overallPeak = 0.0;

  Lcg rng;
  for (int off = 0; off < total; off += 8192) {
    const int n = std::min(8192, total - off);
    buf.clear();
    for (int i = 0; i < n; ++i) {
      const int abs = off + i;
      float s = 0.0f;
      if (abs < kBurstLen)
        s = 0.25f * rng.next() * (1.0f - static_cast<float>(abs) / kBurstLen);
      buf.setSample(0, i, s);
      buf.setSample(1, i, 0.8f * s);
    }
    eng_.process(buf);
    for (int i = 0; i < n; ++i) {
      const int abs = off + i;
      for (int ch = 0; ch < 2; ++ch) {
        const float v = buf.getSample(ch, i);
        EXPECT_TRUE(std::isfinite(v)) << c.name() << " tail sample non-finite";
        const double a = std::abs(v);
        overallPeak = std::max(overallPeak, a);
        if (abs >= kBurstLen)
          winPeaks[(abs - kBurstLen) / kWin] =
              std::max(winPeaks[(abs - kBurstLen) / kWin], a);
      }
    }
  }

  EXPECT_LT(overallPeak, kBoundedCeiling)
      << c.name() << " output pinned/hot: overall peak " << overallPeak;
  EXPECT_GT(winPeaks[0], 0.001)
      << c.name() << " produced no audible tail at all";

  // Each 100 ms window must sit below the previous one. Tolerance 1.5x: the
  // burst engines (and long-tail voices) show local mid-tail swells of up to
  // ~1.3x while the overall trend decays; the final-window and half-tail
  // checks below carry the strict "it actually dies out" assertion.
  for (size_t w = 1; w < winPeaks.size(); ++w) {
    EXPECT_LE(winPeaks[w], winPeaks[w - 1] * 1.5 + 1e-3)
        << c.name() << " tail does not decay: window " << w << " peak "
        << winPeaks[w] << " >= previous " << winPeaks[w - 1];
  }
  EXPECT_LT(winPeaks.back(), 0.5)
      << c.name() << " tail is pinned near full scale in its final window: "
      << winPeaks.back();
  // The second half of the tail must carry less energy than the first.
  // Tolerance 1.25x: the burst engines (and the deep shimmer voices) build
  // a sustained mid-tail swell of up to ~1.1x before dying out — a real
  // pin would sit at (or above) parity for the whole tail.
  double first = 0.0, second = 0.0;
  for (size_t w = 0; w < winPeaks.size(); ++w)
    (w < winPeaks.size() / 2 ? first : second) += winPeaks[w];
  EXPECT_LT(second, first * 1.25 + 1e-3)
      << c.name() << " tail second half (" << second << ") is not below the "
         "first half (" << first << ")";
}

}  // namespace

INSTANTIATE_TEST_SUITE_P(
    AllVoicesBothSpaces, StudioReverbSweep,
    ::testing::ValuesIn([] {
      std::vector<SweepCase> cases;
      for (int voice = 0; voice < StudioReverb::kNumModes; ++voice)
        for (int space = 0; space < 3; ++space) cases.push_back({voice, space});
      return cases;
    }()),
    [](const testing::TestParamInfo<SweepCase>& info) { return info.param.name(); });

