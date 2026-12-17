// RetroReverb (EffectKind::RetroReverb): the 28-program modelled retro reverb
// (6 base characters + 22 extended characters).
// engine (RetroReverb.h). Exercises the engine directly, the way
// overdrive_tests.cpp drives Overdrive: the params clamp, zero latency, the
// per-program boundedness/finite over a full knob sweep, the decay tail
// scaling, the pre-delay onset shift, and the real chain path
// (wave.process -> retroReverb.process -> mix). Every program stays bounded
// and finite across the sweep, and every program produces a non-silent tail.
//
// The engine runs at its native 48 kHz (the house 48k chain domain). A chain
// rate that is neither 48 kHz nor an integer x2/x4/x8 multiple (e.g. a 44.1k
// chain) leaves the block unprepared and process() passes the dry through
// untouched; chain-oversampling rates (48k x {2,4,8}) round-trip each block
// through the in-block ChainOversampler island (decimate -> engine ->
// interpolate) instead -- pinned by OversamplingIslandWetTail and
// OversamplingChainMatchesBaseRate.

#include "RetroReverb.h"
#include "Wave.h"
#include "Processor.h"
#include "ChainBlock.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

constexpr int kBlock = 4096;

// kFs (48000) comes from test_helpers.h.

// Render `in` (per-sample mono, pushed identically to both channels) through
// the engine in `block`-sized blocks, returning channel 0 in order. The last
// chunk runs a full block (zeros past the input) and collects only `in`.
std::vector<float> renderWithBlock(RetroReverb& d, const std::vector<float>& in,
                                   int block) {
  juce::AudioBuffer<float> buf(2, block);
  std::vector<float> out;
  out.reserve(in.size());
  for (size_t off = 0; off < in.size(); off += static_cast<size_t>(block)) {
    const int n = static_cast<int>(std::min<size_t>(block, in.size() - off));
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

// The house block size (the chain-domain block the engine tests render in).
std::vector<float> render(RetroReverb& d, const std::vector<float>& in) {
  return renderWithBlock(d, in, kBlock);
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

// Liveness-test burst geometry: the excitation length and the tail window the
// fader-liveness tests measure over. Was a 16000/8192 magic pair repeated
// inline in every liveness test.
constexpr int kBurstLen = 16000;
constexpr int kTailLen = 8192;

// Tail-window RMS difference of two renders: RMS(a - b) over
// [kBurstLen, end). The shared liveness metric (was a lambda duplicated in
// three tests plus two inline diff/base loops).
double tailDiffRms(const std::vector<float>& a, const std::vector<float>& b) {
  const size_t n = a.size() > static_cast<size_t>(kBurstLen)
                       ? a.size() - static_cast<size_t>(kBurstLen)
                       : 0;
  if (n == 0) return 0.0;
  double diff = 0.0;
  for (size_t i = kBurstLen; i < a.size(); ++i) {
    const double d = static_cast<double>(a[i]) - b[i];
    diff += d * d;
  }
  return std::sqrt(diff / static_cast<double>(n));
}

// Tail-window RMS of one render: RMS(a) over [kBurstLen, end) -- the energy
// denominator the pre-delay / XL-decay liveness tests divide by.
double tailRms(const std::vector<float>& a) {
  const size_t n = a.size() > static_cast<size_t>(kBurstLen)
                       ? a.size() - static_cast<size_t>(kBurstLen)
                       : 0;
  if (n == 0) return 0.0;
  double sum = 0.0;
  for (size_t i = kBurstLen; i < a.size(); ++i) {
    const double x = static_cast<double>(a[i]);
    sum += x * x;
  }
  return std::sqrt(sum / static_cast<double>(n));
}

// One continuous fader of RetroReverb::Params: name, struct default, and an
// absolute-value setter. Mode is NOT a fader -- it is the program axis the
// tests loop over. Shared by the corner-extremes and live-sweep tests.
struct Fader {
  const char* name;
  double def;
  void (*set)(RetroReverb::Params&, double);
};
const std::vector<Fader>& faders() {
  static const std::vector<Fader> t = {
      {"decay", 0.5, [](RetroReverb::Params& p, double v) { p.decay = v; }},
      {"pre", 0.2, [](RetroReverb::Params& p, double v) { p.pre = v; }},
      {"diffusion", 0.15,
       [](RetroReverb::Params& p, double v) { p.diffusion = v; }},
      {"crossover", 0.5,
       [](RetroReverb::Params& p, double v) { p.crossover = v; }},
      {"treble", 0.5, [](RetroReverb::Params& p, double v) { p.treble = v; }},
      {"mid", 0.5, [](RetroReverb::Params& p, double v) { p.mid = v; }},
      {"bass", 0.5, [](RetroReverb::Params& p, double v) { p.bass = v; }},
      {"modRate", 0.25,
       [](RetroReverb::Params& p, double v) { p.modRate = v; }},
      {"modDepth", 0.4,
       [](RetroReverb::Params& p, double v) { p.modDepth = v; }},
      {"dirt", 0.0, [](RetroReverb::Params& p, double v) { p.dirt = v; }},
      {"width", 0.5, [](RetroReverb::Params& p, double v) { p.width = v; }},
  };
  return t;
}

// Sample-exact render comparison: mismatch count (IEEE equality, so +/-0.0
// compare equal), first mismatching index, max abs difference.
struct RenderDiff {
  size_t mismatches = 0;
  size_t first = 0;
  float maxAbs = 0.0f;
};
RenderDiff diffRenders(const std::vector<float>& a, const std::vector<float>& b) {
  RenderDiff d;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    d.maxAbs = std::max(d.maxAbs, std::abs(a[i] - b[i]));
    if (a[i] != b[i]) {
      if (d.mismatches == 0) d.first = i;
      ++d.mismatches;
    }
  }
  return d;
}

// One block's row in the chain-state payload, by id (the amp_persist_tests
// pattern).
juce::var chainBlockRow(TONE3000Processor& proc, const juce::String& blockId) {
  const juce::var state = proc.getChainState(-1);
  for (const auto* laneKey : {"chain", "chainRight"})
    if (const auto* lane = state[laneKey].getArray())
      for (const auto& item : *lane)
        if (item["blockId"].toString() == blockId)
          return item;
  return {};
}

// --- Full-processor rig helpers (the chain-path tests) ---------------------

// Global oversampling exactly as a host sets it (the eq_chain_rate_tests
// pattern): MUST run before prepareToPlay -- the chain domain (rate and
// block size) is sized from it.
void setOversampling(TONE3000Processor& proc, int factor) {
  const bool on = factor > 1;
  proc.parameters.getParameter("osEnabled")->setValueNotifyingHost(on ? 1.0f : 0.0f);
  if (on) {
    const int choiceIndex = factor == 2 ? 0 : factor == 4 ? 1 : 2;
    proc.parameters.getParameter("osFactor")->setValueNotifyingHost(choiceIndex / 2.0f);
  }
}

// Fresh processor + ONE RetroReverb block + `overrides` (stored
// setBlockParam values), input gate off, prepared at `hostRate` with global
// oversampling `osFactor`. Returns the block id.
std::string makeRig(TONE3000Processor& proc,
                    const std::vector<std::pair<std::string, double>>& overrides,
                    double hostRate = kFs, int osFactor = 1, int blockSize = 512) {
  proc.setPlayConfigDetails(2, 2, hostRate, blockSize);
  if (osFactor > 1)
    setOversampling(proc, osFactor);
  proc.prepareToPlay(hostRate, blockSize);
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;  // the input gate must not mask the probe (sweep convention)
  const auto id = proc.addEffectBlock(EffectKind::RetroReverb, "left", 0);
  if (id.empty())
    throw std::runtime_error("addEffectBlock rejected RetroReverb");
  for (const auto& [k, v] : overrides)
    if (!proc.setBlockParam(id, k, v))
      throw std::runtime_error(std::string("setBlockParam rejected: ") + k);
  return id;
}

// Prime `primeBlocks` silent blocks (the wet-fade 25 ms + mix 50 ms smoothers
// settle within ~85 ms), then render `in` (mono, mirrored stereo) in
// blockSize chunks; returns {left, right}. Mirrors render()'s partial-block
// handling.
std::pair<std::vector<float>, std::vector<float>> renderRig(
    TONE3000Processor& proc, const std::vector<float>& in, int blockSize = 512,
    int primeBlocks = 8) {
  juce::AudioBuffer<float> buf(2, blockSize);
  juce::MidiBuffer midi;
  std::vector<float> l, r;
  l.reserve(in.size());
  r.reserve(in.size());
  const int primeSamples = primeBlocks * blockSize;
  for (int off = -primeSamples; off < static_cast<int>(in.size()); off += blockSize) {
    buf.clear();
    const size_t base = off >= 0 ? static_cast<size_t>(off) : 0;
    const int n = off >= 0
                      ? static_cast<int>(std::min<size_t>(blockSize, in.size() - base))
                      : 0;
    for (int i = 0; i < n; ++i) {
      buf.setSample(0, i, in[base + static_cast<size_t>(i)]);
      buf.setSample(1, i, in[base + static_cast<size_t>(i)]);
    }
    proc.processBlock(buf, midi);
    for (int i = 0; i < n; ++i) {
      l.push_back(buf.getSample(0, i));
      r.push_back(buf.getSample(1, i));
    }
  }
  return {l, r};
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
  // Saturation ceilings (MEASURED, stage-1 Alt wave; m8 re-measured after
  // the audition-fix cap revert): with this test's own
  // excitation the loop-sum clamp fired on exactly two programs in both
  // states — mode 8 (max 388: Alt-on decay=1 dirt=1 post-revert, was 996 at
  // cap_alt 0.99; off-state max 221) and
  // mode 21 (max 2); the other 26 programs stayed at 0. The ceiling is
  // >= 25x the worst measured count (10000 / 388 = 25.8x) and covers both
  // states; a runaway loop trips it by orders of magnitude. Campaign
  // cross-check (run6 peak sweep, decay=0.5 amp=0.5 window): m8=343, m21=51,
  // all others 0 — same two programs, same order.
  constexpr uint64_t kSatCeiling = 10000;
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
        EXPECT_LT(d.saturationCount(mode), kSatCeiling) << "mode=" << mode;
      }
    }
  }
  // Alt dimension (stage 1): the 22 extended programs with the alternate
  // voicing ON — the same bounded/finite contract, the same saturation
  // ceiling, both states checked (the seam counts the engine's in-loop
  // sum-clamp events since arm/reset).
  for (int mode = 6; mode < RetroReverb::kNumModes; ++mode) {
    for (double decay = 0.0; decay <= 1.0001; decay += 0.5) {
      for (double dirt = 0.0; dirt <= 1.0001; dirt += 1.0) {
        RetroReverb d;
        d.prepare(kFs);
        RetroReverb::Params p;
        p.mode = mode;
        p.alt = 1.0;
        p.decay = decay;
        p.dirt = dirt;
        d.setParams(p);
        const auto out = render(d, in);
        for (float s : out)
          EXPECT_TRUE(std::isfinite(s)) << "mode=" << mode << " alt";
        EXPECT_LT(peak(out), 100.0f) << "mode=" << mode << " alt";
        EXPECT_LT(d.saturationCount(mode), kSatCeiling) << "mode=" << mode << " alt";
      }
    }
  }
}

// P3: more decay = a longer, louder tail. The RMS of the tail further out is
// higher for a longer decay.
TEST(RetroReverbTest, DecayIncreasesTail) {
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);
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
  // Measure the tail RMS well after the burst.
  const float rmsLo = rms(outLo, kBurstLen, 4096);
  const float rmsHi = rms(outHi, kBurstLen, 4096);
  EXPECT_GT(rmsHi, rmsLo);
}

// P4: the pre-delay control is live. The engine implements pre-delay by
// repositioning early taps inside the feedback network (hall.cpp: the setting
// indexes a tap-offset table and shifts two tap offsets by 20*(predelay_ms-24)
// samples), not by a pure delay-line gate. So the energy in a fixed window is
// not monotonic in the setting; the defensible property is that sweeping the
// control measurably changes the response while staying bounded + finite.
TEST(RetroReverbTest, PreDelayIsLive) {
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);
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
  const double diffRms = tailDiffRms(outA, outB);
  const double baseRms = tailRms(outA);
  std::cout << "  [pre-delay] baseRms=" << baseRms << " diffRms=" << diffRms << std::endl;
  EXPECT_GT(baseRms, 1e-5);
  EXPECT_GT(diffRms, 0.05 * baseRms) << "pre-delay=1 must measurably change the response";
}

// P5: the converter dirt (Damp) audibly changes the tail while keeping it
// bounded: the dirt=1 render differs from dirt=0 and stays finite/bounded.
TEST(RetroReverbTest, DampChangesTone) {
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);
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
  for (size_t i = kBurstLen; i < outClean.size(); ++i)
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
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);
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
  const double diffRms = tailDiffRms(outA, outB);
  const double baseRms = tailRms(outA);
  std::cout << "  [xl-decay] baseRms=" << baseRms << " diffRms=" << diffRms << std::endl;
  EXPECT_GT(baseRms, 1e-5);
  EXPECT_GT(diffRms, 0.05 * baseRms) << "XL decay=0.9 must measurably change the response";
}

// ModRate/ModDepth: the extended programs' modulation (the engine wobble) is
// enabled + driven by these two knobs. modDepth scales the modulator step,
// modRate scales its rate. Both must be live (measurably change the response)
// and stay bounded/finite (the modulator misbehaves past the safe 0.5x..2x band).
TEST(RetroReverbTest, ModRateModDepthAreLive) {
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);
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
  const double depthDiff = tailDiffRms(outD01, outD09);
  const double rateDiff = tailDiffRms(outR01, outR09);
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
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);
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
  const double depthDiff = tailDiffRms(outD01, outD09);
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
  const double in[] = {0.0, 0.25, 0.5, 0.75, 1.0};
  // Returns the peak and reports finiteness via `finiteOut` -- no sentinel:
  // a -1.0 "non-finite" return would silently double as a legitimate
  // (silent-but-finite) zero peak and conflate the two failure messages.
  auto renderMod = [&](int mode, bool altOn, double modRate, double modDepth,
                       bool& finiteOut) -> double {
    RetroReverb d; d.prepare((int)kFsT);
    RetroReverb::Params p; p.mode = mode;
    p.alt = altOn ? 1.0 : 0.0;
    p.modRate = modRate; p.modDepth = modDepth;
    d.setParams(p);
    const int total = (int)(kFsT * 1.0);
    double peak = 0.0;
    finiteOut = true;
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
        if (!std::isfinite(v)) { finiteOut = false; return 0.0; }
        peak = std::max(peak, (double)std::abs(v));
      }
    }
    return peak;
  };
  // The original pin: mode 19 (Rich Plate, bare: uses the Plate (3) fallback
  // mod), Alt off.
  for (double r : in) for (double dp : in) {
    bool finite = true;
    const double peak = renderMod(19, false, r, dp, finite);
    std::cout << "  [mod-grid] rate=" << r << " depth=" << dp << " peak=" << peak << std::endl;
    EXPECT_TRUE(finite) << "the mod output must stay FINITE (no runaway) at rate=" << r << " depth=" << dp;
    // The peak must be bounded (a runaway would blow to a huge value).
    EXPECT_LT(peak, 10.0) << "the mod output must stay bounded at rate=" << r << " depth=" << dp;
    // The excitation itself must come through (catches dead-modulation
    // regressions that are finite but silent).
    EXPECT_GT(peak, 0.0) << "the mod output must be non-silent at rate=" << r << " depth=" << dp;
  }
  // Alt dimension (stage 1): the same 5x5 rate/depth grid with the alternate
  // voicing ON for all 22 extended programs. Every one of the 22 has a wired
  // modulator (its own profile or the fallback/borrow table — the Alt deltas
  // only rescale the existing gated path and redirect the borrow source; they
  // never wire a modulator where the design has none).
  for (int m = 6; m < RetroReverb::kNumModes; ++m)
    for (double r : in) for (double dp : in) {
      bool finite = true;
      const double peak = renderMod(m, true, r, dp, finite);
      std::cout << "  [mod-grid-alt] mode=" << m << " rate=" << r << " depth=" << dp << " peak=" << peak << std::endl;
      EXPECT_TRUE(finite) << "the Alt mod output must stay FINITE (no runaway) at mode=" << m << " rate=" << r << " depth=" << dp;
      EXPECT_LT(peak, 10.0) << "the Alt mod output must stay bounded at mode=" << m << " rate=" << r << " depth=" << dp;
      EXPECT_GT(peak, 0.0) << "the Alt mod output must be non-silent at mode=" << m << " rate=" << r << " depth=" << dp;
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
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);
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
  const double trebleDiff = tailDiffRms(outT0, outT1);
  const double midDiff = tailDiffRms(outM0, outM1);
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
  // crossover=0 ramps the cutoff to its 100 Hz maximum; crossover >= 0.5 (and
  // so 1) is the neutral ~20 Hz corner. The RMS delta is small by construction
  // (measured ~7e-6, printed below) -- a bare threshold on it sits within an
  // order of magnitude of the effect itself, so the liveness assertion is an
  // ORDERING one: the 60 Hz band (below both corners) must come out harder at
  // crossover=1 (full lows) than at crossover=0 (rumble trimmed). The measured
  // ratio is printed for the margin record.
  const double crossDiff = tailDiffRms(outX0, outX1);
  std::cout << "  [xl-filter] crossDiffRms=" << crossDiff << std::endl;
  const float lowX0 = dftAmp(outX0, 60.0f, kBurstLen);
  const float lowX1 = dftAmp(outX1, 60.0f, kBurstLen);
  std::cout << "  [xl-filter] low60Hz cross=0:" << lowX0 << " cross=1:" << lowX1
            << " ratio=" << (lowX1 > 0.0f ? static_cast<double>(lowX0) / lowX1 : -1.0)
            << std::endl;
  EXPECT_LT(lowX0, lowX1)
      << "crossover=0 (100 Hz HPF) must cut the 60 Hz band harder than crossover=1 (20 Hz)";
  // The small-effect floor stays as well (measured ~7e-6; the 1e-6 threshold
  // sits ~7x below it) -- the ordering assertion above is the robust half.
  EXPECT_GT(crossDiff, 1e-6) << "crossover must measurably change the response";
  // bass: a post low-shelf that boosts/cuts the low-end.
  // bass=1 (more rumble) must differ from bass=0 (tighter lows).
  const double bassDiff = tailDiffRms(outB0, outB1);
  std::cout << "  [xl-filter] bassDiffRms=" << bassDiff << std::endl;
  EXPECT_GT(bassDiff, 1e-5) << "bass must measurably change the response";
}

// Width: M/S reshape of the wet stereo image. 0 = mono (channels identical),
// 0.5 = the native image (the identity path, no M/S math at all), 1 = extended
// (the side energy doubles, the mid is untouched).
TEST(RetroReverbTest, WidthShapesTheStereoImage) {
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);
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
  // Bit-exact (was 1e-4 NEAR): reset() re-arms via the fresh path
  // (engine_.activate + xl_.resetAll + clearWrapperState), so a post-reset
  // render must reproduce the fresh-construct render sample-for-sample.
  // Verified empirically for base and XL modes before tightening.
  const auto d2 = diffRenders(a, b);
  EXPECT_EQ(d2.mismatches, 0u)
      << "post-reset render must be bit-identical to a fresh one (first mismatch i="
      << d2.first << ", maxAbs=" << d2.maxAbs << ")";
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

// ===========================================================================
// Audit-wave tests (fix-wave hardening): state round-trip, corner extremes,
// long soak, block-size invariance, sample-rate re-prepare, the B1
// oversampling island, the house mix taper, live fader moves, and bypass over
// a live tail.
// ===========================================================================

// (a) Non-default mode + every fader survives getStateInformation ->
// setStateInformation on a FRESH processor: the chain-state rows carry the
// exact values back (this is what guards the retroReverbWidth persistence in
// ProcessorState.cpp), AND the restored rig renders the same burst
// bit-identically (the engine actually received the values, width included).
TEST(RetroReverbTest, ParamsRoundTripThroughState) {
  const std::vector<std::pair<std::string, double>> kSet = {
      {"retroReverbMode", 19.0},       // XL: Rich Plate
      {"retroReverbDecay", 0.83},
      {"retroReverbPre", 0.31},
      {"retroReverbDiffusion", 0.62},
      {"retroReverbCrossover", 0.27},
      {"retroReverbTreble", 0.71},
      {"retroReverbMid", 0.44},
      {"retroReverbBass", 0.58},
      {"retroReverbModRate", 0.36},
      {"retroReverbModDepth", 0.79},
      {"retroReverbDirt", 0.18},
      {"retroReverbWidth", 0.91},      // the fix-wave addition: must persist
      {"retroReverbAlt", 1.0},         // stage-2: the Alt toggle must persist (mode 19 is XL: Alt maps)
  };
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);

  // The src rig applies params FADERS-FIRST, MODE-LAST. The XL engine's
  // compiled-dynamics state is history-dependent (Native48::
  // set_native_controls computes update_decay by comparing each raw cell
  // against control_values_): incremental per-param setBlockParam calls
  // (ProcessorChain.cpp:3754+, mode first) leave different dynamics state
  // than the ONE bulk setParams a state restore performs (ProcessorState.cpp
  // applyBlockSettings). This order-dependence is PRE-EXISTING, not from the
  // fix wave: on HEAD the same single-shot-vs-incremental comparison yields
  // 6281 sample mismatches (first=1862, maxAbs=0.0087) vs 6274 (first=1862,
  // maxAbs=0.0239) on the current tree -- the wave only changed the deviation
  // magnitude via the soft-clip loop perturbation. Applying the faders while
  // mode is still 0 and switching mode LAST arms the XL engine exactly once
  // with the final faders, which is bit-identical to the bulk path (measured:
  // 0 mismatches engine-level; the full processor-level render below is the
  // proof). The bit-identical render guard still does its job: a Width
  // persistence failure would render the dst rig at the width=0.5 default and
  // mismatch.
  std::vector<std::pair<std::string, double>> kSetModeLast;
  for (const auto& kv : kSet)
    if (kv.first != "retroReverbMode") kSetModeLast.push_back(kv);
  for (const auto& kv : kSet)
    if (kv.first == "retroReverbMode") kSetModeLast.push_back(kv);

  TONE3000Processor src;
  const auto id = makeRig(src, kSetModeLast);

  juce::MemoryBlock blob;
  src.getStateInformation(blob);
  ASSERT_GT(blob.getSize(), 0);

  // HOST-ORDER restore: setStateInformation BEFORE prepareToPlay -- the
  // startup contract the house restore tests pin (ChainLoadParamRestoreTest:
  // "the same startup contract", zero setBlockParam after setState).
  // prepareToPlay is what prepares the restored block (prepareChain ->
  // prepareChainBlock -> retroReverb.prepare). A MID-PLAYBACK restore
  // (prepareToPlay first) lands the fresh block through
  // reconcileChainFromTree (ProcessorHistory.cpp:129), which never calls
  // prepareChainBlock -- only addEffectBlock (ProcessorChain.cpp:450) and
  // prepareToPlay (Processor.cpp:1055) do -- so the block renders unprepared.
  // Measured on this rig: a mid-playback restore mismatches src by L=23528 /
  // R=23453 samples (first=664, the first wet arrival; maxAbs=0.014/0.022),
  // while mid-playback + a second prepareToPlay, and host-order, are BOTH
  // bit-identical to src (0 mismatches). That unprepared mid-playback path is
  // pre-existing house behaviour (untouched by the fix wave) -- reported as a
  // follow-up, not fixed here.
  TONE3000Processor dst;
  dst.setPlayConfigDetails(2, 2, kFs, 512);
  dst.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
  dst.prepareToPlay(kFs, 512);
  if (auto* v = dst.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;  // the blob already carries gate=0; belt-and-braces

  // Value round-trip: every one of the 13 comes back exactly.
  const auto srcRow = chainBlockRow(src, id);
  const auto dstRow = chainBlockRow(dst, id);
  ASSERT_TRUE(static_cast<bool>(srcRow)) << "src chain row missing";
  ASSERT_TRUE(static_cast<bool>(dstRow)) << "dst chain row missing";
  for (const auto& [name, want] : kSet) {
    const double got =
        dstRow["params"][name.c_str()].toString().getDoubleValue();
    EXPECT_DOUBLE_EQ(got, want) << name;
  }

  // Render round-trip: same excitation through both rigs must be
  // bit-identical (same priming, same fresh-processor starting state).
  const auto [srcL, srcR] = renderRig(src, in);
  const auto [dstL, dstR] = renderRig(dst, in);
  // Sanity: neither rig is silently dry -- the wet tail is present in BOTH
  // (an unprepared/unrestored dst rig would render dry-only and slip past a
  // src-only check).
  EXPECT_GT(peak(srcL, static_cast<int>(kBurstLen)), 1e-4f);
  EXPECT_GT(peak(dstL, static_cast<int>(kBurstLen)), 1e-4f);
  const auto dL = diffRenders(srcL, dstL);
  const auto dR = diffRenders(srcR, dstR);
  EXPECT_EQ(dL.mismatches, 0u) << "left mismatch (first i=" << dL.first
                               << ", maxAbs=" << dL.maxAbs << ")";
  EXPECT_EQ(dR.mismatches, 0u) << "right mismatch (first i=" << dR.first
                               << ", maxAbs=" << dR.maxAbs << ")";

  src.releaseResources();
  dst.releaseResources();
}

// (b) Corner extremes: every program x every fader at 0 and 1 individually +
// the all-0 / all-1 vectors. Outputs stay finite and bounded (peak < 100).
// The decay=0 corner must not RING: its tail must settle far below the burst
// arrival level within 6 s (measured contract -- see checkDecayZero).
//
// Why not "decay=0 -> RMS < 1e-6" (the original audit text): decay=0 is the
// engine's MINIMUM-decay setting, not a mute, and <1e-6 was never true --
// measured on HEAD: mode 0 window RMS 0.0189 -> 0.0032 over 24.5 s
// (bit-identical on the current tree), mode 6 -> 7.4e-6, mode 27 -> ~7e-6;
// only loop-cap-below-1.0 programs (Rich Plate class) reach <1e-6. No shipped
// test ever pinned decay=0 silence (HEAD's sweep checks finiteness only at
// decay 0/0.5/1.0). The original window [256, 8448) also contained the
// pre-delayed burst (max pre-delay 152 ms = 7296 samples). The decay law is
// the stronger regression guard: a decay-0 corner that rings sustains or
// grows, which last < first catches.
TEST(RetroReverbTest, AllProgramsCornerExtremesBounded) {
  const auto in = burstThenSilence(0.5f, 256, 8192);
  auto check = [&](const std::string& what, const std::vector<float>& out) {
    int nonFinite = 0;
    for (float s : out)
      if (!std::isfinite(s)) ++nonFinite;
    EXPECT_EQ(nonFinite, 0) << what << " has non-finite samples";
    const float pk = peak(out);
    EXPECT_LT(pk, 100.0f) << what << " peak=" << pk << " (runaway?)";
  };
  // decay=0 contract -- MEASURED, not assumed. decay=0 is the MINIMUM-decay
  // setting, not a mute: the loop still rings. On HEAD (before the fix wave)
  // a per-fader decay=0 tail measured rms 0.0189 decaying to 0.0032 on mode
  // 0, 0.0091 -> 7.4e-6 on mode 6, 0.0058 -> 4.5e-9 on mode 19, 0.0081 ->
  // 7.8e-6 on mode 27 -- the original "< 1e-6 silent tail" claim was never
  // true on HEAD either. Three measured phenomena (60 s renders of every
  // failing corner) shape the contract:
  //   * LATE ARRIVALS: mode 22 ("Chorus & Echo") keeps a fixed echo delay --
  //     silent through 0.3 s, swelling to 7.3e-2 (-23 dBFS) at ~1 s and
  //     collapsing to its floor by 1.05 s; mode 15 all-0 has a reflection
  //     cluster at ~0.55 s (8.4e-4). Window pairs inside the first second
  //     straddle these swells and fail on arrival, not ringing.
  //   * NUMERICAL FLOORS: mode 20 all-0 settles to a flat 7-11e-6 and mode 22
  //     to ~2e-5 (-88..-100 dBFS), sustained 60 s with NO growth -- the
  //     feedback loop's quantization limit cycle at minimum decay, the same
  //     physics as the mode-6 soak floor (8e-5) accepted there.
  //   * EXACT SILENCE: mode 0/2 all-0 render exactly 0 (the all-zero fader
  //     vector mutes those programs) -- "last < first" would be 0 < 0.
  // Contract on a 6 s-tail render: first = the burst-arrival window
  // [4096, 6144). If the corner arrived (first >= 1e-6), the tail must be
  // BELOW that arrival at the last 2048 samples (late < first). If it never
  // arrived (pre-arrival, dust or silent), late must still sit under the
  // 1e-4 (-80 dBFS) cap. Any sustained or growing ring at an audible level
  // fails one branch or the other; arrivals, swells and numerical floors
  // pass. Measured margins: the tightest corners are mode 22 (decay=0
  // late=4.0e-5, all-0 late=2.2e-5 vs the 1e-4 cap: 2.5x/4.6x -- its echo
  // loop rings down slowly and the floor oscillates 1.5e-5..4e-5); every
  // other cap-branch corner is >= 11x and every decay-branch corner >= 270x.
  // Renders are bit-deterministic, so these margins are fixed, not flaky.
  const auto inDecay = burstThenSilence(0.5f, 4096, 6 * kFs);
  auto checkDecayZero = [&](const std::string& what, int m, bool allZero,
                            bool altOn) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = m;
    if (altOn) p.alt = 1.0;
    if (allZero) {
      for (const auto& f : faders())
        f.set(p, 0.0);
    } else {
      p.decay = 0.0;
    }
    d.setParams(p);
    const auto out = render(d, inDecay);
    check(what + " (decay0-long)", out);
    const double first = rms(out, 4096, 2048);
    const double late = rms(out, static_cast<int>(out.size()) - 2048, 2048);
    std::cout << "  [corner-decay0] " << what << " first=" << first
              << " late=" << late << std::endl;
    if (first >= 1e-6)
      EXPECT_LT(late, first)
          << what << " decay=0 tail did not DECAY below its burst arrival"
          << " (first=" << first << ", late=" << late << ") -- a ringing"
          << " decay=0 corner is a real engine regression";
    else
      EXPECT_LT(late, 1e-4)
          << what << " decay=0 corner never arrived but holds " << late
          << " at ~6 s (>= 1e-4, -80 dBFS) -- a late-arriving ring";
  };
  for (int m = 0; m < RetroReverb::kNumModes; ++m) {
    for (const auto& f : faders()) {
      for (const double corner : {0.0, 1.0}) {
        RetroReverb d;
        d.prepare(kFs);
        RetroReverb::Params p;
        p.mode = m;
        f.set(p, corner);
        d.setParams(p);
        const std::string what =
            "mode=" + std::to_string(m) + " " + f.name + "=" + std::to_string(corner);
        check(what, render(d, in));
        if (std::strcmp(f.name, "decay") == 0 && corner == 0.0)
          checkDecayZero(what, m, false, false);
      }
    }
    for (const double corner : {0.0, 1.0}) {
      RetroReverb d;
      d.prepare(kFs);
      RetroReverb::Params p;
      p.mode = m;
      for (const auto& f : faders())
        f.set(p, corner);
      d.setParams(p);
      const std::string what =
          "mode=" + std::to_string(m) + " all-" + std::to_string((int)corner);
      check(what, render(d, in));
      if (corner == 0.0)
        checkDecayZero(what, m, true, false);
    }
  }
  // Alt dimension (stage 1): the same corner battery with the alternate
  // voicing ON for the 22 extended programs. alt is NOT a fader (it is a
  // mode-like toggle), so it is an explicit pass, not a faders() entry.
  // MEASURED margins (campaign, bit-deterministic): the tightest Alt decay=0
  // corners are mode 22 "Dub" (fb_cell_push=128: decay-knob-0 late=3.4e-5 and
  // all-0 late=3.8e-5 vs the 1e-4 cap — 2.6x/2.9x; its echo loop rings down
  // slowly exactly like the off-state mode-22 corners above) and mode 8
  // "Deeper" (cap_alt=0.99: decay-knob-0 late=7.9e-5 vs first=4.4e-2 — 550x).
  // Every other Alt corner is >= 10x on its branch.
  for (int m = 6; m < RetroReverb::kNumModes; ++m) {
    for (const auto& f : faders()) {
      for (const double corner : {0.0, 1.0}) {
        RetroReverb d;
        d.prepare(kFs);
        RetroReverb::Params p;
        p.mode = m;
        p.alt = 1.0;
        f.set(p, corner);
        d.setParams(p);
        const std::string what =
            "alt mode=" + std::to_string(m) + " " + f.name + "=" + std::to_string(corner);
        check(what, render(d, in));
        if (std::strcmp(f.name, "decay") == 0 && corner == 0.0)
          checkDecayZero(what, m, false, true);
      }
    }
    for (const double corner : {0.0, 1.0}) {
      RetroReverb d;
      d.prepare(kFs);
      RetroReverb::Params p;
      p.mode = m;
      p.alt = 1.0;
      for (const auto& f : faders())
        f.set(p, corner);
      d.setParams(p);
      const std::string what =
          "alt mode=" + std::to_string(m) + " all-" + std::to_string((int)corner);
      check(what, render(d, in));
      if (corner == 0.0)
        checkDecayZero(what, m, true, true);
    }
  }
}

// (c) Long soak: the heaviest-corner programs at decay=1, dirt=1, modDepth=1,
// width=1 rendered for >30 s past the burst. Everything stays finite,
// bounded, and there is no sustained energy growth (consecutive 1-s window
// RMS must not climb: every window stays within the mod-ripple tolerance of
// the running maximum).
TEST(RetroReverbTest, LongSoakStaysFinite) {
  const int burst = kFs;          // 1 s excitation
  const int soakSec = 30;         // >= 30 s of tail (task floor)
  auto soakCell = [&](int mode, bool altOn) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = mode;
    if (altOn) p.alt = 1.0;
    p.decay = 1.0;
    p.dirt = 1.0;
    p.modDepth = 1.0;
    p.width = 1.0;
    d.setParams(p);
    const auto in = burstThenSilence(0.5f, burst, soakSec * kFs);
    const auto out = render(d, in);
    ASSERT_EQ(out.size(), in.size());
    int nonFinite = 0;
    for (float s : out)
      if (!std::isfinite(s)) ++nonFinite;
    EXPECT_EQ(nonFinite, 0) << "mode=" << mode << " soak produced non-finite samples";
    EXPECT_LT(peak(out), 100.0f) << "mode=" << mode << " soak runaway";
    // Consecutive 1-s window RMS: bounded-growth contract. At this corner
    // (decay=1, dirt=1) the deep tail is a LIMIT CYCLE, not silence: measured
    // on HEAD it sits flat at ~8e-5 (-82 dBFS, mode 6); the current tree's
    // soft-clip/float-tap loop perturbation (deviation budgets 1.94e-4 / 1e-4)
    // turns that floor into a bounded beating that rises transiently to
    // 1.08e-4 (window 28) and oscillates within 6.5e-5..9.8e-5 for 60 s --
    // no runaway, and identical with modDepth=0, so not LFO-driven. The prior
    // 5%-per-window cap failed on this measured beating. Two checks catch a
    // real instability: (i) no window exceeds the RUNNING MAX by >1.25x
    // (measured worst step 1.153x), and (ii) the last window stays within
    // 2.0x of the first tail window (measured 1.30x) -- sustained exponential
    // buildup violates (i) within a few windows and (ii) within ~4.
    double prev = rms(out, burst, kFs);
    const double first = prev;
    double maxSoFar = prev;
    for (int w = 1; w < soakSec; ++w) {
      const double cur = rms(out, burst + w * kFs, kFs);
      std::cout << "  [soak] mode=" << mode << (altOn ? " alt" : "")
                << " win=" << w << " rms=" << cur << std::endl;
      EXPECT_LE(cur, maxSoFar * 1.25 + 1e-9)
          << "mode=" << mode << " window " << w << " exceeded the running max "
          << maxSoFar << " -> " << cur;
      maxSoFar = std::max(maxSoFar, cur);
      prev = cur;
    }
    EXPECT_LE(prev, first * 2.0 + 1e-9)
        << "mode=" << mode << " net growth over the soak: last window " << prev
        << " vs first " << first;
    std::cout << "  [soak] mode=" << mode << (altOn ? " alt" : "")
              << " windowMax=" << maxSoFar << std::endl;
  };
  for (const int mode : {0, 6, 13, 19, 27}) soakCell(mode, false);
  // Alt dimension (stage 1): the heaviest corner with the alternate voicing
  // ON for all 22 extended programs (measured +26 s wall; the 30 s floor is
  // the task contract, kept). The campaign's 60-s Alt soaks at this corner
  // (run1-run5 evidence) showed net decay or flat limit-cycle floors on every
  // row — no Alt row grows.
  for (int mode = 6; mode < RetroReverb::kNumModes; ++mode) soakCell(mode, true);
}

// (d) Block-size invariance. Base programs run a purely per-sample path (the
// XL post-filter smoothing is `if (isXl)`-gated in RetroReverb::process), so
// their render must be BIT-IDENTICAL across block sizes. XL programs hold the
// smoothed post-filter coefficients for the whole call (k depends on
// numSamples), so their render is NOT sample-invariant to block size -- the
// ramp WALL-CLOCK time is ((1-k_B)^n = exp(-t/tau)); those are pinned finite/
// bounded and their cross-size deltas printed for the record.
TEST(RetroReverbTest, BlockSizeInvariance) {
  const std::vector<int> sizes = {32, 128, 512, 2048, 4096};
  const auto in = burstThenSilence(0.5f, 8192, 8192);
  for (const int mode : {0, 5}) {
    std::vector<std::vector<float>> refs;
    for (const int s : sizes) {
      RetroReverb d;
      d.prepare(kFs);
      RetroReverb::Params p;
      p.mode = mode;
      d.setParams(p);
      refs.push_back(renderWithBlock(d, in, s));
    }
    for (size_t i = 1; i < refs.size(); ++i) {
      const auto dd = diffRenders(refs[0], refs[i]);
      EXPECT_EQ(dd.mismatches, 0u)
          << "mode=" << mode << " block " << sizes[i]
          << " must be bit-identical to block " << sizes[0]
          << " (first i=" << dd.first << ", maxAbs=" << dd.maxAbs << ")";
    }
  }
  for (const int mode : {19, 27}) {
    std::vector<std::vector<float>> refs;
    for (const int s : sizes) {
      RetroReverb d;
      d.prepare(kFs);
      RetroReverb::Params p;
      p.mode = mode;
      d.setParams(p);
      const auto out = renderWithBlock(d, in, s);
      int nonFinite = 0;
      for (float x : out)
        if (!std::isfinite(x)) ++nonFinite;
      EXPECT_EQ(nonFinite, 0) << "mode=" << mode << " block " << s << " non-finite";
      EXPECT_LT(peak(out), 100.0f) << "mode=" << mode << " block " << s << " runaway";
      EXPECT_GT(peak(out, 8192), 1e-4f) << "mode=" << mode << " block " << s << " tail dead";
      refs.push_back(out);
    }
    for (size_t i = 1; i < refs.size(); ++i) {
      const auto dd = diffRenders(refs[0], refs[i]);
      std::cout << "  [bsi] XL mode=" << mode << " block " << sizes[i] << " vs "
                << sizes[0] << ": mismatches=" << dd.mismatches << " maxAbs=" << dd.maxAbs
                << " (time-based smoothing: wall-clock ramp invariant, not samples)"
                << std::endl;
    }
  }
}

// (e) Sample-rate change re-prepares: one instance, re-prepare at each chain
// rate. A non-multiple rate (44.1k chain) leaves the block dry; 48k and the
// island multiples x2/x4 prepare and render a wet tail. NOTE: the audit text
// expected 96k to be dry -- that pre-dates the B1 island fix; 96k/192k chain
// rates now render through ChainOversampler (pinned by (f)).
TEST(RetroReverbTest, SampleRateChangeReprepares) {
  const auto in = burstThenSilence(0.5f, 4096, 8192);
  RetroReverb d;

  d.prepare(44100);
  EXPECT_FALSE(d.ready()) << "a 44.1k chain rate is not an engine multiple";
  const auto dryOut = render(d, in);
  for (size_t i = 0; i < in.size(); ++i)
    ASSERT_EQ(dryOut[i], in[i]) << "unprepared block must pass dry at i=" << i;

  d.prepare(kFs);
  ASSERT_TRUE(d.ready());
  const auto out48 = render(d, in);
  EXPECT_GT(peak(out48, 4096), 1e-4f) << "48k tail dead";

  d.prepare(96000);  // x2 island
  ASSERT_TRUE(d.ready()) << "96k chain = 48k x2 island";
  const auto out96 = render(d, in);
  EXPECT_GT(peak(out96, 4096), 1e-4f) << "96k island tail dead";
  for (float s : out96) ASSERT_TRUE(std::isfinite(s));

  d.prepare(192000);  // x4 island
  ASSERT_TRUE(d.ready()) << "192k chain = 48k x4 island";
  const auto out192 = render(d, in);
  EXPECT_GT(peak(out192, 4096), 1e-4f) << "192k island tail dead";
  for (float s : out192) ASSERT_TRUE(std::isfinite(s));
}

// (e2) Full-processor, non-48k HOST rate: the boundary resampler holds the
// chain at 48k for ANY host rate, so the block stays prepared and the tail is
// WET at 44.1k/96k hosts. (The audit's "non-48k -> dry" expectation applies
// to the BLOCK level only -- a 44.1k CHAIN rate, pinned in (e).)
TEST(RetroReverbTest, FullProcessorNon48kHostStillWet) {
  for (const double hostRate : {44100.0, 96000.0}) {
    TONE3000Processor proc;
    makeRig(proc, {{"retroReverbDecay", 1.0}}, hostRate);
    const auto in = burstThenSilence(0.5f, 4096, 16384);
    const auto [l, r] = renderRig(proc, in, 512);
    int nonFinite = 0;
    for (float s : l)
      if (!std::isfinite(s)) ++nonFinite;
    EXPECT_EQ(nonFinite, 0) << "host " << hostRate << " non-finite";
    EXPECT_GT(peak(l, 4096), 1e-4f) << "host " << hostRate << ": no wet tail";
    proc.releaseResources();
  }
}

// (f) Regression pin for the B1 island fix: a RetroReverb block prepared at a
// chain-oversampling rate (48k x2 / x4) renders a real wet tail. Pre-fix, any
// non-48k chain rate left the block unprepared -- the tail here would be
// exactly zero.
TEST(RetroReverbTest, OversamplingIslandWetTail) {
  // Engine-level island path (prepare at 48k x {2,4,8}: decimate -> native
  // 48k engine -> interpolate). Parity probe: feed the island its OWN base
  // rate back via zero-order-hold (each 48k sample repeated f times); the
  // half-band decimation cascade recovers the original excitation (images
  // removed), so the engine tail energy must closely match the native-48k
  // render. The wrapper worker measured +0.00 dB tail-RMS parity at
  // x2/x4/x8; the pin below carries the measured margin.
  const auto in = burstThenSilence(0.5f, 4096, 8192);
  auto zoh = [](const std::vector<float>& v, int f) {
    std::vector<float> o;
    o.reserve(v.size() * static_cast<size_t>(f));
    for (float s : v)
      for (int j = 0; j < f; ++j)
        o.push_back(s);
    return o;
  };
  auto tailCheck = [&](const std::vector<float>& out, int from, int len,
                       const std::string& what) {
    int nonFinite = 0;
    for (float s : out)
      if (!std::isfinite(s)) ++nonFinite;
    EXPECT_EQ(nonFinite, 0) << what << " non-finite";
    EXPECT_LT(peak(out), 100.0f) << what << " runaway";
    EXPECT_GT(peak(out, from), 1e-4f)
        << what << ": island produced NO wet tail (B1 regression?)";
  };
  double refTail = 0.0;
  {
    RetroReverb d;
    d.prepare(kFs);
    ASSERT_TRUE(d.ready());
    const auto out = render(d, in);
    tailCheck(out, 4096, 8192, "factor=1");
    refTail = rms(out, 4096, 8192);
    ASSERT_GT(refTail, 1e-4);
  }
  for (const int factor : {2, 4, 8}) {
    RetroReverb d;
    d.prepare(static_cast<double>(kFs) * factor);
    ASSERT_TRUE(d.ready()) << "factor=" << factor;
    const auto out = render(d, zoh(in, factor));  // 12288*f is a multiple of kBlock and of the factor
    tailCheck(out, 4096 * factor, 8192 * factor, "factor=" + std::to_string(factor));
    const double tail = rms(out, 4096 * factor, 8192 * factor);
    const double ratio = tail / refTail;
    std::cout << "  [os-island] factor=" << factor << " tailRms=" << tail
              << " refTailRms=" << refTail << " ratio=" << ratio
              << " dB=" << (20.0 * std::log10(ratio)) << std::endl;
    // Measured pin: x2=0.9963, x4=0.9956, x8=0.9942 (-0.05..-0.03 dB -- the
    // decimate/interpolate cascade's passband ripple). 0.97/1.03 keeps ~5x
    // margin on the worst measured deviation while still catching a real
    // cascade or engine regression.
    EXPECT_GT(ratio, 0.97)
        << "factor=" << factor << " island tail energy collapsed vs 48k (ratio="
        << ratio << ")";
    EXPECT_LT(ratio, 1.03)
        << "factor=" << factor << " island tail energy inflated vs 48k (ratio="
        << ratio << ")";
  }
}

// (f2) Chain-level cross-check: the same burst through the full processor at
// osFactor 1 vs 2 vs 4 vs 8 produces tails of comparable energy (the boundary
// resampler makes the excitation equivalent; resampling tolerance -- measured
// margin documented at the threshold).
TEST(RetroReverbTest, OversamplingChainMatchesBaseRate) {
  const auto in = burstThenSilence(0.5f, 4096, 16384);
  std::vector<double> tailRmsPerOs;
  std::vector<std::vector<float>> tails;
  std::vector<int> osValues;
  for (const int os : {1, 2, 4, 8}) {
    osValues.push_back(os);
    TONE3000Processor proc;
    makeRig(proc, {}, kFs, os);
    const auto [l, r] = renderRig(proc, in, 512);
    tails.push_back(l);
    double acc = 0.0;
    const size_t from = 4096;
    for (size_t i = from; i < l.size(); ++i) {
      const double x = static_cast<double>(l[i]);
      acc += x * x;
    }
    tailRmsPerOs.push_back(std::sqrt(acc / static_cast<double>(l.size() - from)));
    std::cout << "  [os-chain] osFactor=" << os << " tailRms=" << tailRmsPerOs.back()
              << std::endl;
    proc.releaseResources();
  }
  for (const auto& t : tails) {
    const size_t from = 4096;
    for (size_t i = from; i < t.size(); ++i) ASSERT_TRUE(std::isfinite(t[i]));
  }
  // Resampling changes the tail sample-by-sample (filters see a different
  // rate domain) but the ENERGY must match within the measured tolerance.
  const double base = tailRmsPerOs[0];
  EXPECT_GT(base, 5e-4) << "base-rate tail dead";
  for (size_t i = 1; i < tailRmsPerOs.size(); ++i) {
    const double ratio = tailRmsPerOs[i] / base;
    std::cout << "  [os-chain] ratio os=" << osValues[i] << " = " << ratio << std::endl;
    // Measured pin: os2=1.0004, os4=1.0011, os8=1.0016 (<= +0.16%). The chain
    // boundary resamplers are near-transparent at the island path's rates, so
    // 0.98/1.02 carries ~12x margin on the worst measured deviation.
    EXPECT_GT(ratio, 0.98)
        << "osFactor tail energy collapsed vs base (ratio=" << ratio << ")";
    EXPECT_LT(ratio, 1.02) << "osFactor tail energy inflated vs base (ratio=" << ratio << ")";
  }
}

// (g) The house mix taper is SQUARE: out = dry*(1-m) + wet*m with m = mix^2
// (Processor.cpp processBlock, PLT face v2). mix=0 is the house dry contract:
// bit-identical to the same processor with NO effect blocks. The taper law
// holds to 1e-5 against the two endpoint renders.
TEST(RetroReverbTest, MixTaperSquareLaw) {
  const auto in = burstThenSilence(0.5f, 8192, 8192);
  // 128 prime blocks (1.37 s) fully settle the 50 ms mix smoother
  // (e^-27 ~ 2e-12 residual) so every render starts its ramp from rest.
  auto renderAtMix = [&](double v) {
    TONE3000Processor proc;
    makeRig(proc, {{"mix", v}});
    auto [l, r] = renderRig(proc, in, 512, 128);
    proc.releaseResources();
    return l;
  };
  const auto out0 = renderAtMix(0.0);
  const auto out1 = renderAtMix(1.0);
  ASSERT_EQ(out0.size(), in.size());
  ASSERT_EQ(out1.size(), in.size());
  // mix=0: EXACT house dry. The chain always runs a 5 Hz first-order DC
  // blocker post-chain (Processor.cpp: makeFirstOrderHighPass(sampleRate, 5),
  // dcBlocker.process every callback), so the mix=0 output is DCblocked(input)
  // and can NEVER be bit-identical to the raw input (measured: maxAbs 0.0064
  // on this burst = the -LP(in) component; std ~= amp*sqrt((1-a)/(1+a)) ~=
  // 0.005 for a = exp(-2pi*5/48000)). The contract the house guarantees -- and
  // what this test pins -- is that the BLOCK contributes nothing at mix=0: the
  // render is bit-identical to the same processor with no effect blocks
  // (measured: 0 mismatches over 16384 samples).
  std::vector<float> bare;
  {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, kFs, 512);
    proc.prepareToPlay(kFs, 512);
    if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
      *v = 0.0f;
    auto [l, r] = renderRig(proc, in, 512, 128);
    bare = l;
    proc.releaseResources();
  }
  const auto dBare = diffRenders(out0, bare);
  EXPECT_EQ(dBare.mismatches, 0u)
      << "mix=0 must be bit-identical to the no-block house dry path (first i="
      << dBare.first << ", maxAbs=" << dBare.maxAbs << ")";
  EXPECT_GT(peak(out1), 0.01f) << "mix=1 render is silent (wet path dead?)";
  for (const double v : {0.25, 0.5}) {
    const auto outV = renderAtMix(v);
    const double m = v * v;  // square taper
    double maxErr = 0.0;
    for (size_t i = 0; i < in.size(); ++i) {
      const double expected =
          static_cast<double>(out0[i]) * (1.0 - m) + static_cast<double>(out1[i]) * m;
      maxErr = std::max(maxErr, std::abs(static_cast<double>(outV[i]) - expected));
    }
    std::cout << "  [mix-taper] v=" << v << " m=" << m << " maxErr=" << maxErr << std::endl;
    EXPECT_LT(maxErr, 1e-5) << "mix=" << v << " deviates from the square taper law";
  }
}

// (h) Live fader moves mid-tail: each fader is stepped from its default to
// 1.0 across consecutive blocks while the tail rings. Output stays finite,
// bounded, and the per-sample jump stays within the click guard (a bounded
// multiple of the held-fader baseline plus a small absolute allowance).
// Mode-19 dirt live-sweep click bound — DOCUMENTED AMENDMENT (owner FINAL
// ruling 2026-12-17, m19 Rich Plate rework; supervisor-approved). The 3.0x
// click guard in LiveParamSweepDuringTail was empirically calibrated on the
// QUIET classic 0.88 Rich Plate default (mode-19 dirt measured 2.26x there).
// The owner-ruled lush default (cap 0.93) and even-lush Alt (cap 0.98 +
// diffusion floor 48) are louder/denser, so the dirt DRIVE knob sweeping a
// bigger tail produces larger absolute per-sample excursions: measured 4.41x
// (lush default) and 4.76x (even-lush Alt — the high-water). This is
// DISTRIBUTED level growth clustered across the dirt ramp (23 deltas >0.30
// over blocks 16-32, max mid-ramp at dirt~=0.44, NOT the dirt=1.0 DAC-bypass
// branch), not an isolated click; the dirt code path (adc/dac set_dirt) is
// byte-unchanged by the rework, and the always-lush Alt state (lush since
// stage 1) shows the same/even-higher ratio, ruling out a mechanism
// regression. 6.0x = the 4.76x measured high-water + ~26% margin (>=24%
// absolute headroom in both shipped states; renders are bit-deterministic so
// the margin is fixed, not flaky). SCOPE: mode-19 dirt ONLY — mode 0 and
// every other mode/fader keep the 3.0x bound. OWNER-AUDITION FLAG: if the
// ear hears a click / dirt-sweep artifact on Rich Plate at re-audition, this
// bound raise is reverted WITH the voicing (the audition rules, m8 precedent).
constexpr double kM19DirtSweepClickBound = 6.0;

TEST(RetroReverbTest, LiveParamSweepDuringTail) {
  const int block = 512;
  const int burstBlocks = 16, stepBlocks = 16, quietBlocks = 16;
  // (mode, alt) cases. Mode 0 is a base program (no Alt voicing) -> the
  // default state only. Mode 19 Rich Plate is the dual-state rework (owner
  // FINAL ruling 2026-12-17): BOTH shipped states are swept, so the click
  // contract covers the lush default AND the even-lush Alt, not just the
  // default.
  struct SweepCase {
    int mode;
    double alt;
  };
  for (const SweepCase cs : {SweepCase{0, 0.0}, SweepCase{19, 0.0}, SweepCase{19, 1.0}}) {
    const int mode = cs.mode;
    const double alt = cs.alt;
    for (const auto& f : faders()) {
      // Baseline: the fader HELD at its default through the same tail.
      auto renderSweep = [&](bool step) {
        RetroReverb d;
        d.prepare(kFs);
        RetroReverb::Params p;
        p.mode = mode;
        p.alt = alt;
        d.setParams(p);
        const auto in =
            burstThenSilence(0.5f, burstBlocks * block, (stepBlocks + quietBlocks) * block);
        juce::AudioBuffer<float> buf(2, block);
        std::vector<float> out;
        out.reserve(in.size());
        size_t si = 0;
        for (int b = 0; b < burstBlocks + stepBlocks + quietBlocks; ++b) {
          RetroReverb::Params q = p;
          if (step && b >= burstBlocks && b < burstBlocks + stepBlocks) {
            const double frac =
                (b - burstBlocks + 1) / static_cast<double>(stepBlocks);
            f.set(q, f.def + (1.0 - f.def) * frac);
          }
          d.setParams(q);
          const int n = block;
          buf.clear();
          for (int i = 0; i < n; ++i) {
            const float s = in[si + static_cast<size_t>(i)];
            buf.setSample(0, i, s);
            buf.setSample(1, i, s);
          }
          si += static_cast<size_t>(n);
          d.process(buf);
          for (int i = 0; i < n; ++i)
            out.push_back(buf.getSample(0, i));
        }
        return out;
      };
      auto metrics = [](const std::vector<float>& v) {
        int nonFinite = 0;
        for (float s : v)
          if (!std::isfinite(s)) ++nonFinite;
        double maxDelta = 0.0;
        for (size_t i = 1; i < v.size(); ++i)
          maxDelta = std::max(maxDelta, (double)std::abs(v[i] - v[i - 1]));
        return std::tuple<int, float, double>(nonFinite, peak(v), maxDelta);
      };
      const auto held = metrics(renderSweep(false));
      const auto swept = metrics(renderSweep(true));
      const std::string what =
          "mode=" + std::to_string(mode) + (alt > 0.5 ? "-alt" : "") + " " + f.name;
      EXPECT_EQ(std::get<0>(swept), 0) << what << " live sweep non-finite";
      EXPECT_LT(std::get<1>(swept), 100.0f) << what << " live sweep runaway";
      std::cout << "  [live-sweep] " << what << " heldDelta=" << std::get<2>(held)
                << " sweptDelta=" << std::get<2>(swept)
                << " ratio=" << (std::get<2>(held) > 0 ? std::get<2>(swept) / std::get<2>(held) : -1.0)
                << std::endl;
      // Click guard: a stepped fader may not jump further per sample than a
      // bounded multiple of the held-fader baseline motion + small absolute.
      // 3.0x for every mode/path; the ONE documented exception is mode-19
      // dirt (kM19DirtSweepClickBound above — the owner-ruled louder default
      // pushes the dirt drive knob's absolute excursion past the classic-
      // calibrated bound; distributed growth, not a click; see the comment).
      const double bound =
          (mode == 19 && std::strcmp(f.name, "dirt") == 0) ? kM19DirtSweepClickBound
                                                           : 3.0;
      EXPECT_LE(std::get<2>(swept), bound * std::get<2>(held) + 0.05)
          << what << " live sweep produced a click (delta jump)";
    }
  }
}

// (j) Bypass over a live tail. House contract: bypassing fades the wet out
// over kWetFadeSeconds (25 ms), then the block is skipped entirely (its input
// passes through exactly); the processor's always-on 5 Hz DC blocker rings out
// the state the live tail left in it -- a bounded, geometrically decaying
// residual, not exact silence. Re-enabling resumes the frozen engine tail.
// (There is no per-block mute parameter for RetroReverb -- mute-splice is a
// structural op -- so this pins the "enabled" bypass path.)
TEST(RetroReverbTest, BypassMutesLiveTail) {
  const int block = 512;
  const int burstBlocks = 8;
  const int preBypassBlocks = 133;  // ~1.4 s of live tail before bypass
  const int bypassBlocks = 24;      // bypassed window (25 ms fade + exact dry)
  const int rewetBlocks = 32;       // re-enabled, frozen tail resumes
  const int totalBlocks = burstBlocks + preBypassBlocks + bypassBlocks + rewetBlocks;
  const int bypassAt = (burstBlocks + preBypassBlocks) * block;  // sample index
  const int dryFrom = bypassAt + 8 * block;   // fade done by 2.4 blocks; margin
  const int dryMid = bypassAt + 16 * block;   // ring-out halves split here
  const int dryTo = bypassAt + bypassBlocks * block;
  const int rewetAt = bypassAt + bypassBlocks * block;
  const int wetFrom = rewetAt + 8 * block;

  TONE3000Processor proc;
  const auto id = makeRig(proc, {{"retroReverbDecay", 1.0}});
  const auto in = burstThenSilence(0.5f, burstBlocks * block,
                                   (totalBlocks - burstBlocks) * block);
  juce::AudioBuffer<float> buf(2, block);
  juce::MidiBuffer midi;
  double tailPeak = 0.0, fadePeak = 0.0, bypassLatePeak = 0.0, bypassLatePeak2 = 0.0,
        rewetRms = 0.0;
  size_t rewetCount = 0;
  int nonFinite = 0;
  size_t si = 0;
  for (int b = 0; b < totalBlocks; ++b) {
    if (b * block == bypassAt)
      EXPECT_TRUE(proc.setBlockParam(id, "enabled", 0.0)) << "bypass write failed";
    if (b * block == rewetAt)
      EXPECT_TRUE(proc.setBlockParam(id, "enabled", 1.0)) << "rewet write failed";
    buf.clear();
    for (int i = 0; i < block; ++i)
      buf.setSample(0, i, in[si + i]), buf.setSample(1, i, in[si + i]);
    si += static_cast<size_t>(block);
    proc.processBlock(buf, midi);
    for (int i = 0; i < block; ++i) {
      const float s = buf.getSample(0, i);
      if (!std::isfinite(s)) ++nonFinite;
      const int at = b * block + i;
      if (at >= burstBlocks * block && at < bypassAt)
        tailPeak = std::max(tailPeak, (double)std::abs(s));
      if (at >= bypassAt && at < bypassAt + 4 * block)
        fadePeak = std::max(fadePeak, (double)std::abs(s));
      if (at >= dryFrom && at < dryTo)
        bypassLatePeak = std::max(bypassLatePeak, (double)std::abs(s));
      if (at >= dryMid && at < dryTo)
        bypassLatePeak2 = std::max(bypassLatePeak2, (double)std::abs(s));
      if (at >= wetFrom) {
        rewetRms += (double)s * s;
        ++rewetCount;
      }
    }
  }
  rewetRms = rewetCount ? std::sqrt(rewetRms / static_cast<double>(rewetCount)) : 0.0;
  std::cout << "  [bypass] tailPeak=" << tailPeak << " fadePeak=" << fadePeak
            << " bypassLatePeak=" << bypassLatePeak << " bypassLatePeak2="
            << bypassLatePeak2 << " rewetRms=" << rewetRms << std::endl;
  EXPECT_EQ(nonFinite, 0) << "bypass cycle produced non-finite samples";
  EXPECT_GT(tailPeak, 1e-4) << "tail was dead before the bypass";
  EXPECT_GT(fadePeak, 1e-4) << "bypass mid-fade must still carry wet audio";
  // After the fade the block contributes exactly zero (wetSilent skip), but
  // the post-chain 5 Hz DC blocker rings out the tail state it accumulated:
  // measured per-512-block peaks decay geometrically 1.2e-3 -> 6.2e-8 across
  // the bypass window (ratio 0.72/block = the 5 Hz law, tau ~32 ms), leaving
  // 9.47e-6 in the late window -- >10x below the 1e-4 floor pinned here.
  EXPECT_LT(bypassLatePeak, 1e-4)
      << "after the 25 ms wet fade the residual must be the bounded DC-blocker "
         "ring-out (measured 9.47e-6), got "
      << bypassLatePeak;
  // The ring-out must DECAY: the second half of the late window is strictly
  // quieter than the first (measured 1.27e-6 vs 9.47e-6 peak -- a sustained
  // residual would mean the block itself is leaking, not the blocker).
  EXPECT_LT(bypassLatePeak2, bypassLatePeak * 0.5)
      << "bypass residual did not decay (half1=" << bypassLatePeak
      << ", half2=" << bypassLatePeak2 << ")";
  EXPECT_GT(rewetRms, 1e-5)
      << "re-enabling must resume the frozen engine tail (got silence)";
  proc.releaseResources();
}

// (i) Per-program fader liveness across the 22 XL programs (modes 6..27).
// The all_params_sweep kindTable still sweeps only modes 0..5 (modeCount 6) --
// raising it to 28 would multiply the aggregate test ~4.7x and blow the ~30 s
// single-test house cap (the RackReverb precedent split 21 modes into per-mode
// TESTs for exactly that reason), so this dedicated test carries the XL-mode
// liveness contract. Two faders, two wirings, both pinned by measurement:
//
// TREBLE rides the wrapper's XL post-filter LPF -- wired on EVERY extended
// program (RetroReVerb.cpp process(): the isXl branch) -- but it is a CUT
// control with a step at 0.5: treble >= 0.5 -> 20 kHz (no filtering), the
// lower half ramps log-wise to a 3 kHz floor. The default (0.5) and 1.0 are
// therefore bit-identical (measured tailDiffRms=0 on all 22 modes), so the
// liveness probe straddles the step: 0.0 (darkest) vs 1.0 (transparent).
//
// MODDEPTH feeds the engine modulator -- xl_engine_set.hpp setControlsImpl
// calls set_modulation only when count>0 && rate_tenths>1. Measured live on
// modes 6..25 (tailDiffRms 0.0003..0.059). Modes 26/27 -- "Plate / Plate" and
// "Plate / Hall", the bank-5 combination programs (graph_list.inc) -- wire no
// usable modulator: modDepth def-vs-1 renders bit-identical (tailDiffRms
// exactly 0) -- the fader is physically disconnected there. This test pins
// that measured reality; if a future bank wires modulation into those
// programs, this audit table must be revisited.
TEST(RetroReverbTest, XlProgramFadersLiveAllPrograms) {
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);
  const auto findFader = [](const char* name) -> const Fader* {
    for (const auto& f : faders())
      if (std::strcmp(f.name, name) == 0) return &f;
    return nullptr;
  };
  for (int m = 6; m < RetroReverb::kNumModes; ++m) {
    auto renderWith = [&](const Fader& f, double v) {
      RetroReverb d;
      d.prepare(kFs);
      RetroReverb::Params p;
      p.mode = m;
      f.set(p, v);
      d.setParams(p);
      return render(d, in);
    };

    // Treble: straddle the 0.5 step (0.0 = 3 kHz cut vs 1.0 = transparent).
    const Fader* treble = findFader("treble");
    ASSERT_TRUE(treble != nullptr) << "faders() lost treble";
    const double tDiff =
        tailDiffRms(renderWith(*treble, 0.0), renderWith(*treble, 1.0));
    std::cout << "  [xl-live] mode=" << m << " treble 0-vs-1 tailDiffRms="
              << tDiff << std::endl;
    EXPECT_GT(tDiff, 1e-5)
        << "mode=" << m << " treble is inert across the full cut range"
        << " (tailDiffRms=" << tDiff << ")";

    // modDepth: def vs 1.0 where the bank wires a modulator (modes 6..25);
    // pinned disconnected (bit-identical) on the two combination programs.
    const Fader* mod = findFader("modDepth");
    ASSERT_TRUE(mod != nullptr) << "faders() lost modDepth";
    const double mDiff =
        tailDiffRms(renderWith(*mod, mod->def), renderWith(*mod, 1.0));
    std::cout << "  [xl-live] mode=" << m << " modDepth def-vs-1 tailDiffRms="
              << mDiff << std::endl;
    if (m <= 25)
      EXPECT_GT(mDiff, 1e-5)
          << "mode=" << m << " modDepth is inert on this XL program"
          << " (tailDiffRms=" << mDiff << ")";
    else
      EXPECT_EQ(mDiff, 0.0)
          << "mode=" << m << " modDepth became live on a program measured"
          << " disconnected - bank changed; revisit this audit";
  }
}

// ---------------------------------------------------------------------------
// STAGE 2 — the Alt toggle's user-facing carrier path + per-Alt liveness.
//
// The UI carrier lands on RetroReverb::Params.alt (ChainBlock::retroReverbParams
// binds .alt; ProcessorChain's setBlockParam "retroReverbAlt" handler writes the
// field and re-pushes the packer). These tests drive the engine the way the
// base-fader liveness tests do (XlDecayIsLive / DecayIncreasesTail shapes) and
// pin each curated Alt's INTENDED DIRECTION (table: xl/alt_voicing.hpp). Every
// render stays bounded + finite. Measured values are in the comments + the
// campaign evidence dir (~/.pi/agent/campaign-evidence/zz_retroreverb_alt/).
// ---------------------------------------------------------------------------

// The lush family + the three rows that share the decay-remap mechanism but
// were not in the brief's lush list (m6 Grand, m8 Deeper, m13 Airy): every
// remap row maps decay onto [127,254] instead of [0,254] (m8 NARROWED to
// [127,225] in the oscillation-fix wave — see AltHighDecayDoesNotLimitCycle),
// so at EQUAL decay the Alt tail holds more energy than off. Measured tail RMS
// (off -> alt):
// m6 .0147->.0201, m8 .0582->.0722 (1.241x — re-curated to band 127/225 in
// the high-decay oscillation-fix wave; the decay-0.5 tail is bit-identical to
// the old 127/254 row because raw 176 and 190 land in the SAME flat decay-curve
// region, so this margin is unchanged — the fix lives at decay>=0.95, see
// AltHighDecayDoesNotLimitCycle), m9 .0154->.0213, m10 .0154->.0209,
// m11 .0080->.0139, m12 .0236->.0287, m13 .0330->.0348, m16 .0154->.0213,
// m19 .0137->.0295 (DUAL-STATE rework, owner ruling 2026-12-17 — see note
// below), m23 .0196->.0221, m24 .0324->.0359, m25 .0122->.0138,
// m27 .0095->.0148 — all strictly rising (min margin m13 1.055x).
//
// m19 Rich Plate note (m19 rework wave): m19 is now a DUAL-STATE row — its
// OFF/default state IS the former lush Alt voicing (cap 0.93, so the new off
// tail 0.0137 equals the old lush-alt tail), and its Alt-lit state is the
// even-lush voicing (cap 0.98 + diffusion floor 48). Both states carry the
// 127/254 decay remap, so m19's rise is from the CAP push (0.98 > 0.93), not
// the remap-vs-off mechanism the other rows use — it stays in this list
// because the asserted direction (Alt tail > off tail at equal decay) is the
// measured truth between the two shipped states (2.16x margin).
TEST(RetroReverbTest, AltLushProgramsGrowTheTail) {
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);
  auto renderAlt = [&](int mode, double alt) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = mode;
    p.alt = alt;
    d.setParams(p);
    return render(d, in);
  };
  for (int mode : {6, 8, 9, 10, 11, 12, 13, 16, 19, 23, 24, 25, 27}) {
    SCOPED_TRACE(mode);
    const auto outOff = renderAlt(mode, 0.0);
    const auto outAlt = renderAlt(mode, 1.0);
    const double rmsOff = tailRms(outOff);
    const double rmsAlt = tailRms(outAlt);
    std::cout << "  [alt-lush] mode=" << mode << " off=" << rmsOff
              << " alt=" << rmsAlt << std::endl;
    EXPECT_GT(rmsOff, 1e-6) << "mode=" << mode << " off-state tail must not be silent";
    EXPECT_GT(rmsAlt, rmsOff)
        << "mode=" << mode << " Alt must grow the tail at equal decay";
    for (float s : outAlt) EXPECT_TRUE(std::isfinite(s));
    EXPECT_LT(peak(outAlt), 100.0f);
  }
}

namespace {
// Windowed-RMS envelope PLATEAU of a render's post-arrival tail: the fraction
// of the tail's peak envelope that the tail SUSTAINS in its late portion.
// Envelope = RMS of each winSamples window over [skipSamples, end); active =
// windows at or above 2% of peak (skips the inaudible numerical floor); the
// plateau = min(active envelope) / peak. A clean decaying tail falls to the 2%
// cutoff -> plateau ~ 0.02. A SUSTAINED limit cycle holds energy -> plateau
// 0.27-0.65. This is the MUSICAL discriminator the bounded/finite/soak tests
// cannot see (see AltHighDecayDoesNotLimitCycle).
double lateTailPlateau(const std::vector<float>& out, int winSamples,
                       int skipSamples) {
  std::vector<double> env;
  for (size_t s = static_cast<size_t>(skipSamples);
       s + static_cast<size_t>(winSamples) <= out.size();
       s += static_cast<size_t>(winSamples)) {
    double sum = 0.0;
    for (int i = 0; i < winSamples; ++i) {
      const double x = static_cast<double>(out[s + static_cast<size_t>(i)]);
      sum += x * x;
    }
    env.push_back(std::sqrt(sum / static_cast<double>(winSamples)));
  }
  if (env.empty()) return 0.0;
  const double pk = *std::max_element(env.begin(), env.end());
  if (pk <= 1e-12) return 0.0;
  double minActive = pk;
  for (double e : env)
    if (e >= 0.02 * pk) minActive = std::min(minActive, e);
  return minActive / pk;
}
}  // namespace

// ---------------------------------------------------------------------------
// HIGH-DECAY OSCILLATION GUARD — m8 Dark Hall "Deeper" Alt (re-curation wave,
// owner ruling 2026-12-17: "dark hall still oscillates at high decay levels
// (about 95% and higher)" — "for dark halls alt mode only that is").
//
// THE MUSICAL METRIC the bounded/finite/soak tests cannot see. At high decay
// the dark-hall loop is marginally stable; the Alt row's diffusion floor tips
// it over unity into a SUSTAINED ~500 Hz limit cycle — the tail PLATEAUS instead
// of decaying. AllProgramsBoundedFinite / CornerExtremes / LongSoak PASS that
// (bounded != musical — the m8 lesson; the owner ear rules over the stability
// grid). This test pins the property directly: the late-tail envelope must
// DECAY, not hold a steady floor.
//
// REJECTED BASELINE (the old 127/254 remap row, measured 2026-12-17 — it MUST
// fail this guard): plateau = 0.2722 @ decay 0.95 and 0.6470 @ decay 1.00
// (tail-hold 0.60/0.96; late-tail 500 Hz narrowband mag 9.2/23.3 vs off 0.9).
// The locked band-127/225 row measures plateau 0.0231 @ 0.95 and 0.0206 @ 1.00
// — 4x+ below the 0.10 bound. The bound 0.10 sits between the clean ~0.02 and
// the rejected ~0.27, so the guard is NON-VACUOUS: reintroducing the old row
// (or any cap-variant that limit-cycles) trips it.
//
// PATTERN for future cap-variant rows: render the Alt state across the
// high-decay knob range, compute lateTailPlateau, and bound it below the
// limit-cycle floor — the bound must sit between the row's clean-decay plateau
// (~0.02) and the smallest plateau that is audibly a ring. Document the
// rejected baseline's measured plateau in the comment. The tail MUST be long
// (>= 8 s here): a clean decay only crosses the 2% active cutoff after several
// seconds, and the limit cycle sustains for the whole window.
// ---------------------------------------------------------------------------
TEST(RetroReverbTest, AltHighDecayDoesNotLimitCycle) {
  const int burst = static_cast<int>(0.25 * kFs);
  const int tail = static_cast<int>(8.0 * kFs);
  const auto in = burstThenSilence(0.5f, burst, tail);
  const int winSamples = static_cast<int>(0.1 * kFs);   // 100 ms envelope window
  const int skipSamples = static_cast<int>(0.5 * kFs);  // post-arrival
  // The owner's complained-of range: decay knob >= 0.95, plus 0.90 for margin
  // (the old row limit-cycled there too: plateau 0.2722).
  for (const double decay : {0.90, 0.95, 1.00}) {
    SCOPED_TRACE(decay);
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = 8;
    p.alt = 1.0;
    p.decay = decay;
    d.setParams(p);
    const auto out = render(d, in);
    const double plateau = lateTailPlateau(out, winSamples, skipSamples);
    std::cout << "  [m8-osc-guard] decay=" << decay << " plateau=" << plateau
              << std::endl;
    // Non-vacuous: the tail must actually arrive (else a silent render would
    // plateau at ~0 and pass without testing anything). First second of the
    // tail carries the reverb arrival (~0.03-0.04 measured); floor 1e-3.
    EXPECT_GT(rms(out, burst, static_cast<int>(kFs)), 1e-3)
        << "decay=" << decay << " m8 Alt tail never arrived - guard vacuous";
    EXPECT_LT(plateau, 0.10)
        << "decay=" << decay << " m8 Alt tail plateaus at " << plateau
        << " (>= 0.10) - a sustained limit cycle, the oscillation the owner"
        << " ruled out. Rejected baseline (old 127/254 row): 0.2722 @ 0.95,"
        << " 0.6470 @ 1.00.";
    for (float s : out) EXPECT_TRUE(std::isfinite(s));
  }
}

// Warm/dark (m7 Bright Hall "Warm" +3 dB shelf, m14 Dark Chamber "Deep"
// +2 dB): the Alt lifts the bass low-shelf, so the tail's HF/low band-energy
// ratio DROPS. Metric: the mean 8-bin DFT amplitude of 3-8 kHz over
// 150-900 Hz — the multi-bin band ratio (a single 6k/500 bin is null-
// fragile: the single-bin metric flips m7's direction on a 500 Hz null).
// Measured ratios (off -> alt): m7 1.347 -> 1.049, m14 0.446 -> 0.342.
TEST(RetroReverbTest, AltWarmDarkDropTheHighBand) {
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);
  auto renderAlt = [&](int mode, double alt) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = mode;
    p.alt = alt;
    d.setParams(p);
    return render(d, in);
  };
  auto bandAmp = [](const std::vector<float>& v, float lo, float hi, int from) {
    double e = 0;
    constexpr int kBins = 8;
    for (int b = 0; b < kBins; ++b) {
      const float f =
          lo + (hi - lo) * (static_cast<float>(b) + 0.5f) / static_cast<float>(kBins);
      e += static_cast<double>(dftAmp(v, f, from));
    }
    return e / kBins;
  };
  for (int mode : {7, 14}) {
    SCOPED_TRACE(mode);
    const auto outOff = renderAlt(mode, 0.0);
    const auto outAlt = renderAlt(mode, 1.0);
    const double ratioOff = bandAmp(outOff, 3000.0f, 8000.0f, kBurstLen) /
                            bandAmp(outOff, 150.0f, 900.0f, kBurstLen);
    const double ratioAlt = bandAmp(outAlt, 3000.0f, 8000.0f, kBurstLen) /
                            bandAmp(outAlt, 150.0f, 900.0f, kBurstLen);
    std::cout << "  [alt-warm] mode=" << mode << " ratioOff=" << ratioOff
              << " ratioAlt=" << ratioAlt << std::endl;
    EXPECT_LT(ratioAlt, ratioOff)
        << "mode=" << mode << " Alt must drop the HF/low band-energy ratio";
    for (float s : outAlt) EXPECT_TRUE(std::isfinite(s));
    EXPECT_LT(peak(outAlt), 100.0f);
  }
}

// Motion family (m17 Motion+, m18 Wide, m20 Echo+, m26 Chorus+). The stage-2
// brief's uniform "modulation-side variance rises" claim is MEASURED-FALSE:
// 8 metric variants (envelope window-RMS variance abs/rel at 2 window scales
// and 2 diffusion settings, second-difference energy, spectral flux, 10 kHz
// HF floor) show the envelope FALLS or stays flat under Alt on these programs
// (full matrix: campaign evidence motion_family_matrix.txt; supervisor ruling
// 2026-12-17: pins record measured truth, never a false law). What holds with
// large margin is LIVENESS: the Alt's mod deltas (+4..+8 step, rate scale)
// measurably change every motion render — tail diffRms 0.21..0.70x baseRms
// (m17 0.0073/0.0346, m18 0.0274/0.0406, m20 0.0117/0.0168, m26 0.0098/0.0163).
// Pin that (diffRms > 0.1x baseRms — 2-7x margin); the 22 kAltHash digest rows
// already pin each motion Alt's exact render. The rows stay audition-amendable
// (table-only) if the owner re-curates the "more movement" character later.
TEST(RetroReverbTest, AltMotionProgramsStayLive) {
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);
  auto renderAlt = [&](int mode, double alt) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = mode;
    p.alt = alt;
    d.setParams(p);
    return render(d, in);
  };
  for (int mode : {17, 18, 20, 26}) {
    SCOPED_TRACE(mode);
    const auto outOff = renderAlt(mode, 0.0);
    const auto outAlt = renderAlt(mode, 1.0);
    const double baseRms = tailRms(outOff);
    const double diff = tailDiffRms(outOff, outAlt);
    std::cout << "  [alt-motion] mode=" << mode << " baseRms=" << baseRms
              << " diffRms=" << diff << std::endl;
    EXPECT_GT(baseRms, 1e-6) << "mode=" << mode << " off-state tail must not be silent";
    EXPECT_GT(diff, 0.1 * baseRms)
        << "mode=" << mode << " Alt must measurably change the motion program";
    for (float s : outAlt) EXPECT_TRUE(std::isfinite(s));
    EXPECT_LT(peak(outAlt), 100.0f);
  }
}

// Ring (m21 Resonant Chords "Ring+"): the measured wet-gain lift
// (wet_gain_alt 0.35 vs the 0.25 base — campaign run2/3 linear 1.4x) raises
// the wet level. Measured tail RMS: 0.0237 -> 0.0331 = 1.396x (the gain
// ratio itself — the two-trim law held: wet never touched the loop).
TEST(RetroReverbTest, AltRingRaisesTheWetLevel) {
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);
  auto renderAlt = [&](double alt) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = 21;
    p.alt = alt;
    d.setParams(p);
    return render(d, in);
  };
  const auto outOff = renderAlt(0.0);
  const auto outAlt = renderAlt(1.0);
  const double rmsOff = tailRms(outOff);
  const double rmsAlt = tailRms(outAlt);
  std::cout << "  [alt-ring] off=" << rmsOff << " alt=" << rmsAlt << std::endl;
  EXPECT_GT(rmsOff, 1e-6);
  EXPECT_GT(rmsAlt, 1.1 * rmsOff)
      << "Alt must lift the wet level (measured 1.40x = the 0.35/0.25 gain ratio)";
  for (float s : outAlt) EXPECT_TRUE(std::isfinite(s));
  EXPECT_LT(peak(outAlt), 100.0f);
}

// Dub (m22 Multiband Delay "Dub"): the feedback-cell push (raw 128 into the
// bank's filter cells 36/37, campaign-measured) raises feedback/depth. The
// effect lives at the HEAVY corner, not the defaults (the campaign grid: the
// default-knob effect is ~0; the corner late-tail rises ~9x in the campaign's
// geometry). Measured here at the all-1 corner (every fader maxed, the
// campaign's corner family), campaign burst geometry (256 burst, 8192 tail,
// late = last 2048): off 4.06e-4 -> alt 1.40e-2 = 34.6x. Assert 2x (17x
// margin) + the bounded/finite contract (the corner is a stability-proven
// site — stage-1 corner-extremes covers it).
TEST(RetroReverbTest, AltDubRaisesTheFeedbackAtTheHeavyCorner) {
  const auto in = burstThenSilence(0.5f, 256, 8192);
  auto renderDub = [&](double alt) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = 22;
    p.alt = alt;
    // The all-1 corner: every fader maxed (the campaign's effect site).
    p.decay = p.pre = p.diffusion = p.crossover = p.treble = p.mid = p.bass =
        p.modRate = p.modDepth = p.dirt = p.width = 1.0;
    d.setParams(p);
    return render(d, in);
  };
  const auto outOff = renderDub(0.0);
  const auto outAlt = renderDub(1.0);
  const double lateOff = rms(outOff, static_cast<int>(outOff.size()) - 2048, 2048);
  const double lateAlt = rms(outAlt, static_cast<int>(outAlt.size()) - 2048, 2048);
  std::cout << "  [alt-dub] lateOff=" << lateOff << " lateAlt=" << lateAlt << std::endl;
  EXPECT_GT(lateOff, 1e-7);
  EXPECT_GT(lateAlt, 2.0 * lateOff)
      << "Alt must raise the dub feedback/depth at the heavy corner (measured 34.6x)";
  for (float s : outAlt) EXPECT_TRUE(std::isfinite(s));
  EXPECT_LT(peak(outAlt), 100.0f);
}

// Inverse Room (m15 "Inverted Lush"): the E3 floor-only row (owner decision
// 2026-12-17 — the approved step+4/decay-remap measured-unstable on this
// program). Its character delta is the diffusion floor 24, which lifts the
// default diffusion index (1+0.15*62 ~ 10) to 24 — the Alt render must be
// DISTINCT from off (the PreDelayIsLive liveness shape). Measured:
// baseRms 0.0187, diffRms 0.0155 = 0.83x (16x margin over the 0.05 bar).
TEST(RetroReverbTest, AltInverseRoomDiffersFromOff) {
  const auto in = burstThenSilence(0.5f, kBurstLen, kTailLen);
  auto renderAlt = [&](double alt) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = 15;
    p.alt = alt;
    d.setParams(p);
    return render(d, in);
  };
  const auto outOff = renderAlt(0.0);
  const auto outAlt = renderAlt(1.0);
  const double baseRms = tailRms(outOff);
  const double diff = tailDiffRms(outOff, outAlt);
  std::cout << "  [alt-m15] baseRms=" << baseRms << " diffRms=" << diff << std::endl;
  EXPECT_GT(baseRms, 1e-5);
  EXPECT_GT(diff, 0.05 * baseRms)
      << "the E3 floor-only row must differ from off (measured 0.83x)";
  for (float s : outAlt) EXPECT_TRUE(std::isfinite(s));
  EXPECT_LT(peak(outAlt), 100.0f);
}

// Click/transient: flipping Alt mid-tail must not discontinuity the output —
// the XL path is ramp-smoothed (the wrapper post-filter coefficients ride the
// kSmoothTauSeconds=0.15 s per-sample ramp; the engine-side deltas ride
// setControlsImpl's dynamics path; the Alt is deliberately NOT a filter-state
// reset — RetroReverb.cpp setParams' coefChanged comment). Mode 9 (Plate
// "Lush" — decay-remap + diffusion-floor deltas only, no wet/cap/shelf/LPF
// delta) toggled at a block boundary mid-tail. Assertions (measured margins
// in comments):
//  - per-sample boundedness: max |dx| in the toggle window <= 4x the max
//    |dx| of the preceding block (measured 0.46x — a true step would be
//    orders of magnitude above the local smooth delta);
//  - block-envelope continuity: the per-block RMS ratio across the toggle
//    stays within [0.2, 2.0] (measured 0.51/0.67 — the natural decay trend;
//    a level jump would break the 2.0 bound in one block);
//  - the toggle is not vacuous: the post-toggle tail differs from a matched
//    no-toggle control render.
TEST(RetroReverbTest, AltToggleMidTailIsRampSmoothed) {
  constexpr int kTotal = kBurstLen + 16 * kBlock;
  const auto in = burstThenSilence(0.5f, kBurstLen, kTotal - kBurstLen);
  constexpr int kToggleBlock = 6;  // mid-tail, on a block boundary
  const int kToggleSample = kToggleBlock * kBlock;

  auto renderToggle = [&](bool toggle) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = 9;
    d.setParams(p);
    std::vector<float> out;
    out.reserve(static_cast<size_t>(kTotal));
    for (int blk = 0; blk * kBlock < kTotal; ++blk) {
      if (toggle && blk == kToggleBlock) {
        RetroReverb::Params p2;
        p2.mode = 9;
        p2.alt = 1.0;
        d.setParams(p2);
      }
      juce::AudioBuffer<float> buf(2, kBlock);
      buf.clear();
      for (int i = 0; i < kBlock; ++i) {
        const size_t idx = static_cast<size_t>(blk * kBlock + i);
        const float s = idx < in.size() ? in[idx] : 0.0f;
        buf.setSample(0, i, s);
        buf.setSample(1, i, s);
      }
      d.process(buf);
      for (int i = 0; i < kBlock; ++i)
        out.push_back(buf.getSample(0, i));
    }
    return out;
  };
  const auto out = renderToggle(true);
  const auto control = renderToggle(false);
  ASSERT_EQ(out.size(), control.size());
  for (float s : out) EXPECT_TRUE(std::isfinite(s));
  EXPECT_LT(peak(out), 100.0f);

  auto maxDelta = [&](const std::vector<float>& v, int from, int to) {
    double m = 0;
    for (int i = std::max(1, from); i < std::min(static_cast<int>(v.size()), to); ++i)
      m = std::max(m, std::abs(static_cast<double>(v[static_cast<size_t>(i)]) -
                               v[static_cast<size_t>(i - 1)]));
    return m;
  };
  const double preDelta =
      maxDelta(out, kToggleSample - kBlock, kToggleSample);
  const double toggleDelta =
      maxDelta(out, kToggleSample - 64, kToggleSample + kBlock);
  std::cout << "  [alt-click] preDelta=" << preDelta << " toggleDelta=" << toggleDelta
            << std::endl;
  EXPECT_GT(preDelta, 1e-9);
  EXPECT_LE(toggleDelta, 4.0 * preDelta)
      << "the Alt toggle must not step the output (measured 0.46x of the local "
         "smooth delta; a discontinuity would sit orders of magnitude above)";

  // Block-envelope continuity across the toggle.
  const double envPrev = rms(out, (kToggleBlock - 1) * kBlock, kBlock);
  const double envAt = rms(out, kToggleBlock * kBlock, kBlock);
  const double envNext = rms(out, (kToggleBlock + 1) * kBlock, kBlock);
  const double r1 = envPrev > 0 ? envAt / envPrev : 1.0;
  const double r2 = envAt > 0 ? envNext / envAt : 1.0;
  std::cout << "  [alt-click] envRatio=" << r1 << "/" << r2 << std::endl;
  EXPECT_GE(r1, 0.2);
  EXPECT_LE(r1, 2.0);
  EXPECT_GE(r2, 0.2);
  EXPECT_LE(r2, 2.0);

  // Not vacuous: the post-toggle tail differs from the no-toggle control.
  const double postDiff = tailDiffRms(
      std::vector<float>(out.begin() + kToggleSample, out.end()),
      std::vector<float>(control.begin() + kToggleSample, control.end()));
  std::cout << "  [alt-click] postToggleDiffRms=" << postDiff << std::endl;
  EXPECT_GT(postDiff, 1e-5) << "the mid-tail Alt toggle must actually change the tail";
}

// Click/transient (m19 rework, owner FINAL ruling 2026-12-17): flipping Alt
// mid-tail on Rich Plate — the dual-state lush (alt=0: cap 0.93 + diffusion
// floor 24) -> even-lush (alt=1: cap 0.98 + floor 48) move — must not
// discontinuity the output. Both states are coefficient-side: the loop cap
// rides set_loop_cap (a decay-SLOPE change, not an output step) and the
// diffusion floor rides the feedforward allpass index; the Alt is deliberately
// NOT a filter-state reset (RetroReverb.cpp setParams' coefChanged comment).
// Same shape as the stage-2 AltToggleMidTailIsRampSmoothed (mode 9), measured
// margins in comments:
//  - per-sample boundedness: max |dx| in the toggle window <= 4x the max
//    |dx| of the preceding block (measured 0.98x — the flip sits AT the local
//    smooth delta; a true step would be orders of magnitude above);
//  - block-envelope continuity: the per-block RMS ratio across the toggle
//    stays within [0.2, 2.0] (measured 0.73/0.48 — the natural decay trend;
//    a level jump would break the 2.0 bound in one block);
//  - the toggle is not vacuous: the post-toggle tail differs from a matched
//    no-toggle control render.
TEST(RetroReverbTest, AltRichPlateToggleMidTailIsRampSmoothed) {
  constexpr int kTotal = kBurstLen + 16 * kBlock;
  const auto in = burstThenSilence(0.5f, kBurstLen, kTotal - kBurstLen);
  constexpr int kToggleBlock = 6;  // mid-tail, on a block boundary
  const int kToggleSample = kToggleBlock * kBlock;

  auto renderToggle = [&](bool toggle) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = 19;  // Rich Plate — the lush default
    d.setParams(p);
    std::vector<float> out;
    out.reserve(static_cast<size_t>(kTotal));
    for (int blk = 0; blk * kBlock < kTotal; ++blk) {
      if (toggle && blk == kToggleBlock) {
        RetroReverb::Params p2;
        p2.mode = 19;
        p2.alt = 1.0;  // -> even-lush
        d.setParams(p2);
      }
      juce::AudioBuffer<float> buf(2, kBlock);
      buf.clear();
      for (int i = 0; i < kBlock; ++i) {
        const size_t idx = static_cast<size_t>(blk * kBlock + i);
        const float s = idx < in.size() ? in[idx] : 0.0f;
        buf.setSample(0, i, s);
        buf.setSample(1, i, s);
      }
      d.process(buf);
      for (int i = 0; i < kBlock; ++i)
        out.push_back(buf.getSample(0, i));
    }
    return out;
  };
  const auto out = renderToggle(true);
  const auto control = renderToggle(false);
  ASSERT_EQ(out.size(), control.size());
  for (float s : out) EXPECT_TRUE(std::isfinite(s));
  EXPECT_LT(peak(out), 100.0f);

  auto maxDelta = [&](const std::vector<float>& v, int from, int to) {
    double m = 0;
    for (int i = std::max(1, from); i < std::min(static_cast<int>(v.size()), to); ++i)
      m = std::max(m, std::abs(static_cast<double>(v[static_cast<size_t>(i)]) -
                               v[static_cast<size_t>(i - 1)]));
    return m;
  };
  const double preDelta =
      maxDelta(out, kToggleSample - kBlock, kToggleSample);
  const double toggleDelta =
      maxDelta(out, kToggleSample - 64, kToggleSample + kBlock);
  std::cout << "  [alt-click-m19] preDelta=" << preDelta << " toggleDelta=" << toggleDelta
            << std::endl;
  EXPECT_GT(preDelta, 1e-9);
  EXPECT_LE(toggleDelta, 4.0 * preDelta)
      << "the Rich Plate lush<->even-lush flip must not step the output "
         "(measured 0.98x of the local smooth delta; a discontinuity would "
         "sit orders of magnitude above)";

  // Block-envelope continuity across the toggle.
  const double envPrev = rms(out, (kToggleBlock - 1) * kBlock, kBlock);
  const double envAt = rms(out, kToggleBlock * kBlock, kBlock);
  const double envNext = rms(out, (kToggleBlock + 1) * kBlock, kBlock);
  const double r1 = envPrev > 0 ? envAt / envPrev : 1.0;
  const double r2 = envAt > 0 ? envNext / envAt : 1.0;
  std::cout << "  [alt-click-m19] envRatio=" << r1 << "/" << r2 << std::endl;
  EXPECT_GE(r1, 0.2);
  EXPECT_LE(r1, 2.0);
  EXPECT_GE(r2, 0.2);
  EXPECT_LE(r2, 2.0);

  // Not vacuous: the post-toggle tail differs from the no-toggle control.
  const double postDiff = tailDiffRms(
      std::vector<float>(out.begin() + kToggleSample, out.end()),
      std::vector<float>(control.begin() + kToggleSample, control.end()));
  std::cout << "  [alt-click-m19] postToggleDiffRms=" << postDiff << std::endl;
  EXPECT_GT(postDiff, 1e-5) << "the mid-tail Rich Plate Alt toggle must actually change the tail";
}

// Preset law: the kRetroPresets Default row must equal the fresh-insert state
// (the ChainBlock NSDMI defaults) — including Alt = 0.0 (the factory rows
// predate the toggle; the missing-key default IS the fresh-insert state). The
// packer binding is pinned both ways: a fresh ChainBlock's retroReverbParams()
// matches the Default row field-for-field, and a set retroReverbAlt field
// reaches the Params (the UI carrier path lands on the same struct).
TEST(RetroReverbTest, DefaultPresetRowMatchesFreshInsertState) {
  ChainBlock blk("retro-default-law", ChainBlockType::EFFECT);
  const auto p = blk.retroReverbParams();
  // The Default row of kRetroPresets (NodeView.cpp) verbatim.
  EXPECT_EQ(p.mode, 0);
  EXPECT_DOUBLE_EQ(p.decay, 0.50);
  EXPECT_DOUBLE_EQ(p.pre, 0.20);
  EXPECT_DOUBLE_EQ(p.diffusion, 0.15);
  EXPECT_DOUBLE_EQ(p.crossover, 0.50);
  EXPECT_DOUBLE_EQ(p.treble, 0.50);
  EXPECT_DOUBLE_EQ(p.mid, 0.50);
  EXPECT_DOUBLE_EQ(p.bass, 0.50);
  EXPECT_DOUBLE_EQ(p.modRate, 0.25);
  EXPECT_DOUBLE_EQ(p.modDepth, 0.40);
  EXPECT_DOUBLE_EQ(p.dirt, 0.00);
  EXPECT_DOUBLE_EQ(p.width, 0.50);
  EXPECT_DOUBLE_EQ(p.alt, 0.00) << "Default row == fresh insert: Alt off";
  // The carrier path: the field reaches the packer (the UI writes the field,
  // the packer binds .alt — a renamed/removed field fails to compile).
  blk.retroReverbAlt = 1.0;
  EXPECT_DOUBLE_EQ(blk.retroReverbParams().alt, 1.0);
}
