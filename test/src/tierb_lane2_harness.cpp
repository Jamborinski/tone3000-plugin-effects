// TEMPORARY (Tier-B lane 2): render-dump + CPU harness for the per-sample
// transcendental pass (conv reverb mod layer + studio-reverb engines).
// Active only when T3K_LANE2_OUT (render dump) or T3K_LANE2_CPU (timing)
// is set; dumps raw float32 L/R per scenario. Delete with the CMakeLists
// entry after the lane closes.
#include "ConvolutionReverb.h"
#include "StudioReverb.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

namespace {

constexpr int kBlock = 512;
constexpr double kSr = 48000.0;
constexpr int kRenderSec = 6;

// Deterministic stimulus: 0.5 s impulse train, 2 s noise burst, sweep to end.
std::vector<float> makeStimulus(int frames, unsigned seed) {
  std::mt19937 rng(seed);
  std::uniform_real_distribution<float> d(-0.5f, 0.5f);
  std::vector<float> v(static_cast<size_t>(frames), 0.0f);
  // Impulse train (50 ms spacing) for the first 0.5 s.
  for (int i = 0; i < static_cast<int>(0.5 * kSr); i += static_cast<int>(0.05 * kSr))
    v[static_cast<size_t>(i)] = 0.9f;
  // Noise burst 0.5 s .. 2.5 s.
  for (int i = static_cast<int>(0.5 * kSr); i < static_cast<int>(2.5 * kSr); ++i)
    v[static_cast<size_t>(i)] += d(rng);
  // Log sweep 20 Hz -> 8 kHz from 2.5 s to end.
  {
    const int s0 = static_cast<int>(2.5 * kSr);
    const double dur = (frames - s0) / kSr;
    double phase = 0.0;
    for (int i = s0; i < frames; ++i) {
      const double t = (i - s0) / kSr;
      const double f = 20.0 * std::pow(400.0, t / dur);
      phase += 2.0 * juce::MathConstants<double>::pi * f / kSr;
      v[static_cast<size_t>(i)] += 0.4f * static_cast<float>(std::sin(phase));
    }
  }
  return v;
}

const char* outDir() { return std::getenv("T3K_LANE2_OUT"); }
bool cpuMode() { return std::getenv("T3K_LANE2_CPU") != nullptr; }

void dumpScene(const std::string& name, const std::vector<float>& l,
               const std::vector<float>& r) {
  const char* dir = outDir();
  if (dir == nullptr)
    return;
  juce::File d(dir);
  d.createDirectory();
  for (const auto& [suffix, data] : {std::pair{"L", l}, std::pair{"R", r}}) {
    auto f = d.getChildFile(juce::String(name) + "." + suffix + ".f32");
    auto stream = f.createOutputStream();
    stream->write(data.data(), static_cast<int>(data.size() * sizeof(float)));
  }
  std::printf("[tierb-lane2] dumped %s (%zu samples/ch)\n", name.c_str(), l.size());
}

std::vector<float> stereoL(const juce::AudioBuffer<float>& b) {
  return {b.getReadPointer(0), b.getReadPointer(0) + b.getNumSamples()};
}
std::vector<float> stereoR(const juce::AudioBuffer<float>& b) {
  return b.getNumChannels() > 1
             ? std::vector<float>(b.getReadPointer(1),
                                  b.getReadPointer(1) + b.getNumSamples())
             : stereoL(b);
}

// Run `blocks` blocks of 512 through `process`, optionally dumping the
// final render (out mode) or timing the steady state (cpu mode).
template <typename Process>
void runScene(const std::string& name, Process&& process) {
  const int frames = kRenderSec * static_cast<int>(kSr);
  const std::vector<float> stim = makeStimulus(frames, 0x7A07u);
  juce::AudioBuffer<float> buf(2, kBlock);

  const bool dump = outDir() != nullptr;
  const bool cpu = cpuMode();
  std::vector<float> outL, outR;
  if (dump) {
    outL.reserve(static_cast<size_t>(frames));
    outR.reserve(static_cast<size_t>(frames));
  }

  const int warmBlocks = cpu ? 200 : 0;
  const int timedBlocks = cpu ? 1200 : 0;
  std::chrono::steady_clock::time_point t0{};
  if (cpu)
    t0 = std::chrono::steady_clock::now();
  int block = 0;
  int produced = 0;
  while (produced < frames || cpu) {
    for (int c = 0; c < 2; ++c) {
      float* w = buf.getWritePointer(c);
      for (int i = 0; i < kBlock; ++i) {
        const int idx = (produced + i) % frames;
        w[i] = (c == 0) ? stim[static_cast<size_t>(idx)]
                        : 0.7f * stim[static_cast<size_t>(idx)];
      }
    }
    process(buf);
    produced += kBlock;
    if (dump && produced <= frames) {
      const auto& l = stereoL(buf);
      const auto& r = stereoR(buf);
      outL.insert(outL.end(), l.begin(), l.end());
      outR.insert(outR.end(), r.begin(), r.end());
    }
    if (cpu && block == warmBlocks)
      t0 = std::chrono::steady_clock::now();
    if (cpu && block >= warmBlocks + timedBlocks)
      break;
    ++block;
  }
  if (dump)
    dumpScene(name, outL, outR);
  if (cpu) {
    const double secs =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const double perBlock = secs / timedBlocks * 1e6;
    std::printf("[tierb-lane2-cpu] %-24s avg %.2f us/block@%d\n", name.c_str(),
                perBlock, kBlock);
  }
}

ConvolutionReverb::Params convParams(double mod, double gain) {
  ConvolutionReverb::Params p;
  p.mod = mod;
  p.gain = gain;
  return p;
}

juce::AudioBuffer<float> ExpDecayIr(int n, double fs, double tau) {
  juce::AudioBuffer<float> ir(2, n);
  double s2 = 0;
  for (int i = 0; i < n; ++i) {
    const double v = std::exp(-(double)i / fs / tau);
    ir.setSample(0, i, static_cast<float>(v));
    ir.setSample(1, i, static_cast<float>(v));
    s2 += v * v;
  }
  for (int c = 0; c < 2; ++c)
    for (int i = 0; i < n; ++i)
      ir.setSample(c, i, static_cast<float>(ir.getSample(c, i) / std::sqrt(s2)));
  return ir;
}

TEST(TierBLane2Harness, ConvReverbScenes) {
  if (outDir() == nullptr && !cpuMode())
    return;
  struct Scene {
    const char* name;
    double mod;
    double gainDb;
  };
  const Scene scenes[] = {
      {"conv_mod0", 0.0, 0.0},
      {"conv_mod1", 1.0, 0.0},
      {"conv_mod1_hot", 1.0, 18.0},  // drives the tanh layer into saturation
  };
  const juce::AudioBuffer<float> ir = ExpDecayIr(2 * static_cast<int>(kSr), kSr, 0.6);
  for (const auto& s : scenes) {
    ConvolutionReverb fx;
    ASSERT_TRUE(fx.loadBuffer(ir, kSr));
    fx.prepare(kSr);
    fx.setClipEnabledForTest(false);  // isolate the layer law from the clip LUT
    fx.setParams(convParams(s.mod, ConvolutionReverb::dbToGain(s.gainDb)));
    runScene(s.name, [&](juce::AudioBuffer<float>& b) { fx.process(b); });
  }
}

TEST(TierBLane2Harness, StudioReverbAllVoices) {
  if (outDir() == nullptr && !cpuMode())
    return;
  for (int mode = 0; mode < StudioReverb::kNumModes; ++mode) {
    StudioReverb e;
    e.prepare(kSr);
    StudioReverb::Params q;
    q.mode = mode;
    e.setParams(q);
    const std::string name = "sr_mode" + std::to_string(mode);
    runScene(name, [&](juce::AudioBuffer<float>& b) { e.process(b); });
  }
}

}  // namespace