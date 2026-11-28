// StudioCompressor (EffectKind::StudioCompressor): the 8-character studio
// compressor wrapping the multi-character compressor (multi-comp) DSP core (8 modes: OPTO, FET
// BLACK, VCA, BUS, FET BLUE, STUDIO VCA, DIGITAL, MULTIBAND).
//
// Mirrors the pattern of retro_reverb_tests.cpp: drive the wrapper directly
// (mode names + out-of-range clamping, params echo/defaults, per-mode
// boundedness/finite over param extremes + representative sweeps, real
// compression in DIGITAL mode, internal-mix hardwired to 100% (inert p.mix),
// clean reset/re-prepare,
// latency) plus the real chain path through TONE3000Processor
// (addEffectBlock -> prepareToPlay -> processBlock).
//
// The engine runs in the chain's sample-rate domain (the house 48k base);
// the wrapper's process() replaces the buffer contents with the (mixed)
// engine output and guards non-finite samples.

#include "StudioCompressor.h"
#include "Processor.h"
#include "ChainBlock.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kBlock = 4096;

// Render `in` (per-sample mono, pushed identically to both channels) through
// the effect in kBlock-sized blocks, returning channel 0 in order.
std::vector<float> render(StudioCompressor& d, const std::vector<float>& in) {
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

float peak(const std::vector<float>& v, int from = 0) {
  float p = 0.0f;
  for (size_t i = static_cast<size_t>(from); i < v.size(); ++i)
    p = std::max(p, std::abs(v[i]));
  return p;
}

float rms(const std::vector<float>& v, int from = 0) {
  double sum = 0.0;
  for (size_t i = static_cast<size_t>(from); i < v.size(); ++i)
    sum += static_cast<double>(v[i]) * v[i];
  if (v.empty()) return 0.0f;
  return static_cast<float>(std::sqrt(sum / static_cast<double>(v.size())));
}

// A 2 s @ 44.1 kHz sine + noise mix: the sine loads the compression law, the
// noise exercises the detector on broadband material.
std::vector<float> sinePlusNoise2s() {
  const double fs = 44100.0;
  const int n = static_cast<int>(fs * 2.0);
  auto sine = makeSine(n, 440.0, 0.5f, fs);
  auto noise = makeNoise(n, 0x5EEDu, 0.25f);
  for (auto& s : sine) s += noise[static_cast<size_t>(&s - sine.data())];
  return sine;
}

}  // namespace

// ---------------------------------------------------------------------------
// StudioCompressor
// ---------------------------------------------------------------------------

// modeName() covers all 8 modes with the expected strings; out-of-range
// indexes clamp to the nearest valid mode (StudioCompressor.cpp:
// names[std::clamp(index, 0, kNumModes - 1)]).
TEST(StudioCompressorTest, ModeNames) {
  const char* const expected[StudioCompressor::kNumModes] = {
      "OPTO",       "FET BLACK", "VCA",       "BUS",
      "FET BLUE",   "STUDIO VCA", "DIGITAL",  "MULTIBAND"};
  for (int m = 0; m < StudioCompressor::kNumModes; ++m)
    EXPECT_STREQ(StudioCompressor::modeName(m), expected[m]);
  // Out-of-range handling: clamps to the ends, never a bad pointer.
  EXPECT_STREQ(StudioCompressor::modeName(-1), expected[0]);
  EXPECT_STREQ(StudioCompressor::modeName(StudioCompressor::kNumModes),
               expected[StudioCompressor::kNumModes - 1]);
  EXPECT_STREQ(StudioCompressor::modeName(999),
               expected[StudioCompressor::kNumModes - 1]);
}

// params() echoes setParams exactly (the wrapper stores the struct verbatim);
// defaults are the documented ones.
TEST(StudioCompressorTest, ParamsEchoAndDefaults) {
  StudioCompressor d;
  const auto& p = d.params();
  EXPECT_EQ(p.mode, 0);
  EXPECT_DOUBLE_EQ(p.threshold, 0.5);
  EXPECT_DOUBLE_EQ(p.ratio, 0.5);
  EXPECT_DOUBLE_EQ(p.attack, 0.5);
  EXPECT_DOUBLE_EQ(p.release, 0.5);
  EXPECT_DOUBLE_EQ(p.makeup, 0.5);
  EXPECT_DOUBLE_EQ(p.mix, 1.0);
  EXPECT_DOUBLE_EQ(p.knee, 0.5);
  EXPECT_DOUBLE_EQ(p.drive, 0.0);

  StudioCompressor::Params q;
  q.mode = 6;
  q.threshold = 0.25;
  q.ratio = 0.75;
  q.attack = 0.1;
  q.release = 0.9;
  q.makeup = 0.33;
  q.mix = 0.5;
  q.knee = 0.2;
  q.drive = 0.4;
  d.prepare(44100.0);
  d.setParams(q);
  const auto& e = d.params();
  EXPECT_EQ(e.mode, 6);
  EXPECT_DOUBLE_EQ(e.threshold, 0.25);
  EXPECT_DOUBLE_EQ(e.ratio, 0.75);
  EXPECT_DOUBLE_EQ(e.attack, 0.1);
  EXPECT_DOUBLE_EQ(e.release, 0.9);
  EXPECT_DOUBLE_EQ(e.makeup, 0.33);
  EXPECT_DOUBLE_EQ(e.mix, 0.5);
  EXPECT_DOUBLE_EQ(e.knee, 0.2);
  EXPECT_DOUBLE_EQ(e.drive, 0.4);
}

// Every mode stays bounded + finite over the full param extremes ({0,1}^5
// over threshold/ratio/attack/release/makeup) plus a representative 5-value
// sweep of each parameter in turn, on a 2 s 44.1k sine + noise mix.
// Bound: at max makeup (+20 dB) + headroom the 0.75-peak input legitimately
// reaches 9.43 (BUS mode) -- gain staging, not instability. A runaway would
// blow far past the 10.0 bound.
TEST(StudioCompressorTest, AllModesBoundedFinite) {
  const auto in = sinePlusNoise2s();
  const double kSweep[] = {0.0, 0.25, 0.5, 0.75, 1.0};
  int renders = 0;
  for (int mode = 0; mode < StudioCompressor::kNumModes; ++mode) {
    auto run = [&](double t, double r, double a, double rel, double mk) {
      StudioCompressor d;
      d.prepare(44100.0);
      StudioCompressor::Params p;
      p.mode = mode;
      p.threshold = t;
      p.ratio = r;
      p.attack = a;
      p.release = rel;
      p.makeup = mk;
      d.setParams(p);
      const auto out = render(d, in);
      ASSERT_EQ(out.size(), in.size()) << "mode=" << mode;
      for (float s : out)
        EXPECT_TRUE(std::isfinite(s)) << "mode=" << mode;
      EXPECT_LT(peak(out), 10.0f) << "mode=" << mode
                                 << " t=" << t << " r=" << r << " a=" << a
                                 << " rel=" << rel << " mk=" << mk;
      ++renders;
    };
    // Full param extremes: {0,1}^5.
    for (int bits = 0; bits < 32; ++bits)
      run((bits & 1) ? 1.0 : 0.0, (bits & 2) ? 1.0 : 0.0,
          (bits & 4) ? 1.0 : 0.0, (bits & 8) ? 1.0 : 0.0,
          (bits & 16) ? 1.0 : 0.0);
    // Representative sweep of one parameter at a time (the rest at 0.5).
    for (double v : kSweep) {
      run(v, 0.5, 0.5, 0.5, 0.5);   // threshold
      run(0.5, v, 0.5, 0.5, 0.5);   // ratio
      run(0.5, 0.5, v, 0.5, 0.5);   // attack
      run(0.5, 0.5, 0.5, v, 0.5);   // release
      run(0.5, 0.5, 0.5, 0.5, v);   // makeup
    }
  }
  std::cout << "  [bounded] renders=" << renders << std::endl;
  EXPECT_EQ(renders, StudioCompressor::kNumModes * (32 + 5 * 5));
}

// Compression actually happens: DIGITAL (mode 6) with a loud 0 dBFS sine,
// threshold=0 (most compression), ratio=1 (max), makeup=0: the output RMS is
// clearly below the input RMS; raising the threshold to 1.0 brings the output
// back toward the input (monotone: rms(thr=1) > rms(thr=0)).
TEST(StudioCompressorTest, DigitalModeCompresses) {
  const double fs = 44100.0;
  const auto in = makeSine(static_cast<int>(fs * 2.0), 440.0, 1.0f, fs);
  const float inRms = rms(in);
  ASSERT_GT(inRms, 0.5f);  // 0 dBFS sine ~= 0.707

  auto renderAt = [&](double threshold) {
    StudioCompressor d;
    d.prepare(fs);
    StudioCompressor::Params p;
    p.mode = 6;           // DIGITAL
    p.threshold = threshold;
    p.ratio = 1.0;        // max ratio
    p.makeup = 0.0;
    d.setParams(p);
    return render(d, in);
  };

  const auto outLow = renderAt(0.0);
  const auto outHigh = renderAt(1.0);
  const float rmsLow = rms(outLow);
  const float rmsHigh = rms(outHigh);
  std::cout << "  [digital] inRms=" << inRms << " rms(thr=0)=" << rmsLow
            << " rms(thr=1)=" << rmsHigh << std::endl;
  for (float s : outLow) EXPECT_TRUE(std::isfinite(s));
  // Not a silence floor of 0.01: at 100:1 with a -60 dB threshold the real
  // gain reduction is tens of dB, so a sub-mRMS output is the correct answer
  // (measured 7.7e-4). The floor only guards against a dry drop-to-zero.
  EXPECT_GT(rmsLow, 1e-4f) << "output is silent (dry-drop?)";
  EXPECT_LT(rmsLow, 0.9 * inRms) << "no measurable compression at thr=0";
  EXPECT_GT(rmsHigh, rmsLow) << "raising the threshold must reduce the gain reduction";
}

// The internal Mix is hardwired to 100%: it is redundant with the
// block-level Mix (the block's wet/dry law), so StudioCompressor::setParams
// drives the engine mix from 1.0, ignoring p.mix (the Params field stays for
// save compatibility). A mix=0.0 render must therefore be sample-identical
// to a mix=1.0 render. Checked in VCA mode (the global-mix path) and DIGITAL
// mode (its own-face mix path).
TEST(StudioCompressorTest, InternalMixHardwiredFullWet) {
  const double fs = 44100.0;
  const auto in = makeSine(static_cast<int>(fs * 2.0), 440.0, 0.2f, fs);
  for (int mode : {2, 6}) {  // VCA (global mix), DIGITAL (own-face mix)
    auto renderAt = [&](double mix) {
      StudioCompressor d;
      d.prepare(fs);
      StudioCompressor::Params p;
      p.mode = mode;
      p.mix = mix;
      d.setParams(p);
      return render(d, in);
    };
    const auto mixZero = renderAt(0.0);
    const auto mixFull = renderAt(1.0);
    ASSERT_EQ(mixZero.size(), mixFull.size());
    float maxDiff = 0.0f;
    for (size_t i = 0; i < mixZero.size(); ++i)
      maxDiff = std::max(maxDiff, std::abs(mixZero[i] - mixFull[i]));
    std::cout << "  [mix mode=" << mode << "] maxDiff(mix=0 vs mix=1)="
              << maxDiff << std::endl;
    EXPECT_LT(maxDiff, 1e-6f) << "p.mix must be inert in mode " << mode;
  }
}

// reset() + re-prepare works: after reset() and a fresh prepare() the same
// input renders identically (no leftover engine state); and latencySamples()
// is >= 0 and stable (deterministic) before and after prepare at 44.1k and
// 48k.
TEST(StudioCompressorTest, ResetAndReprepareClean) {
  const double fs = 44100.0;
  const auto in = sinePlusNoise2s();
  auto make = [&](double rate) {
    auto d = std::make_unique<StudioCompressor>();
    d->prepare(rate);
    StudioCompressor::Params p;
    p.mode = 2;  // VCA
    d->setParams(p);
    return d;
  };
  {
    auto a = make(fs);
    const auto outA = render(*a, in);
    a->reset();
    a->prepare(fs);  // re-prepare (re-seeds the engine with the last params)
    const auto outB = render(*a, in);
    ASSERT_EQ(outA.size(), outB.size());
    float maxDiff = 0.0f;
    for (size_t i = 0; i < outA.size(); ++i)
      maxDiff = std::max(maxDiff, std::abs(outA[i] - outB[i]));
    std::cout << "  [reset] maxDiff=" << maxDiff << std::endl;
    EXPECT_LT(maxDiff, 1e-4f) << "reset()+prepare() must not change the response";
  }
  // Latency: >= 0 unprepared, >= 0 and stable after prepare at both rates.
  StudioCompressor d;
  EXPECT_GE(d.latencySamples(), 0);
  d.prepare(44100.0);
  const int lat44 = d.latencySamples();
  EXPECT_GE(lat44, 0);
  EXPECT_EQ(lat44, d.latencySamples());  // deterministic
  d.prepare(48000.0);
  const int lat48 = d.latencySamples();
  EXPECT_GE(lat48, 0);
  EXPECT_EQ(lat48, d.latencySamples());
  std::cout << "  [latency] 44.1k=" << lat44 << " 48k=" << lat48 << std::endl;
}

// Real chain path: a real TONE3000Processor with a StudioCompressor block
// added through the public API, mix set through setBlockParam, then driven
// with a sine + noise stream. The output must stay finite and non-silent
// (mirrors retro_reverb_tests.cpp's full-processor test).
TEST(StudioCompressorTest, FullProcessor_StudioCompressorBlock_Renders) {
  const double sr = 48000.0;  // the house chain rate
  const int blockSize = 4096;

  TONE3000Processor proc;
  const std::string id = proc.addEffectBlock(EffectKind::StudioCompressor, "left", 0);
  std::cout << "  [FullProc] addEffectBlock id: " << id << std::endl;
  ASSERT_FALSE(id.empty());
  // A couple of params through the public chain API.
  EXPECT_TRUE(proc.setBlockParam(id, "mix", 1.0));
  EXPECT_TRUE(proc.setBlockParam(id, "enabled", 1));
  proc.prepareToPlay(sr, blockSize);

  juce::AudioBuffer<float> buf(2, blockSize);
  juce::MidiBuffer midi;
  const int nBlocks = 8;
  uint32_t seed = 0x5EEDu;
  float peakOut = 0.0f;
  int nonFinite = 0;
  for (int b = 0; b < nBlocks; ++b) {
    for (int ch = 0; ch < 2; ++ch) {
      float* p = buf.getWritePointer(ch);
      for (int i = 0; i < blockSize; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const float n =
            static_cast<float>(static_cast<int32_t>(seed) >> 8) / 8388608.0f;
        const int smp = b * blockSize + i;
        p[i] = 0.4f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * smp / sr))
             + 0.2f * n;
      }
    }
    proc.processBlock(buf, midi);
    for (int ch = 0; ch < 2; ++ch)
      for (int i = 0; i < blockSize; ++i) {
        const float v = buf.getSample(ch, i);
        if (!std::isfinite(v)) ++nonFinite;
        peakOut = std::max(peakOut, std::abs(v));
      }
  }
  std::cout << "  [FullProc] peakOut=" << peakOut << " nonFinite=" << nonFinite
            << std::endl;
  EXPECT_EQ(nonFinite, 0) << "chain output contains non-finite samples";
  EXPECT_GT(peakOut, 0.01f) << "chain output is silent (dry-drop?)";
  EXPECT_LT(peakOut, 10.0f) << "chain output ran away";

  proc.releaseResources();
}
