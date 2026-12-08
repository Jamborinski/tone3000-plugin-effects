// TEMPORARY (Tier-B lane 1): render-dump + CPU harness for the per-sample
// transcendental pass (TapeEcho wow/flutter LFOs + hum, TapeEcho/SpringReverb
// tanh saturation, SpringReverb coil LFO, Tremolo sine shape). Active only
// when T3K_LANE1_OUT (render dump) or T3K_LANE1_CPU (timing) is set; dumps
// raw float32 L/R per scenario (lane convention) PLUS a float32 WAV per
// scenario for ear A/B. Delete with the CMakeLists entry after the lane
// closes.
//
// Determinism notes:
//  - TapeEcho renders use rev=0 exclusively: the internal SpringReverb is
//    seeded randomly per instance (no reseed hook), but with rev=0 its
//    return is gated to exactly 0, so the render is deterministic while the
//    spring feed path (and the hoisted scratch AudioBuffer) still runs.
//  - SpringReverb renders call reseedSprings(0x5eed1234) after prepare() and
//    before setParams() (setParams copies the coil coefficients), matching
//    the existing deterministic-test pattern.
//  - Tremolo has no random state.

#include "TapeEcho.h"
#include "SpringReverb.h"
#include "Tremolo.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {

constexpr int kBlock = 128;
constexpr double kSr = 48000.0;
constexpr int kRenderSec = 5;

// Deterministic stimulus per docs/agents/audio-testing.md: STIM_NOISE (±0.3,
// seeded), STIM_TONE (440 Hz), STIM_PLUCK (82.41 Hz + 1/h harmonics, exp
// decay, first 1.5 s), then a 20 Hz -> 8 kHz log sweep over the last 1.2 s.
// Peak-normalised to 0.9 so the tape drive/saturation paths stay in range.
std::vector<float> makeStimulus(int frames, unsigned seed) {
  std::mt19937 rng(seed);
  std::uniform_real_distribution<float> d(-0.3f, 0.3f);
  std::vector<float> v(static_cast<size_t>(frames), 0.0f);
  for (auto& x : v)
    x = d(rng);

  // 440 Hz tone, double-accumulated phase (deterministic, drift-free).
  {
    double phase = 0.0;
    const double inc = 2.0 * juce::MathConstants<double>::pi * 440.0 / kSr;
    for (int i = 0; i < frames; ++i) {
      phase += inc;
      v[static_cast<size_t>(i)] += 0.5f * static_cast<float>(std::sin(phase));
    }
  }

  // Pluck: E2 fundamental + harmonics to ~2 kHz, 1/h amplitudes (-6 dB/oct),
  // exponential decay, first 1.5 s.
  {
    const int pluckLen = std::min(frames, static_cast<int>(1.5 * kSr));
    for (int i = 0; i < pluckLen; ++i) {
      const double t = static_cast<double>(i) / kSr;
      const double env = std::exp(-2.5 * t);
      double s = 0.0;
      for (int h = 1; h <= 24; ++h)
        s += std::sin(2.0 * juce::MathConstants<double>::pi * 82.41 * h * t) /
             static_cast<double>(h);
      v[static_cast<size_t>(i)] +=
          0.35f * static_cast<float>(s * env);
    }
  }

  // Log sweep 20 Hz -> 8 kHz over the last 1.2 s.
  {
    const int s0 = std::max(0, frames - static_cast<int>(1.2 * kSr));
    const double dur = static_cast<double>(frames - s0) / kSr;
    double phase = 0.0;
    for (int i = s0; i < frames; ++i) {
      const double t = static_cast<double>(i - s0) / kSr;
      const double f = 20.0 * std::pow(400.0, t / dur);
      phase += 2.0 * juce::MathConstants<double>::pi * f / kSr;
      v[static_cast<size_t>(i)] += 0.35f * static_cast<float>(std::sin(phase));
    }
  }

  // Peak-normalise to 0.9.
  float peak = 0.0f;
  for (float x : v)
    peak = std::max(peak, std::fabs(x));
  if (peak > 0.9f) {
    const float g = 0.9f / peak;
    for (auto& x : v)
      x *= g;
  }
  return v;
}

const char* outDir() { return std::getenv("T3K_LANE1_OUT"); }
bool cpuMode() { return std::getenv("T3K_LANE1_CPU") != nullptr; }

void dumpWav(const juce::File& f, const std::vector<float>& l,
             const std::vector<float>& r, int numChannels) {
  juce::WavAudioFormat fmt;
  auto stream = f.createOutputStream();
  if (stream == nullptr)
    return;
  // This JUCE build's writer takes OWNERSHIP of the stream (same pattern as
  // bbd_delay_tests.cpp makeLaneIrWav); 32 bits/sample => IEEE float WAV.
  auto base = std::unique_ptr<juce::OutputStream>(stream.release());
  juce::AudioFormatWriterOptions opts;
  opts = opts.withSampleRate(kSr)
              .withNumChannels(static_cast<unsigned>(numChannels))
              .withBitsPerSample(32);
  if (auto writer = fmt.createWriterFor(base, opts); writer != nullptr) {
    juce::AudioBuffer<float> buf(numChannels, static_cast<int>(l.size()));
    buf.copyFrom(0, 0, l.data(), 1, static_cast<int>(l.size()));
    if (numChannels > 1)
      buf.copyFrom(1, 0, r.data(), 1, static_cast<int>(r.size()));
    writer->writeFromAudioSampleBuffer(buf, 0, static_cast<int>(l.size()));
  }
}

void dumpScene(const std::string& name, const std::vector<float>& l,
               const std::vector<float>& r, int numChannels) {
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
  dumpWav(d.getChildFile(juce::String(name) + ".wav"), l, r, numChannels);
  std::printf("[tierb-lane1] dumped %s (%zu samples/ch, %d ch)\n", name.c_str(),
              l.size(), numChannels);
}

// Run `blocks` blocks of 128 through `process`, optionally dumping the render
// (out mode, kRenderSec seconds) and/or timing the steady state (cpu mode:
// 20 warm blocks + 1900 timed blocks). Both envs may be set in one run.
template <typename Process>
void runScene(const std::string& name, int numChannels, Process&& process) {
  const int frames = kRenderSec * static_cast<int>(kSr);
  const std::vector<float> stim = makeStimulus(frames, 4242u);
  juce::AudioBuffer<float> buf(numChannels, kBlock);

  const bool dump = outDir() != nullptr;
  const bool cpu = cpuMode();
  std::vector<float> outL, outR;
  if (dump) {
    outL.reserve(static_cast<size_t>(frames));
    outR.reserve(static_cast<size_t>(frames));
  }

  constexpr int kWarmBlocks = 20;
  // >= frames/kBlock (1875) so a dump+cpu combined run captures the full
  // render before the timing loop breaks.
  constexpr int kTimedBlocks = 1900;
  std::chrono::steady_clock::time_point t0{};
  if (cpu)
    t0 = std::chrono::steady_clock::now();
  int block = 0;
  int produced = 0;
  while (produced < frames || cpu) {
    for (int c = 0; c < numChannels; ++c) {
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
      const float* srcL = buf.getReadPointer(0);
      const float* srcR = (numChannels > 1) ? buf.getReadPointer(1) : srcL;
      outL.insert(outL.end(), srcL, srcL + kBlock);
      outR.insert(outR.end(), srcR, srcR + kBlock);
    }
    if (cpu && block == kWarmBlocks)
      t0 = std::chrono::steady_clock::now();
    if (cpu && block >= kWarmBlocks + kTimedBlocks)
      break;
    ++block;
  }
  if (dump)
    dumpScene(name, outL, outR, numChannels);
  if (cpu) {
    const double secs =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
            .count();
    const double perBlock = secs / kTimedBlocks * 1e6;
    std::printf("[tierb-lane1-cpu] %-28s avg %.2f us/block@%d\n", name.c_str(),
                perBlock, kBlock);
  }
}

TapeEcho::Params tapeExtremeParams() {
  TapeEcho::Params p;
  p.head1 = 1.0;
  p.head2 = 1.0;
  p.head3 = 1.0;
  p.rev = 0.0;  // determinism: the internal spring is randomly seeded
  p.rate = 0.0;
  p.intensity = 0.9;
  p.input = 1.0;
  p.record = 1.0;
  p.age = 2.0;
  p.noise = 1.0;
  p.hum = 1.0;
  p.wow = 1.0;
  p.bass = 0.0;
  p.treble = 1.0;
  p.echoLevel = 1.0;
  p.reverbLevel = 1.0;
  p.spring = 1.0;
  p.sync = 0.0;
  p.echoPan = 0.25;
  p.reverbPan = 0.75;
  p.dwell = 1.0;
  p.springSize = 1.0;
  p.springDecay = 1.0;
  p.springDark = 0.0;
  p.springDiffuse = 1.0;
  p.width = 1.0;
  p.detune = 0.0;
  return p;
}

SpringReverb::Params springExtremeParams(int mode) {
  SpringReverb::Params p;
  p.size = 1.0;
  p.resonance = 1.0;
  p.damping = 0.0;
  p.coupling = 1.0;
  p.spread = 1.0;
  p.pitch = 0.0;
  p.coils = 1.0;    // 7 coils
  p.stages = 1.0;   // 256 dispersion stages
  p.modRate = 1.0;  // 100 Hz
  p.modDepth = 1.0;
  p.width = 1.0;
  p.mode = mode;
  return p;
}

TEST(TierBLane1Harness, TapeEchoScenes) {
  if (outDir() == nullptr && !cpuMode())
    return;

  {
    TapeEcho fx;
    fx.prepare(kSr);
    fx.setParams(TapeEcho::Params{});
    runScene("tape_default_stereo", 2,
             [&](juce::AudioBuffer<float>& b) { fx.process(b); });
  }
  {
    TapeEcho fx;
    fx.prepare(kSr);
    fx.setParams(tapeExtremeParams());
    runScene("tape_extreme_stereo", 2,
             [&](juce::AudioBuffer<float>& b) { fx.process(b); });
  }
  {
    TapeEcho fx;
    fx.prepare(kSr);
    fx.setParams(tapeExtremeParams());
    runScene("tape_extreme_mono", 1,
             [&](juce::AudioBuffer<float>& b) { fx.process(b); });
  }
  {
    // Fast-flutter regime: rate at max, heavy wow, detune +3%, light feedback.
    TapeEcho fx;
    fx.prepare(kSr);
    TapeEcho::Params p;
    p.rate = 1.0;
    p.wow = 0.8;
    p.intensity = 0.5;
    p.input = 0.9;
    p.age = 1.0;
    p.noise = 0.3;
    p.detune = 1.0;
    fx.setParams(p);
    runScene("tape_rate1_stereo", 2,
             [&](juce::AudioBuffer<float>& b) { fx.process(b); });
  }
}

TEST(TierBLane1Harness, SpringReverbScenes) {
  if (outDir() == nullptr && !cpuMode())
    return;

  {
    SpringReverb fx;
    fx.prepare(kSr);
    fx.reseedSprings(0x5eed1234u);
    fx.setParams(SpringReverb::Params{});
    runScene("spring_default_stereo", 2,
             [&](juce::AudioBuffer<float>& b) { fx.process(b); });
  }
  {
    SpringReverb fx;
    fx.prepare(kSr);
    fx.reseedSprings(0x5eed1234u);
    fx.setParams(SpringReverb::Params{});
    runScene("spring_default_mono", 1,
             [&](juce::AudioBuffer<float>& b) { fx.process(b); });
  }
  {
    SpringReverb fx;
    fx.prepare(kSr);
    fx.reseedSprings(0x5eed1234u);
    fx.setParams(springExtremeParams(0));
    runScene("spring_extreme_stereo", 2,
             [&](juce::AudioBuffer<float>& b) { fx.process(b); });
  }
  {
    SpringReverb fx;
    fx.prepare(kSr);
    fx.reseedSprings(0x5eed1234u);
    fx.setParams(springExtremeParams(1));
    runScene("spring_tape_extreme_stereo", 2,
             [&](juce::AudioBuffer<float>& b) { fx.process(b); });
  }
}

TEST(TierBLane1Harness, TremoloScenes) {
  if (outDir() == nullptr && !cpuMode())
    return;

  {
    Tremolo fx;
    fx.prepare(kSr);
    fx.setParams(Tremolo::Params{});
    runScene("tremolo_default_stereo", 2,
             [&](juce::AudioBuffer<float>& b) { fx.process(b); });
  }
  {
    Tremolo fx;
    fx.prepare(kSr);
    Tremolo::Params p;
    p.rateHz = 12.0;
    p.depth = 1.0;
    p.spread = 1.0;
    p.tone = 0.0;
    p.wave = 0;
    fx.setParams(p);
    runScene("tremolo_extreme_stereo", 2,
             [&](juce::AudioBuffer<float>& b) { fx.process(b); });
  }
  {
    // Control scene: saw shape must come out BIT-IDENTICAL before/after the
    // lane (the substitution touches the sine branch only).
    Tremolo fx;
    fx.prepare(kSr);
    Tremolo::Params p;
    p.rateHz = 7.0;
    p.depth = 0.8;
    p.spread = 0.4;
    p.tone = 1.0;
    p.wave = 2;
    fx.setParams(p);
    runScene("tremolo_control_saw_stereo", 2,
             [&](juce::AudioBuffer<float>& b) { fx.process(b); });
  }
  {
    Tremolo fx;
    fx.prepare(kSr);
    fx.setParams(Tremolo::Params{});
    runScene("tremolo_default_mono", 1,
             [&](juce::AudioBuffer<float>& b) { fx.process(b); });
  }
}

}  // namespace