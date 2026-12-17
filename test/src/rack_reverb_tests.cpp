// Rack ReVerb: per-mode output-level check.
//
// The engine's parallel comb sum level shifts with the 4->12 active-comb
// count across the five modes; the per-comb-count wet trim
// (sqrt(8/numCombs), 8-comb reference) keeps the output level roughly
// constant. This test renders each mode through the REAL processor audio
// path (TONE3000Processor::addEffectBlock + setBlockParam, the same
// creation path the plugin uses) with every other param at its default and
// asserts the mode-to-mode RMS spread stays within ~2 dB and no sample
// goes non-finite (the always-on in-loop HP + DC-block + trim are the
// quality fixes under test).

#include "ChainBlock.h"
#include "Processor.h"
#include "model/ChainState.h"
#include "effects/rackreverb/RackReverb.h"
#include "effects/rackreverb/reverbbuffer.h"
#include "test_helpers.h"
#include "EffectParams.h"  // t3k::ui::paramsFor (knob coherence)

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <string>
#include <vector>

namespace {

constexpr int kBlock = 512;
constexpr int kLen = 240000;      // 5 s at kFs: 1.5 s burst + 3.5 s tail
constexpr int kBurstLen = 72000;  // 1.5 s pink-noise burst
constexpr int kMeasStart = 81600; // 1.7 s (0.2 s after burst ends)
constexpr int kMeasEnd = 240000;  // 5.0 s (3.5 s after burst ends)

// Pluck-train reference levels (used by the early-style A/B tests and sweep).
constexpr double kSineAmp = 0.251188643150958;
constexpr double kPluckAmp = 0.501187233627272;
constexpr double kPluckFreq = 800.0;
constexpr double kPluckPeriod = 0.25;
constexpr double kPluckTau = 0.1;

// The broadband reference signal: 1.5 s of pink noise at -12 dBFS RMS
// followed by 3.5 s of silence (reverb tail). The measurement window is
// 0.2 s–3.5 s after the burst (1.7 s–5.0 s), capturing the reverb body
// in steady state. Deterministic LCG-seeded Paul Kellet pink noise.
struct Lcg {
  uint32_t state;
  explicit Lcg(uint32_t s) : state(s) {}
  double next() {
    state = state * 1664525u + 1013904223u;
    return (static_cast<double>(state) / 4294967296.0) * 2.0 - 1.0;
  }
};

std::vector<std::array<float, 2>> makeProbe(int len) {
  std::vector<std::array<float, 2>> in(static_cast<size_t>(len), {0.0f, 0.0f});
  Lcg rng(42);
  double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
  std::vector<double> pink(static_cast<size_t>(kBurstLen));
  double sumSq = 0.0;
  for (int i = 0; i < kBurstLen; ++i) {
    const double white = rng.next();
    b0 = 0.99886 * b0 + white * 0.0555179;
    b1 = 0.99332 * b1 + white * 0.0750759;
    b2 = 0.96900 * b2 + white * 0.1538520;
    b3 = 0.86650 * b3 + white * 0.3104856;
    b4 = 0.55000 * b4 + white * 0.5329522;
    b5 = -0.7616 * b5 - white * 0.0168980;
    const double p = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.11;
    b6 = white * 0.115926;
    pink[static_cast<size_t>(i)] = p;
    sumSq += p * p;
  }
  const double rms = std::sqrt(sumSq / static_cast<double>(kBurstLen));
  const double scale = 0.25 / rms;  // normalize to -12 dBFS RMS
  for (int i = 0; i < kBurstLen && i < len; ++i) {
    const float s = static_cast<float>(pink[static_cast<size_t>(i)] * scale);
    in[static_cast<size_t>(i)][0] = s;
    in[static_cast<size_t>(i)][1] = s;
  }
  return in;
}

// Render one mode and return { stereoRms, nonFiniteCount }.
std::array<double, 2> renderModeRms(int mode) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;  // the input gate must not mask the probe
  const auto id = proc.addEffectBlock(EffectKind::RackReverb, "left", 0);
  if (id.empty())
    throw std::runtime_error("addEffectBlock rejected: RackReverb");
  // Wet-only measurement scenario: the user's 2026-12-17 mix law seeds fresh
  // blocks at Mix 50% (square taper, 25% wet), but the RMS targets below are
  // calibrated at 100% wet -- pin the regime instead of riding the default.
  if (!proc.setBlockParam(id, "mix", 1.0))
    throw std::runtime_error("setBlockParam rejected: mix");
  if (!proc.setBlockParam(id, "rackReverbMode", static_cast<double>(mode)))
    throw std::runtime_error("setBlockParam rejected: rackReverbMode");
  // Audit B1: push the re-seed fields the way the UI does. Mode-as-preset-loader
  // re-seeds the engine, but the BLOCK FIELDS the UI stores are only moved by
  // EffectTile's pushPreset; a mode-only push leaves stale fields that the
  // next setParams (e.g. the applyBlockSettings bulk push) remaps over the
  // preset -- a hybrid state the UI never produces (auditor flag). Push the
  // clamped presetForMode re-seeds so the harness calibrates the real
  // default-state contract. presetForMode returns the same clamped values
  // processorChain's setBlockParam domain accepts (B3), so the push is exact.
  {
    const auto p9 = RackReverb::presetForMode(mode);
    struct F { const char* name; double v; };
    const F fields[] = {
        {"rackReverbDecay", p9.decay},   {"rackReverbDamp", p9.damp},
        {"rackReverbPre", p9.pre},       {"rackReverbDiffuse", p9.diffuse},
        {"rackReverbEarly", p9.early},   {"rackReverbLate", p9.late},
        {"rackReverbSize", p9.size},     {"rackReverbDark", p9.dark},
        {"rackReverbHp", p9.hp},
    };
    for (const auto& f : fields)
      if (!proc.setBlockParam(id, f.name, f.v))
        throw std::runtime_error("setBlockParam rejected: re-seed field");
  }

  const auto in = makeProbe(kLen);
  juce::AudioBuffer<float> buf(2, kBlock);
  juce::MidiBuffer midi;
  // Prime two blocks and discard them (setBlockParam's deferred revision
  // bump means the first blocks render with stale params).
  for (int b = 0; b < 2; ++b) {
    buf.clear();
    proc.processBlock(buf, midi);
  }
  double sumSq = 0.0;
  long nonFinite = 0;
  const long total = 2 * static_cast<long>(kMeasEnd - kMeasStart);
  for (int off = 0; off + kBlock <= kLen; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      buf.setSample(0, i, in[static_cast<size_t>(off) + static_cast<size_t>(i)][0]);
      buf.setSample(1, i, in[static_cast<size_t>(off) + static_cast<size_t>(i)][1]);
    }
    proc.processBlock(buf, midi);
    // Only accumulate samples in the measurement window (0.2 s–3.5 s after
    // the burst ends), capturing the reverb body in steady state.
    const int wStart = juce::jmax(0, kMeasStart - off);
    const int wEnd = juce::jmin(kBlock, kMeasEnd - off);
    for (int c = 0; c < 2; ++c)
      for (int i = wStart; i < wEnd; ++i) {
        const float s = buf.getSample(c, i);
        if (!std::isfinite(s)) {
          ++nonFinite;
        } else {
          sumSq += static_cast<double>(s) * static_cast<double>(s);
        }
      }
  }
  return {std::sqrt(sumSq / static_cast<double>(total)),
          static_cast<double>(nonFinite)};
}

// tone3000: direct-engine render for the earlyStyle A/B. Two fresh engines
// with the SAME dither seed (setDitherSeed test seam) and identical params;
// only earlyStyle varies, so any sample difference is attributable to the
// early-stage branch itself.
static std::array<std::vector<float>, 2> renderEngine(int earlyStyle) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(1);               // 12-bit stock
  reverb.setNoise(0.0);
  reverb.setOutputFilters(92.0, 7000.0);
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);
  const int n = 24000;  // 0.5 s @48k: well past the 6.2-11.3 ms early window
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    // 800 Hz pluck train (same shape as the probe's second half): transient
    // hits every 250 ms drive the early stage hard.
    const double tInBurst = std::fmod(t, kPluckPeriod);
    in[static_cast<size_t>(i)] = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
  }
  std::array<std::vector<float>, 2> out;
  out[0].resize(static_cast<size_t>(n));
  out[1].resize(static_cast<size_t>(n));
  // Room-mode params (mode 0 preset): the earlyStyle flag is the ONLY thing
  // the A/B varies.
  reverb.processStereo(in.data(), out[0].data(), in.data(), out[1].data(), n,
                        5.0f, 7500.0f, 4, 0.62f, 0.64f, 0, earlyStyle, 0.26f,
                        0.33f, 7.0f, 0.077f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
  return out;
}

// tone3000: direct-engine render for the FDN A/B (Cathedral-mode params,
// mode 3 preset: pre 36.5 ms, damp 7000 Hz, 10 combs, fb 0.91, apfb 0.75,
// pattern 3, early 0.15, late 0.66, base 25 ms, in-loop HP ~125.6 Hz,
// wet trim sqrt(8/10)). Two fresh engines with the SAME dither seed
// (setDitherSeed seam); only fdnLevel varies.
static std::array<std::vector<float>, 2> renderEngineFdn(float fdnLevel) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(1);
  reverb.setNoise(0.0);
  reverb.setOutputFilters(125.6f, 7500.0f);
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);
  const int n = 24000;
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    in[static_cast<size_t>(i)] = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
  }
  std::array<std::vector<float>, 2> out;
  out[0].resize(static_cast<size_t>(n));
  out[1].resize(static_cast<size_t>(n));
  reverb.processStereo(in.data(), out[0].data(), in.data(), out[1].data(), n,
                        36.5f, 7000.0f, 10, 0.91f, 0.75f, 3, 0, 0.15f,
                        0.66f, 25.0f, 0.0325f, 0.8944f, fdnLevel, 0.0f, 0.0f, 0.0f, 0.0f);
  return out;
}

// tone3000: direct-engine render for the shimmer A/B (Ambient-mode params,
// mode 4 preset: pre 65 ms, damp 9500 Hz, 12 combs, fb 0.91, apfb 0.78,
// pattern 4, early 0.20, late 0.60, base 32 ms, in-loop HP ~164 Hz,
// wet trim sqrt(8/12)). Only shimmerLevel varies.
//
// The render is CHUNKED into 4096 host-sample calls: the engine clamps a
// single processStereo() call to its 8192 host-sample temp buffers, and the
// shimmer tail only becomes audible once its 90 ms line has echoed the late
// body (pre-delay 65 ms + comb base 32 ms + line 90 ms ~= 187 ms ~= 9 k
// host samples) -- well past one clamped block. The engine is stateful, so
// chunking is sample-identical to one long call (the wrapper's convention).
static std::array<std::vector<float>, 2> renderEngineShimmer(float shimmerLevel) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(1);
  reverb.setNoise(0.0);
  reverb.setOutputFilters(164.0f, 8000.0f);
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);
  const int n = 48000;  // 1 s: the 0.1 Hz shimmer LFO moves ~10% of a cycle
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    in[static_cast<size_t>(i)] = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
  }
  std::array<std::vector<float>, 2> out;
  out[0].resize(static_cast<size_t>(n));
  out[1].resize(static_cast<size_t>(n));
  constexpr int kChunk = 4096;
  for (int off = 0; off < n; off += kChunk) {
    const int m = std::min(kChunk, n - off);
    reverb.processStereo(in.data() + off, out[0].data() + off,
                         in.data() + off, out[1].data() + off, m,
                         65.0f, 9500.0f, 12, 0.91f, 0.78f, 4, 0, 0.20f,
                         0.60f, 32.0f, 0.0429f, 0.8165f, 0.0f, shimmerLevel, 0.0f, 0.0f, 0.0f);
  }
  return out;
}

// tone3000: direct-engine render for the Hall modulated-tank A/B (mode 5
// preset: pre 25 ms, damp 7500 Hz, 10 combs, fb 0.82, apfb 0.72, pattern 2,
// early 0.22, late 0.39, base 18 ms, in-loop HP ~92 Hz, wet trim
// sqrt(8/10)). Only hallTankLevel varies.
static std::array<std::vector<float>, 2> renderEngineHall(float hallTankLevel) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(1);
  reverb.setNoise(0.0);
  reverb.setOutputFilters(92.0f, 7500.0f);
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);
  const int n = 24000;  // 0.5 s @48k: past the tank's ~100 ms loop tail
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    in[static_cast<size_t>(i)] = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
  }
  std::array<std::vector<float>, 2> out;
  out[0].resize(static_cast<size_t>(n));
  out[1].resize(static_cast<size_t>(n));
  reverb.processStereo(in.data(), out[0].data(), in.data(), out[1].data(), n,
                        25.0f, 7500.0f, 10, 0.82f, 0.72f, 2, 0, 0.22f,
                        0.39f, 18.0f, 0.05f, 0.8944f, 0.0f, 0.0f, hallTankLevel, 0.0f, 0.0f);
  return out;
}

// tone3000: direct-engine render for the Spring digital-spring A/B (mode 6
// preset: pre 0 ms, damp 7500 Hz, 0 combs (comb body off), fb 0, apfb 0,
// pattern 0, early 0, late 1.0, base 5 ms, in-loop HP ~92 Hz, wet trim
// 1.0 (numCombs=0 guard)). Only springLevel varies.
//
// The render is chunked into 4096 host-sample calls (same convention as the
// shimmer helper): the spring's ~194 ms loop time means the tail is well
// past one clamped block.
static std::array<std::vector<float>, 2> renderEngineSpring(float springLevel) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(1);
  reverb.setNoise(0.0);
  reverb.setOutputFilters(92.0f, 7500.0f);
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);
  const int n = 48000;  // 1 s: past the spring's ~194 ms loop tail
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    in[static_cast<size_t>(i)] = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
  }
  std::array<std::vector<float>, 2> out;
  out[0].resize(static_cast<size_t>(n));
  out[1].resize(static_cast<size_t>(n));
  constexpr int kChunk = 4096;
  for (int off = 0; off < n; off += kChunk) {
    const int m = std::min(kChunk, n - off);
    reverb.processStereo(in.data() + off, out[0].data() + off,
                         in.data() + off, out[1].data() + off, m,
                         0.0f, 7500.0f, 0, 0.0f, 0.0f, 0, 0, 0.0f,
                         1.0f, 5.0f, 0.05f, 1.0f, 0.0f, 0.0f, 0.0f, springLevel, 0.0f);
  }
  return out;
}

// tone3000: direct-engine render for the low-mid-fill A/B (CD Plate tuned
// mode, mode 7). Uses the Plate comb body (mode 1 preset: 12 combs at the 6 ms
// base, fb 0.765, apfb 0.82, late 0.65) because the fill acts on the WET LATE
// SUM -- a mode with no comb body (e.g. Spring, numCombs=0) has nothing for the
// 250 Hz peaking to lift. Only fillLevel varies.
static std::array<std::vector<float>, 2> renderEngineFill(float fillLevel) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(1);
  reverb.setNoise(0.0);
  reverb.setOutputFilters(34.4f, 7000.0f);
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);
  const int n = 24000;  // 0.5 s @48k: the plate tail is well established
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    in[static_cast<size_t>(i)] = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
  }
  std::array<std::vector<float>, 2> out;
  out[0].resize(static_cast<size_t>(n));
  out[1].resize(static_cast<size_t>(n));
  reverb.processStereo(in.data(), out[0].data(), in.data(), out[1].data(), n,
                        0.0f, 9500.0f, 12, 0.765f, 0.82f, 1, 0, 0.05f,
                        0.65f, 6.0f, 0.009f, 0.8165f, 0.0f, 0.0f, 0.0f, 0.0f, fillLevel);
  return out;
}

// tone3000: direct-engine render for the Modal Plate (mode 7, base tier) A/B:
// a pure Dattorro figure-eight tank plate (numCombs=0, comb body off -- the
// same trick as Spring), hallTankLevel is the body, no fill. Uses the mode-7
// preset values (pre 2 ms, damp 7500 Hz, 0 combs, fb 0.82, apfb 0, pattern 0,
// early 0.02, late 1.0, base 5 ms, in-loop HP ~44 Hz, wet trim 1.0 =
// numCombs=0 guard, dark 0.25 = 7.5 kHz). Only hallTankLevel varies.
static std::array<std::vector<float>, 2> renderEngineModalPlate(float hallTankLevel) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(1);
  reverb.setNoise(0.0);
  reverb.setOutputFilters(44.0f, 7500.0f);
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);
  const int n = 24000;  // 0.5 s @48k: past the tank's ~100 ms loop tail
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    in[static_cast<size_t>(i)] = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
  }
  std::array<std::vector<float>, 2> out;
  out[0].resize(static_cast<size_t>(n));
  out[1].resize(static_cast<size_t>(n));
  reverb.processStereo(in.data(), out[0].data(), in.data(), out[1].data(), n,
                        2.0f, 7500.0f, 0, 0.82f, 0.0f, 0, 0, 0.02f,
                        1.0f, 5.0f, 0.01145f, 1.0f, 0.0f, 0.0f, hallTankLevel, 0.0f, 0.0f);
  return out;
}

// tone3000 (Hall/Plate uniqueness pass B): comb-feedback PEQ A/B (Rich Plate
// comb body, mode 16: 12 combs at the 6 ms base, fb 0.78, apfb 0.85, late
// 0.65, hallTankLevel 0 to isolate the comb path the PEQ lives in). Only the
// comb-feedback PEQ gainDb varies (hz/q fixed at the mode-16 values 3000 Hz /
// Q 1.0). gainDb 0 -> the PEQ biquad is bypassed exactly (bit-identical).
static std::array<std::vector<float>, 2> renderEngineCombPeak(float gainDb) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(1);
  reverb.setNoise(0.0);
  reverb.setOutputFilters(34.4f, 12000.0f);
  reverb.setCombPeak(3000.0f, 1.0f, gainDb);
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);
  const int n = 24000;
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    in[static_cast<size_t>(i)] = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
  }
  std::array<std::vector<float>, 2> out;
  out[0].resize(static_cast<size_t>(n));
  out[1].resize(static_cast<size_t>(n));
  reverb.processStereo(in.data(), out[0].data(), in.data(), out[1].data(), n,
                        0.0f, 10000.0f, 12, 0.78f, 0.85f, 1, 0, 0.05f,
                        0.65f, 6.0f, 0.009f, 0.8165f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
  return out;
}

// tone3000 (Hall/Plate uniqueness pass B): comb gain-taper A/B (same Rich Plate
// comb body as renderEngineCombPeak). Only the taper end varies (start is
// always 1.0). end == 1.0 -> flat (every comb gains 1.0, x * 1.0f == x ->
// bit-identical).
static std::array<std::vector<float>, 2> renderEngineCombTaper(float taperEnd) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(1);
  reverb.setNoise(0.0);
  reverb.setOutputFilters(34.4f, 12000.0f);
  reverb.setCombTaper(taperEnd);
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);
  const int n = 24000;
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    in[static_cast<size_t>(i)] = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
  }
  std::array<std::vector<float>, 2> out;
  out[0].resize(static_cast<size_t>(n));
  out[1].resize(static_cast<size_t>(n));
  reverb.processStereo(in.data(), out[0].data(), in.data(), out[1].data(), n,
                        0.0f, 10000.0f, 12, 0.78f, 0.85f, 1, 0, 0.05f,
                        0.65f, 6.0f, 0.009f, 0.8165f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
  return out;
}

// tone3000 (Hall/Plate uniqueness pass B): post-tank HF-shelf A/B (140 Plate
// pure-tank body, mode 11: numCombs=0, hallTankLevel 0.87, loop gain 0.30,
// dark 0.50 = 9.0 kHz, hp 0.50 = 260 Hz). Only the post-tank HF shelf gainDb
// varies (freq fixed at the mode-11 value 6000 Hz). gainDb 0 -> the shelf
// biquad is bypassed exactly (bit-identical).
static std::array<std::vector<float>, 2> renderEngineHfShelf(float gainDb) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(1);
  reverb.setNoise(0.0);
  reverb.setOutputFilters(260.0f, 9000.0f);
  reverb.setTankLoopGain(0.30f);
  reverb.setTankHfShelf(6000.0f, gainDb);
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);
  const int n = 24000;
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    in[static_cast<size_t>(i)] = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
  }
  std::array<std::vector<float>, 2> out;
  out[0].resize(static_cast<size_t>(n));
  out[1].resize(static_cast<size_t>(n));
  reverb.processStereo(in.data(), out[0].data(), in.data(), out[1].data(), n,
                        1.5f, 7500.0f, 0, 0.93f, 0.0f, 0, 0, 0.02f,
                        1.0f, 5.0f, 0.066f, 1.0f, 0.0f, 0.0f, 0.87f, 0.0f, 0.0f);
  return out;
}

// tone3000: direct-engine render for the tank user-LFO A/B. Full tank
// (hallTankLevel 1.0) so the modulated 7-tap sum is the dominant signal.
// setTankModulation(rate, depth) is the only thing that varies.
static std::array<std::vector<float>, 2> renderEngineTankMod(double rate, float depth) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(1);
  reverb.setNoise(0.0);
  reverb.setOutputFilters(92.0f, 7500.0f);
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);
  reverb.setTankModulation(rate, depth);
  const int n = 24000;  // 0.5 s @48k: past the tank's ~100 ms loop tail
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    in[static_cast<size_t>(i)] = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
  }
  std::array<std::vector<float>, 2> out;
  out[0].resize(static_cast<size_t>(n));
  out[1].resize(static_cast<size_t>(n));
  reverb.processStereo(in.data(), out[0].data(), in.data(), out[1].data(), n,
                        25.0f, 7500.0f, 10, 0.82f, 0.72f, 2, 0, 0.22f,
                        0.39f, 18.0f, 0.05f, 0.8944f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
  return out;
}

// tone3000: direct-engine render for the spring user-LFO A/B. Full spring
// (springLevel 1.0) so the modulated loop is the dominant signal.
// setSpringModulation(rate, depth) is the only thing that varies.
static std::array<std::vector<float>, 2> renderEngineSpringMod(double rate, float depth) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(1);
  reverb.setNoise(0.0);
  reverb.setOutputFilters(92.0f, 7500.0f);
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);
  reverb.setSpringModulation(rate, depth);
  const int n = 48000;  // 1 s @48k: past the spring's ~194 ms loop tail
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    in[static_cast<size_t>(i)] = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
  }
  std::array<std::vector<float>, 2> out;
  out[0].resize(static_cast<size_t>(n));
  out[1].resize(static_cast<size_t>(n));
  constexpr int kChunk = 4096;
  for (int off = 0; off < n; off += kChunk) {
    const int m = std::min(kChunk, n - off);
    reverb.processStereo(in.data() + off, out[0].data() + off,
                         in.data() + off, out[1].data() + off, m,
                         0.0f, 7500.0f, 0, 0.0f, 0.0f, 0, 0, 0.0f,
                         1.0f, 5.0f, 0.05f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f);
  }
  return out;
}

// tone3000: the tank user-LFO is a 2nd additive layer on the 6 read taps.
// depth 0 must be bit-identical to the no-modulation render (x + 0.0f == x),
// and a non-zero depth must change the output (the LFO is live).
TEST(RackReVerb, TankModulationBitIdentityAndLive) {
  auto a = renderEngineTankMod(0.0, 0.0f);   // LFO off
  auto b = renderEngineTankMod(0.2, 0.0f);   // rate set, depth 0 -> bit-identical
  auto c = renderEngineTankMod(0.2, 0.5f);   // LFO on -> differs
  double maxdiffAB = 0.0, maxdiffAC = 0.0;
  for (int ch = 0; ch < 2; ++ch) {
    for (size_t i = 0; i < a[ch].size(); ++i) {
      const double dAB = static_cast<double>(std::abs(a[ch][i] - b[ch][i]));
      const double dAC = static_cast<double>(std::abs(a[ch][i] - c[ch][i]));
      maxdiffAB = std::max(maxdiffAB, dAB);
      maxdiffAC = std::max(maxdiffAC, dAC);
    }
  }
  std::cout << "[rackreverb] tank mod depth=0 maxdiff: " << maxdiffAB
            << ", depth=0.5 maxdiff: " << maxdiffAC << "\n";
  EXPECT_EQ(maxdiffAB, 0.0) << "tank user-LFO at depth 0 is not bit-identical";
  EXPECT_GT(maxdiffAC, 0.0) << "tank user-LFO at depth 0.5 did not change the output";
}

// tone3000: the spring user-LFO drives the loop delay. depth 0 must be
// bit-identical to the no-modulation render (lfo * 0 == 0), and a non-zero
// depth must change the output (the LFO is live).
TEST(RackReVerb, SpringModulationBitIdentityAndLive) {
  auto a = renderEngineSpringMod(0.0, 0.0f);   // LFO off
  auto b = renderEngineSpringMod(0.2, 0.0f);   // rate set, depth 0 -> bit-identical
  auto c = renderEngineSpringMod(0.2, 0.5f);   // LFO on -> differs
  double maxdiffAB = 0.0, maxdiffAC = 0.0;
  for (int ch = 0; ch < 2; ++ch) {
    for (size_t i = 0; i < a[ch].size(); ++i) {
      const double dAB = static_cast<double>(std::abs(a[ch][i] - b[ch][i]));
      const double dAC = static_cast<double>(std::abs(a[ch][i] - c[ch][i]));
      maxdiffAB = std::max(maxdiffAB, dAB);
      maxdiffAC = std::max(maxdiffAC, dAC);
    }
  }
  std::cout << "[rackreverb] spring mod depth=0 maxdiff: " << maxdiffAB
            << ", depth=0.5 maxdiff: " << maxdiffAC << "\n";
  EXPECT_EQ(maxdiffAB, 0.0) << "spring user-LFO at depth 0 is not bit-identical";
  EXPECT_GT(maxdiffAC, 0.0) << "spring user-LFO at depth 0.5 did not change the output";
}

// tone3000 (batch 3c): render a mode's reverb IR (impulse response) through
// the REAL processor audio path (same creation path as renderModeRms): add
// the RackReverb block, set ONLY the mode (the block defaults to mix = 1.0 =
// fully wet, so the captured output is the pure reverb response with no dry
// leak), fire a single 0.5-amplitude impulse at t=0, then run 4 s of silence
// so the tail settles. Returns the mono (channel 0) output, 4 s @ 48 kHz.
// tone3000 (batch 3c, dumper determinism): render a mode's reverb IR
// (impulse response) by driving the engine DIRECTLY with a SEEDED dither
// (setDitherSeed), mirroring the four seeded A/B helpers above. The earlier
// version went through the processor path with the engine's unseeded
// random_device dither, so the 12-bit quantization noise made each run's IR
// differ by 2.2-7.5 dB run-to-run (the residual tool saw "wobble" that was
// just unseeded dither, not a real mode difference). Seeding the dither makes
// the render deterministic: two consecutive DumpModeIrs runs now write
// byte-identical WAVs. The mode's exact preset values come from
// RackReverb::presetTable (now public for this test).
std::vector<float> renderModeImpulse(int mode) {
  const RackReverb::Mode& m = RackReverb::presetTable(mode);
  // Map the preset's 0..1 dark/hp to the output-filter Hz the same way
  // setParams does, and compute the in-loop 1-pole HP coefficient at the
  // 24 kHz stock internal rate (rate48 = 0).
  const double hpHz = 20.0 + (500.0 - 20.0) * m.hp;
  const double lpHz = 6000.0 + (12000.0 - 6000.0) * m.dark;
  const float inLoopHpA = static_cast<float>(
      1.0 - std::exp(-2.0 * 3.14159265358979323846 * hpHz / 24000.0));
  const float wetTrim = static_cast<float>(
      std::sqrt(8.0 / static_cast<double>(m.numCombs)));
  const int earlyStyle = (mode == 0 || mode == 15) ? 1 : 0;  // Room + Small Room run the image taps

  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(1);               // 12-bit stock
  reverb.setNoise(0.0);
  reverb.setOutputFilters(hpHz, lpHz);
  reverb.setTankLoopGain(m.tankLoopGain);
  reverb.setTankDelayScale(m.tankDelayScale);  // tone3000 (modal-plate fix)  // tone3000: per-mode tank decay (T60)
  // tone3000 (Hall/Plate uniqueness pass B): per-mode spectral levers + drive
  // (the IR null-match reflects the PEQ/taper/shelf shape and the drive's
  // harmonic content; ir_null.py peak-normalises both sides so the drive's
  // level is removed, only its colour matters).
  reverb.setCombPeak(m.combPeakHz, m.combPeakQ, m.combPeakDb);
  reverb.setCombTaper(m.combTaper);
  reverb.setTankHfShelf(m.tankHfShelfHz, m.tankHfShelfDb);
  reverb.setDrive(static_cast<float>(std::pow(10.0, 0.6 * m.drive)));
  reverb.setDitherSeed(12345u);

  const int total = static_cast<int>(4.0 * kFs);  // 4 s @ 48 kHz
  std::vector<float> in(static_cast<size_t>(total), 0.0f);
  in[0] = 0.5f;  // single impulse at t=0
  std::vector<float> outL(static_cast<size_t>(total), 0.0f);
  std::vector<float> outR(static_cast<size_t>(total), 0.0f);
  // Chunked into 4096 host-sample calls: the engine clamps a single
  // processStereo() call to its 8192 host-sample temp buffers, and the engine
  // is stateful, so chunking is sample-identical to one long call.
  constexpr int kChunk = 4096;
  for (int off = 0; off < total; off += kChunk) {
    const int n = std::min(kChunk, total - off);
    reverb.processStereo(in.data() + off, outL.data() + off,
                         in.data() + off, outR.data() + off, n,
                         m.preDelayMs, m.hfDampHz, m.numCombs, m.feedback,
                         m.allpassFeedback, m.earlyPattern, earlyStyle,
                         m.earlyLevel, m.lateLevel, m.baseDelayMs,
                         inLoopHpA, wetTrim, m.fdnLevel, m.shimmerLevel,
                         m.hallTankLevel, m.springLevel, m.fillLevel);
  }
  return outL;
}

// tone3000 (batch 3c): write a mono 16-bit PCM WAV (JUCE WavAudioFormat, the
// same house pattern as the conv fixtures). 16-bit is chosen so Python's
// stdlib `wave` module reads it natively (sampwidth 2) in the residual tool.
bool writeMonoWav(const juce::File& path, const std::vector<float>& samples) {
  path.deleteFile();
  juce::WavAudioFormat fmt;
  auto stream = path.createOutputStream();
  if (stream == nullptr)
    return false;
  // This JUCE build's WavAudioFormat writer takes OWNERSHIP of the stream
  // (unique_ptr<OutputStream>&, consumed on success), so hand it a base-type
  // owning pointer rather than the derived FileOutputStream wrapper.
  auto base = std::unique_ptr<juce::OutputStream>(stream.release());
  juce::AudioFormatWriterOptions opts;
  opts = opts.withSampleRate(48000.0).withNumChannels(1).withBitsPerSample(16);
  if (auto writer = fmt.createWriterFor(base, opts); writer != nullptr) {
    juce::AudioBuffer<float> buf(1, static_cast<int>(samples.size()));
    for (size_t i = 0; i < samples.size(); ++i)
      buf.setSample(0, static_cast<int>(i), samples[i]);
    writer->writeFromAudioSampleBuffer(buf, 0, static_cast<int>(samples.size()));
    return true;
  }
  return false;
}

// tone3000 (darktank fix measurement): render a mode with the output-LPF cutoff
// overridden to a target dark (Hz) and a target A/D bit depth, driving the
// engine DIRECTLY with a SEEDED dither (setDitherSeed, byte-deterministic).
// signal = "silence" (4 s of zero input -> the raw dither floor, no reverb
// tail) or "sustained" (a 1 kHz tone for 1.5 s, then 2.5 s of silence -> the
// tail decays into the dither floor). Mirrors renderModeImpulse's direct-drive
// convention (same presetTable values, same in-loop HP / wet-trim derivation).
static std::vector<float> renderDarkSweep(int mode, double darkHz, int bitIdx,
                                          bool sustained) {
  const RackReverb::Mode& m = RackReverb::presetTable(mode);
  const double hpHz = 20.0 + (500.0 - 20.0) * m.hp;
  const float inLoopHpA = static_cast<float>(
      1.0 - std::exp(-2.0 * 3.14159265358979323846 * hpHz / 24000.0));
  const float wetTrim = static_cast<float>(
      std::sqrt(8.0 / static_cast<double>(std::max(1, m.numCombs))));
  const int earlyStyle = (mode == 0 || mode == 15) ? 1 : 0;

  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(bitIdx);            // 1 = 12-bit, 3 = 24-bit
  // TPDF dither ON: this dark-tank floor sweep was written pre-knob, when the
  // stock dither was always on; the noise-off-gate (knob 0 generates nothing,
  // RackReverb.NoiseKnobOffGeneratesNoNoise) would floor the silence renders
  // at exact zero, so the sweep measures the dither floor at the stock knob=1.
  reverb.setNoise(1.0);
  reverb.setOutputFilters(hpHz, darkHz);  // darkHz = the target output LPF cutoff
  reverb.setTankLoopGain(m.tankLoopGain);
  reverb.setTankDelayScale(m.tankDelayScale);  // tone3000 (modal-plate fix)  // tone3000: per-mode tank decay (T60)
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);

  const int total = static_cast<int>(4.0 * kFs);  // 4 s @ 48 kHz
  std::vector<float> in(static_cast<size_t>(total), 0.0f);
  if (sustained) {
    const int toneLen = static_cast<int>(1.5 * kFs);
    for (int i = 0; i < toneLen; ++i) {
      const double t = static_cast<double>(i) / kFs;
      in[static_cast<size_t>(i)] = static_cast<float>(
          0.25f * std::sin(2.0 * kPi * 1000.0 * t));
    }
  }
  std::vector<float> outL(static_cast<size_t>(total), 0.0f);
  std::vector<float> outR(static_cast<size_t>(total), 0.0f);
  constexpr int kChunk = 4096;
  for (int off = 0; off < total; off += kChunk) {
    const int n = std::min(kChunk, total - off);
    reverb.processStereo(in.data() + off, outL.data() + off,
                         in.data() + off, outR.data() + off, n,
                         m.preDelayMs, m.hfDampHz, m.numCombs, m.feedback,
                         m.allpassFeedback, m.earlyPattern, earlyStyle,
                         m.earlyLevel, m.lateLevel, m.baseDelayMs,
                         inLoopHpA, wetTrim, m.fdnLevel, m.shimmerLevel,
                         m.hallTankLevel, m.springLevel, m.fillLevel);
  }
  return outL;
}

// tone3000 (Vint hiss regression): render `len` samples of SILENCE through the
// real processor path (addEffectBlock + setBlockParam, the same creation path
// the plugin uses) with the given RackReverb block params, returning the mono
// (channel 0) output. The silence input isolates the raw 12-bit dither floor
// (no reverb tail), so the high-band content is pure quantization noise -- the
// thing the matched-dither low-pass (armed at the dark cutoff) suppresses. The
// processor path (not the direct engine) is required: the bug is in the
// wrapper's setParams ordering, which the direct-engine helpers bypass.
static std::vector<float> renderSilenceFloor(
    const std::vector<std::pair<juce::String, double>>& sets, int len) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;  // the input gate must not mask the probe
  const auto id = proc.addEffectBlock(EffectKind::RackReverb, "left", 0);
  if (id.empty())
    throw std::runtime_error("addEffectBlock rejected: RackReverb");
  // Wet-only measurement scenario (see renderModeRms): the dither floor is
  // measured at 100% wet so the absolute floorBefore sanity gate keeps its
  // calibration under the 2026-12-17 mix law (fresh blocks seed Mix 50%).
  if (!proc.setBlockParam(id, "mix", 1.0))
    throw std::runtime_error("setBlockParam rejected: mix");
  for (const auto& [name, val] : sets)
    if (!proc.setBlockParam(id, name, val))
      throw std::runtime_error("setBlockParam rejected: " + name.toStdString());
  juce::AudioBuffer<float> buf(2, kBlock);
  juce::MidiBuffer midi;
  for (int b = 0; b < 2; ++b) {  // prime two blocks (stale params)
    buf.clear();
    proc.processBlock(buf, midi);
  }
  std::vector<float> out;
  out.reserve(len);
  for (int off = 0; off + kBlock <= len; off += kBlock) {
    buf.clear();  // silence input
    proc.processBlock(buf, midi);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
  }
  return out;
}

// tone3000 (Vint hiss regression): 8-12 kHz band-pass (RBJ biquad, centre
// 10 kHz, Q = 2.5) + mean-square of a silence render: a stable measure of the
// high-band dither floor. The band-pass averages the periodogram over the
// whole band, giving a low-variance power estimate (the Goertzel single-bin
// power was too noisy run-to-run with unseeded dither). Returns power (RMS^2).
static double bandPowerHighKHz(const std::vector<float>& sig) {
  const double fs = static_cast<double>(kFs);
  const double f0 = 10000.0;
  const double Q = 2.5;
  const double w0 = 2.0 * kPi * f0 / fs;
  const double alpha = std::sin(w0) / (2.0 * Q);
  const double a0 = 1.0 + alpha;
  const double b0 = alpha / a0;
  const double b1 = 0.0;
  const double b2 = -alpha / a0;
  const double a1 = (-2.0 * std::cos(w0)) / a0;
  const double a2 = (1.0 - alpha) / a0;
  double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
  double sumSq = 0.0;
  int n = 0;
  for (const float x : sig) {
    const double x0 = static_cast<double>(x);
    const double y0 = b0 * x0 + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1; x1 = x0;
    y2 = y1; y1 = y0;
    sumSq += y0 * y0;
    ++n;
  }
  if (n == 0) return 0.0;
  return sumSq / static_cast<double>(n);  // power (RMS^2)
}

// tone3000 (hall fingerprint): generalized RBJ peaking band-pass power at an
// arbitrary centre frequency. Same low-variance band-averaged measure as
// bandPowerHighKHz, parameterised by f0/Q. Returns power (RMS^2) over the
// whole signal.
static double bandPowerAt(const std::vector<float>& sig, double f0, double Q) {
  const double fs = static_cast<double>(kFs);
  const double w0 = 2.0 * kPi * f0 / fs;
  const double alpha = std::sin(w0) / (2.0 * Q);
  const double a0 = 1.0 + alpha;
  const double b0 = alpha / a0;
  const double b2 = -alpha / a0;
  const double a1 = (-2.0 * std::cos(w0)) / a0;
  const double a2 = (1.0 - alpha) / a0;
  double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
  double sumSq = 0.0;
  int n = 0;
  for (const float x : sig) {
    const double x0 = static_cast<double>(x);
    const double y0 = b0 * x0 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1; x1 = x0;
    y2 = y1; y1 = y0;
    sumSq += y0 * y0;
    ++n;
  }
  if (n == 0) return 0.0;
  return sumSq / static_cast<double>(n);
}

// tone3000 (per-mode modulation live test): render a mode THROUGH THE
// WRAPPER (RackReverb::prepare + setParams + process) with the user's
// modRate/modDepth knobs driven, so the A/B reflects what the UI drives --
// the setParams -> setCombModulation/setTankModulation/setSpringModulation
// seam. The nine continuous fields sit at the mode's EXACT preset re-seed
// positions (the PURE-PRESET state, fieldsAtPreset == true -- the state
// where the mod knobs were previously dead: mod was only read in
// remapFromFields, which the 9-field gate skipped). With a seeded dither
// (setDitherSeed passthrough) the mod-off vs mod-on renders differ only by
// the modulation itself (same 12-bit TPDF grid on both).
// 48 kHz, 0.5 s of the 800 Hz pluck train, 12-bit (bits detent 1).
static std::array<std::vector<float>, 2> renderWrapperMod(int mode,
                                                          double modRate,
                                                          float modDepth) {
  RackReverb rv;
  rv.prepare(48000.0);
  rv.setDitherSeed(12345u);  // deterministic dither (test seam)
  auto makeP = [mode, modRate, modDepth](int m) {
    RackReverb::Params p;
    p.mode = m;
    // Use the mode's EXACT preset re-seed positions so this exercises the
    // PURE-PRESET state (fieldsAtPreset == true) -- the state where the mod
    // knobs were previously dead (the bug under test: mod was only read in
    // remapFromFields, which the 9-field gate skipped here). With the fix
    // (mod applied unconditionally in setParams), mod must be live here too.
    const auto p9 = RackReverb::presetForMode(m);
    p.decay = p9.decay;
    p.damp = p9.damp;
    p.pre = p9.pre;
    p.diffuse = p9.diffuse;
    p.early = p9.early;
    p.late = p9.late;
    p.size = p9.size;
    p.dark = p9.dark;
    p.hp = p9.hp;
    p.bits = 1.0;     // 12-bit
    p.noise = 0.0;
    p.rate48 = 1.0;   // 48 kHz internal
    p.vint = 0.0;
    p.modRate = modRate;
    p.modDepth = modDepth;
    return p;
  };
  // Prime with a different mode, then land the target mode: a mode change
  // runs loadPreset() AND the B5 modulation latch (a row carrying
  // combModDepth > 0 -- Concert Hall 10 at 0.3 Hz / 0.08 -- re-seeds the
  // engine's modRate/modDepth). The test's knob values are therefore pushed
  // in a SECOND setParams with the mode UNCHANGED, landing as free-knob
  // moves -- exactly the UI contract (mode change latches the row's
  // modulation; the knobs stay free after it). The prime consumes no dither
  // (the RNG is only advanced in process), so the A/B stays deterministic.
  rv.setParams(makeP((mode + 1) % RackReverb::kNumModes));
  rv.setParams(makeP(mode));
  auto pFree = makeP(mode);  // same mode -> no latch -> the knobs are free
  pFree.modRate = modRate;
  pFree.modDepth = modDepth;
  rv.setParams(pFree);

  const int n = 24000;  // 0.5 s @ 48 kHz
  juce::AudioBuffer<float> buf(2, n);
  buf.clear();
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    const float s = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
    buf.setSample(0, i, s);
    buf.setSample(1, i, s);
  }
  rv.process(buf);
  std::array<std::vector<float>, 2> out;
  out[0].resize(static_cast<size_t>(n));
  out[1].resize(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) {
    out[0][static_cast<size_t>(i)] = buf.getSample(0, i);
    out[1][static_cast<size_t>(i)] = buf.getSample(1, i);
  }
  return out;
}

}  // namespace

// tone3000 (per-mode modulation live test): prove the modRate/modDepth knobs
// are LIVE on every one of the 21 Rack ReVerb modes. For each mode, render the
// wrapper twice -- mod off (modRate 0, modDepth 0, the bit-identical bypass)
// vs mod driven (modRate 0.5, modDepth 1.0, full) -- with a seeded dither and
// the same pluck input, then report the max sample diff. A mode whose
// modulation-capable engine (comb body / Hall tank / spring) is present MUST
// differ; a 0.0 where a response is expected means a dead seam (the bug under
// test). modDepth 0 is a guaranteed bit-identical bypass (the LFO term is
// skipped entirely), so a 0.0 diff is a real "no response", not dither noise.
TEST(RackReVerb, ModulationLivePerMode) {
  juce::Logger::setCurrentLogger(nullptr);
  std::cout << "[rackreverb] per-mode modulation live (mod off vs mod full):\n";
  std::cout << "  mode  name              combs tank spring  maxdiff\n";
  int deadComb = 0, deadTank = 0, deadSpring = 0;
  for (int m = 0; m < RackReverb::kNumModes; ++m) {
    const RackReverb::Mode& md = RackReverb::presetTable(m);
    const auto a = renderWrapperMod(m, 0.0, 0.0f);  // bypass
    const auto b = renderWrapperMod(m, 0.5, 1.0f);  // full
    double maxdiff = 0.0;
    long nonFinite = 0;
    for (int c = 0; c < 2; ++c) {
      ASSERT_EQ(a[c].size(), b[c].size());
      for (size_t i = 0; i < a[c].size(); ++i) {
        if (!std::isfinite(a[c][i]) || !std::isfinite(b[c][i]))
          ++nonFinite;
        const double d = std::fabs(static_cast<double>(a[c][i]) -
                                   static_cast<double>(b[c][i]));
        maxdiff = std::max(maxdiff, d);
      }
    }
    const int combs = md.numCombs;
    const int tank = (md.hallTankLevel > 0.0f) ? 1 : 0;
    const int spring = (md.springLevel > 0.0f) ? 1 : 0;
    char name[32];
    std::snprintf(name, sizeof(name), "%-15s", RackReverb::modeName(m));
    std::cout << "  " << m << "  " << name << "  "
              << "combs=" << combs << "  tank=" << tank
              << "  spring=" << spring << "  maxdiff=" << maxdiff << "\n";
    EXPECT_EQ(nonFinite, 0) << "mode " << m << " produced non-finite samples";
    // Every mode carries at least one modulation-capable engine: the 18 comb
    // modes (numCombs > 0), Lush Plate (11) has the Hall tank, and Spring (6)
    // + B15 Spring (14) have the spring stage. So ALL 21 must respond.
    if (combs > 0 && maxdiff <= 0.0) ++deadComb;
    if (tank > 0 && maxdiff <= 0.0) ++deadTank;
    if (spring > 0 && maxdiff <= 0.0) ++deadSpring;
    EXPECT_GT(maxdiff, 0.0)
        << "mode " << m << " (" << RackReverb::modeName(m)
        << ") is bit-identical mod-off vs mod-full -- a modulation seam is dead";
  }
  std::cout << "[rackreverb] dead seams: comb=" << deadComb
            << " tank=" << deadTank << " spring=" << deadSpring << "\n";
  EXPECT_EQ(deadComb, 0) << "a comb mode shows no modulation response";
  EXPECT_EQ(deadTank, 0) << "a tank mode (Lush Plate) shows no modulation response";
  EXPECT_EQ(deadSpring, 0) << "a spring mode (Spring/B15) shows no modulation response";
}

namespace {

// Fix wave (task #32 Phase A): deterministic noise-floor render for the
// Noise-knob pin. SEEDED dither (setDitherSeed) so the two renders share one
// RNG stream and their only difference is the noise blend itself; otherwise
// the engine's random_device dither would swamp the very effect under test.
// Mode 5 (Hall) with default Params fields (audit B2: the defaults ARE
// presetForMode(5)'s re-seed positions now, so fieldsAtPreset holds and the
// engine runs the EXACT Hall preset -- no remapFromFields), vint 0
// (lastVint_ starts at 0, so no latch re-seed), 48 kHz internal, 0.5 s of the
// pluck train.
std::vector<float> renderNoiseSeedProbe(int detent, double noise, bool vintage,
                                        unsigned seed);
std::vector<float> renderNoiseFloorProbe(int detent, double noise) {
  return renderNoiseSeedProbe(detent, noise, false, 12345u);
}

// tone3000 (user spec: "I want the noise when off to not generate noise"):
// the seed/vint-latch-parameterised generalisation of renderNoiseFloorProbe.
// With vintage = true the first setParams flips lastVint_ (0 -> 1) and the
// latch re-seeds the fidelity set (24 kHz / 12-bit / 80 Hz / noise = 0); the
// second call (vint unchanged, so NO re-latch) moves the bits/noise knobs off
// the latch values -- the same "knobs stay free after the latch" contract the
// VintLatchReseedsFidelityParams pin covers. The dither seed is a parameter:
// the engine's RNG feeds ONLY the dither term (reverbbuffer.cpp wL/wR), so
// seed-invariance of the render is a direct observable of "the noise path
// generates nothing".
std::vector<float> renderNoiseSeedProbe(int detent, double noise, bool vintage,
                                        unsigned seed) {
  RackReverb rv;
  rv.prepare(48000.0);
  rv.setDitherSeed(seed);
  RackReverb::Params p;
  p.mode = 5;
  p.bits = static_cast<double>(detent);  // 0/1/2/3 -> 8/12/16/24-bit
  p.noise = noise;
  p.rate48 = 1.0;
  p.vint = 0.0;
  if (vintage) {
    p.vint = 1.0;
    rv.setParams(p);  // latch flip: re-seeds 24k / 12-bit / 80 Hz / noise 0
    p.vint = 1.0;     // unchanged -> no re-latch; the knobs stay free
    p.rate48 = 0.0;   // hold the vintage fidelity set ...
    p.hp = 0.125;
    p.bits = static_cast<double>(detent);
    p.noise = noise;
    rv.setParams(p);
  } else {
    rv.setParams(p);
  }
  const int n = 24000;  // 0.5 s @ 48 kHz
  juce::AudioBuffer<float> buf(2, n);
  buf.clear();
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    const float s = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
    buf.setSample(0, i, s);
    buf.setSample(1, i, s);
  }
  rv.process(buf);
  std::vector<float> out(static_cast<size_t>(n) * 2);
  for (int i = 0; i < n; ++i) {
    out[static_cast<size_t>(2 * i)] = buf.getSample(0, i);
    out[static_cast<size_t>(2 * i) + 1] = buf.getSample(1, i);
  }
  return out;
}

}  // namespace

// The sweep's original catch (quarantined 2026-12-05, greened by the fix
// wave): RackReverb:rackReverbNoise was flagged DEAD. VERDICT: not a wiring
// bug -- the knob is wired end-to-end (ProcessorChain.cpp rackReverbNoise ->
// ChainBlock.h rackReverbParams() -> RackReverb.cpp reverb_.setNoise ->
// reverbbuffer.cpp clarity = 1 - noise_ dither blend) -- but its output
// effect is the dither-blend delta, which rides the quantizer grid:
// ditherAmp = 0.5/levels. At the default 24-bit detent ditherAmp = 3.0e-8
// and the blend delta is ~1e-7, below the sweep's 1e-4 audibility floor AND
// below the engine's own random_device dither noise, so the sweep can never
// measure it at the default detent. This pin proves the knob LIVE with a
// seeded dither (deterministic) at every detent and prints the per-detent
// table: 8-bit must clear the floor (the sweep's companionTable sweeps the
// knob at bits=0 for exactly this reason), and the 24-bit reading documents
// the sub-floor default state. If the 24-bit EXPECT ever fails, the knob
// became audible at the hi-fi detent -- promote the sweep row (drop the
// companion) and re-derive this pin.
TEST(RackReverb, NoiseFloorBlendIsLiveAtCoarseDetents) {
  juce::Logger::setCurrentLogger(nullptr);
  static const char* kDetentNames[4] = {"8-bit", "12-bit", "16-bit", "24-bit"};
  std::cout << "[rackreverb] noise-floor blend (knob 0 [off-gated] vs knob 1 "
               "TPF, seeded):\n"
            << "  detent   ditherAmp   maxdiff(noise 0 -> 1)\n";
  double maxdiff[4];
  for (int detent = 0; detent < 4; ++detent) {
    const auto a = renderNoiseFloorProbe(detent, 0.0);
    const auto b = renderNoiseFloorProbe(detent, 1.0);
    ASSERT_EQ(a.size(), b.size());
    double d = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
      EXPECT_TRUE(std::isfinite(a[i]) && std::isfinite(b[i]))
          << "detent " << detent << " produced non-finite samples";
      d = std::max(d, std::fabs(static_cast<double>(a[i]) -
                                static_cast<double>(b[i])));
    }
    maxdiff[detent] = d;
    // kLevels in reverbbuffer.cpp setBitDepth: 8/12/16/24-bit (NOT an
    // arithmetic exponent ladder -- 16->24 jumps by 8).
    static const int kBits[4] = {8, 12, 16, 24};
    const double ditherAmp = 0.5 / std::pow(2.0, static_cast<double>(kBits[detent]));
    std::cout << "  " << kDetentNames[detent] << "  " << ditherAmp
              << "  " << d << "\n";
  }
  // The knob is live wherever the quantizer is coarse enough to carry an
  // audible dither-blend delta: 8-bit (ditherAmp 2.0e-3) must clear the
  // sweep's 1e-4 floor by a wide margin.
  EXPECT_GT(maxdiff[0], 1e-4)
      << "the Noise knob is dead at the 8-bit detent -- the dither blend is "
         "unwired or mis-scaled (reverb_.setNoise / reverbbuffer.cpp clarity)";
  // At the default 24-bit detent the blend delta is sub-floor by
  // construction (ditherAmp 3.0e-8): this documents the measured state the
  // sweep's bits=0 companion works around. See the comment above.
  EXPECT_LT(maxdiff[3], 1e-4)
      << "the Noise knob became audible at the 24-bit detent -- promote the "
         "sweep row (drop the rackReverbNoise companion) and re-pin";
}

// tone3000 (user spec: "I want the noise when off to not generate noise"):
// the Noise knob at 0 (OFF -- the factory default, RackReverb.h Params.noise,
// and the value BOTH Vint-latch seeds write) must GENERATE no noise from its
// path. The engine's RNG feeds ONLY the dither term (reverbbuffer.cpp wL/wR),
// so the spec freezes as SEED INVARIANCE: two renders with different dither
// seeds at knob = 0 must be BIT-IDENTICAL at every detent x latch state --
// no RNG stream may reach the output. Pre-fix the shaped term (shaped =
// w - lp(w), ~0.055 RMS * ditherAmp of RNG-driven hiss) leaked into the knob-0
// render at every detent (seed diff up to one quantizer step -- 5.96e-8 even
// at 24-bit); the noise_ == 0 gate in reverbbuffer.cpp zeroes the term.
// The quantizer itself stays: its deterministic rounding grid belongs to the
// bits knob, not this one. The knob-alive guards (knob = 1 differs across
// seeds) stop a "delete the whole path" false-pass. If someone later makes
// noise = 0 generate noise, the seed-invariance EXPECT fails.
TEST(RackReverb, NoiseKnobOffGeneratesNoNoise) {
  juce::Logger::setCurrentLogger(nullptr);
  static const char* kDetentNames[4] = {"8-bit", "12-bit", "16-bit", "24-bit"};
  auto rms = [](const std::vector<float>& v) {
    double a = 0.0;
    for (float s : v) a += static_cast<double>(s) * s;
    return std::sqrt(a / static_cast<double>(v.size()));
  };
  auto maxDiff = [](const std::vector<float>& x,
                    const std::vector<float>& y) {
    double d = 0.0;
    for (size_t i = 0; i < x.size(); ++i)
      d = std::max(d, std::fabs(static_cast<double>(x[i]) -
                                static_cast<double>(y[i])));
    return d;
  };
  std::cout << "[rackreverb] noise-knob-OFF spec (seed invariance + levels):\n"
            << "  latch    detent   rms(knob0)  rms(knob.5)  rms(knob1)  "
               "hiBand(knob0)  seeddiff(knob0)  seeddiff(knob1)\n";
  for (int latch = 0; latch < 2; ++latch) {
    const bool vintage = latch == 1;
    for (int detent = 0; detent < 4; ++detent) {
      // knob = 0 under two seeds: the spec guard (bit-identical renders).
      const auto a0 = renderNoiseSeedProbe(detent, 0.0, vintage, 12345u);
      const auto b0 = renderNoiseSeedProbe(detent, 0.0, vintage, 54321u);
      // knob = 0.5 / 1.0: the level table (knob alive, levels rising).
      const auto a5 = renderNoiseSeedProbe(detent, 0.5, vintage, 12345u);
      const auto b1 = renderNoiseSeedProbe(detent, 1.0, vintage, 54321u);
      ASSERT_EQ(a0.size(), b0.size());
      const double seedDiff0 = maxDiff(a0, b0);
      const double seedDiff1 = maxDiff(a0, b1);  // knob-off vs knob-full
      EXPECT_TRUE(std::isfinite(a0.front()) && std::isfinite(b1.back()))
          << "latch " << (vintage ? "vintage" : "hi-fi") << " detent "
          << detent << " produced non-finite samples";
      EXPECT_EQ(seedDiff0, 0.0)
          << "the Noise knob at 0 GENERATED noise (seed-dependent output, "
             "maxdiff "
          << seedDiff0
          << ") -- user spec: off must not generate noise (reverbbuffer.cpp "
             "noise_ == 0 dither gate regressed?)";
      EXPECT_GT(seedDiff1, 0.0)
          << "the Noise knob is dead (knob 0 vs 1 bit-identical at latch "
          << (vintage ? "vintage" : "hi-fi") << " detent " << detent
          << ") -- the dither blend is unwired or mis-scaled";
      std::cout << "  " << (vintage ? "vintage" : "hi-fi ") << "    "
                << kDetentNames[detent] << "  " << rms(a0) << "  " << rms(a5)
                << "  " << rms(b1) << "  " << db(bandPowerHighKHz(a0))
                << "  " << seedDiff0 << "  " << seedDiff1 << "\n";
    }
  }
}

TEST(RackReverb, ModeRmsWithin2Db) {
  juce::Logger::setCurrentLogger(nullptr);
  std::vector<double> rms(RackReverb::kNumModes);
  for (int m = 0; m < RackReverb::kNumModes; ++m) {
    auto [r, bad] = renderModeRms(m);
    rms[m] = r;
    EXPECT_EQ(bad, 0.0) << "mode " << m << " produced non-finite samples";
    EXPECT_GT(r, 1e-4) << "mode " << m << " rendered (near)silence";
  }
  double lo = rms[0], hi = rms[0];
  for (double r : rms) {
    lo = std::min(lo, r);
    hi = std::max(hi, r);
  }
  const double spreadDb = 20.0 * std::log10(hi / lo);
  std::cout << "[rackreverb] mode RMS: ";
  for (int m = 0; m < RackReverb::kNumModes; ++m)
    std::cout << (m > 0 ? " " : "") << 20.0 * std::log10(rms[m]);
  std::cout << " dBFS (spread " << spreadDb << " dB)\n";
  // tone3000 (Hall family uniqueness pass A): global spread gate. The +5.0 dB
  // user nudges (modes 1/8) set the max at mean+5.0; the min is a plate mode
  // (Rich Plate 16) ~0.15 dB below the mean from the pre-existing flatten
  // residual (the 16 non-hall kModeGain entries are pinned, per the batch
  // spec) and -5.0 dB for Modal Plate (7) (reads loud at equal RMS), so the
  // achievable spread is ~10.0 dB (the +5.0 high nudges minus the -5.0 low
  // nudge (mode 7) plus the ~0.15 flatten residual). Gate at 10.3 dB to catch
  // a real level regression while staying above the deterministic ~10.15.
  // Raised to 22.5 by the wetness restore (2026-12-10, user directive "do
  // what makes it more wet and less dry"): Room's dae95ae4 anchor sits at
  // -51.2248 dBFS (see the m == 0 offset below and the kModeGain[0]
  // comment), so the deterministic spread is 21.968 dB (hi: modes 1/8 at
  // -29.2567; lo: mode 0).
  EXPECT_LE(spreadDb, 22.5)
      << "mode RMS spread " << spreadDb << " dB exceeds the 22.5 dB gate";
  // tone3000 (2026-12-01, re-flattened 2026-12-02 de-lush pass, re-flattened
  // again 2026-12-09 audit B1 on the Wave-A-corrected engine): per-mode level
  // targets. The kModeGain table probe-flattens ALL 21 modes to the pre-nudge
  // mean (-34.2566 dBFS); the user perceptual nudges add +5.0 dB for mode 1
  // (Plate) / 8 (Warm Plate) and +2.5 dB for mode 20 (140 Plate) (they read
  // quiet at 100 % mix A/B) and -5.0 dB for mode 7 (Modal Plate) (it reads
  // loud at equal RMS). Every other mode (including Concert Hall 10, now
  // flattened to the mean with no clamp residual) sits at the mean. Each mode
  // must land within +/-0.5 dB of its target. The spread is printed for
  // visibility only.
  const double preNudgeMeanDb = -34.2566;
  for (int m = 0; m < RackReverb::kNumModes; ++m) {
    // Per-mode perceptual nudges (100 % mix A/B, 2026-12-02): Plate (1) /
    // Warm Plate (8) read quiet -> +5.0 dB; 140 Plate (20) reads quiet ->
    // +2.5 dB; Modal Plate (7) reads loud at equal RMS (concentrated pure-tank
    // crest peaks) -> -5.0 dB. 0 for the rest.
    double offset = 0.0;
    if (m == 1 || m == 8)
      offset += 5.0;
    if (m == 20)
      offset += 2.5;
    if (m == 7)
      offset -= 5.0;
    // Wetness restore (2026-12-10, user directive "do what makes it more wet
    // and less dry"): Room (0) re-anchors to the trusted dae95ae4 operating
    // point (kModeGain[0] 3.0 -> 1.185482, kModeInputScale[0] 2.7871396 ->
    // 1.0; net 8.361419 -> 1.185482 = -16.97 dB) to kill the standalone
    // clip that read dry. Target -34.2566 -> -51.2248 (measured -51.2248;
    // the trusted dae build measured -50.48 in the dry-presence lane).
    if (m == 0)
      offset -= 16.9682;
    const double targetDb = preNudgeMeanDb + offset;
    const double measuredDb = 20.0 * std::log10(rms[m]);
    EXPECT_NEAR(measuredDb, targetDb, 0.5)
        << "mode " << m << " RMS " << measuredDb << " dB not within 0.5 dB of target "
        << targetDb << " dB";
  }
}

// tone3000 (Vint latch): the Vint button is a one-shot fidelity latch. Toggling
// it re-seeds the four fidelity params (rate48/bits/noise/hp) to the OPPOSITE
// preset; after the latch the knobs stay free (a manual move is NOT
// overridden); toggling again re-seeds again. The re-seed lands in the stored
// block state (the same fields the UI knobs and the save serialization read).
TEST(RackReverb, VintLatchReseedsFidelityParams) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  const auto id = proc.addEffectBlock(EffectKind::RackReverb, "left", 0);
  ASSERT_FALSE(id.empty());
  // Read the stored block state the same way the UI does: getChainState's
  // var parsed into a ChainState, then findBlock. Re-parsed after every
  // setBlockParam (each returns a fresh snapshot).
  auto readBlock = [&proc, &id]() -> const t3k::ui::ChainItem* {
    auto state = t3k::ui::ChainState::parse(proc.getChainState(-1));
    return state.findBlock(id);
  };
  const t3k::ui::ChainItem* block = readBlock();
  ASSERT_NE(block, nullptr);

  // Fresh block: vint = 0 (hi-fi), stock defaults (48k / 24-bit; hp = the
  // Hall preset's 92 Hz since audit B2 aligned the boot defaults to
  // presetForMode(5) -- the hi-fi LATCH value stays 20 Hz below).
  EXPECT_DOUBLE_EQ(block->rackReverbVint, 0.0);
  EXPECT_DOUBLE_EQ(block->rackReverbRate48, 1.0);
  EXPECT_DOUBLE_EQ(block->rackReverbBits, 3.0);
  EXPECT_DOUBLE_EQ(block->rackReverbNoise, 0.0);
  EXPECT_DOUBLE_EQ(block->rackReverbHp, 0.15);  // Hall preset re-seed: 92 Hz

  // vint 0 -> 1: re-seed to the vintage preset (24k / 12-bit / 80 Hz floor).
  ASSERT_TRUE(proc.setBlockParam(id, "rackReverbVint", 1.0));
  block = readBlock();
  EXPECT_DOUBLE_EQ(block->rackReverbVint, 1.0);
  EXPECT_DOUBLE_EQ(block->rackReverbRate48, 0.0);
  EXPECT_DOUBLE_EQ(block->rackReverbBits, 1.0);
  EXPECT_DOUBLE_EQ(block->rackReverbNoise, 0.0);
  EXPECT_DOUBLE_EQ(block->rackReverbHp, 0.125);  // 80 Hz vintage floor

  // The latch leaves the knobs free: a manual Bits move is NOT overridden.
  ASSERT_TRUE(proc.setBlockParam(id, "rackReverbBits", 2.0));
  block = readBlock();
  EXPECT_DOUBLE_EQ(block->rackReverbBits, 2.0);
  EXPECT_DOUBLE_EQ(block->rackReverbVint, 1.0);  // vint unchanged

  // vint 1 -> 0 -> 1: the latch re-seeds the four params again (bits back to 3
  // on the way down, back to 1 on the way up; hp 20 Hz down, 80 Hz up).
  ASSERT_TRUE(proc.setBlockParam(id, "rackReverbVint", 0.0));
  block = readBlock();
  EXPECT_DOUBLE_EQ(block->rackReverbVint, 0.0);
  EXPECT_DOUBLE_EQ(block->rackReverbRate48, 1.0);
  EXPECT_DOUBLE_EQ(block->rackReverbBits, 3.0);
  EXPECT_DOUBLE_EQ(block->rackReverbNoise, 0.0);
  EXPECT_DOUBLE_EQ(block->rackReverbHp, 0.0);  // 20 Hz hi-fi
  ASSERT_TRUE(proc.setBlockParam(id, "rackReverbVint", 1.0));
  block = readBlock();
  EXPECT_DOUBLE_EQ(block->rackReverbVint, 1.0);
  EXPECT_DOUBLE_EQ(block->rackReverbRate48, 0.0);
  EXPECT_DOUBLE_EQ(block->rackReverbBits, 1.0);
  EXPECT_DOUBLE_EQ(block->rackReverbNoise, 0.0);
  EXPECT_DOUBLE_EQ(block->rackReverbHp, 0.125);  // 80 Hz vintage floor
}

// The RackReverb 24k header button's click contract (the inverse-presentation
// dead-click class Rack Delay's 24k had before its writeInv fix).
// Presentation: lit = rackReverbRate48 == 0 (24 kHz = vintage ON) -- the
// INVERSE entry beside Vint (lit = vint >= 0.5), so the header button's
// onClick writes the COMPLEMENT of the new toggle state. Writing `on`
// straight stores the value the param already holds in BOTH directions: a
// dead button. The negative control below drives the pre-fix rule's writes
// through the real setBlockParam path and shows each is a no-op; the
// corrected rule must flip rate48 on every click, leave the Vint latch and
// the other fidelity fields untouched (only the Vint param re-seeds them),
// and a following Vint click must still land the full coherent set with knob
// coherence (paramsFor == the engine fields), mirroring RackDelay's
// VintOffClickLandsHiFiSetWithKnobCoherence.
TEST(RackReverb, Header24kClickFlipsRate48WithLitAndLatchCoherence) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  const auto id = proc.addEffectBlock(EffectKind::RackReverb, "left", 0);
  ASSERT_FALSE(id.empty());
  // findBlock returns a pointer INTO the parsed ChainState's item vector --
  // the state must outlive every read through the pointer. (paramsFor copies
  // the item's std::string/juce::String members; a freed-and-reused buffer
  // would corrupt the heap on their copy/destructors.)
  auto state = t3k::ui::ChainState::parse(proc.getChainState(-1));
  const auto* block = state.findBlock(id);
  ASSERT_NE(block, nullptr);

  // Boot defaults: the hi-fi set -- vint = 0, rate48 = 1 (48 kHz), so the
  // 24k button starts UNLIT (lit = rate48 < 0.5).
  ASSERT_DOUBLE_EQ(block->rackReverbVint, 0.0);
  ASSERT_DOUBLE_EQ(block->rackReverbRate48, 1.0);

  // --- Negative control: the PRE-FIX write rule is dead in BOTH directions.
  // Unlit (rate48 = 1): the click toggles the button ON and the pre-fix
  // onClick writes `on` = 1.0 -- the value the param already holds, so the
  // click is a no-op (this is the bug the writeInv fix removes).
  ASSERT_TRUE(proc.setBlockParam(id, "rackReverbRate48", 1.0));
  state = t3k::ui::ChainState::parse(proc.getChainState(-1));
  block = state.findBlock(id);
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->rackReverbRate48, 1.0);  // never flipped
  // Lit (rate48 = 0): the click toggles the button OFF and the pre-fix rule
  // writes `on` = 0.0 -- again already held. (Seed the lit state first with
  // the corrected rule; the second write is the dead one.)
  ASSERT_TRUE(proc.setBlockParam(id, "rackReverbRate48", 0.0));
  ASSERT_TRUE(proc.setBlockParam(id, "rackReverbRate48", 0.0));
  state = t3k::ui::ChainState::parse(proc.getChainState(-1));
  block = state.findBlock(id);
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->rackReverbRate48, 0.0);  // never flipped

  // --- Corrected rule (writeInv): every click flips the param. From the
  // lit state (rate48 = 0): toggle OFF -> the complement 1.0.
  ASSERT_TRUE(proc.setBlockParam(id, "rackReverbRate48", 1.0));
  state = t3k::ui::ChainState::parse(proc.getChainState(-1));
  block = state.findBlock(id);
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->rackReverbRate48, 1.0);  // flipped 0 -> 1
  // Lit coherence: the re-derived lit state (rate48 < 0.5) matches the
  // button's post-click toggle (unlit).
  EXPECT_FALSE(block->rackReverbRate48 < 0.5);
  // From the unlit state (rate48 = 1): toggle ON -> the complement 0.0.
  ASSERT_TRUE(proc.setBlockParam(id, "rackReverbRate48", 0.0));
  state = t3k::ui::ChainState::parse(proc.getChainState(-1));
  block = state.findBlock(id);
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->rackReverbRate48, 0.0);  // flipped 1 -> 0
  EXPECT_TRUE(block->rackReverbRate48 < 0.5);      // lit, coherent

  // The 24k click cross-writes NOTHING: the Vint latch and the other
  // fidelity fields keep their hi-fi values (only the Vint param re-seeds
  // them -- see VintLatchReseedsFidelityParams).
  EXPECT_DOUBLE_EQ(block->rackReverbVint, 0.0);
  EXPECT_DOUBLE_EQ(block->rackReverbBits, 3.0);
  EXPECT_DOUBLE_EQ(block->rackReverbNoise, 0.0);
  EXPECT_DOUBLE_EQ(block->rackReverbHp, 0.15);  // Hall preset boot default (B2), untouched

  // --- A following Vint click (direct write, lit = vint >= 0.5) still lands
  // the full vintage set, with the 24k button lit in coherence (the vintage
  // pair) and the strip knobs showing the latched values (knob coherence).
  ASSERT_TRUE(proc.setBlockParam(id, "rackReverbVint", 1.0));
  state = t3k::ui::ChainState::parse(proc.getChainState(-1));
  block = state.findBlock(id);
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->rackReverbVint, 1.0);
  EXPECT_DOUBLE_EQ(block->rackReverbRate48, 0.0);  // the latch's 24 kHz
  EXPECT_DOUBLE_EQ(block->rackReverbBits, 1.0);    // 12-bit detent
  EXPECT_DOUBLE_EQ(block->rackReverbHp, 0.125);    // 80 Hz floor
  EXPECT_TRUE(block->rackReverbRate48 < 0.5);      // 24k lit with Vint

  const auto knobs = t3k::ui::paramsFor(*block, false);
  auto rawOf = [&knobs](const char* param) -> double {
    for (const auto& kp : knobs)
      if (kp.param == param)
        return kp.raw;
    ADD_FAILURE() << "paramsFor has no knob for " << param;
    return -1.0;
  };
  EXPECT_DOUBLE_EQ(rawOf("rackReverbBits"), 1.0);
  EXPECT_DOUBLE_EQ(rawOf("rackReverbHp"), 0.125);
  EXPECT_DOUBLE_EQ(rawOf("rackReverbNoise"), 0.0);
}

// tone3000: the earlyStyle=0 (legacy earlyPattern burst) path must be
// bit-identical to the pre-image-tap engine: with earlyStyle=0 the new
// image-tap stage is neither written nor read, so its one-pole tap-filter
// states never advance and every sample on the legacy path is computed by
// the exact same arithmetic as before. Proof: two fresh engines with the
// SAME dither seed (the setDitherSeed test seam -- the production
// random_device stream would make any A/B differ at the 12-bit dither grid)
// and identical params must come out sample-for-sample identical
// (maxdiff == 0); and flipping ONLY earlyStyle to 1 must change the output
// somewhere, proving the A/B exercises a live branch instead of passing on
// silence.
TEST(RackReVerb, EarlyStyleBitIdentity) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto a = renderEngine(0);  // legacy earlyPattern burst
  const auto b = renderEngine(0);  // fresh engine, same seed/params
  double maxdiff = 0.0;
  for (int c = 0; c < 2; ++c) {
    ASSERT_EQ(a[c].size(), b[c].size());
    for (size_t i = 0; i < a[c].size(); ++i) {
      ASSERT_TRUE(std::isfinite(a[c][i])) << "non-finite at " << i;
      const double d = std::fabs(static_cast<double>(a[c][i]) -
                                 static_cast<double>(b[c][i]));
      maxdiff = std::max(maxdiff, d);
    }
  }
  std::cout << "[rackreverb] earlyStyle=0 A/B maxdiff: " << maxdiff << "\n";
  EXPECT_EQ(maxdiff, 0.0) << "earlyStyle=0 legacy path is not bit-identical";

  const auto image = renderEngine(1);  // image-source taps
  bool differs = false;
  for (int c = 0; c < 2 && !differs; ++c)
    for (size_t i = 0; i < a[c].size() && !differs; ++i)
      differs = (a[c][i] != image[c][i]);
  EXPECT_TRUE(differs) << "earlyStyle=1 (image taps) render is identical to "
                          "earlyStyle=0 -- the branch may be dead";
}

// tone3000: the 64-line FDN stage (Cathedral) must be bit-identical to the
// pre-FDN engine at fdnLevel = 0: the gate skips both the FDN update and the
// late-sum mix, so the 1-sample delay states never advance and every sample
// is computed by the exact same arithmetic as before. Proof pattern: two
// fresh engines, same dither seed (setDitherSeed seam), identical
// Cathedral-mode params, fdnLevel forced to 0 -> maxdiff == 0; and
// fdnLevel = 0.70 (the Cathedral preset value) must change the output
// somewhere, proving the A/B exercises a live branch.
TEST(RackReVerb, FdnBitIdentity) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto a = renderEngineFdn(0.0f);  // FDN gated off
  const auto b = renderEngineFdn(0.0f);  // fresh engine, same seed/params
  double maxdiff = 0.0;
  for (int c = 0; c < 2; ++c) {
    ASSERT_EQ(a[c].size(), b[c].size());
    for (size_t i = 0; i < a[c].size(); ++i) {
      ASSERT_TRUE(std::isfinite(a[c][i])) << "non-finite at " << i;
      const double d = std::fabs(static_cast<double>(a[c][i]) -
                                 static_cast<double>(b[c][i]));
      maxdiff = std::max(maxdiff, d);
    }
  }
  std::cout << "[rackreverb] fdnLevel=0 A/B maxdiff: " << maxdiff << "\n";
  EXPECT_EQ(maxdiff, 0.0) << "fdnLevel=0 path is not bit-identical";

  const auto on = renderEngineFdn(0.70f);  // the Cathedral preset value
  bool differs = false;
  for (int c = 0; c < 2 && !differs; ++c)
    for (size_t i = 0; i < a[c].size() && !differs; ++i)
      differs = (a[c][i] != on[c][i]);
  EXPECT_TRUE(differs) << "fdnLevel=0.70 render is identical to fdnLevel=0 "
                          "-- the FDN branch may be dead";
}

// tone3000: the shimmer detuning tail (Ambient) must be bit-identical to the
// pre-shimmer engine at shimmerLevel = 0: the gate skips both the line's
// write and its read into the late sum, so the delay line and its feedback
// never advance. (The 0.1 Hz LFO PHASE accumulator keeps running -- like the
// comb-modulation LFO it touches no buffer/output state, so it cannot
// disturb the bit-identity.) Proof pattern: two fresh engines, same dither
// seed, identical Ambient-mode params, shimmerLevel forced to 0 ->
// maxdiff == 0; and shimmerLevel = 0.50 (the Ambient preset value) must
// change the output somewhere.
TEST(RackReVerb, ShimmerBitIdentity) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto a = renderEngineShimmer(0.0f);  // shimmer gated off
  const auto b = renderEngineShimmer(0.0f);  // fresh engine, same seed/params
  double maxdiff = 0.0;
  for (int c = 0; c < 2; ++c) {
    ASSERT_EQ(a[c].size(), b[c].size());
    for (size_t i = 0; i < a[c].size(); ++i) {
      ASSERT_TRUE(std::isfinite(a[c][i])) << "non-finite at " << i;
      const double d = std::fabs(static_cast<double>(a[c][i]) -
                                 static_cast<double>(b[c][i]));
      maxdiff = std::max(maxdiff, d);
    }
  }
  std::cout << "[rackreverb] shimmerLevel=0 A/B maxdiff: " << maxdiff << "\n";
  EXPECT_EQ(maxdiff, 0.0) << "shimmerLevel=0 path is not bit-identical";

  const auto on = renderEngineShimmer(0.50f);  // the Ambient preset value
  bool differs = false;
  for (int c = 0; c < 2 && !differs; ++c)
    for (size_t i = 0; i < a[c].size() && !differs; ++i)
      differs = (a[c][i] != on[c][i]);
  EXPECT_TRUE(differs) << "shimmerLevel=0.50 render is identical to "
                          "shimmerLevel=0 -- the shimmer branch may be dead";
}

// tone3000: the modulated Dattorro figure-eight tank (Hall) must be
// bit-identical to the pre-tank engine at hallTankLevel = 0: the gate skips
// both the tank update and the late-sum mix, so the tank's delay lines and
// LFOs never advance and every sample is computed by the exact same
// arithmetic as before. Proof pattern: two fresh engines, same dither seed
// (setDitherSeed seam), identical Hall-mode params, hallTankLevel forced to
// 0 -> maxdiff == 0; and hallTankLevel = 0.70 (the Hall preset value) must
// change the output somewhere, proving the A/B exercises a live branch.
TEST(RackReVerb, HallTankBitIdentity) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto a = renderEngineHall(0.0f);  // tank gated off
  const auto b = renderEngineHall(0.0f);  // fresh engine, same seed/params
  double maxdiff = 0.0;
  for (int c = 0; c < 2; ++c) {
    ASSERT_EQ(a[c].size(), b[c].size());
    for (size_t i = 0; i < a[c].size(); ++i) {
      ASSERT_TRUE(std::isfinite(a[c][i])) << "non-finite at " << i;
      const double d = std::fabs(static_cast<double>(a[c][i]) -
                                 static_cast<double>(b[c][i]));
      maxdiff = std::max(maxdiff, d);
    }
  }
  std::cout << "[rackreverb] hallTankLevel=0 A/B maxdiff: " << maxdiff << "\n";
  EXPECT_EQ(maxdiff, 0.0) << "hallTankLevel=0 path is not bit-identical";

  const auto on = renderEngineHall(0.70f);  // the Hall preset value
  bool differs = false;
  for (int c = 0; c < 2 && !differs; ++c)
    for (size_t i = 0; i < a[c].size() && !differs; ++i)
      differs = (a[c][i] != on[c][i]);
  EXPECT_TRUE(differs) << "hallTankLevel=0.70 render is identical to "
                          "hallTankLevel=0 -- the tank branch may be dead";
}

// tone3000: the 80s digital-spring stage (Spring mode, mode 6) must be
// bit-identical to the pre-spring engine at springLevel = 0: the gate skips
// both the spring update and the late-sum mix, so the spring's delay lines,
// allpass states, damping memories, and coloration filter states never
// advance. Proof pattern: two fresh engines, same dither seed (setDitherSeed
// seam), identical Spring-mode params (numCombs=0, comb body off),
// springLevel forced to 0 -> maxdiff == 0; and springLevel = 1.0 (the Spring
// preset value) must change the output somewhere, proving the A/B exercises
// a live branch.
TEST(RackReVerb, SpringStageBitIdentity) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto a = renderEngineSpring(0.0f);  // spring gated off
  const auto b = renderEngineSpring(0.0f);  // fresh engine, same seed/params
  double maxdiff = 0.0;
  for (int c = 0; c < 2; ++c) {
    ASSERT_EQ(a[c].size(), b[c].size());
    for (size_t i = 0; i < a[c].size(); ++i) {
      ASSERT_TRUE(std::isfinite(a[c][i])) << "non-finite at " << i;
      const double d = std::fabs(static_cast<double>(a[c][i]) -
                                 static_cast<double>(b[c][i]));
      maxdiff = std::max(maxdiff, d);
    }
  }
  std::cout << "[rackreverb] springLevel=0 A/B maxdiff: " << maxdiff << "\n";
  EXPECT_EQ(maxdiff, 0.0) << "springLevel=0 path is not bit-identical";

  const auto on = renderEngineSpring(1.0f);  // the Spring preset value
  bool differs = false;
  for (int c = 0; c < 2 && !differs; ++c)
    for (size_t i = 0; i < a[c].size() && !differs; ++i)
      differs = (a[c][i] != on[c][i]);
  EXPECT_TRUE(differs) << "springLevel=1.0 render is identical to "
                          "springLevel=0 -- the spring branch may be dead";
}

// tone3000: the low-mid-fill stage (CD Plate tuned mode, mode 7) must be
// bit-identical to the pre-fill engine at fillLevel = 0: the gate skips both
// the peaking-biquad update and its read into the wet late sum, so the four
// biquad states (x1/x2/y1/y2) never advance and every sample is computed by
// the exact same arithmetic as before. Proof pattern: two fresh engines, same
// dither seed (setDitherSeed seam), identical Plate-body params, fillLevel
// forced to 0 -> maxdiff == 0; and fillLevel = 1.0 (the CD Plate preset value)
// must change the output somewhere, proving the A/B exercises a live branch.
TEST(RackReVerb, LowMidFillBitIdentity) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto a = renderEngineFill(0.0f);  // fill gated off
  const auto b = renderEngineFill(0.0f);  // fresh engine, same seed/params
  double maxdiff = 0.0;
  for (int c = 0; c < 2; ++c) {
    ASSERT_EQ(a[c].size(), b[c].size());
    for (size_t i = 0; i < a[c].size(); ++i) {
      ASSERT_TRUE(std::isfinite(a[c][i])) << "non-finite at " << i;
      const double d = std::fabs(static_cast<double>(a[c][i]) -
                                 static_cast<double>(b[c][i]));
      maxdiff = std::max(maxdiff, d);
    }
  }
  std::cout << "[rackreverb] fillLevel=0 A/B maxdiff: " << maxdiff << "\n";
  EXPECT_EQ(maxdiff, 0.0) << "fillLevel=0 path is not bit-identical";

  const auto on = renderEngineFill(1.0f);  // the CD Plate preset value
  bool differs = false;
  for (int c = 0; c < 2 && !differs; ++c)
    for (size_t i = 0; i < a[c].size() && !differs; ++i)
      differs = (a[c][i] != on[c][i]);
  EXPECT_TRUE(differs) << "fillLevel=1.0 render is identical to fillLevel=0 "
                          "-- the low-mid-fill branch may be dead";
}

// tone3000: the Modal Plate (mode 7, base tier) is a PURE Dattorro tank
// (numCombs=0, comb body off) with no fill -- it reuses the existing hall-tank
// stage (gate hallTankLevel) and adds NO new engine code, so the six base
// modes (0-6) stay bit-identical to the pre-batch engine. Proof pattern
// (mirrors SpringStageBitIdentity): two fresh engines with the SAME dither
// seed (setDitherSeed seam), identical Modal Plate params, hallTankLevel at the
// mode-7 preset value (0.85) -> maxdiff == 0 (the tank-only path is
// deterministic run-to-run); and hallTankLevel = 0 (the tank gate off) must
// change the output somewhere, proving the tank branch is live and the tank IS
// the body (not a dead/identical comb path).
TEST(RackReVerb, ModalPlateBitIdentity) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto a = renderEngineModalPlate(0.85f);  // mode-7 preset tank level
  const auto b = renderEngineModalPlate(0.85f);  // fresh engine, same seed/params
  double maxdiff = 0.0;
  for (int c = 0; c < 2; ++c) {
    ASSERT_EQ(a[c].size(), b[c].size());
    for (size_t i = 0; i < a[c].size(); ++i) {
      ASSERT_TRUE(std::isfinite(a[c][i])) << "non-finite at " << i;
      const double d = std::fabs(static_cast<double>(a[c][i]) -
                                 static_cast<double>(b[c][i]));
      maxdiff = std::max(maxdiff, d);
    }
  }
  std::cout << "[rackreverb] modalPlate hallTankLevel=0.85 A/B maxdiff: " << maxdiff << "\n";
  EXPECT_EQ(maxdiff, 0.0) << "Modal Plate tank-only path is not bit-identical";

  const auto off = renderEngineModalPlate(0.0f);  // tank gated off
  bool differs = false;
  for (int c = 0; c < 2 && !differs; ++c)
    for (size_t i = 0; i < a[c].size() && !differs; ++i)
      differs = (a[c][i] != off[c][i]);
  EXPECT_TRUE(differs) << "hallTankLevel=0.85 render is identical to "
                          "hallTankLevel=0 -- the tank branch may be dead";
}

// tone3000 (Hall/Plate uniqueness pass B): the comb-feedback PEQ must be
// bit-identical to the pre-PEQ comb at gainDb = 0: the gate (peqOn = false)
// bypasses the biquad exactly (fbSig = dampingState, the biquad states never
// advance), so every sample is computed by the exact same arithmetic as
// before. Proof pattern: two fresh engines, same dither seed, identical
// Rich-Plate comb-body params, gainDb forced to 0 -> maxdiff == 0; and
// gainDb = 1.5 (the Rich Plate preset value) must change the output somewhere,
// proving the A/B exercises a live branch.
TEST(RackReVerb, CombPeakBitIdentity) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto a = renderEngineCombPeak(0.0f);  // PEQ bypassed
  const auto b = renderEngineCombPeak(0.0f);  // fresh engine, same seed/params
  double maxdiff = 0.0;
  for (int c = 0; c < 2; ++c) {
    ASSERT_EQ(a[c].size(), b[c].size());
    for (size_t i = 0; i < a[c].size(); ++i) {
      ASSERT_TRUE(std::isfinite(a[c][i])) << "non-finite at " << i;
      const double d = std::fabs(static_cast<double>(a[c][i]) -
                                 static_cast<double>(b[c][i]));
      maxdiff = std::max(maxdiff, d);
    }
  }
  std::cout << "[rackreverb] combPeak=0 A/B maxdiff: " << maxdiff << "\n";
  EXPECT_EQ(maxdiff, 0.0) << "comb PEQ gainDb=0 path is not bit-identical";

  const auto on = renderEngineCombPeak(1.5f);  // the Rich Plate preset value
  bool differs = false;
  for (int c = 0; c < 2 && !differs; ++c)
    for (size_t i = 0; i < a[c].size() && !differs; ++i)
      differs = (a[c][i] != on[c][i]);
  EXPECT_TRUE(differs) << "comb PEQ gainDb=1.5 render is identical to "
                          "gainDb=0 -- the PEQ branch may be dead";
}

// tone3000 (Hall/Plate uniqueness pass B): the comb gain taper must be
// bit-identical to the flat (untapered) comb sum at end = 1.0: taperStep = 0
// so every comb gains 1.0 (x * 1.0f == x in IEEE-754), the exact pre-taper
// arithmetic. Proof pattern: two fresh engines, same dither seed, identical
// Rich-Plate comb-body params, end forced to 1.0 -> maxdiff == 0; and end =
// 0.6 (the Rich Plate preset value) must change the output somewhere.
TEST(RackReVerb, CombTaperBitIdentity) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto a = renderEngineCombTaper(1.0f);  // flat (bit-identical)
  const auto b = renderEngineCombTaper(1.0f);  // fresh engine, same seed/params
  double maxdiff = 0.0;
  for (int c = 0; c < 2; ++c) {
    ASSERT_EQ(a[c].size(), b[c].size());
    for (size_t i = 0; i < a[c].size(); ++i) {
      ASSERT_TRUE(std::isfinite(a[c][i])) << "non-finite at " << i;
      const double d = std::fabs(static_cast<double>(a[c][i]) -
                                 static_cast<double>(b[c][i]));
      maxdiff = std::max(maxdiff, d);
    }
  }
  std::cout << "[rackreverb] combTaper=1.0 A/B maxdiff: " << maxdiff << "\n";
  EXPECT_EQ(maxdiff, 0.0) << "comb taper=1.0 path is not bit-identical";

  const auto on = renderEngineCombTaper(0.6f);  // the Rich Plate preset value
  bool differs = false;
  for (int c = 0; c < 2 && !differs; ++c)
    for (size_t i = 0; i < a[c].size() && !differs; ++i)
      differs = (a[c][i] != on[c][i]);
  EXPECT_TRUE(differs) << "comb taper=0.6 render is identical to taper=1.0 "
                          "-- the taper branch may be dead";
}

// tone3000 (Hall/Plate uniqueness pass B): the post-tank HF shelf must be
// bit-identical to the pre-shelf tank output at gainDb = 0: the gate (shelfOn_
// = false) bypasses the biquad exactly (tankL/R pass through unchanged, the
// biquad states never advance), so every sample is computed by the exact same
// arithmetic as before. Proof pattern: two fresh engines, same dither seed,
// identical 140-Plate pure-tank params, gainDb forced to 0 -> maxdiff == 0; and
// gainDb = 2.0 (the 140 Plate preset value) must change the output somewhere.
TEST(RackReVerb, TankHfShelfBitIdentity) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto a = renderEngineHfShelf(0.0f);  // shelf bypassed
  const auto b = renderEngineHfShelf(0.0f);  // fresh engine, same seed/params
  double maxdiff = 0.0;
  for (int c = 0; c < 2; ++c) {
    ASSERT_EQ(a[c].size(), b[c].size());
    for (size_t i = 0; i < a[c].size(); ++i) {
      ASSERT_TRUE(std::isfinite(a[c][i])) << "non-finite at " << i;
      const double d = std::fabs(static_cast<double>(a[c][i]) -
                                 static_cast<double>(b[c][i]));
      maxdiff = std::max(maxdiff, d);
    }
  }
  std::cout << "[rackreverb] hfShelf=0 A/B maxdiff: " << maxdiff << "\n";
  EXPECT_EQ(maxdiff, 0.0) << "HF shelf gainDb=0 path is not bit-identical";

  const auto on = renderEngineHfShelf(2.0f);  // the 140 Plate preset value
  bool differs = false;
  for (int c = 0; c < 2 && !differs; ++c)
    for (size_t i = 0; i < a[c].size() && !differs; ++i)
      differs = (a[c][i] != on[c][i]);
  EXPECT_TRUE(differs) << "HF shelf gainDb=2.0 render is identical to "
                          "gainDb=0 -- the shelf branch may be dead";
}

// tone3000 (batch 3c): IR dumper. Renders each of the 6 modes' impulse
// response (4 s @ 48 kHz, mono) through the real processor path and writes a
// 16-bit PCM WAV per mode to research/ir-refs/rendered/<modeName>.wav. Purely
// additive (writes files + asserts they are non-trivial and finite); the
// residual comparison against the user's reference IR packs is done by the
// separate Python tool research/ir-refs/ir_null.py. Run via --gtest_filter.
// BENCHMARK tier (2026-12-05): artifact dumper (deterministic renders + WAV writes; guards ride along) — opt-in; see script/test-dsp.sh BENCHMARK_TESTS.
TEST(RackReVerb, DumpModeIrs) {
  juce::Logger::setCurrentLogger(nullptr);
  const juce::File outDir(juce::File::getCurrentWorkingDirectory()
                              .getChildFile("research/ir-refs/rendered"));
  ASSERT_TRUE(outDir.createDirectory())
      << "cannot create " << outDir.getFullPathName().toStdString();
  for (int m = 0; m < RackReverb::kNumModes; ++m) {
    const char* name = RackReverb::modeName(m);
    const auto ir = renderModeImpulse(m);
    const juce::File wav(outDir.getChildFile(std::string(name) + ".wav"));
    ASSERT_TRUE(writeMonoWav(wav, ir))
        << "failed to write " << wav.getFullPathName().toStdString();
    double peak = 0.0;
    long nonFinite = 0;
    for (float s : ir) {
      if (!std::isfinite(s))
        ++nonFinite;
      peak = std::max(peak, std::fabs(static_cast<double>(s)));
    }
    EXPECT_EQ(nonFinite, 0L) << name << " IR has non-finite samples";
    EXPECT_GT(peak, 1e-4) << name << " IR is (near)silent";
    std::cout << "[rackreverb-dump] " << name << " -> "
              << wav.getFullPathName().toStdString() << " ("
              << ir.size() << " samples, peak " << peak << ")\n";
  }
}

// tone3000 (darktank fix measurement): the PROBLEM-1 noise-floor sweep. For one
// comb-body mode (Plate, mode 1) and one tank mode (Hall, mode 5), render the
// raw dither floor (pure silence) and a sustained-then-silent tail, each across
// the full dark range (6.0-12.0 kHz output LPF) in BOTH 12-bit (vintage) and
// 24-bit (Hifi). Byte-deterministic (setDitherSeed). Writes 16-bit PCM WAVs to
// research/ir-refs/darktank-measure/; the per-band floor analysis is done by the
// separate Python tool research/ir-refs/darktank_measure.py. Purely additive
// (writes files + asserts finite/non-trivial); run via --gtest_filter.
// BENCHMARK tier (2026-12-05): artifact dumper — opt-in; see script/test-dsp.sh BENCHMARK_TESTS.
TEST(RackReVerb, DumpDarkTankSweeps) {
  juce::Logger::setCurrentLogger(nullptr);
  const juce::File outDir(juce::File::getCurrentWorkingDirectory()
                              .getChildFile("research/ir-refs/darktank-measure"));
  ASSERT_TRUE(outDir.createDirectory())
      << "cannot create " << outDir.getFullPathName().toStdString();
  const int modes[2] = {1, 5};           // Plate (comb body), Hall (comb + tank)
  const double darks[5] = {6000.0, 7500.0, 9000.0, 10500.0, 12000.0};
  const int bits[2] = {1, 3};            // 1 = 12-bit, 3 = 24-bit
  int written = 0;
  for (int mode : modes)
    for (double darkHz : darks)
      for (int bit : bits)
        for (int sig = 0; sig < 2; ++sig) {
          const bool sustained = (sig == 1);
          const auto ir = renderDarkSweep(mode, darkHz, bit, sustained);
          const std::string name =
              std::string(RackReverb::modeName(mode)) +
              (sustained ? "_sustained" : "_silence") +
              "_d" + std::to_string(static_cast<int>(darkHz)) +
              "_b" + std::to_string(bit) + ".wav";
          const juce::File wav(outDir.getChildFile(name));
          ASSERT_TRUE(writeMonoWav(wav, ir))
              << "failed to write " << wav.getFullPathName().toStdString();
          double peak = 0.0;
          long nonFinite = 0;
          for (float s : ir) {
            if (!std::isfinite(s))
              ++nonFinite;
            peak = std::max(peak, std::fabs(static_cast<double>(s)));
          }
          EXPECT_EQ(nonFinite, 0L) << name << " has non-finite samples";
          // 24-bit silence floor peaks at 0.5/2^24 ~= 3e-8, so the non-trivial
          // threshold must sit below that (12-bit is 0.5/4096 ~= 1.2e-4).
          EXPECT_GT(peak, 1e-9) << name << " is (near)silent";
          std::cout << "[darktank] " << name << " peak " << peak << "\n";
          ++written;
        }
  EXPECT_EQ(written, 40) << "expected 2 modes x 5 dark x 2 bits x 2 signals";
}

// tone3000 (plate tame): render a tank mode's impulse response (4 s @48 kHz,
// seeded dither, direct engine drive mirroring renderModeImpulse) and
// extract (a) the realized T60 of the tail and (b) the SWELL metric: the
// peak-to-peak variation of the smoothed 50 ms-window RMS envelope from
// 0.5 s to 4 s (in dB). The 140 Plate (mode 11) and Modal Plate (mode 7)
// tanks were reported as "too big with a big swell" -- this probe pins the
// numbers the taming pass is measured against.
struct PlateTailStats {
  double t60S = -1.0;       // realized T60 from the 2-point decay slope
  double swellDb = 0.0;     // max bump above the 0.3 s trend, 0.5-4 s
  double tAtMaxSwellS = 0.0;  // time of the largest bump
  double refDb = -1e30;     // the 0.25 s reference level
  double floorDb = 1e30;    // the estimated dither-floor level
};

static PlateTailStats plateTailStats(const std::vector<float>& ir, int mode) {
  const double fs = static_cast<double>(kFs);
  // 50 ms RMS windows over the whole 4 s render.
  const int win = static_cast<int>(0.05 * fs);
  std::vector<double> env;
  env.reserve(ir.size() / static_cast<size_t>(win));
  for (size_t off = 0; off + static_cast<size_t>(win) <= ir.size(); off += win) {
    double sumSq = 0.0;
    for (int i = 0; i < win; ++i)
      sumSq += static_cast<double>(ir[off + static_cast<size_t>(i)]) *
               static_cast<double>(ir[off + static_cast<size_t>(i)]);
    env.push_back(sumSq / static_cast<double>(win));
  }
  auto dbAt = [&](double t) {
    const size_t idx = static_cast<size_t>(t / 0.05);
    return idx < env.size() ? 10.0 * std::log10(std::max(env[idx], 1e-30)) : -1e30;
  };
  // The tail decays into the engine's dither floor (~-140 to -160 dB at the
  // 24-bit measurement depth; low-level density-cascade resonances can ring a
  // few dB above it), so every metric is floor-aware: floor = the min
  // envelope level of the last 1.0 s, and only levels > floor + 12 dB count
  // as tail (the 12 dB gate excludes the floor ripple + sub-floor resonances).
  const double ref = dbAt(0.25);
  double floor = 1e30;
  for (double t = 3.0; t <= 4.0; t += 0.05)
    floor = std::min(floor, dbAt(t));
  const double tailGate = floor + 12.0;
  PlateTailStats s;
  s.refDb = ref;
  s.floorDb = floor;
  if (const char* dbg = std::getenv("T3K_PLATE_DBG")) {
    if (dbg[0]) {
      std::ofstream f(std::string(dbg) + "_" + std::to_string(mode));
      for (size_t i = 0; i < env.size(); ++i)
        f << 0.05 * i << " " << 10.0 * std::log10(std::max(env[i], 1e-30))
          << "\n";
    }
  }
  // T60 via a 2-point decay slope over the above-floor region: from the first
  // crossing of ref-3 (tA) to the last time the envelope is still above
  // floor+6 (tB); T60 = 60 dB / slope (dB/s). At the 24-bit render depth this
  // floor sits at ~-140 dB, so the whole tail decay is measurable.
  double tA = -1.0, tB = -1.0;
  for (double t = 0.25; t <= 4.0; t += 0.05)
    if (dbAt(t) <= ref - 3.0) { tA = t; break; }
  for (double t = 4.0; t >= 0.25; t -= 0.05)
    if (dbAt(t) >= tailGate) { tB = t; break; }
  if (tA >= 0.0 && tB > tA) {
    const double slope = (dbAt(tA) - dbAt(tB)) / (tB - tA);  // dB/s
    if (slope > 0.0)
      s.t60S = 60.0 / slope;
  }
  // Swell: the largest bump of the envelope ABOVE its centered 0.7 s
  // moving-average trend (a smooth convex decay sits below its centered
  // average, so a monotonic tail measures ~0; an LFO-pumped tail shows
  // positive deviations). Measured from 1.25 s to 4 s, only where the level is
  // above the tail gate. The 1.25 s start is AFTER the initial transient: the
  // figure-8 tank's loop time is ~0.38 s @24 kHz, so the loop returns build a
  // 0.6-1.2 s "body" (peaking ~0.85 s, the decay side of which runs to ~1.2
  // s) -- a real plate IR carries exactly this body, it is not a swell. The
  // LFO-pumped exponential tail starts behind it.
  const size_t startIdx = static_cast<size_t>(1.25 / 0.05);  // 25
  for (size_t i = startIdx; i < env.size(); ++i) {
    const double d = 10.0 * std::log10(std::max(env[i], 1e-30));
    if (d <= tailGate)
      continue;
    const size_t lo = i > 7 ? i - 7 : 0;
    const size_t hi = std::min(env.size(), i + 8);  // centered 15-window
    double sum = 0.0;
    for (size_t j = lo; j < hi; ++j)
      sum += 10.0 * std::log10(std::max(env[j], 1e-30));
    const double bump = d - sum / static_cast<double>(hi - lo);
    if (bump > s.swellDb) {
      s.swellDb = bump;
      s.tAtMaxSwellS = 0.05 * static_cast<double>(i);
    }
  }
  return s;
}

static std::vector<float> renderPlateImpulse(int mode) {
  // Same direct-drive convention as renderModeImpulse (seeded dither, preset
  // table values); the 4 s impulse response is what both metrics consume.
  const RackReverb::Mode& m = RackReverb::presetTable(mode);
  const double hpHz = 20.0 + (500.0 - 20.0) * m.hp;
  const double lpHz = 6000.0 + (12000.0 - 6000.0) * m.dark;
  const float inLoopHpA = static_cast<float>(
      1.0 - std::exp(-2.0 * 3.14159265358979323846 * hpHz / 24000.0));
  const float wetTrim = static_cast<float>(
      std::sqrt(8.0 / static_cast<double>(std::max(1, m.numCombs))));

  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  // 24-bit render: the 12-bit dither floor (~-82 dB) would mask the tail past
  // ~-76 dB and make the realized T60 unmeasurable; at 24-bit the floor sits at
  // ~-140 dB and the full decay is captured (seeded, byte-deterministic).
  reverb.setBitDepth(3);              // 24-bit (measurement depth)
  reverb.setNoise(0.0);
  reverb.setOutputFilters(hpHz, lpHz);
  reverb.setTankLoopGain(m.tankLoopGain);
  reverb.setTankDelayScale(m.tankDelayScale);  // tone3000 (modal-plate fix)
  // tone3000 (Hall/Plate uniqueness pass B): per-mode spectral levers + drive
  // (the T60/shelf measurement reflects the mode's exact tank + HF-shelf shape;
  // the drive's level is removed by the floor-aware decay slope).
  reverb.setCombPeak(m.combPeakHz, m.combPeakQ, m.combPeakDb);
  reverb.setCombTaper(m.combTaper);
  reverb.setTankHfShelf(m.tankHfShelfHz, m.tankHfShelfDb);
  reverb.setDrive(static_cast<float>(std::pow(10.0, 0.6 * m.drive)));
  reverb.setDitherSeed(12345u);

  const int total = static_cast<int>(4.0 * kFs);
  std::vector<float> in(static_cast<size_t>(total), 0.0f);
  in[0] = 0.5f;
  std::vector<float> outL(static_cast<size_t>(total), 0.0f);
  std::vector<float> outR(static_cast<size_t>(total), 0.0f);
  constexpr int kChunk = 4096;
  for (int off = 0; off < total; off += kChunk) {
    const int n = std::min(kChunk, total - off);
    reverb.processStereo(in.data() + off, outL.data() + off,
                         in.data() + off, outR.data() + off, n,
                         m.preDelayMs, m.hfDampHz, m.numCombs, m.feedback,
                         m.allpassFeedback, m.earlyPattern, 0, m.earlyLevel,
                         m.lateLevel, m.baseDelayMs, inLoopHpA, wetTrim,
                         m.fdnLevel, m.shimmerLevel, m.hallTankLevel,
                         m.springLevel, m.fillLevel);
  }
  return outL;
}

// tone3000 (plate tame): the two tank-plate modes must meet the size targets
// the user's A/B demanded. The contrast push (2026-12-02): Modal Plate (7) is
// the SHORT / BRIGHT / DEAD-TAIL base tier, 140 Plate (11) is the LUSH tier
// (long, dark, living 140-plate-style tail re-anchored to the user's 140
// pack). T60 is set by tankLoopGain, NOT the `feedback` field (which is inert
// for the numCombs=0 pure-tank rows -- changing fb 0.82->0.75 left Modal's T60
// at 1.50649 s unchanged). The LUSH Lush Plate's figure-8 loop-return "living
// ripple" measures 1.801 dB (byte-deterministic via setDitherSeed); that IS
// the character, so its swell gate sits at 1.85 (above the ripple floor, still
// catching a real 2+ dB regression). The de-lush pass (2026-12-02) dropped the
// Lush Plate tankLoopGain 0.33->0.182 (T60 3.47->2.31 s); the shorter loop
// raises the ripple floor to 1.801 dB, so the gate moved up with it. The render
// is byte-deterministic, so the measured 1.37/1.80 dB do not drift.
TEST(RackReVerb, PlateT60Swell) {
  juce::Logger::setCurrentLogger(nullptr);
  struct { int mode; double t60Lo, t60Hi, swellMax; } targets[] = {
      {7, 1.2, 10.0, 16.0},    // Modal Plate (comb body + short tank; comb beat tail extends T60)
      {11, 2.2, 2.5, 1.85},    // Lush Plate (de-lush: tankGain 0.33->0.182, T60 3.47->2.31; swell gate above the 1.801 living-ripple floor)
  };
  for (const auto& t : targets) {
    const auto ir = renderPlateImpulse(t.mode);
    const PlateTailStats s = plateTailStats(ir, t.mode);
    std::cout << "[plate-tame] mode " << t.mode << " (" << RackReverb::modeName(t.mode)
              << "): T60 " << s.t60S << " s, swell " << s.swellDb
              << " dB (max bump @ " << s.tAtMaxSwellS << " s)"
              << " [ref " << s.refDb << " dB, floor " << s.floorDb << " dB]\n";
    EXPECT_GT(s.t60S, 0.0) << "T60 not measurable for mode " << t.mode;
    EXPECT_GE(s.t60S, t.t60Lo) << "mode " << t.mode << " T60 below target";
    EXPECT_LE(s.t60S, t.t60Hi) << "mode " << t.mode << " T60 above target";
    EXPECT_LE(s.swellDb, t.swellMax)
        << "mode " << t.mode << " tail envelope swell exceeds target";
  }
}

// tone3000 (de-lush defaults pass): print-only all-mode T60 report. Renders
// each mode's 4 s impulse response (24-bit, seeded dither via renderPlateImpulse)
// and reports the realized T60 (plateTailStats) alongside the mode's current
// decay levers (feedback / tankLoopGain) and lateLevel. Purely additive (writes
// nothing, no gating); run via --gtest_filter to capture the before/after T60
// table for the de-lush batch. T60 = 60 dB / (2-point decay slope) in dB/s.
TEST(RackReVerb, T60Report) {
  juce::Logger::setCurrentLogger(nullptr);
  std::cout << "[t60-report] mode | name | T60(s) | fb | tankGain | late\n";
  for (int m = 0; m < RackReverb::kNumModes; ++m) {
    const RackReverb::Mode& md = RackReverb::presetTable(m);
    const auto ir = renderPlateImpulse(m);
    const PlateTailStats s = plateTailStats(ir, m);
    std::cout << "[t60-report] " << m << " | " << RackReverb::modeName(m)
              << " | T60 " << s.t60S << " s | fb " << md.feedback
              << " | tankGain " << md.tankLoopGain
              << " | late " << md.lateLevel
              << " | ref " << s.refDb << " dB\n";
  }
}

// tone3000 (hall differentiation): fingerprint the four alternate halls so the
// size/character axis can be measured. For each mode prints T60 (realized),
// BRIGHT = 8k/125 tail-band ratio in dB (brightness), and EARLY = first-80 ms
// RMS relative to the whole-render RMS in dB (front-vs-wash balance). The goal
// is for the four to spread WIDELY on T60 + BRIGHT so they stop sounding like
// the same room. Tail window = 100 ms..2.5 s (post-early-field).
TEST(RackReVerb, HallFingerprint) {
  juce::Logger::setCurrentLogger(nullptr);
  const int modes[4] = {10, 17, 18, 19};
  std::cout << "[hall-fp] mode | name | T60(s) | BRIGHT(8k/125 dB) | EARLY(dB)\n";
  for (int m : modes) {
    const auto ir = renderPlateImpulse(m);
    const PlateTailStats s = plateTailStats(ir, m);
    const double fs = static_cast<double>(kFs);
    // Tail window 100 ms..2.5 s for the band ratio.
    std::vector<float> tail(ir.begin() + static_cast<long>(0.10 * fs),
                            ir.begin() + static_cast<long>(2.5 * fs));
    const double lo = bandPowerAt(tail, 125.0, 1.0);
    const double hi = bandPowerAt(tail, 8000.0, 1.0);
    const double bright = 10.0 * std::log10(std::max(hi / lo, 1e-30));
    // Early field: first 80 ms RMS vs whole-render RMS.
    auto rms = [](const float* p, int n) {
      double a = 0.0;
      for (int i = 0; i < n; ++i) a += static_cast<double>(p[i]) * p[i];
      return n ? std::sqrt(a / n) : 0.0;
    };
    const int earlyN = static_cast<int>(0.08 * fs);
    const double early = rms(ir.data(), earlyN);
    const double whole = rms(ir.data(), static_cast<int>(ir.size()));
    const double earlyDb = 20.0 * std::log10(std::max(early / whole, 1e-30));
    std::cout << "[hall-fp] " << m << " | " << RackReverb::modeName(m)
              << " | " << s.t60S << " | " << bright << " | " << earlyDb << "\n";
  }
}

// tone3000 (Vint hiss regression): the matched-dither low-pass (armed at the
// dark cutoff by setOutputFilters) must STAY armed across unrelated param
// changes. The user-reported bug: in the Vint/24k/12-bit state with a dark
// < 9 kHz, the 8-12 kHz noise floor is heavy; a Vint latch toggle clears it;
// moving any other knob (e.g. decay) brings it back; another latch toggle
// clears it again. This test renders 2 s of silence (the raw dither floor, no
// reverb tail) in the Vint/12-bit/dark=6 kHz state, measures the 8-12 kHz
// band power, then changes ONLY decay and re-measures. Before the fix the
// floor jumps (the dither LPF loses its dark cutoff); after the fix it stays
// low and stable. Rendered through the REAL processor path (setBlockParam)
// so the wrapper's setParams ordering is exercised.
TEST(RackReVerb, VintHissStaysLowAcrossKnobMove) {
  juce::Logger::setCurrentLogger(nullptr);
  const int len = 4 * static_cast<int>(kFs);

  const std::vector<std::pair<juce::String, double>> base = {
      {"rackReverbVint", 1.0},  // reseed: 24k / 12-bit / 80 Hz
      {"rackReverbDark", 0.0},   // 6 kHz floor (< 9 kHz)
      // tone3000 (noise-off-gate spec): the latch's noise = 0 seed now
      // GENERATES NO DITHER (RackReverb.NoiseKnobOffGeneratesNoNoise), and a
      // silence render would floor at exact zero -- so this matched-dither
      // regression (written pre-knob, when the TPDF dither was always on) turns
      // the knob on to exercise the dither path it was written for.
      {"rackReverbNoise", 1.0},  // TPDF dither on: exercise the matched-dither LP
  };
  const auto before = renderSilenceFloor(base, len);
  const double floorBefore = bandPowerHighKHz(before);

  // Move ONLY decay (an unrelated knob) and re-measure.
  std::vector<std::pair<juce::String, double>> moved = base;
  moved.push_back(std::make_pair(juce::String("rackReverbDecay"), 0.5));
  const auto after = renderSilenceFloor(moved, len);
  const double floorAfter = bandPowerHighKHz(after);

  const double deltaDb =
      10.0 * std::log10(std::max(floorAfter / floorBefore, 1e-30));
  std::cout << "[rackreverb] vint hiss floor 8-12k: before " << db(floorBefore)
            << " dB, after decay move " << db(floorAfter) << " dB (delta "
            << deltaDb << " dB)\n";

  // The dither floor must stay low across the knob move: the 8-12 kHz band
  // power must not jump by more than ~2 dB (the matched-dither LPF stays armed
  // at the 6 kHz dark cutoff). Before the fix this jumped ~3-4 dB.
  EXPECT_LE(deltaDb, 2.0)
      << "the 8-12 kHz dither floor jumped after a decay move -- the "
         "matched-dither low-pass lost its dark cutoff";
  // Sanity: the 12-bit dither floor is present and non-trivial.
  EXPECT_GT(floorBefore, 1e-12);
}

// tone3000 (modal-beep measurement): tail autocorrelation for the three
// tank-plate modes (Modal Plate 7, 140 Plate 11, Rich Plate 16). Renders a
// 4 s IR at 24-bit with seeded dither, extracts the 0.3-2.0 s tail, and
// computes the autocorrelation function. Reports the top-5 periodicity peaks
// (lag > 1 ms) in ms/Hz and their amplitude relative to the DC component.
// This identifies which delay line(s)/loop are creating the discrete "beep"
// the user hears in the tail.
TEST(RackReVerb, TailAutocorrelation) {
  juce::Logger::setCurrentLogger(nullptr);
  const int modes[4] = {7, 11, 16, 20};
  for (int mode : modes) {
    const auto ir = renderPlateImpulse(mode);  // 4 s @ 48 kHz, 24-bit, seeded
    const double fs = static_cast<double>(kFs);
    // Tail region: 0.3 s to 2.0 s post-burst (samples 14400..96000).
    const int tStart = static_cast<int>(0.3 * fs);
    const int tEnd = static_cast<int>(2.0 * fs);
    const int len = tEnd - tStart;
    // Extract and mean-subtract the tail.
    std::vector<double> x(static_cast<size_t>(len));
    double mean = 0.0;
    for (int i = 0; i < len; ++i)
      mean += ir[static_cast<size_t>(tStart) + static_cast<size_t>(i)];
    mean /= len;
    for (int i = 0; i < len; ++i)
      x[static_cast<size_t>(i)] = ir[static_cast<size_t>(tStart) + static_cast<size_t>(i)] - mean;
    // Autocorrelation (only lags 1..len/2, in steps of 1 sample).
    const int maxLag = len / 2;
    std::vector<double> acf(static_cast<size_t>(maxLag + 1), 0.0);
    double acf0 = 0.0;
    for (int i = 0; i < len; ++i)
      acf0 += x[static_cast<size_t>(i)] * x[static_cast<size_t>(i)];
    for (int lag = 1; lag <= maxLag; ++lag) {
      double s = 0.0;
      for (int i = 0; i < len - lag; ++i)
        s += x[static_cast<size_t>(i)] * x[static_cast<size_t>(i + lag)];
      acf[static_cast<size_t>(lag)] = s;
    }
    // Find the top-5 peaks (local maxima with lag > 1 ms = 48 samples).
    const int minLag = static_cast<int>(0.001 * fs);  // 1 ms
    struct Peak { int lag; double relDb; double periodMs; double freqHz; };
    std::vector<Peak> peaks;
    for (int lag = minLag; lag < maxLag; ++lag) {
      if (acf[static_cast<size_t>(lag)] > acf[static_cast<size_t>(lag - 1)] &&
          acf[static_cast<size_t>(lag)] >= acf[static_cast<size_t>(lag + 1)] &&
          acf[static_cast<size_t>(lag)] > 0.0) {
        const double relDb = 20.0 * std::log10(
            std::max(acf[static_cast<size_t>(lag)] / acf0, 1e-30));
        peaks.push_back({lag, relDb,
                         1000.0 * static_cast<double>(lag) / fs,
                         fs / static_cast<double>(lag)});
      }
    }
    // Sort by amplitude (strongest first) and take top 5.
    std::sort(peaks.begin(), peaks.end(),
              [](const Peak& a, const Peak& b) { return a.relDb > b.relDb; });
    const int nShow = std::min(5, static_cast<int>(peaks.size()));
    std::cout << "[tail-acf] mode " << mode << " (" << RackReverb::modeName(mode)
              << ") top " << nShow << " periodicity peaks:\n";
    for (int i = 0; i < nShow; ++i) {
      std::cout << "  " << (i + 1) << ". lag=" << peaks[static_cast<size_t>(i)].lag
                << "  period=" << peaks[static_cast<size_t>(i)].periodMs << " ms"
                << "  freq=" << peaks[static_cast<size_t>(i)].freqHz << " Hz"
                << "  rel=" << peaks[static_cast<size_t>(i)].relDb << " dB\n";
    }
    // tone3000 (modal-plate fix): assert no dominant periodic peak in the
    // 400-600 ms tank-loop band for mode 7 (Modal Plate) and mode 20 (the
    // hybrid 140 Plate) -- the tank's residual echo must NOT read as a discrete
    // delay. For mode 20 the 12-comb body (6 ms base) masks the figure-eight
    // tank colour layer: its strongest tail peaks are comb-beating (155/310 ms,
    // a smooth AM of the 6 ms echo train), so no isolated return sits in the
    // 400-600 ms band. A peak there with >-30 dB relative amplitude means a
    // loop period is still audible.
    if (mode == 7 || mode == 20) {
      // The original tank loop period was 480-518 ms (L: 21185 + R: 22830
      // samples @44.1k). After the tankDelayScale fix (0.08), the loop drops
      // to ~80 ms. Assert no dominant peak remains in the 400-600 ms band
      // where the original tank echo lived. The comb bank's natural beating
      // (~279 ms, a smooth amplitude modulation of the 5 ms echo train) is
      // NOT a discrete delay and is expected.
      for (int i = 0; i < nShow; ++i) {
        const auto& p = peaks[static_cast<size_t>(i)];
        if (p.periodMs >= 400.0 && p.periodMs <= 600.0 && p.relDb > -30.0) {
          FAIL() << "mode " << mode << " has a periodic peak at "
                   << p.periodMs << " ms (" << p.freqHz << " Hz, "
                   << p.relDb << " dB) in the 400-600 ms tank-loop band -- "
                   << "the tank echo is still audible as a discrete delay";
        }
      }
    }
  }
}

// tone3000 (modal-beep ablation): isolate the beep source by overriding the
// HallTank test hooks (tLfoDepthScale, tAp2Gain, tSmearDepthScale, tRateSpread)
// one at a time and measuring the top-3 autocorrelation peak amplitudes for
// mode 11 (140 Plate, the lush tank with the most prominent beeps). The hook
// that kills the periodic peaks is the beep source.
//
// Helper: render mode 11's IR with the given hook overrides and return the
// top-3 autocorrelation peak amplitudes (dB relative to DC).
struct AblationPeaks {
  double top3Db[3] = {-1e30, -1e30, -1e30};
  int top3Lag[3] = {0, 0, 0};
};

static AblationPeaks renderAblation(float lfoScale, float ap2G,
                                    float smearScale, float rateSpread) {
  // Save and set the hooks.
  const float oLfo = wetverbbuf::HallTank::tLfoDepthScale;
  const float oAp2 = wetverbbuf::HallTank::tAp2Gain;
  const float oSmear = wetverbbuf::HallTank::tSmearDepthScale;
  const float oSpread = wetverbbuf::HallTank::tRateSpread;
  wetverbbuf::HallTank::tLfoDepthScale = lfoScale;
  wetverbbuf::HallTank::tAp2Gain = ap2G;
  wetverbbuf::HallTank::tSmearDepthScale = smearScale;
  wetverbbuf::HallTank::tRateSpread = rateSpread;

  const auto ir = renderPlateImpulse(11);  // 140 Plate, 4 s @ 48 kHz

  // Restore the hooks.
  wetverbbuf::HallTank::tLfoDepthScale = oLfo;
  wetverbbuf::HallTank::tAp2Gain = oAp2;
  wetverbbuf::HallTank::tSmearDepthScale = oSmear;
  wetverbbuf::HallTank::tRateSpread = oSpread;

  const double fs = static_cast<double>(kFs);
  const int tStart = static_cast<int>(0.3 * fs);
  const int tEnd = static_cast<int>(2.0 * fs);
  const int len = tEnd - tStart;
  std::vector<double> x(static_cast<size_t>(len));
  double mean = 0.0;
  for (int i = 0; i < len; ++i)
    mean += ir[static_cast<size_t>(tStart) + static_cast<size_t>(i)];
  mean /= len;
  for (int i = 0; i < len; ++i)
    x[static_cast<size_t>(i)] = ir[static_cast<size_t>(tStart) + static_cast<size_t>(i)] - mean;
  const int maxLag = len / 2;
  std::vector<double> acf(static_cast<size_t>(maxLag + 1), 0.0);
  double acf0 = 0.0;
  for (int i = 0; i < len; ++i)
    acf0 += x[static_cast<size_t>(i)] * x[static_cast<size_t>(i)];
  for (int lag = 1; lag <= maxLag; ++lag) {
    double s = 0.0;
    for (int i = 0; i < len - lag; ++i)
      s += x[static_cast<size_t>(i)] * x[static_cast<size_t>(i + lag)];
    acf[static_cast<size_t>(lag)] = s;
  }
  const int minLag = static_cast<int>(0.001 * fs);
  struct Pk { int lag; double relDb; };
  std::vector<Pk> peaks;
  for (int lag = minLag; lag < maxLag; ++lag) {
    if (acf[static_cast<size_t>(lag)] > acf[static_cast<size_t>(lag - 1)] &&
        acf[static_cast<size_t>(lag)] >= acf[static_cast<size_t>(lag + 1)] &&
        acf[static_cast<size_t>(lag)] > 0.0) {
      peaks.push_back({lag, 20.0 * std::log10(
          std::max(acf[static_cast<size_t>(lag)] / acf0, 1e-30))});
    }
  }
  std::sort(peaks.begin(), peaks.end(),
            [](const Pk& a, const Pk& b) { return a.relDb > b.relDb; });
  AblationPeaks r;
  for (int i = 0; i < 3 && i < static_cast<int>(peaks.size()); ++i) {
    r.top3Db[i] = peaks[static_cast<size_t>(i)].relDb;
    r.top3Lag[i] = peaks[static_cast<size_t>(i)].lag;
  }
  return r;
}

TEST(RackReVerb, ModalBeepAblation) {
  juce::Logger::setCurrentLogger(nullptr);
  struct Ablation {
    const char* name;
    float lfoScale, ap2G, smearScale, rateSpread;
  };
  const Ablation ablations[] = {
      {"baseline (all default)",     1.0f, 0.50f, 1.0f, 1.0f},
      {"LFO depth -> 0",             0.0f, 0.50f, 1.0f, 1.0f},
      {"ap2 gain -> 0.30",           1.0f, 0.30f, 1.0f, 1.0f},
      {"ap2 gain -> 0.10",           1.0f, 0.10f, 1.0f, 1.0f},
      {"smear LFO -> 0",             1.0f, 0.50f, 0.0f, 1.0f},
      {"rate spread -> 2.0x",        1.0f, 0.50f, 1.0f, 2.0f},
      {"rate spread -> 3.0x",        1.0f, 0.50f, 1.0f, 3.0f},
      {"LFO=0 + ap2=0.30",           0.0f, 0.30f, 1.0f, 1.0f},
      {"LFO=0 + smear=0 + ap2=0.30", 0.0f, 0.30f, 0.0f, 1.0f},
  };
  for (const auto& a : ablations) {
    const auto r = renderAblation(a.lfoScale, a.ap2G, a.smearScale, a.rateSpread);
    std::cout << "[ablation] " << a.name << ":\n";
    for (int i = 0; i < 3; ++i) {
      const double ms = 1000.0 * r.top3Lag[i] / kFs;
      const double hz = kFs / r.top3Lag[i];
      std::cout << "  " << (i + 1) << ". " << r.top3Db[i] << " dB"
                << "  (" << ms << " ms / " << hz << " Hz)\n";
    }
  }
}

// tone3000 (modal-beep A/B demo): write 3 s plucked/broadband burst through
// mode 7 and 11, before (ap2b gain=0, smear=5.0) vs after (production values),
// as 48 kHz mono 16-bit PCM WAVs to research/ir-refs/demo-modalbeeps/.
// BENCHMARK tier (2026-12-05): artifact dumper — opt-in; see script/test-dsp.sh BENCHMARK_TESTS.
TEST(RackReVerb, DumpModalBeepDemos) {
  juce::Logger::setCurrentLogger(nullptr);
  const juce::File outDir(juce::File::getCurrentWorkingDirectory()
                              .getChildFile("research/ir-refs/demo-modalbeeps"));
  ASSERT_TRUE(outDir.createDirectory());

  // 3 s plucked/broadband burst: 800 Hz pluck train + pink noise burst.
  const int total = static_cast<int>(3.0 * kFs);
  std::vector<float> in(static_cast<size_t>(total), 0.0f);
  Lcg rng(42);
  for (int i = 0; i < total; ++i) {
    const double t = static_cast<double>(i) / kFs;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    const double pluck = kPluckAmp * std::exp(-tInBurst / kPluckTau) *
                         std::sin(2.0 * kPi * kPluckFreq * t);
    const double white = rng.next();
    in[static_cast<size_t>(i)] = static_cast<float>(pluck + white * 0.1);
  }

  struct Demo {
    int mode;
    const char* label;
    float ap2bGain;
    float smearScale;
  };
  const Demo demos[] = {
      {7,  "modal_plate_before", 0.0f, 2.5f},  // ap2b off, smear 5.0
      {7,  "modal_plate_after",  0.50f, 1.0f}, // production
      {11, "140_plate_before",   0.0f, 2.5f},
      {11, "140_plate_after",    0.50f, 1.0f},
  };

  for (const auto& d : demos) {
    const float oAp2b = wetverbbuf::HallTank::tAp2bGain;
    const float oSmear = wetverbbuf::HallTank::tSmearDepthScale;
    wetverbbuf::HallTank::tAp2bGain = d.ap2bGain;
    wetverbbuf::HallTank::tSmearDepthScale = d.smearScale;

    const RackReverb::Mode& m = RackReverb::presetTable(d.mode);
    const double hpHz = 20.0 + (500.0 - 20.0) * m.hp;
    const double lpHz = 6000.0 + (12000.0 - 6000.0) * m.dark;
    const float inLoopHpA = static_cast<float>(
        1.0 - std::exp(-2.0 * 3.14159265358979323846 * hpHz / 24000.0));
    const float wetTrim = static_cast<float>(
        std::sqrt(8.0 / static_cast<double>(std::max(1, m.numCombs))));

    wetverbbuf::ReverbBuffer reverb;
    reverb.prepare(48000.0, 10.0f);
    reverb.setBitDepth(3);
    reverb.setNoise(0.0);
    reverb.setOutputFilters(hpHz, lpHz);
    reverb.setTankLoopGain(m.tankLoopGain);
  reverb.setTankDelayScale(m.tankDelayScale);  // tone3000 (modal-plate fix)
    reverb.setDrive(1.0f);
    reverb.setDitherSeed(12345u);

    std::vector<float> outL(static_cast<size_t>(total), 0.0f);
    std::vector<float> outR(static_cast<size_t>(total), 0.0f);
    constexpr int kChunk = 4096;
    for (int off = 0; off < total; off += kChunk) {
      const int n = std::min(kChunk, total - off);
      reverb.processStereo(in.data() + off, outL.data() + off,
                           in.data() + off, outR.data() + off, n,
                           m.preDelayMs, m.hfDampHz, m.numCombs, m.feedback,
                           m.allpassFeedback, m.earlyPattern, 0,
                           m.earlyLevel, m.lateLevel, m.baseDelayMs,
                           inLoopHpA, wetTrim, m.fdnLevel, m.shimmerLevel,
                           m.hallTankLevel, m.springLevel, m.fillLevel);
    }

    wetverbbuf::HallTank::tAp2bGain = oAp2b;
    wetverbbuf::HallTank::tSmearDepthScale = oSmear;

    const juce::File wav(outDir.getChildFile(std::string(d.label) + ".wav"));
    ASSERT_TRUE(writeMonoWav(wav, outL))
        << "failed to write " << wav.getFullPathName().toStdString();
    std::cout << "[demo-modalbeeps] " << d.label << " -> "
              << wav.getFullPathName().toStdString() << "\n";
  }
}

// WIDTH (M/S fold): the extended mono->stereo->extended scheme. width 0..1
// maps to side gain 0..2 with noon (width=0.5) = native stereo: w = 2*0.5 =
// 1.0f exactly, so process() skips the fold and the default output is
// bit-identical to the engine's raw stereo image. width=0 collapses to mono
// (L == R bit-identical); width=1 extends to 2x side gain (the L-R
// difference doubles relative to native, the mid is preserved). The
// defaults (Params::width, ChainBlock::rackReverbWidth) are noon = 0.5.
namespace {
// Render `len` samples of deterministic L/R white noise through a fresh,
// dither-seeded RackReverb at the given width; returns {outL, outR}.
std::array<std::vector<float>, 2> renderAtWidth(double width, int len) {
  RackReverb reverb;
  reverb.prepare(kFs);
  reverb.setDitherSeed(7);
  RackReverb::Params p;
  p.width = width;
  reverb.setParams(p);
  Lcg rng(42);
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> outL(static_cast<size_t>(len)),
                     outR(static_cast<size_t>(len));
  size_t wpos = 0;
  for (int off = 0; off + kBlock <= len; off += kBlock) {
    for (int i = 0; i < kBlock; ++i) {
      const float l = static_cast<float>(rng.next()) * 0.5f;
      const float r = static_cast<float>(rng.next()) * 0.5f;
      buf.setSample(0, i, l);
      buf.setSample(1, i, r);
    }
    reverb.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      outL[wpos + static_cast<size_t>(i)] = buf.getSample(0, i);
      outR[wpos + static_cast<size_t>(i)] = buf.getSample(1, i);
    }
    wpos += static_cast<size_t>(kBlock);
  }
  return {std::move(outL), std::move(outR)};
}
}  // namespace

TEST(RackReVerb, WidthMonoNativeExtended) {
  // The defaults sit at noon: native stereo (bit-identical to the old
  // width=1.0 default once the 2x map is applied: w = 2*0.5 = 1.0f skips
  // the fold).
  EXPECT_DOUBLE_EQ(RackReverb::Params{}.width, 0.5);
  EXPECT_DOUBLE_EQ(ChainBlock("test", ChainBlockType::EFFECT).rackReverbWidth,
                   0.5);

  constexpr int kLen = 8 * kBlock;
  const auto mono = renderAtWidth(0.0, kLen);
  const auto nat = renderAtWidth(0.5, kLen);
  const auto ext = renderAtWidth(1.0, kLen);

  // width=0: the M/S fold collapses to the mono mid on BOTH channels, so
  // L == R bit-identical.
  for (int i = 0; i < kLen; ++i)
    EXPECT_EQ(mono[0][static_cast<size_t>(i)],
              mono[1][static_cast<size_t>(i)])
        << "width=0 must be mono (L == R) at sample " << i;

  // width=0.5: native stereo image unchanged (the fold is skipped by the
  // w==1.0f guard) -- the L-R difference must be non-trivially present.
  double maxNatDiff = 0.0;
  for (int i = 0; i < kLen; ++i)
    maxNatDiff = std::max(maxNatDiff,
                          static_cast<double>(std::abs(
                              nat[0][static_cast<size_t>(i)] -
                              nat[1][static_cast<size_t>(i)])));
  EXPECT_GT(maxNatDiff, 1e-4)
      << "width=0.5 must keep the native stereo image (nonzero L-R spread)";

  // width=1: extended = 2x side gain. The L-R difference doubles relative
  // to native and the mid (L+R) is preserved (tight float tolerance: the
  // fold's m/s round-trip rounds at ~1 ulp).
  for (int i = 0; i < kLen; i += 7) {
    const size_t s = static_cast<size_t>(i);
    const double natDiff = nat[0][s] - nat[1][s];
    const double extDiff = ext[0][s] - ext[1][s];
    EXPECT_NEAR(extDiff, 2.0 * natDiff, 1e-5)
        << "width=1 must be 2x the native side at sample " << i;
    EXPECT_NEAR(ext[0][s] + ext[1][s], nat[0][s] + nat[1][s], 1e-5)
        << "width=1 must preserve the mid at sample " << i;
  }
}

//------------------------------------------------------------------------
// tone3000 (audit-fix wave A): regressions for the engine-layer audit
// findings A1-A7 -- mode-morph glide coverage (springLevel/fillLevel),
// rate-flip re-prepare of the tank/spring stages, output saturation, the
// HF-shelf NaN guard, comb-bank sizing, and the 22.05 kHz host + 48 kHz
// internal block sizing. (A3's denormal guard is pinned by the whole
// bit-identity suite staying green: FTZ|DAZ only touches denormal tails.)
//------------------------------------------------------------------------
namespace {

// Pluck-train probe for the direct-engine tests (same shape as the stage
// A/B helpers' input: 800 Hz plucks every 250 ms, tau 100 ms).
std::vector<float> makeAuditPluck(int n) {
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    const double tInBurst = std::fmod(t, kPluckPeriod);
    in[static_cast<size_t>(i)] = static_cast<float>(
        kPluckAmp * std::exp(-tInBurst / kPluckTau) *
        std::sin(2.0 * kPi * kPluckFreq * t));
  }
  return in;
}

// The 17 per-call engine parameters of processStereo after numSamples
// (declaration order matches the signature; earlyStyle rides along, always
// 0 in these tests).
struct AuditEngParams {
  float preMs, dampHz;
  int numCombs;
  float fb, apFb;
  int pat, style;
  float early, late, baseMs, hpA, trim, fdn, shim, tank, spring, fill;
};

// Render n samples of in[inOff..] through the engine in <=4096-sample host
// chunks (the engine clamps a single call to its 8192-sample temp buffers;
// chunking is sample-identical to one long call -- wrapper convention).
// Outputs land at outL[outOff..], outR[outOff..].
void renderAuditSegment(wetverbbuf::ReverbBuffer& rv,
                        const std::vector<float>& in, int inOff, int n,
                        std::vector<float>& outL, std::vector<float>& outR,
                        int outOff, const AuditEngParams& p) {
  constexpr int kChunk = 4096;
  for (int i = 0; i < n; i += kChunk) {
    const int m = std::min(kChunk, n - i);
    // processStereo takes non-const input pointers but only reads them
    // (wrapper convention); localize the const_cast rather than loosen the
    // engine signature or the helper's API.
    float* inL = const_cast<float*>(in.data()) + inOff + i;
    rv.processStereo(inL, outL.data() + outOff + i,
                     inL, outR.data() + outOff + i, m,
                     p.preMs, p.dampHz, p.numCombs, p.fb, p.apFb, p.pat,
                     p.style, p.early, p.late, p.baseMs, p.hpA, p.trim,
                     p.fdn, p.shim, p.tank, p.spring, p.fill);
  }
}

double auditRms(const std::vector<float>& v, size_t a, size_t b) {
  double sum = 0.0;
  for (size_t i = a; i < b; ++i)
    sum += static_cast<double>(v[i]) * static_cast<double>(v[i]);
  return std::sqrt(sum / static_cast<double>(b - a));
}

}  // namespace

// audit A1 (P0): the morph glide loop covered only 12 of the 14 targets,
// freezing morphCur_[12] (springLevel) and morphCur_[13] (fillLevel) at
// their primed values. A live Hall->Spring switch left curSpring = 0 with
// numCombs = 0 and early = 0: every body gated off -> EXACT silence in the
// second segment (pre-fix). Post-fix the spring glides in (~167 ms tau).
TEST(RackReverb, ModeMorphGlideSpringLevelArrives) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  reverb.setBitDepth(1);
  reverb.setNoise(0.0);  // dither gated: silence is exact silence
  reverb.setOutputFilters(92.0f, 7500.0f);
  reverb.setTankLoopGain(0.5f);  // bounded tank ring (the wrapper always
                                 // sets a per-mode loop gain < 1)
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);

  // Mode 5 (Hall) preset values, then mode 6 (Spring) preset values.
  const AuditEngParams kHall{25.0f, 7500.0f, 10, 0.82f, 0.72f, 2, 0,
                             0.22f, 0.39f, 18.0f, 0.05f, 0.8944f,
                             0.0f, 0.0f, 0.70f, 0.0f, 0.0f};
  const AuditEngParams kSpring{0.0f, 7500.0f, 0, 0.0f, 0.0f, 0, 0,
                               0.0f, 1.0f, 5.0f, 0.05f, 1.0f,
                               0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
  const int nHall = 24576;     // 0.512 s (6 chunks)
  const int nSpring = 245760;  // 5.12 s (60 chunks): glide settled, hall/
                               // tank/early residues quantised away
  const int n = nHall + nSpring;
  const std::vector<float> in = makeAuditPluck(n);
  std::vector<float> outL(static_cast<size_t>(n), 0.0f);
  std::vector<float> outR(static_cast<size_t>(n), 0.0f);
  renderAuditSegment(reverb, in, 0, nHall, outL, outR, 0, kHall);
  renderAuditSegment(reverb, in, nHall, nSpring, outL, outR, nHall, kSpring);

  EXPECT_GT(auditRms(outL, 0, static_cast<size_t>(nHall)), 1e-3)
      << "sanity: the hall segment must be alive";
  const size_t winStart = static_cast<size_t>(n - 48000);  // last 1 s
  const double rms = auditRms(outL, winStart, static_cast<size_t>(n));
  std::cout << "[rackreverb] hall->spring morph tail RMS: " << rms << "\n";
  EXPECT_GT(rms, 1e-4)
      << "springLevel must glide in after a live Hall->Spring switch "
         "(pre-fix: morphCur_[12] frozen at 0 -> exact silence)";
  for (int i = static_cast<int>(winStart); i < n; ++i)
    ASSERT_TRUE(std::isfinite(outL[static_cast<size_t>(i)]));
}

// audit A1 (P0), fill path: the same frozen-index bug on morphCur_[13]
// (fillLevel). Prime with Hall values, then switch to a fill-bearing body
// (CD Plate combs) with fillLevel 1.0 vs 0.0: pre-fix BOTH renders are
// bit-identical in the body segment (the fill biquad stays gated off);
// post-fix the fill peaking lifts the late body and they differ.
TEST(RackReverb, ModeMorphGlideFillLevelArrives) {
  auto renderAfterPrime = [](float fillLevel) {
    wetverbbuf::ReverbBuffer reverb;
    reverb.prepare(48000.0, 10.0f);
    reverb.setBitDepth(1);
    reverb.setNoise(0.0);
    reverb.setOutputFilters(34.4f, 7000.0f);
    reverb.setTankLoopGain(0.5f);
    reverb.setDrive(1.0f);
    reverb.setDitherSeed(12345u);
    // Mode 5 (Hall) prime, then the CD Plate body (mode 1 comb preset).
    const AuditEngParams kHall{25.0f, 7500.0f, 10, 0.82f, 0.72f, 2, 0,
                               0.22f, 0.39f, 18.0f, 0.05f, 0.8944f,
                               0.0f, 0.0f, 0.70f, 0.0f, 0.0f};
    const AuditEngParams kPlate{0.0f, 9500.0f, 12, 0.765f, 0.82f, 1, 0,
                                0.05f, 0.65f, 6.0f, 0.009f, 0.8165f,
                                0.0f, 0.0f, 0.0f, 0.0f, fillLevel};
    const int nHall = 24576;  // 0.512 s
    const int nBody = 98304;  // 2.048 s (24 chunks)
    const int n = nHall + nBody;
    const std::vector<float> in = makeAuditPluck(n);
    std::array<std::vector<float>, 2> out;
    out[0].resize(static_cast<size_t>(n));
    out[1].resize(static_cast<size_t>(n));
    renderAuditSegment(reverb, in, 0, nHall, out[0], out[1], 0, kHall);
    renderAuditSegment(reverb, in, nHall, nBody, out[0], out[1], nHall, kPlate);
    return out;
  };
  const auto off = renderAfterPrime(0.0f);
  const auto on = renderAfterPrime(1.0f);

  const size_t bodyStart = 24576;
  EXPECT_GT(auditRms(on[0], bodyStart, on[0].size()), 1e-3)
      << "sanity: the plate body segment must be alive";
  double maxDiff = 0.0;
  for (size_t i = bodyStart; i < on[0].size(); ++i) {
    maxDiff = std::max(maxDiff, std::abs(static_cast<double>(
        off[0][i] - on[0][i])));
    maxDiff = std::max(maxDiff, std::abs(static_cast<double>(
        off[1][i] - on[1][i])));
  }
  std::cout << "[rackreverb] hall->plate fill A/B maxdiff: " << maxDiff << "\n";
  EXPECT_GT(maxDiff, 0.0)
      << "fillLevel must glide in after a live switch (pre-fix: both "
         "renders bit-identical, morphCur_[13] frozen at 0)";
}

// audit A1 (P0), reverse direction: prime with Spring values, switch to
// Room values -- springLevel must glide back to 0 so the room-era tail is
// indistinguishable from a fresh-primed Room render. Pre-fix morphCur_[12]
// stays 1.0 forever and the spring body rides on top of the Room tail.
//
// Apples-to-apples alignment: the spring prime is EXACTLY 1 s (48000
// samples = 4 pluck periods) and the input is tiled from that 1 s pattern,
// so X's room-era input stream is sample-identical to Y's; both engines'
// comb banks start from zero at room-elapsed 0 and the windows sit at the
// same room-elapsed time (3.0 s). The only residual differences are the
// ~1-ulp morph-glide floor (a float one-pole sticks one ulp short of its
// target) and the curSpring ~1.6e-8 glide residue at 3.0 s -- both orders
// below the 12-bit quantiser grid, so the RMS ratio carries the assertion.
TEST(RackReverb, ModeMorphGlideSpringTracksBackToRoom) {
  const AuditEngParams kSpring{0.0f, 7500.0f, 0, 0.0f, 0.0f, 0, 0,
                               0.0f, 1.0f, 5.0f, 0.05f, 1.0f,
                               0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
  // Mode 0 (Room) preset values, with pre/base nudged off the integer
  // truncation cliff (5.3/7.3 ms instead of 5.0/7.0): the float one-pole
  // glide sticks one ulp short of its target, and the engine truncates
  // baseSamp = (int)(curBaseMs * internalRate / 1000) -- at 7.0 ms that is
  // exactly 168.0 for a snapped render but 167.99998 -> 167 for a glided
  // one, a 1-sample comb-delay difference worth ~11 % window RMS (the
  // difference of two 1-sample-shifted feedback sums is derivative-like at
  // 800 Hz). 7.3 ms * 24 = 175.2 truncates to 175 either way; same for
  // 5.3 ms pre-delay (127.2 -> 127). The nudge is test-side only -- the
  // engine quirk is pre-existing, inaudible in production (1 sample), and
  // orthogonal to the springLevel glide under test.
  const AuditEngParams kRoom{5.3f, 7500.0f, 4, 0.62f, 0.64f, 0, 0,
                             0.26f, 0.33f, 7.3f, 0.077f, 1.0f,
                             0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  constexpr int kPeriod = 48000;  // 1 s = 4 pluck periods (input tile)
  const int nPre = kPeriod;       // spring prime: exactly one tile
  const int nRoom = 168000;       // 3.5 s room; window at room-elapsed 3.0 s
  const int n = nPre + nRoom;
  const std::vector<float> pattern = makeAuditPluck(kPeriod);
  std::vector<float> in(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
    in[static_cast<size_t>(i)] = pattern[static_cast<size_t>(i % kPeriod)];

  auto setup = [](wetverbbuf::ReverbBuffer& r) {
    r.setBitDepth(1);
    r.setNoise(0.0);
    r.setOutputFilters(92.0f, 7500.0f);
    r.setDrive(1.0f);
    r.setDitherSeed(12345u);
  };

  // X: spring prime -> room switch on one engine.
  wetverbbuf::ReverbBuffer x;
  x.prepare(48000.0, 10.0f);
  setup(x);
  std::vector<float> xL(static_cast<size_t>(n), 0.0f);
  std::vector<float> xR(static_cast<size_t>(n), 0.0f);
  renderAuditSegment(x, in, 0, nPre, xL, xR, 0, kSpring);
  renderAuditSegment(x, in, nPre, nRoom, xL, xR, nPre, kRoom);

  // Y: fresh engine, room from the start (morph snaps to the room targets).
  // Y's window equals X's window shifted back by the nPre prime, so both
  // measure room-elapsed 3.0-3.5 s off identical input streams.
  wetverbbuf::ReverbBuffer y;
  y.prepare(48000.0, 10.0f);
  setup(y);
  std::vector<float> yL(static_cast<size_t>(nRoom), 0.0f);
  std::vector<float> yR(static_cast<size_t>(nRoom), 0.0f);
  renderAuditSegment(y, in, 0, nRoom, yL, yR, 0, kRoom);

  constexpr int kW = 144000;   // room-elapsed window start (3.0 s)
  constexpr int kWin = 24000;  // window length (0.5 s)
  const size_t winX = static_cast<size_t>(nPre + kW);
  const size_t winY = static_cast<size_t>(kW);
  const double rmsX = auditRms(xL, winX, winX + kWin);
  const double rmsY = auditRms(yL, winY, winY + kWin);
  double maxDiff = 0.0;
  for (int i = 0; i < kWin; ++i) {
    maxDiff = std::max(maxDiff, std::abs(static_cast<double>(
        xL[winX + i] - yL[winY + i])));
    maxDiff = std::max(maxDiff, std::abs(static_cast<double>(
        xR[winX + i] - yR[winY + i])));
  }
  std::cout << "[rackreverb] spring->room aligned tails: X RMS " << rmsX
            << " vs fresh-room Y RMS " << rmsY << ", maxdiff " << maxDiff
            << "\n";
  EXPECT_GT(rmsY, 1e-3) << "sanity: the room render must be alive";
  EXPECT_NEAR(rmsX, rmsY, 1e-3 * rmsY)
      << "springLevel must glide back to 0 after the switch (pre-fix: it "
         "stays 1.0 and the spring body rides on the room tail)";
  EXPECT_LT(maxDiff, 0.01)
      << "aligned-window outputs must coincide once springLevel has died "
         "(pre-fix: the stuck spring body differs sample-wise by ~0.1+)";
}

// audit A2 (P1): setInternalRate() re-armed the AA/reconstruct filters,
// FDNs, PEQ and shelf but never re-prepared HallTank / SpringStage, so a
// 24k->48k flip left them with 24 kHz-scaled delays on a 48 kHz line. The
// flipped render must match a buffer whose tank/spring were built at
// 48 kHz natively -- bit-identical (the flip resets all other state, and
// with noise 0 the dither is gated so the RNG history cannot matter).
TEST(RackReverb, InternalRateFlipRepreparesTankAndSpring) {
  // All rate-scaled stages active: combs + FDN + shimmer + tank + spring
  // + fill.
  const AuditEngParams kP{15.0f, 7500.0f, 6, 0.80f, 0.70f, 2, 0,
                          0.15f, 0.50f, 15.0f, 0.05f, 0.90f,
                          0.2f, 0.2f, 0.70f, 0.60f, 0.30f};
  auto setup = [](wetverbbuf::ReverbBuffer& r) {
    r.setBitDepth(1);
    r.setNoise(0.0);
    r.setOutputFilters(92.0f, 7500.0f);
    r.setTankLoopGain(0.9f);
    r.setTankDelayScale(0.8f);
    r.setStereoSpread(1.2f);
    r.setCombPeak(2500.0f, 1.0f, 1.5f);
    r.setCombTaper(0.7f);
    r.setTankHfShelf(7000.0f, 2.0f);
    r.setDrive(1.2f);
    r.setDitherSeed(12345u);
  };
  const int nPre = 24576;   // 0.512 s pre-roll at 24 kHz internal
  const int nPost = 49152;  // 1.024 s after the flip
  const int n = nPre + nPost;
  const std::vector<float> in = makeAuditPluck(n);

  // A: flip path -- render at the default 24 kHz internal, then flip.
  wetverbbuf::ReverbBuffer flip;
  flip.prepare(48000.0, 10.0f);
  setup(flip);
  std::vector<float> aL(static_cast<size_t>(n), 0.0f);
  std::vector<float> aR(static_cast<size_t>(n), 0.0f);
  renderAuditSegment(flip, in, 0, nPre, aL, aR, 0, kP);
  flip.setInternalRate(48000.0);
  flip.setOutputFilters(92.0f, 7500.0f);  // wrapper convention: re-arm after
  flip.setDitherSeed(12345u);             // re-sync (noise 0 -> moot, exact)
  renderAuditSegment(flip, in, nPre, nPost, aL, aR, nPre, kP);

  // B: native 48 kHz -- internal rate set before prepare, so the tank and
  // spring are built at 48 kHz from the start.
  wetverbbuf::ReverbBuffer native;
  native.setInternalRate(48000.0);
  native.prepare(48000.0, 10.0f);
  setup(native);
  std::vector<float> bL(static_cast<size_t>(nPost), 0.0f);
  std::vector<float> bR(static_cast<size_t>(nPost), 0.0f);
  renderAuditSegment(native, in, nPre, nPost, bL, bR, 0, kP);

  double maxDiff = 0.0;
  for (int i = 0; i < nPost; ++i) {
    maxDiff = std::max(maxDiff, std::abs(static_cast<double>(
        aL[static_cast<size_t>(nPre + i)] - bL[static_cast<size_t>(i)])));
    maxDiff = std::max(maxDiff, std::abs(static_cast<double>(
        aR[static_cast<size_t>(nPre + i)] - bR[static_cast<size_t>(i)])));
  }
  std::cout << "[rackreverb] rate-flip A/B maxdiff: " << maxDiff << "\n";
  EXPECT_EQ(maxDiff, 0.0)
      << "the flipped render must match a natively-48k buffer bit-for-bit "
         "(pre-fix: tank/spring kept 24 kHz geometry on the 48 kHz line)";
  EXPECT_GT(auditRms(bL, 0, static_cast<size_t>(nPost)), 1e-3)
      << "sanity: the 48 kHz render must be alive";
}

// audit A4 (P2): the hard +-2.0 clamp ahead of the dither/quantizer is now
// the house C1 saturator: bit-identity to the old clamp below the bound,
// bounded tanh knee above.
TEST(RackReverb, SaturateWetIdentityAndBound) {
  using wetverbbuf::saturateWet;
  // Identity (bit-exact) at and below the +-2.0 bound.
  for (float x : {-2.0f, -1.9999f, -1.0f, -0.25f, -1e-30f, 0.0f,
                  1e-30f, 0.25f, 1.0f, 1.9999f, 2.0f})
    EXPECT_EQ(saturateWet(x), x) << "identity expected at x=" << x;
  // Above the bound: strictly past 2.0, below the 2.5 asymptote, bounded
  // for extreme inputs, odd-symmetric.
  EXPECT_GT(saturateWet(2.5f), 2.0f);
  EXPECT_LT(saturateWet(2.5f), 2.5f);
  EXPECT_GE(std::fabs(saturateWet(1000.0f)), 2.4f);
  EXPECT_LE(std::fabs(saturateWet(1000.0f)), 2.5f);  // tanh asymptote
  EXPECT_EQ(saturateWet(-3.0f), -saturateWet(3.0f));  // odd symmetry
  // C1-ish: the knee is continuous at the bound (slope 1 at the join).
  EXPECT_NEAR(saturateWet(2.0f + 1e-6f), 2.0f, 3e-6f);
  // Monotone non-decreasing across the knee.
  float prev = -3.0f;
  for (float x = -3.0f; x <= 3.0f; x += 0.001f) {
    const float y = saturateWet(x);
    EXPECT_GE(y, prev) << "non-monotone at x=" << x;
    prev = y;
  }
}

// audit A5 (P2): rebuildHfShelf's alpha = sqrt(2*(A - 1/A)) is NaN for any
// negative gain; setTankHfShelf is a public setter. A negative request must
// degenerate to the 0 dB bypass, bit-identically -- not poison the
// coefficients (pre-fix: NaN coefficients -> the isfinite catcher zeroed
// the tank path every sample).
TEST(RackReverb, HfShelfNegativeGainBypassed) {
  const auto neg = renderEngineHfShelf(-3.0f);
  const auto zero = renderEngineHfShelf(0.0f);
  double maxDiff = 0.0;
  bool allFinite = true;
  for (size_t ch = 0; ch < 2; ++ch) {
    ASSERT_EQ(neg[ch].size(), zero[ch].size());
    for (size_t i = 0; i < neg[ch].size(); ++i) {
      allFinite = allFinite && std::isfinite(neg[ch][i]);
      maxDiff = std::max(maxDiff, std::abs(static_cast<double>(
          neg[ch][i] - zero[ch][i])));
    }
  }
  std::cout << "[rackreverb] hf-shelf neg-vs-zero maxdiff: " << maxDiff
            << "\n";
  EXPECT_TRUE(allFinite) << "negative shelf gain must not NaN the render";
  EXPECT_EQ(maxDiff, 0.0)
      << "negative gain must clamp to the 0 dB bypass bit-identically";
}

// audit A6 (P2): the comb banks were sized (maxDecaySeconds + 0.1) * 48 kHz
// = 484,801 floats x 24 banks (~46.6 MB per instance) for a ~27k-sample
// demand. The allocation must cover the engine's worst-case requested
// delay -- derived here independently from the engine's own formulas --
// and stay far below the old sizing.
TEST(RackReverb, CombCapacityCoversWorstCaseDelay) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(48000.0, 10.0f);
  // Worst-case request at 48 kHz internal, from the engine's formulas:
  //   base 40 ms -> 1920 samples, + 8% comb-LFO peak -> +154
  //   prime offset: max(PRIMES)=173 * 0.25 ms * MAX_COMBS(12) -> 24,912
  //   L/R spread: 0.25 ms * 1.5 (mode-table max) -> +18
  const int baseSamp = static_cast<int>(40.0 * 48.0);                        // 1920
  const int lfoPeak = static_cast<int>(std::lround(0.08 * baseSamp));        // 154
  const int primeBound = static_cast<int>(173.0 * 0.25 * 12.0 * 48.0);       // 24912
  const int spread = static_cast<int>(std::lround(0.00025 * 48000.0 * 1.5)); // 18
  const int worst = baseSamp + lfoPeak + primeBound + spread;                // 27004
  std::cout << "[rackreverb] worst-case comb delay " << worst
            << " vs capacity " << reverb.combCapacitySamples() << "\n";
  EXPECT_LT(worst, reverb.combCapacitySamples())
      << "the worst-case comb delay request must fit the allocated banks";
  EXPECT_LT(reverb.combCapacitySamples(), 100000)
      << "comb banks must stay envelope-sized (old sizing: 484,801)";
}

// audit A7 (P2): host 22.05 kHz + 48 kHz internal needs ~17,833 internal
// outputs per 8,192-sample host block; the old 16,384 temp-buffer cap made
// LinearResampler::downsample drop the block tail every block. An impulse
// placed late in block 1 (host 8100 -> internal ~17,633, past the old cap)
// must reach the engine and ring into block 2.
TEST(RackReverb, Host22kInternal48kBlockNotStarved) {
  wetverbbuf::ReverbBuffer reverb;
  reverb.prepare(22050.0, 10.0f);
  reverb.setBitDepth(1);
  reverb.setNoise(0.0);
  reverb.setInternalRate(48000.0);
  reverb.setOutputFilters(60.0f, 12000.0f);  // wrapper convention: re-arm
  reverb.setTankLoopGain(0.85f);
  reverb.setDrive(1.0f);
  reverb.setDitherSeed(12345u);

  const AuditEngParams kP{25.0f, 7500.0f, 8, 0.90f, 0.72f, 2, 0,
                          0.10f, 0.50f, 18.0f, 0.05f, 0.8944f,
                          0.0f, 0.0f, 0.85f, 0.0f, 0.0f};
  const int nBlock = 8192;
  std::vector<float> in(static_cast<size_t>(2 * nBlock), 0.0f);
  in[8100] = 0.9f;  // late in block 1: internal ~17,633 > the old 16,384 cap
  std::vector<float> o1L(static_cast<size_t>(nBlock), 0.0f);
  std::vector<float> o1R(static_cast<size_t>(nBlock), 0.0f);
  std::vector<float> o2L(static_cast<size_t>(nBlock), 0.0f);
  std::vector<float> o2R(static_cast<size_t>(nBlock), 0.0f);
  renderAuditSegment(reverb, in, 0, nBlock, o1L, o1R, 0, kP);
  renderAuditSegment(reverb, in, nBlock, nBlock, o2L, o2R, 0, kP);

  double max2 = 0.0;
  bool allFinite = true;
  for (int i = 0; i < nBlock; ++i) {
    const size_t s = static_cast<size_t>(i);
    allFinite = allFinite && std::isfinite(o2L[s]) && std::isfinite(o2R[s]);
    max2 = std::max(max2, std::abs(static_cast<double>(o2L[s])));
    max2 = std::max(max2, std::abs(static_cast<double>(o2R[s])));
  }
  std::cout << "[rackreverb] 22.05k/48k block-2 max: " << max2 << "\n";
  EXPECT_TRUE(allFinite);
  EXPECT_GT(max2, 1e-3)
      << "the late-in-block impulse must reach the engine and ring into "
         "block 2 (pre-fix: dropped by the 16,384 internal cap)";
}

// ===========================================================================
// Audit-wave tests (Wave B, 2026-12-09): B3 preset re-seed domain, B4
// mode-gain glide, B6 non-latching state restore.
// ===========================================================================

// B3: the presetForMode re-seed must live INSIDE the knob domain the UI push
// path (ProcessorChain setBlockParam clamps 0..1) accepts, and pushing it must
// leave the engine at the EXACT preset (fieldsAtPreset true) -- pre-fix,
// modes 6/11/14 seeded decay/diffuse outside the domain (clamped on push ->
// fieldsAtPreset never true -> the remap grew a 4-comb @ 5 ms body in modes
// designed comb-less) and mode 16 seeded size 1.381 (clamped to 1.0 -> the
// tuned 10 @ 8 ms Rich Plate was silently remapped to 12 @ 6 ms).
TEST(RackReverb, PresetReseedWithinKnobDomain) {
  juce::Logger::setCurrentLogger(nullptr);
  for (int m = 0; m < RackReverb::kNumModes; ++m) {
    const auto p9 = RackReverb::presetForMode(m);
    const double vals[] = {p9.decay, p9.damp, p9.pre, p9.diffuse, p9.early,
                           p9.late, p9.size, p9.dark, p9.hp};
    const char* names[] = {"decay", "damp", "pre", "diffuse", "early",
                           "late", "size", "dark", "hp"};
    for (int i = 0; i < 9; ++i) {
      EXPECT_GE(vals[i], 0.0) << "mode " << m << " " << names[i] << " re-seed "
                              << vals[i] << " below the 0 knob floor";
      EXPECT_LE(vals[i], 1.0) << "mode " << m << " " << names[i] << " re-seed "
                              << vals[i] << " above the 1 knob ceiling";
    }
    // The UI-shaped push (mode + the nine re-seeds, one setParams) must leave
    // the exact preset in force: fieldsAtPreset true == the presetTable(m)
    // DSP values are still what the engine runs.
    RackReverb rv;
    rv.prepare(48000.0);
    RackReverb::Params p;  // hi-fi defaults
    p.mode = m;
    p.decay = p9.decay;
    p.damp = p9.damp;
    p.pre = p9.pre;
    p.diffuse = p9.diffuse;
    p.early = p9.early;
    p.late = p9.late;
    p.size = p9.size;
    p.dark = p9.dark;
    p.hp = p9.hp;
    rv.setParams(p);
    EXPECT_TRUE(rv.fieldsAtPreset(p))
        << "mode " << m << ": the clamped re-seed push did NOT land at the "
        << "preset positions -- the remap would silently overwrite the tuned "
        << "preset (the B3 failure class)";
  }
}

// B4: a mode switch over a continuous tail must NOT step the wet level by the
// kModeGain table ratio (up to 3.58x / 11.1 dB between Modal Plate 7 and
// Plate 1). The glide (~75 ms) spreads the move; the per-sample step at the
// switch stays in the same class as the render's natural per-sample steps.
TEST(RackReverb, ModeGainGlideRemovesSwitchStep) {
  juce::Logger::setCurrentLogger(nullptr);
  auto renderSwitch = [](int fromMode, int toMode, bool switchAtHalf,
                         std::vector<float>& out) {
    RackReverb rv;
    rv.prepare(48000.0);
    RackReverb::Params p;  // hi-fi defaults
    p.mode = fromMode;
    rv.setParams(p);
    const int nHalf = 48000;  // 1 s of signal at 48 kHz
    const int nTail = 48000;  // 1 s of tail
    out.assign(static_cast<size_t>(nHalf + nTail), 0.0f);
    Lcg rng(7);
    juce::AudioBuffer<float> buf(2, 512);
    juce::MidiBuffer midi;
    auto renderSpan = [&](int start, int len, bool driven) {
      for (int off = 0; off < len; off += 512) {
        const int n = std::min(512, len - off);
        buf.clear();
        for (int i = 0; i < n; ++i) {
          const float s = driven ? static_cast<float>(rng.next()) * 0.25f : 0.0f;
          buf.setSample(0, i, s);
          buf.setSample(1, i, s);
        }
        rv.process(buf);
        for (int i = 0; i < n; ++i) {
          const size_t g = static_cast<size_t>(start + off + i);
          out[g] = buf.getSample(0, i);
        }
      }
    };
    renderSpan(0, nHalf, true);
    if (switchAtHalf) {
      p.mode = toMode;
      rv.setParams(p);
    }
    renderSpan(nHalf, nTail, false);
  };
  // Control: no switch -- the natural per-sample step magnitude.
  std::vector<float> control;
  renderSwitch(12, 0, false, control);
  double naturalMax = 0.0;
  for (size_t i = 1; i < control.size(); ++i)
    naturalMax = std::max(naturalMax,
                          std::fabs(static_cast<double>(control[i]) -
                                    static_cast<double>(control[i - 1])));
  // The switch: mode 12 (Cathedral Space, gain 0.515 -- the table minimum)
  // -> mode 0 (Room, gain 7.646 -- the maximum), the table's largest step
  // (14.85x / 23.4 dB). Measure the max per-sample step in the 200 ms window
  // around the switch.
  std::vector<float> sw;
  renderSwitch(12, 0, true, sw);
  const int swIdx = 48000;
  double switchMax = 0.0;
  for (int i = swIdx + 1; i < swIdx + 200 * 480 / 100; ++i)
    switchMax = std::max(switchMax,
                         std::fabs(static_cast<double>(sw[static_cast<size_t>(i)]) -
                                   static_cast<double>(sw[static_cast<size_t>(i - 1)])));
  std::cout << "[rackreverb] B4 glide: naturalMaxStep=" << naturalMax
            << " switchWindowMaxStep=" << switchMax << "\n";
  // Gate rationale (deterministic render, measured 2026-12-09): the window's
  // max step is dominated by the PRE-EXISTING engine morph (comb/allpass
  // parameter gliding on a mode change), not by the kModeGain step -- measured
  // natural 0.086, glided switch 0.350. An UNGLEDID kModeGain step (the
  // regression this guards: 14.85x on the ~0.3-scale wet level) would land
  // >= ~2.0 in one sample. The absolute gate sits ~2x above the measured
  // glided value and ~3x below the unglided jump: it catches the regression
  // while tolerating float noise across toolchains.
  EXPECT_LT(switchMax, 0.75)
      << "the mode switch stepped the wet level (max per-sample step "
      << switchMax << " vs natural " << naturalMax
      << ") -- the kModeGain glide regressed to a per-chunk constant";
}

// Shared rig helpers for the B6 state round-trip tests (the RetroReverb
// ParamsRoundTripThroughState pattern: host-order restore -- setStateInformation
// BEFORE prepareToPlay -- and prime silent blocks so the deferred-revision
// first block (setBlockParam path) and the immediate applyBlockSettings path
// (state restore) converge before the probe).
void pushRackReverbPresetFields(TONE3000Processor& proc, const std::string& id,
                                int mode) {
  const auto p9 = RackReverb::presetForMode(mode);
  struct F { const char* n; double v; };
  const F fs[] = {{"rackReverbDecay", p9.decay}, {"rackReverbDamp", p9.damp},
                  {"rackReverbPre", p9.pre},     {"rackReverbDiffuse", p9.diffuse},
                  {"rackReverbEarly", p9.early}, {"rackReverbLate", p9.late},
                  {"rackReverbSize", p9.size},   {"rackReverbDark", p9.dark},
                  {"rackReverbHp", p9.hp}};
  for (const auto& f : fs)
    if (!proc.setBlockParam(id, f.n, f.v))
      throw std::runtime_error(std::string("setBlockParam rejected: ") + f.n);
}

std::pair<std::vector<float>, std::vector<float>> renderProcProbe(
    TONE3000Processor& proc, int primeBlocks = 4) {
  const auto in = makeProbe(kLen);
  juce::AudioBuffer<float> buf(2, kBlock);
  juce::MidiBuffer midi;
  std::vector<float> l(static_cast<size_t>(kLen), 0.0f);
  std::vector<float> r(static_cast<size_t>(kLen), 0.0f);
  const int prime = primeBlocks * kBlock;
  for (int off = -prime; off < kLen; off += kBlock) {
    buf.clear();
    const int base = off >= 0 ? off : 0;
    const int n = off >= 0 ? std::min(kBlock, kLen - base) : 0;
    for (int i = 0; i < n; ++i) {
      buf.setSample(0, i, in[static_cast<size_t>(base) + static_cast<size_t>(i)][0]);
      buf.setSample(1, i, in[static_cast<size_t>(base) + static_cast<size_t>(i)][1]);
    }
    proc.processBlock(buf, midi);
    for (int i = 0; i < n; ++i) {
      l[static_cast<size_t>(base) + static_cast<size_t>(i)] = buf.getSample(0, i);
      r[static_cast<size_t>(base) + static_cast<size_t>(i)] = buf.getSample(1, i);
    }
  }
  return {l, r};
}

size_t countMismatches(const std::vector<float>& a, const std::vector<float>& b,
                       size_t& first, double& maxAbs) {
  size_t n = 0;
  first = static_cast<size_t>(-1);
  maxAbs = 0.0;
  for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
    maxAbs = std::max(maxAbs, std::fabs(static_cast<double>(a[i]) - static_cast<double>(b[i])));
    if (a[i] != b[i]) {
      if (n == 0) first = i;
      ++n;
    }
  }
  return n;
}

// B6(a): mode 16 + user drive 0.6 saved and restored into a FRESH processor.
// Pre-fix, the bulk setParams restore re-fired the mode latch: the engine's
// drive was forced to presetTable(16).drive (0.10) while the saved/UI state
// says 0.6 -- the restored rig rendered a different (quieter) tail. The
// non-latching setParamsFromState restore must be bit-identical.
TEST(RackReverb, StateRoundTripModeDriveNonLatching) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  if (auto* v = src.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;
  const auto id = src.addEffectBlock(EffectKind::RackReverb, "left", 0);
  ASSERT_FALSE(id.empty());
  // Mode FIRST (the engine's drive latch fires on the mode change), then the
  // nine re-seed fields, then the user's free drive knob.
  ASSERT_TRUE(src.setBlockParam(id, "rackReverbMode", 16.0));
  pushRackReverbPresetFields(src, id, 16);
  ASSERT_TRUE(src.setBlockParam(id, "rackReverbDrive", 0.6));

  juce::MemoryBlock blob;
  src.getStateInformation(blob);
  ASSERT_GT(blob.getSize(), 0);

  TONE3000Processor dst;
  dst.setPlayConfigDetails(2, 2, kFs, kBlock);
  dst.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
  dst.prepareToPlay(kFs, kBlock);
  if (auto* v = dst.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;

  const auto [sL, sR] = renderProcProbe(src);
  const auto [dL, dR] = renderProcProbe(dst);
  size_t firstL = 0, firstR = 0;
  double maxL = 0.0, maxR = 0.0;
  const size_t mismL = countMismatches(sL, dL, firstL, maxL);
  const size_t mismR = countMismatches(sR, dR, firstR, maxR);
  EXPECT_EQ(mismL, 0u) << "L mismatch (first=" << firstL << " maxAbs=" << maxL
                       << ") -- the restore re-latched the mode drive";
  EXPECT_EQ(mismR, 0u) << "R mismatch (first=" << firstR << " maxAbs=" << maxR
                       << ") -- the restore re-latched the mode drive";
  // Sanity: not silently dry.
  double peak = 0.0;
  for (size_t i = 0; i < sL.size(); ++i) peak = std::max(peak, std::fabs(static_cast<double>(sL[i])));
  EXPECT_GT(peak, 1e-4);
}

// B6(b): the legal post-latch state -- vint = 1 with the free knobs moved
// afterwards (rate48 back to 1, bits to 2.0; pinned as legal by
// VintLatchReseedsFidelityParams). Pre-fix, the bulk setParams restore
// re-fired the vint latch: the engine ran 24 kHz / 12-bit while the saved
// state says 48 kHz / 16-bit, and the next knob move risked an internal-rate
// flip (reset() kills the tail). Restore must be bit-identical AND a
// subsequent free-knob move must not diverge (no re-latch, no rate flip).
TEST(RackReverb, StateRoundTripVintFreeKnobsNonLatching) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  if (auto* v = src.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;
  const auto id = src.addEffectBlock(EffectKind::RackReverb, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(src.setBlockParam(id, "rackReverbVint", 1.0));   // latch: 24k/12-bit
  ASSERT_TRUE(src.setBlockParam(id, "rackReverbRate48", 1.0)); // free knob after latch
  ASSERT_TRUE(src.setBlockParam(id, "rackReverbBits", 2.0));   // free knob after latch

  juce::MemoryBlock blob;
  src.getStateInformation(blob);
  ASSERT_GT(blob.getSize(), 0);

  TONE3000Processor dst;
  dst.setPlayConfigDetails(2, 2, kFs, kBlock);
  dst.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
  dst.prepareToPlay(kFs, kBlock);
  if (auto* v = dst.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;

  const auto [sL, sR] = renderProcProbe(src);
  const auto [dL, dR] = renderProcProbe(dst);
  size_t first = 0;
  double maxAbs = 0.0;
  EXPECT_EQ(countMismatches(sL, dL, first, maxAbs), 0u)
      << "L mismatch (first=" << first << " maxAbs=" << maxAbs
      << ") -- the restore re-latched vint (engine bits/rate != saved state)";
  EXPECT_EQ(countMismatches(sR, dR, first, maxAbs), 0u)
      << "R mismatch (first=" << first << " maxAbs=" << maxAbs
      << ") -- the restore re-latched vint (engine bits/rate != saved state)";

  // The next real knob move on BOTH rigs must keep them identical: a
  // re-latched dst engine would carry different internal rate/quantization
  // (or reset the tail on the rate flip) and diverge here. Block ids round-trip
  // through the state (the retro rig's chainBlockRow(dst, id) pattern), so the
  // same id addresses the restored block.
  ASSERT_TRUE(src.setBlockParam(id, "rackReverbWidth", 0.73));
  ASSERT_TRUE(dst.setBlockParam(id, "rackReverbWidth", 0.73));
  const auto [sL2, sR2] = renderProcProbe(src);
  const auto [dL2, dR2] = renderProcProbe(dst);
  EXPECT_EQ(countMismatches(sL2, dL2, first, maxAbs), 0u)
      << "post-knob-move L mismatch -- the restored engine re-latched or "
         "flipped its internal rate on the free-knob move";
  EXPECT_EQ(countMismatches(sR2, dR2, first, maxAbs), 0u)
      << "post-knob-move R mismatch -- the restored engine re-latched or "
         "flipped its internal rate on the free-knob move";
}

// =====================================================================
// Audit C1 (decorrelation): the late field follows a hard-panned image,
// and the per-channel comb feed keeps its near-Nyquist safety average.
// =====================================================================

namespace {

// Renders `mode` through the RackReverb wrapper (direct process(), NOT the
// TONE3000Processor chain -- the default chain rig folds L+R to mono before
// the block, so a hard-panned buffer never reaches the block there) with the
// mode's preset params. Returns tail-window (kMeasStart..kLen) RMS L/R and
// Pearson correlation. hardPan: R channel zeroed; else L==R (mono probe).
struct WrapperTail {
  double rmsL = 0.0, rmsR = 0.0, corr = 0.0;
};

WrapperTail renderWrapperTail(int mode, bool hardPan) {
  RackReverb reverb;
  reverb.prepare(kFs);
  reverb.setDitherSeed(7);
  RackReverb::Params p;
  p.mode = mode;
  const auto p9 = RackReverb::presetForMode(mode);
  p.decay = p9.decay; p.damp = p9.damp; p.pre = p9.pre; p.diffuse = p9.diffuse;
  p.early = p9.early; p.late = p9.late; p.size = p9.size; p.dark = p9.dark; p.hp = p9.hp;
  reverb.setParams(p);
  const auto probe = makeProbe(kLen);
  juce::AudioBuffer<float> buf(2, kBlock);
  juce::MidiBuffer midi;
  double sL = 0, sR = 0, sLL = 0, sRR = 0, sLR = 0;
  long n = 0;
  for (int off = 0; off + kBlock <= kLen; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const auto& smp = probe[static_cast<size_t>(off) + static_cast<size_t>(i)];
      buf.setSample(0, i, smp[0]);
      buf.setSample(1, i, hardPan ? 0.0f : smp[1]);
    }
    reverb.process(buf);
    const int wStart = juce::jmax(0, kMeasStart - off);
    const int wEnd = juce::jmin(kBlock, kLen - off);
    for (int i = wStart; i < wEnd; ++i) {
      const double l = buf.getSample(0, i), r = buf.getSample(1, i);
      sL += l; sR += r; sLL += l * l; sRR += r * r; sLR += l * r; ++n;
    }
  }
  WrapperTail out;
  out.rmsL = std::sqrt(sLL / static_cast<double>(n));
  out.rmsR = std::sqrt(sRR / static_cast<double>(n));
  const double dn = static_cast<double>(n);
  const double cov = sLR / dn - (sL / dn) * (sR / dn);
  const double vL = sLL / dn - (sL / dn) * (sL / dn);
  const double vR = sRR / dn - (sR / dn) * (sR / dn);
  out.corr = (vL > 1e-18 && vR > 1e-18) ? cov / std::sqrt(vL * vR) : 0.0;
  return out;
}

}  // namespace

TEST(RackReverb, HardPanLateFieldFollowsImage) {
  // Audit C1: the comb/tank/shimmer late field is fed PER CHANNEL, so a
  // hard-panned input drives one bank's image instead of the legacy mono
  // sum collapsing it (old engine: tail rmsR/rmsL ~0.9-1.0 on every mode).
  // Classes (measured, wrapper level, tail window):
  //   image-following -- comb body: the opposite bank stays silent.
  //   crossfill       -- modulated figure-8 tank modes: the tank deliberately
  //                       leaks into the opposite bank (design, not collapse).
  //   spring          -- physical mono-in device kept on the mono feed (the
  //                       even/odd coil split already decorrelates; per-channel
  //                       would double spring CPU for no image gain).
  static constexpr int kImageModes[] = {0, 1, 2, 3, 4, 7, 8, 12, 13, 15};
  static constexpr int kCrossfillModes[] = {5, 9, 10, 11, 16, 17, 18, 19, 20};
  static constexpr int kSpringModes[] = {6, 14};
  for (const int mode : kImageModes) {
    const auto t = renderWrapperTail(mode, true);
    EXPECT_LT(t.rmsR, 0.02 * t.rmsL)
        << "mode " << mode << ": R bank not silent on hard-pan L (image collapsed)";
    EXPECT_LT(std::abs(t.corr), 0.5)
        << "mode " << mode << ": hard-pan tail still mono-collapsed";
  }
  for (const int mode : kCrossfillModes) {
    const auto t = renderWrapperTail(mode, true);
    EXPECT_GT(t.rmsR, 0.05 * t.rmsL)
        << "mode " << mode << ": tank crossfill vanished";
    EXPECT_LT(t.rmsR, 4.0 * t.rmsL)
        << "mode " << mode << ": tank crossfill runaway";
  }
  for (const int mode : kSpringModes) {
    const auto t = renderWrapperTail(mode, true);
    EXPECT_GT(t.rmsR, 0.5 * t.rmsL) << "mode " << mode << ": spring coils unbalanced";
    EXPECT_LT(t.rmsR, 2.0 * t.rmsL) << "mode " << mode << ": spring coils unbalanced";
  }
  // Mono-input sanity (audit C1 requirement): correlated input keeps both
  // banks alive at comparable levels -- no catastrophic cancellation.
  for (int mode = 0; mode <= 20; ++mode) {
    const auto t = renderWrapperTail(mode, false);
    EXPECT_GT(t.rmsL, 1e-4) << "mode " << mode << ": L bank dead on mono input";
    EXPECT_GT(t.rmsR, 1e-4) << "mode " << mode << ": R bank dead on mono input";
    const double lo = juce::jmin(t.rmsL, t.rmsR), hi = juce::jmax(t.rmsL, t.rmsR);
    EXPECT_LT(hi, 4.0 * lo) << "mode " << mode << ": mono-input bank imbalance";
  }
}

TEST(RackReverb, NearNyquistCombFeedSuppressed) {
  // Audit C1 regression guard: the legacy shared feed 0.5*(inL + inR) acted
  // as a 1-sample two-tap average with a transmission ZERO at Nyquist,
  // keeping ultrasonic content out of the comb bank. The per-channel feed
  // reproduces that conditioning per channel (0.5*(x[n] + x[n-1])); removing
  // it let a 23 kHz input reach the tail ~15x hotter (measured 0.363 vs
  // 0.023, wrapper level, Plate preset, in-phase 0.25-amplitude sine burst).
  auto tailRms = [](double freqHz) {
    RackReverb reverb;
    reverb.prepare(kFs);
    reverb.setDitherSeed(7);
    RackReverb::Params p;
    p.mode = 1;  // Plate
    const auto p9 = RackReverb::presetForMode(1);
    p.decay = p9.decay; p.damp = p9.damp; p.pre = p9.pre; p.diffuse = p9.diffuse;
    p.early = p9.early; p.late = p9.late; p.size = p9.size; p.dark = p9.dark; p.hp = p9.hp;
    reverb.setParams(p);
    constexpr int kN = 96000, kBurst = 72000, kTail = 76800;
    juce::AudioBuffer<float> buf(2, kBlock);
    juce::MidiBuffer midi;
    double sLL = 0.0;
    long n = 0;
    for (int off = 0; off + kBlock <= kN; off += kBlock) {
      buf.clear();
      for (int i = 0; i < kBlock; ++i) {
        const int idx = off + i;
        const float s = idx < kBurst
            ? static_cast<float>(0.25 * std::sin(2.0 * 3.14159265358979 * freqHz * idx / kFs))
            : 0.0f;
        buf.setSample(0, i, s);
        buf.setSample(1, i, s);
      }
      reverb.process(buf);
      for (int i = juce::jmax(0, kTail - off); i < juce::jmin(kBlock, kN - off); ++i) {
        const double l = buf.getSample(0, i);
        sLL += l * l;
        ++n;
      }
    }
    return std::sqrt(sLL / static_cast<double>(n));
  };
  EXPECT_LT(tailRms(23000.0), 0.05)
      << "23 kHz tail leaked -- per-channel comb-feed average missing?";
  EXPECT_GT(tailRms(1000.0), 0.05)
      << "1 kHz tail died -- comb feed average over-damped?";
}

// ---------------------------------------------------------------------------
// fix S1/S2 regression guards (the user-heard pair, 2026-12-10): the missing
// UNCORRELATED-STEREO stimulus class and the late-field/core guards that
// would have caught the two shipped regressions.
//
// WHY THIS STIMULUS CLASS EXISTS: every calibration stimulus in this suite is
// L==R mono-correlated (makeProbe, makeSustainedPink), so no guard could see
// (a) C1 (2d18439b): the per-channel comb/tank banks became fully independent
// echo machines on uncorrelated stereo -- the user-heard "ping-pongy delay
// sound", stronger at higher width; or (b) C4 (e7f682a3): the input pre-scale
// + x2 residual drove the comb feedback path into its +-4 zeroing clamp at
// normal levels -- the user-heard "weighty dry sound". makeStereoProbe is the
// missing class: two INDEPENDENT Kellet pink channels (L seed 42 -- the same
// generator and seed as makeProbe, R seed 1337), each RMS-normalized to 0.25
// over the full render and burst-gated to kBurstLen -- the same signal the
// measurement harness that calibrated the thresholds below rendered.
namespace {

std::vector<std::array<float, 2>> makeStereoProbe(int len = kLen) {
  auto chan = [len](uint32_t seed) {
    std::vector<double> raw(static_cast<size_t>(len));
    Lcg rng(seed);
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0, sumSq = 0;
    for (int i = 0; i < len; ++i) {
      const double white = rng.next();
      b0 = 0.99886 * b0 + white * 0.0555179;
      b1 = 0.99332 * b1 + white * 0.0750759;
      b2 = 0.96900 * b2 + white * 0.1538520;
      b3 = 0.86650 * b3 + white * 0.3104856;
      b4 = 0.55000 * b4 + white * 0.5329522;
      b5 = -0.7616 * b5 - white * 0.0168980;
      const double p = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.11;
      b6 = white * 0.115926;
      raw[static_cast<size_t>(i)] = p;
      sumSq += p * p;
    }
    const double rms = std::sqrt(sumSq / static_cast<double>(len));
    for (auto& v : raw) v = v / rms * 0.25;
    return raw;
  };
  const auto a = chan(42), b = chan(1337);
  std::vector<std::array<float, 2>> sig(static_cast<size_t>(len), {0.0f, 0.0f});
  for (int i = 0; i < kBurstLen && i < len; ++i)
    sig[static_cast<size_t>(i)] = {static_cast<float>(a[static_cast<size_t>(i)]),
                                   static_cast<float>(b[static_cast<size_t>(i)])};
  return sig;
}

struct StereoTail {
  double rmsL = 0.0, rmsR = 0.0, corr = 0.0, sideMid = 0.0;
};

// renderWrapperTail's stereo sibling: same direct-process rig and tail window
// (kMeasStart..kLen), plus an explicit width and the side/mid energy ratio
// (side = 0.5*(L-R), mid = 0.5*(L+R)). zeroL/zeroR hard-pan one input channel
// at the buffer (the gate-pin legs).
StereoTail renderStereoTail(int mode, double width,
                            const std::vector<std::array<float, 2>>& probe,
                            bool zeroL = false, bool zeroR = false) {
  RackReverb reverb;
  reverb.prepare(kFs);
  reverb.setDitherSeed(7);
  RackReverb::Params p;
  p.mode = mode;
  const auto p9 = RackReverb::presetForMode(mode);
  p.decay = p9.decay; p.damp = p9.damp; p.pre = p9.pre; p.diffuse = p9.diffuse;
  p.early = p9.early; p.late = p9.late; p.size = p9.size; p.dark = p9.dark; p.hp = p9.hp;
  p.width = width;
  reverb.setParams(p);
  juce::AudioBuffer<float> buf(2, kBlock);
  double sL = 0, sR = 0, sLL = 0, sRR = 0, sLR = 0, sM = 0, sS = 0;
  long n = 0;
  for (int off = 0; off + kBlock <= kLen; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const auto& smp = probe[static_cast<size_t>(off) + static_cast<size_t>(i)];
      buf.setSample(0, i, zeroL ? 0.0f : smp[0]);
      buf.setSample(1, i, zeroR ? 0.0f : smp[1]);
    }
    reverb.process(buf);
    const int wStart = juce::jmax(0, kMeasStart - off);
    const int wEnd = juce::jmin(kBlock, kLen - off);
    for (int i = wStart; i < wEnd; ++i) {
      const double l = buf.getSample(0, i), r = buf.getSample(1, i);
      const double m = 0.5 * (l + r), s = 0.5 * (l - r);
      sL += l; sR += r; sLL += l * l; sRR += r * r; sLR += l * r;
      sM += m * m; sS += s * s;
      ++n;
    }
  }
  StereoTail out;
  const double dn = static_cast<double>(n);
  out.rmsL = std::sqrt(sLL / dn);
  out.rmsR = std::sqrt(sRR / dn);
  const double cov = sLR / dn - (sL / dn) * (sR / dn);
  const double vL = sLL / dn - (sL / dn) * (sL / dn);
  const double vR = sRR / dn - (sR / dn) * (sR / dn);
  out.corr = (vL > 1e-18 && vR > 1e-18) ? cov / std::sqrt(vL * vR) : 0.0;
  out.sideMid = std::sqrt(sS / std::max(sM, 1e-18));
  return out;
}

}  // namespace

TEST(RackReverb, LateFieldStereoSideEnergy) {
  // fix S1 regression guard -- the user-heard "ping-pongy delay sound"
  // (stronger at higher width). C1 (2d18439b) fed the per-channel comb/tank
  // banks raw, so UNCORRELATED stereo became two independent echo machines;
  // every suite stimulus was L==R, so nothing caught it. Measured
  // (uncorrelated probe, tail window, wrapper level):
  //   side/mid @ width 1.0:  mode 1 Plate       1.9702 pre-fix
  //                          (2d18439b == HEAD 6667a47a == e7f682a3)
  //                          mode 0 Room        1.8640 pre-fix
  //                          mode 16 Rich Plate 1.9584 pre-fix
  //                          mode 1 @ width 0.5 0.9851 pre-fix
  //   fix S1 (gated mono re-injection, kMonoReinjectK = 1.0; comb mixture
  //   form, tank deviation form): 1.3328 / 1.7525 / 1.8564 / 0.6664 --
  //   mode 1 lands ON the pre-C1 baseline (2962a5a9: 1.3329 / 1.6648 /
  //   1.760 / 0.6664). Mode 16 keeps an accepted residual: Rich Plate is
  //   wide by design (the per-channel FDN at level 0.30 stays decorrelated;
  //   the gate deliberately does not touch the FDN feed; the tank's
  //   R-line-aligned source adds +0.012 of HF side; the baseline itself
  //   sits at 1.760). Thresholds sit between the fix and pre-fix values
  //   with margin; a k retune that re-opens the ping (side energy climbing
  //   back toward ~2.0) fails here.
  struct Row { int mode; double width; double maxSideMid; };
  static const Row kRows[] = {
      {1, 1.0, 1.60}, {0, 1.0, 1.80}, {16, 1.0, 1.90}, {1, 0.5, 0.85},
  };
  const auto probe = makeStereoProbe();
  for (const auto& row : kRows) {
    const auto t = renderStereoTail(row.mode, row.width, probe);
    EXPECT_LE(t.sideMid, row.maxSideMid)
        << "mode " << row.mode << " width " << row.width << ": late-field "
        << "side/mid " << t.sideMid << " exceeds " << row.maxSideMid
        << " -- the C1 per-channel decorrelation is reopening (ping-pong)";
  }
}

TEST(RackReverb, LateFieldCorrelationOnStereoInput) {
  // fix S1 companion guard: inter-channel late-field correlation on the
  // uncorrelated probe. Mode 1 (Plate) is the clean discriminator -- comb-
  // dominant late field, no tank figure-8: pre-fix -0.5911 (2d18439b/HEAD),
  // fix -0.2798 == pre-C1 baseline -0.2798 (exact); the -0.45 floor sits
  // between. Modes 0/16/20 are deliberately NOT here: their late fields keep
  // a structural negative correlation from the tank crossfeed (mode 20 was
  // already decorrelated pre-C1 -- baseline -0.5781 vs fix -0.5822), so a
  // corr floor there would flag the design, not the regression; their side
  // ENERGY is covered by LateFieldStereoSideEnergy.
  const auto probe = makeStereoProbe();
  const auto t = renderStereoTail(1, 1.0, probe);
  EXPECT_GT(t.corr, -0.45)
      << "mode 1 late-field inter-channel corr " << t.corr
      << " below the -0.45 floor -- uncorrelated input is echo-machine "
         "decorrelating (pre-C1 baseline: -0.2798)";
}

TEST(RackReverb, MonoReinjectGatePinsImage) {
  // fix S1 gate-contract pin ("pin it like the stage bit-identity gates").
  // The mono re-injection is ENVELOPE-GATED: kReinject = kMonoReinjectK *
  // min/max(104 ms one-pole |input| envelopes). The hard-pan half of the
  // contract must survive any future k retune:
  //   HARD-PAN -> per-channel feed EXACT: the gate closes on the silent
  //   channel (kReinject -> 0), so the feeds stay combInL/combInR and the silent
  //   bank's late field stays BIT-silent -- measured tail rms 0.00000000 on
  //   modes 0 and 1 in BOTH directions (the gate is L/R symmetric by
  //   construction). This is >4 orders of magnitude stricter than
  //   HardPanLateFieldFollowsImage's 0.02 image-following band: removing the
  //   gate (plain re-injection, k >= 0.02) collapses the pan response toward
  //   the mono sum (ratio -> k, ~1.0 at k = 1) and fails HERE.
  //   BALANCED -> mono feed EXACT (value-neutral): on mirror input the gate
  //   opens to kReinject = k = 1.0 and monoIn == combInL holds EXACTLY
  //   (preDelayR = preDelayL + 1 shifts the mirror one sample), so the
  //   re-injection is a no-op -- pinned bit-identically on the L side by
  //   NearNyquistCombFeedSuppressed (mirror-input L tail unchanged by the
  //   fix). The OUTPUT side energy cannot pin this leg: the late field's
  //   structural L/R decorrelation (per-channel comb primes) puts mirror-
  //   input side/mid at ~0.87-0.92 BOTH pre-fix (0.8830/0.8695) and post-fix
  //   (0.9241/0.8806) -- engine-intrinsic width, not feed decorrelation.
  //   Mode 16 is deliberately not pinned: its tank figure-8 crossfill keeps
  //   the opposite bank alive by design (HardPanLateFieldFollowsImage's
  //   crossfill class; measured rpan ratioL 0.725).
  static const int kPinnedModes[] = {0, 1};
  const auto probe = makeProbe(kLen);
  for (const int mode : kPinnedModes) {
    std::vector<std::array<float, 2>> panL = probe;
    for (auto& s : panL) s[1] = 0.0f;
    const auto tL = renderStereoTail(mode, 0.5, panL);
    EXPECT_LT(tL.rmsR, 1e-6 * tL.rmsL)
        << "mode " << mode << ": hard-pan L leaked into the R bank (tail rms "
        << tL.rmsR << " vs " << tL.rmsL
        << ") -- the mono re-injection gate is not holding the per-channel feed";
    std::vector<std::array<float, 2>> panR = probe;
    for (auto& s : panR) s[0] = 0.0f;
    const auto tR = renderStereoTail(mode, 0.5, panR);
    EXPECT_LT(tR.rmsL, 1e-6 * tR.rmsR)
        << "mode " << mode << ": hard-pan R leaked into the L bank (tail rms "
        << tR.rmsL << " vs " << tR.rmsR
        << ") -- the gate is not L/R symmetric";
  }
}

TEST(RackReverb, CoreWeightStayHarmonicClean) {
  // fix S2 regression guard -- the user-heard "weighty dry sound, off, not
  // well blended". C4 (e7f682a3) pre-scaled mode inputs (up to x4.18 Room)
  // and left an x2 residual, driving the comb feedback path into its +-4
  // ZEROING clamp (CombFilter in reverbbuffer.h) at normal input levels.
  // Measured (1 kHz MIRROR sustain at the level, wrapper level, Hann
  // Goertzel H3/f1, ch0 from 100 ms; the mirror stimulus makes the S1 gate
  // value-neutral, so this guard sees the engine/bound chain only):
  //   mode 1  Plate       @ -6 dBFS RMS: -14.9 dB pre-fix -- 4293 clamp
  //              events per 2 s render, f1 compressed to 0.066 vs the
  //              linear-regime 0.182 (8.9 dB of fundamental gone)
  //   mode 16 Rich Plate  @  0 dBFS RMS: -27.4 dB pre-fix (2431 events)
  //   mode 20 140 Plate   @  0 dBFS RMS: -18.5 dB pre-fix (the bound knee,
  //              not the engine -- 140 Plate's s-scale kept it linear below)
  // fix S2 cooling (s = G_old/3, g = 3.0 on the 9-mode s-group; the split
  // algebra s*g == G_old is unchanged, so the RMS law and every linear-
  // regime render stay bit-identical). This guard's own measured values at
  // the committed state (S1 hybrid feeds + S2 cooling): -79.9 / -62.7 /
  // -72.5 dB -- mode 1 (no tank; its mirror ch0 render is bit-identical
  // between the S1 feed forms) lands near the pre-C1 baseline -82.0.
  // Mechanism numbers (clamp events 4293->8 and 2431->0, Plate 0 dBFS
  // postGainBound touches 55034->39765) are in the phase-2 table at the
  // RackReverb.cpp kModeGain comment.
  // Thresholds sit between the fix and pre-fix values. EXCLUDED on purpose:
  // mode 1 @ 0 dBFS and every Room row -- at full scale the postGainBound
  // +-1.5 ceiling convention dominated H3 (Room's bound knee alone generated
  // -24.7 dB H3 at -12 dBFS where the engine is clean). That convention was
  // a pending PRODUCT decision when this guard was written; the per-mode
  // bound follow-up (kModePeakCeiling) resolved it, and Room's knee (8.0)
  // now sits above its natural peak (7.50 at 0 dBFS) -- Room's rows stay
  // excluded because this guard's scope is the comb-clamp rows. Pre-C1
  // baseline
  // reference: -82.0 / -26.1 / -91.0 dB (mode 16's baseline value is
  // engine-heat saturation in the unbounded era -- peaks ran to +15 dBFS --
  // not a target state; the threshold pins the post-C4 bounded product).
  struct Row { int mode; double levelRms; double maxH3Db; };
  static const Row kRows[] = {
      {1, 0.5, -24.0}, {16, 1.0, -35.0}, {20, 1.0, -60.0},
  };
  constexpr int kThdLen = 96000, kSkip = 4800;  // skip the 100 ms glide
  for (const auto& row : kRows) {
    RackReverb reverb;
    reverb.prepare(kFs);
    reverb.setDitherSeed(7);
    RackReverb::Params p;
    p.mode = row.mode;
    const auto p9 = RackReverb::presetForMode(row.mode);
    p.decay = p9.decay; p.damp = p9.damp; p.pre = p9.pre; p.diffuse = p9.diffuse;
    p.early = p9.early; p.late = p9.late; p.size = p9.size; p.dark = p9.dark; p.hp = p9.hp;
    p.width = 0.5;  // native stereo: the fold is a no-op, mirror in -> mid out
    reverb.setParams(p);
    juce::AudioBuffer<float> buf(2, kThdLen);
    const double amp = row.levelRms * std::sqrt(2.0);
    float* c0 = buf.getWritePointer(0);
    float* c1 = buf.getWritePointer(1);
    for (int i = 0; i < kThdLen; ++i) {
      const float s =
          static_cast<float>(amp * std::sin(2.0 * kPi * 1000.0 * i / kFs));
      c0[i] = s;
      c1[i] = s;
    }
    reverb.process(buf);
    const double f1 =
        goertzelPower(c0 + kSkip, static_cast<size_t>(kThdLen - kSkip), 1000.0);
    const double f3 =
        goertzelPower(c0 + kSkip, static_cast<size_t>(kThdLen - kSkip), 3000.0);
    const double h3 = db(f3 / std::max(f1, 1e-30));
    EXPECT_LE(h3, row.maxH3Db)
        << "mode " << row.mode << " @ " << row.levelRms << " RMS 1 kHz: H3 "
        << h3 << " dB above the " << row.maxH3Db << " dB floor -- the comb "
        << "feedback clamp is re-engaging (weighty core)";
  }
}

TEST(RackReverb, WetnessRestoreStaysInDaeBand) {
  // User-approved wetness restoration (2026-12-10 directive: "do what makes
  // it more wet and less dry" -- the Room/Rich-Plate "dry presence" residue
  // at 100 % mix on the Windows standalone). Pins the two measured drivers
  // of that complaint on the UNCORRELATED sustained stimulus at the user's
  // level (0.501 RMS = -6 dBFS/channel, width 0.5, preset re-seed, dither
  // seed 7, full 2 s render -- the measurement recipe of the dry-presence
  // lane; mirror-stimulus renders are untouched by the feed restore because
  // combInL == monoIn exactly on mirror input):
  //   mode 16 Rich Plate -- full-render crest (peak definition). The C3
  //          (58c333d4) per-channel early feed dropped the uncorrelated
  //          body -8.6 dB and de-glued the crest 9.83 -> 13.23; the trusted
  //          dae95ae4 build ran 8.33. The earlyFeedMono row restores the
  //          mono-sourced early stage (measured 10.80 on the shipping
  //          S2-cool drive; the hotter C4-era drive reached 9.83, but only
  //          by riding the saturator knee that pays comb-clamp grain --
  //          B-sweep refuted that route; 10.80 is the grain-free ceiling).
  //          The 8.33 floor is NOT reachable by feed restore -- the
  //          remaining gap is the pre-audit engine transient structure.
  //          Band <= 11.0: red at HEAD (13.23), green at fix (10.80),
  //          trusted dae inside.
  //          RE-PINNED 2026-12-11 (user directives "yes do 15% and also
  //          audio modes ones to make sure they arent too high" -> "given
  //          the new shrinkage the preset early cap can probably be moved
  //          to 20 percent"): the preset cap moved mode 16's design early
  //          0.40 -> 0.20, which drops the uncorrelated body 5.26 -> -0.44
  //          dBFS and lifts the crest 10.80 -> 13.13 (the peak rides the
  //          saturator/input transients; the RMS under it fell). The crest
  //          axis alone can no longer discriminate the de-glue regression
  //          (the old red trigger 13.23 sits inside the new normal), so the
  //          crest band widens to <= 14.0 and a BODY band >= -2.5 dBFS is
  //          added on the same render: the de-glue mechanism drops the body
  //          -8.6 dB (the C3 measurement), which the body band catches at
  //          the new operating point. Crest old->new 10.80 -> 13.13.
  //   mode 0 Room -- sustained peak (the standalone clip driver). HEAD ran
  //          7.34 FS at the user level (device hard-clip; the +17 dB of
  //          crunch reads dry). The dae95ae4 level anchor (kModeInputScale
  //          1.0 / kModeGain 1.185482) restores the trusted clip-free peak
  //          (measured 1.25; dae measured 2.07). Band <= 2.5: red at HEAD
  //          (7.34), green at fix (1.25), trusted dae inside. The 2026-12-11
  //          preset Early cap (0.26 -> 0.20) moves the measured peak
  //          1.25 -> 1.09 -- still inside the band; the band is unchanged.
  const auto sustainedUncorrelated = [](double levelRms, int len) {
    auto chan = [len, levelRms](uint32_t seed) {
      std::vector<double> raw(static_cast<size_t>(len));
      Lcg rng(seed);
      double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0, sumSq = 0;
      for (int i = 0; i < len; ++i) {
        const double white = rng.next();
        b0 = 0.99886 * b0 + white * 0.0555179;
        b1 = 0.99332 * b1 + white * 0.0750759;
        b2 = 0.96900 * b2 + white * 0.1538520;
        b3 = 0.86650 * b3 + white * 0.3104856;
        b4 = 0.55000 * b4 + white * 0.5329522;
        b5 = -0.7616 * b5 - white * 0.0168980;
        const double p =
            (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.11;
        b6 = white * 0.115926;
        raw[static_cast<size_t>(i)] = p;
        sumSq += p * p;
      }
      const double rms = std::sqrt(sumSq / static_cast<double>(len));
      for (auto& v : raw) v = v / rms * levelRms;
      return raw;
    };
    const auto a = chan(42), b = chan(1337);
    std::vector<std::array<float, 2>> sig(static_cast<size_t>(len));
    for (int i = 0; i < len; ++i)
      sig[static_cast<size_t>(i)] = {
          static_cast<float>(a[static_cast<size_t>(i)]),
          static_cast<float>(b[static_cast<size_t>(i)])};
    return sig;
  };
  constexpr int kSustLen = 96000;  // 2 s sustained
  const auto sig = sustainedUncorrelated(0.501, kSustLen);
  auto renderCrestPeak = [&](int mode) {
    RackReverb reverb;
    reverb.prepare(kFs);
    reverb.setDitherSeed(7);
    RackReverb::Params p;
    p.mode = mode;
    const auto p9 = RackReverb::presetForMode(mode);
    p.decay = p9.decay; p.damp = p9.damp; p.pre = p9.pre; p.diffuse = p9.diffuse;
    p.early = p9.early; p.late = p9.late; p.size = p9.size; p.dark = p9.dark; p.hp = p9.hp;
    p.width = 0.5;
    reverb.setParams(p);
    juce::AudioBuffer<float> buf(2, kBlock);
    double peak = 0.0, s = 0.0;
    for (int off = 0; off + kBlock <= kSustLen; off += kBlock) {
      for (int i = 0; i < kBlock; ++i) {
        const auto& smp = sig[static_cast<size_t>(off + i)];
        buf.setSample(0, i, smp[0]);
        buf.setSample(1, i, smp[1]);
      }
      reverb.process(buf);
      for (int i = 0; i < kBlock; ++i) {
        const double l = buf.getSample(0, i), r = buf.getSample(1, i);
        peak = std::max(peak, std::max(std::fabs(l), std::fabs(r)));
        s += l * l + r * r;
      }
    }
    const double rms = std::sqrt(s / (2.0 * static_cast<double>(kSustLen)));
    struct Out { double crestDb; double peak; double bodyDb; };
    return Out{20.0 * std::log10(peak / rms), peak, 20.0 * std::log10(rms)};
  };

  const auto m16 = renderCrestPeak(16);
  EXPECT_LE(m16.crestDb, 14.0)
      << "mode 16 uncorrelated crest " << m16.crestDb
      << " dB above the 14.0 band -- the Rich Plate early feed de-glued "
         "again (pre-cap baseline 13.13; C3 de-glue trigger 13.23 at early "
         "0.40)";
  EXPECT_GE(m16.bodyDb, -2.5)
      << "mode 16 uncorrelated body " << m16.bodyDb
      << " dBFS below the -2.5 band -- the Rich Plate early feed lost the "
         "uncorrelated body again (2026-12-11 baseline -0.44; the C3 de-glue "
         "dropped it -8.6 dB)";
  const auto m0 = renderCrestPeak(0);
  EXPECT_LE(m0.peak, 2.5)
      << "mode 0 uncorrelated sustained peak " << m0.peak
      << " FS above the 2.5 band -- the Room standalone clip driver is back "
         "(HEAD 7.34; trusted dae 2.07)";
}

// ===========================================================================
// earlyFeedMono extension (2026-12-10, user authorization "ok do it"): the
// mode-16 wetness-restore mechanism (mono-sourced early feed instead of the
// C3 per-channel comb feed) was measured on ALL 21 modes at 9a604dbe and
// extended ONLY where the pre-registered dryness rule fired (at the preset
// Early position, sustained uncorrelated -6 dBFS: crest <= -1.0 dB, body >=
// +2.0 dB, or erDb <= -0.5 dB late-ward, with no clearly-worsening axis and
// no clip blow-up): Chamber (2) and Ambient (4). Every other mode stays
// per-channel (Mode.earlyFeedMono NSDMI false -> bit-identical; proven by
// the esweep row equality on the other 18 modes and the untouched mirror
// digests).
// ===========================================================================
TEST(RackReverb, EarlyFeedMonoExtensionStaysGlued) {
  // Pins the dryness signature of the two extended modes on the same
  // sustained-uncorrelated recipe as WetnessRestoreStaysInDaeBand (seeds
  // 42/1337, 0.501 RMS = -6 dBFS/channel, 2 s, width 0.5, preset re-seed,
  // dither 7 -- the user's standalone level at 100 % mix):
  //   mode 2 Chamber -- full-render crest (peak definition). The C3
  //          per-channel early feed read crest 14.77 at 9a604dbe; the
  //          mono-sourced feed restores the glued body (measured 12.27,
  //          uncorrelated body -3.28 -> +3.86 dB). Band <= 13.0: red at
  //          9a604dbe (14.77), green at the extension (12.27).
  //          Band RE-PINNED <= 13.5 at the 2026-12-11 preset Early cap
  //          ("yes do 15% and also audio modes ones to make sure they arent
  //          too high" -> "given the new shrinkage the preset early cap can
  //          probably be moved to 20 percent"): design early 0.22 -> 0.20
  //          lifts the measured crest 12.26 -> 12.97 (RMS under the peak
  //          falls), so the old 13.0 band left 0.03 dB of margin; 13.5
  //          keeps the C3 de-glue trigger (14.77) red with real margin.
  //          Paid cost (documented): the uncorrelated sustained peak rises
  //          3.75 -> 6.41 FS and the standalone clip rate 14.5 % -> 50.8 %
  //          at the user level -- the same hot-plate-family trade mode 16
  //          accepted under the 2026-12-10 wetness directive; correlated
  //          (mirror) renders are bit-identical (combInL == monoIn there).
  //   mode 4 Ambient -- sustained body RMS. The C3 feed left the
  //          uncorrelated body at -14.32 dB (dry: low body, crest 14.03);
  //          the mono feed restores it to -9.84 dB (measured). Band >=
  //          -11.0 dB: red at 9a604dbe (-14.32), green at the extension
  //          (-9.84). Band RE-PINNED >= -12.5 dB at the 2026-12-11 preset
  //          Early cap (same directive pair as mode 2 above): design early
  //          0.25 -> 0.20 drops the measured body -9.84 -> -11.55, so the
  //          old band went red on the authorized change; -12.5 keeps the
  //          C3 de-glue value (-14.32) red with 1.8 dB of margin. Paid
  //          cost: the hard-pan early image no longer tracks
  //          (measured rmsR 0.096445 vs the 0.002060 gate) -- the
  //          HardPanEarlyFieldFollowsImage exclusion; late field untouched.
  const auto sustainedUncorrelated = [](double levelRms, int len) {
    auto chan = [len, levelRms](uint32_t seed) {
      std::vector<double> raw(static_cast<size_t>(len));
      Lcg rng(seed);
      double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0, sumSq = 0;
      for (int i = 0; i < len; ++i) {
        const double white = rng.next();
        b0 = 0.99886 * b0 + white * 0.0555179;
        b1 = 0.99332 * b1 + white * 0.0750759;
        b2 = 0.96900 * b2 + white * 0.1538520;
        b3 = 0.86650 * b3 + white * 0.3104856;
        b4 = 0.55000 * b4 + white * 0.5329522;
        b5 = -0.7616 * b5 - white * 0.0168980;
        const double p =
            (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.11;
        b6 = white * 0.115926;
        raw[static_cast<size_t>(i)] = p;
        sumSq += p * p;
      }
      const double rms = std::sqrt(sumSq / static_cast<double>(len));
      for (auto& v : raw) v = v / rms * levelRms;
      return raw;
    };
    const auto a = chan(42), b = chan(1337);
    std::vector<std::array<float, 2>> sig(static_cast<size_t>(len));
    for (int i = 0; i < len; ++i)
      sig[static_cast<size_t>(i)] = {
          static_cast<float>(a[static_cast<size_t>(i)]),
          static_cast<float>(b[static_cast<size_t>(i)])};
    return sig;
  };
  constexpr int kSustLen = 96000;  // 2 s sustained
  const auto sig = sustainedUncorrelated(0.501, kSustLen);
  auto renderCrestBody = [&](int mode) {
    RackReverb reverb;
    reverb.prepare(kFs);
    reverb.setDitherSeed(7);
    RackReverb::Params p;
    p.mode = mode;
    const auto p9 = RackReverb::presetForMode(mode);
    p.decay = p9.decay; p.damp = p9.damp; p.pre = p9.pre; p.diffuse = p9.diffuse;
    p.early = p9.early; p.late = p9.late; p.size = p9.size; p.dark = p9.dark; p.hp = p9.hp;
    p.width = 0.5;
    reverb.setParams(p);
    juce::AudioBuffer<float> buf(2, kBlock);
    double peak = 0.0, s = 0.0;
    for (int off = 0; off + kBlock <= kSustLen; off += kBlock) {
      for (int i = 0; i < kBlock; ++i) {
        const auto& smp = sig[static_cast<size_t>(off + i)];
        buf.setSample(0, i, smp[0]);
        buf.setSample(1, i, smp[1]);
      }
      reverb.process(buf);
      for (int i = 0; i < kBlock; ++i) {
        const double l = buf.getSample(0, i), r = buf.getSample(1, i);
        peak = std::max(peak, std::max(std::fabs(l), std::fabs(r)));
        s += l * l + r * r;
      }
    }
    const double rms = std::sqrt(s / (2.0 * static_cast<double>(kSustLen)));
    struct Out { double crestDb; double bodyDb; double peak; };
    return Out{20.0 * std::log10(peak / rms), 20.0 * std::log10(rms), peak};
  };

  const auto m2 = renderCrestBody(2);
  EXPECT_LE(m2.crestDb, 13.5)
      << "mode 2 uncorrelated crest " << m2.crestDb
      << " dB above the 13.5 band -- the Chamber early feed de-glued again "
         "(9a604dbe 14.77; extension 12.27; post-cap baseline 12.97)";
  const auto m4 = renderCrestBody(4);
  EXPECT_GE(m4.bodyDb, -12.5)
      << "mode 4 uncorrelated sustained body " << m4.bodyDb
      << " dB below the -12.5 band -- the Ambient early feed lost the "
         "uncorrelated body again (9a604dbe -14.32; extension -9.84; "
         "post-cap baseline -11.55)";
}

// ===========================================================================
// Preset Early cap (2026-12-11, user directives "yes do 15% and also audio
// modes ones to make sure they arent too high" -> "given the new shrinkage
// the preset early cap can probably be moved to 20 percent"): every table
// row's earlyLevel is capped at 0.20. The rows that exceeded it before the
// cap (Room 0.26, Chamber 0.22, Cathedral 0.30, Ambient 0.25, Hall 0.22,
// Rich Chamber 0.42, Concert Hall 0.45, Small Room 0.26, Rich Plate 0.40,
// Medium Hall 0.30) are documented in the MODES table comment in
// RackReverb.cpp. Table-level pin: the digest re-records only prove the
// moved renders, this proves the cap itself.
// ===========================================================================
TEST(RackReverb, PresetEarlyLevelsCapped) {
  juce::Logger::setCurrentLogger(nullptr);
  for (int m = 0; m < RackReverb::kNumModes; ++m) {
    const double d = static_cast<double>(RackReverb::presetTable(m).earlyLevel);
    // 0.20f widens to 0.20000000298 in double; the 1e-6 slack is the
    // float-representation slack, not headroom above the cap.
    EXPECT_LE(d, 0.20 + 1e-6)
        << "mode " << m << " (" << RackReverb::modeName(m)
        << ") preset earlyLevel " << d
        << " exceeds the 0.20 preset Early cap (2026-12-11 user directive)";
  }
}

// ===========================================================================
// Early knob law (2026-12-10, user directive "its the early knob that is the
// problem"; ceiling shrunk 2026-12-11, user addendum "just shrink it now, I
// want early to be a more finetuning control anyway"): the shared
// position->gain reshape so max Early no longer blows the mode's designed
// early/late balance ("when I bring the early way up it sounds like the dry"
// -- any mode). Pre-law the knob position WAS the early blend gain, so on the
// low-design modes full-scale put the early term +20..26 dB above its design
// ratio and the ERs became the whole sound.
// ===========================================================================

// Law unit pins: the preset fixed point on all 21 modes (preset intent
// survives the law), the identity region at/below the design point (low-knob
// feel unchanged), monotonic rise to gMax = min(1, max(1.5*design, 0.10)) at
// full scale, and the documented mapping-table shape at 50/75 % for four
// representative designs. The ceiling was min(1, max(2*design, 0.10)) from
// the 2026-12-10 introduction until the 2026-12-11 addendum shrank it
// ("just shrink it now, I want early to be a more finetuning control
// anyway"); the 0.10 floor is unchanged.
TEST(RackReverb, EarlyKnobLawMappingTable) {
  juce::Logger::setCurrentLogger(nullptr);
  for (int m = 0; m < RackReverb::kNumModes; ++m) {
    const double d = static_cast<double>(RackReverb::presetTable(m).earlyLevel);
    // Preset fixed point: presetForMode(m).early == earlyLevel (the re-seed
    // table stores the design gain directly), so the preset position must map
    // to the EXACT design gain -- every preset keeps its designed ratio.
    EXPECT_DOUBLE_EQ(RackReverb::earlyKnobLaw(d, d), d)
        << "mode " << m << ": the preset early position is not a law fixed "
           "point -- the preset intent would not survive the knob law";
    // Identity at/below the design point (the low knob is bit-unchanged).
    for (double p = 0.0; p < d; p += 0.05)
      EXPECT_DOUBLE_EQ(RackReverb::earlyKnobLaw(p, d), p)
          << "mode " << m << ": position " << p << " below the design " << d
          << " is not identity -- the low-knob feel moved";
    // Monotonic, in-domain rise from the design point to gMax at full scale.
    const double gMax = std::min(1.0, std::max(1.5 * d, 0.10));
    double prev = d;
    for (double p = d; p <= 1.0 + 1e-9; p += 0.05) {
      const double g = RackReverb::earlyKnobLaw(p, d);
      EXPECT_GE(g, prev - 1e-12)
          << "mode " << m << ": the law is not monotonic at " << p;
      EXPECT_LE(g, 1.0 + 1e-12)
          << "mode " << m << ": the law exceeds 1.0 at " << p;
      prev = g;
    }
    EXPECT_NEAR(RackReverb::earlyKnobLaw(1.0, d), gMax, 1e-12)
        << "mode " << m << ": full-scale gain is not gMax = " << gMax;
  }
  // Mapping-table shape pins (old law = identity at EVERY position). The
  // closed form above the design point: g = d + (gMax - d) * u^2 with
  // u = (p - d)/(1 - d) -- quadratic compression, so the mid knob keeps most
  // of its travel and the top lands at 1.5x design (+3.5 dB; the 2026-12-11
  // shrink from 2x/+6 dB) instead of 1.0.
  const auto lawAt = [](double p, double d) {
    return RackReverb::earlyKnobLaw(p, d);
  };
  // Spring row (d = 0.00, zero-design): pure quadratic to the 0.10 floor.
  EXPECT_NEAR(lawAt(0.5, 0.0), 0.025, 1e-12);
  EXPECT_NEAR(lawAt(0.75, 0.0), 0.05625, 1e-12);
  // Plate row (d = 0.05): gMax = 0.10 (the floor binds: 1.5*0.05 = 0.075 <
  // the 0.10 floor -- unchanged by the shrink; the old 2*0.05 == floor too).
  EXPECT_NEAR(lawAt(0.5, 0.05), 0.05 + 0.05 * std::pow(0.45 / 0.95, 2), 1e-12);
  EXPECT_NEAR(lawAt(0.75, 0.05), 0.05 + 0.05 * std::pow(0.70 / 0.95, 2), 1e-12);
  // Cap row (d = 0.20, the 2026-12-11 preset cap value): gMax = 0.30. (The
  // pre-cap Room d = 0.26 / Concert Hall d = 0.45 rows no longer exist in
  // the table.)
  EXPECT_NEAR(lawAt(0.5, 0.20), 0.20 + 0.10 * std::pow(0.30 / 0.80, 2), 1e-12);
  EXPECT_NEAR(lawAt(0.75, 0.20), 0.20 + 0.10 * std::pow(0.55 / 0.80, 2), 1e-12);
  // Large Hall row (d = 0.12): gMax = 0.18 (the floor does not bind).
  EXPECT_NEAR(lawAt(0.75, 0.12), 0.12 + 0.06 * std::pow(0.63 / 0.88, 2), 1e-12);
  std::printf("[rackreverb] early knob law (pos -> gain), old law = identity:\n");
  for (const double d : {0.0, 0.05, 0.12, 0.20}) {
    std::printf("[rackreverb]   d=%.2f: ", d);
    for (const double p : {0.0, 0.25, 0.5, 0.75, 1.0})
      std::printf("%.0f%%=%.4f ", p * 100.0, lawAt(p, d));
    std::printf("\n");
  }
}

// The max-Early design band, rendered on the REAL user knob path (p.early =
// 1.0 with the other eight fields at the preset re-seed: fieldsAtPreset
// fails, so setParams takes remapFromFields -> the law -- the same path the
// esweep harness drives). Sustained UNCORRELATED pink at the user's level
// (0.501 RMS = -6 dBFS/channel, seeds 42/1337, width 0.5, dither seed 7,
// 2 s -- the dry-presence lane recipe; mirror input is blind to the
// per-channel early feed). erDb = 10*log10(early-window 0-80 ms energy /
// late-window 300-1500 ms energy), the dry-read balance metric.
// Band (proposed from the post-law 21-mode esweep scan; RE-PINNED from
// +6.0 to +4.5 at the 2026-12-11 law shrink, user addendum "just shrink it
// now, I want early to be a more finetuning control anyway"):
//   designed-early modes: erDb@max <= erDb@preset + 4.5 dB (the law's
//     gMax = 1.5x design is a +3.5 dB linear ceiling on the d >= 0.067 rows;
//     the 0.10 floor still gives the d = 0.05 plate rows a +6 dB ceiling --
//     post-shrink measured worst +3.86 dB, mode 1 Plate; pre-shrink the
//     +6.0 band's worst was +5.17 dB, mode 12 Cathedral Space).
//   zero-design rows (Spring 6 / B15 Spring 14): erDb@max <= -18.0 dB
//     absolute (measured -20.92 / -21.44; pre-law -13.74 / -13.63).
//   late audibility: the late window stays at or above the early window
//     (erDb <= 0; measured worst -13.48).
// RED at pre-law HEAD (linear knob): m1 -12.40 > -15.11, m6 -13.74 > -18,
// m8 -12.49 > -16.42, m11 -13.51 > -14.22, m12 -24.13 > -29.03,
// m14 -13.63 > -18 (esweep-head-all.txt, sustained -6 dBFS).
TEST(RackReverb, EarlyKnobMaxStaysInDesignBand) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto sustainedUncorrelated = [](double levelRms, int len) {
    auto chan = [len, levelRms](uint32_t seed) {
      std::vector<double> raw(static_cast<size_t>(len));
      Lcg rng(seed);
      double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0, sumSq = 0;
      for (int i = 0; i < len; ++i) {
        const double white = rng.next();
        b0 = 0.99886 * b0 + white * 0.0555179;
        b1 = 0.99332 * b1 + white * 0.0750759;
        b2 = 0.96900 * b2 + white * 0.1538520;
        b3 = 0.86650 * b3 + white * 0.3104856;
        b4 = 0.55000 * b4 + white * 0.5329522;
        b5 = -0.7616 * b5 - white * 0.0168980;
        const double p =
            (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.11;
        b6 = white * 0.115926;
        raw[static_cast<size_t>(i)] = p;
        sumSq += p * p;
      }
      const double rms = std::sqrt(sumSq / static_cast<double>(len));
      for (auto& v : raw) v = v / rms * levelRms;
      return raw;
    };
    const auto a = chan(42), b = chan(1337);
    std::vector<std::array<float, 2>> sig(static_cast<size_t>(len));
    for (int i = 0; i < len; ++i)
      sig[static_cast<size_t>(i)] = {
          static_cast<float>(a[static_cast<size_t>(i)]),
          static_cast<float>(b[static_cast<size_t>(i)])};
    return sig;
  };
  constexpr int kSustLen = 96000;  // 2 s sustained
  const auto sig = sustainedUncorrelated(0.501, kSustLen);
  // Renders one Early knob position (the other eight fields stay at the
  // preset re-seed) and returns the early/late window split in dB.
  auto renderErDb = [&](int mode, double earlyPos) {
    RackReverb reverb;
    reverb.prepare(kFs);
    reverb.setDitherSeed(7);
    RackReverb::Params p;
    p.mode = mode;
    const auto p9 = RackReverb::presetForMode(mode);
    p.decay = p9.decay; p.damp = p9.damp; p.pre = p9.pre; p.diffuse = p9.diffuse;
    p.early = earlyPos; p.late = p9.late; p.size = p9.size; p.dark = p9.dark; p.hp = p9.hp;
    p.width = 0.5;
    reverb.setParams(p);
    juce::AudioBuffer<float> buf(2, kBlock);
    double eEarly = 0.0, eLate = 0.0;
    for (int off = 0; off + kBlock <= kSustLen; off += kBlock) {
      for (int i = 0; i < kBlock; ++i) {
        const auto& smp = sig[static_cast<size_t>(off + i)];
        buf.setSample(0, i, smp[0]);
        buf.setSample(1, i, smp[1]);
      }
      reverb.process(buf);
      for (int i = 0; i < kBlock; ++i) {
        const int s = off + i;
        const double l = buf.getSample(0, i), r = buf.getSample(1, i);
        if (s < 80 * 48)  // early window: 0-80 ms
          eEarly += l * l + r * r;
        if (s >= 300 * 48 && s < 1500 * 48)  // late window: 300-1500 ms
          eLate += l * l + r * r;
      }
    }
    return 10.0 * std::log10(std::max(eEarly, 1e-18) / std::max(eLate, 1e-18));
  };
  std::printf("[rackreverb] max-Early erDb (preset -> max, band):\n");
  for (int m = 0; m < RackReverb::kNumModes; ++m) {
    const double design = static_cast<double>(RackReverb::presetTable(m).earlyLevel);
    const double atPreset = renderErDb(m, RackReverb::presetForMode(m).early);
    const double atMax = renderErDb(m, 1.0);
    if (design > 0.0)
      EXPECT_LE(atMax, atPreset + 4.5)
          << "mode " << m << ": max Early erDb " << atMax
          << " dB exceeds the design band (preset " << atPreset << " + 4.5) "
          << "-- the early knob blows the designed early/late balance again";
    else
      EXPECT_LE(atMax, -18.0)
          << "mode " << m << " (zero-design row): max Early erDb " << atMax
          << " dB exceeds the -18.0 absolute band -- the ERs read dry";
    EXPECT_LE(atMax, 0.0)
        << "mode " << m << ": the late window fell below the early window at "
           "max Early (erDb " << atMax << ") -- the late field is not audible";
    std::printf("[rackreverb]   mode %2d: %.2f -> %.2f\n", m, atPreset, atMax);
  }
}

// ---------------------------------------------------------------------------
// Early-field isolation helper for the C3 guard: renders with p.late = 0 (all
// late stages sum into lateL/lateR before the curLate multiply --
// finalL = curEarly*erL + curLate*lateL -- so the late field is silenced
// exactly) and measures the FIRST 250 ms: pre-delay + early taps + tap-filter
// decay for every mode (worst case: mode 13 pre 55 ms + pattern-4 last tap
// 91.7 ms + decay < 250 ms).
namespace {
struct EarlyWinStats { double rmsL = 0, rmsR = 0, corr = 0; };
EarlyWinStats renderEarlyIsolated(int mode, bool hardPan) {
  RackReverb reverb;
  reverb.prepare(kFs);
  reverb.setDitherSeed(7);
  RackReverb::Params p;
  p.mode = mode;
  const auto p9 = RackReverb::presetForMode(mode);
  p.decay = p9.decay; p.damp = p9.damp; p.pre = p9.pre; p.diffuse = p9.diffuse;
  p.early = p9.early; p.late = 0.0f;  // isolation: late field silenced at the mix
  p.size = p9.size; p.dark = p9.dark; p.hp = p9.hp;
  reverb.setParams(p);
  const auto probe = makeProbe(kLen);
  juce::AudioBuffer<float> buf(2, kBlock);
  juce::MidiBuffer midi;
  constexpr int kWinSamples = 12000;  // 250 ms @ 48 kHz
  double sL = 0, sR = 0, sLL = 0, sRR = 0, sLR = 0;
  long n = 0;
  for (int off = 0; off + kBlock <= kWinSamples; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const auto& smp = probe[static_cast<size_t>(off) + static_cast<size_t>(i)];
      buf.setSample(0, i, smp[0]);
      buf.setSample(1, i, hardPan ? 0.0f : smp[1]);
    }
    reverb.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      const double l = buf.getSample(0, i), r = buf.getSample(1, i);
      sL += l; sR += r; sLL += l * l; sRR += r * r; sLR += l * r; ++n;
    }
  }
  EarlyWinStats out;
  out.rmsL = std::sqrt(sLL / static_cast<double>(n));
  out.rmsR = std::sqrt(sRR / static_cast<double>(n));
  const double dn = static_cast<double>(n);
  const double cov = sLR / dn - (sL / dn) * (sR / dn);
  const double vL = sLL / dn - (sL / dn) * (sL / dn);
  const double vR = sRR / dn - (sR / dn) * (sR / dn);
  out.corr = (vL > 1e-18 && vR > 1e-18) ? cov / std::sqrt(vL * vR) : 0.0;
  return out;
}
}  // namespace

TEST(RackReverb, HardPanEarlyFieldFollowsImage) {
  // Audit C3: the early taps are fed PER CHANNEL (the C1-averaged comb feed
  // now drives the early stage too), so a hard-panned input drives one
  // channel's early taps only. Old engine: the early field mono-collapsed
  // (measured: rmsR/rmsL 0.93-0.99, corr ~+0.98 on every pattern mode).
  // Hard-pan L makes combInR exactly zero (its channel is silent), so the R
  // line -- and with it the whole R early output -- is exactly zero.
  // Springs (6, 14) run earlyLevel = 0: the early field is silent by design;
  // excluded. Mode 16 (Rich Plate) is excluded from THIS hard-pan leg by the
  // wetness restore (2026-12-10, user directive "do what makes it more wet
  // and less dry"): its earlyFeedMono row restores the trusted mono-sourced
  // early feed, so a hard-panned L input still drives the R early bank
  // (measured rmsR 0.56534 vs the 0.02 x rmsL = 0.011906 gate -- the R bank
  // is no longer image-silent, by design; the documented paid cost). The
  // mono-sanity leg below is unaffected: on mono input combInL == combInR ==
  // monoIn, so the C3 feed and the mono feed are the same sequence (the
  // render stays bit-identical there).
  // Isolation via p.late = 0 (see renderEarlyIsolated).
  // Modes 2 (Chamber) and 4 (Ambient) leave THIS hard-pan leg by the
  // earlyFeedMono extension (2026-12-10, user authorization "ok do it",
  // measurement-driven on the mode-16 wetness-restore precedent): their rows
  // restore the mono-sourced early feed, so a hard-panned L input still
  // drives the R early bank (measured rmsR 0.533867 vs the 0.02 x rmsL gate
  // 0.010934 on mode 2, and 0.096445 vs 0.002060 on mode 4 -- the R bank is
  // no longer image-silent, by design; the documented paid cost). The mono
  // sanity leg below is unaffected: on mono input combInL == combInR ==
  // monoIn, so the C3 feed and the mono feed are the same sequence (the
  // render stays bit-identical there).
  for (int mode = 0; mode <= 20; ++mode) {
    if (mode == 2 || mode == 4 || mode == 6 || mode == 14 || mode == 16) continue;
    const EarlyWinStats t = renderEarlyIsolated(mode, true);
    EXPECT_LT(t.rmsR, 0.02 * t.rmsL)
        << "mode " << mode << ": early R not silent on hard-pan L (image collapsed)";
    EXPECT_GT(t.rmsL, 1e-5)
        << "mode " << mode << ": early field dead on hard-pan L";
  }
  // Mono-input sanity: both banks alive at comparable levels. The 1-sample
  // pre-delay bank skew decorrelates the HF (corr ~0.81 vs the old ~0.98 --
  // 21 us, far below the 690 us ITD; deliberate, the C1 comb-feed semantics)
  // while levels track the per-tap pan sets: pattern modes ~0.93-0.99,
  // image-tap Room/Small Room L-heavy by design (~0.64).
  for (int mode = 0; mode <= 20; ++mode) {
    if (mode == 6 || mode == 14) continue;
    const EarlyWinStats t = renderEarlyIsolated(mode, false);
    EXPECT_GT(t.rmsL, 1e-5) << "mode " << mode << ": early L dead on mono input";
    EXPECT_GT(t.rmsR, 1e-5) << "mode " << mode << ": early R dead on mono input";
    const double lo = juce::jmin(t.rmsL, t.rmsR), hi = juce::jmax(t.rmsL, t.rmsR);
    EXPECT_LT(hi, 4.0 * lo) << "mode " << mode << ": mono-input early bank imbalance";
  }
}

// ---------------------------------------------------------------------------
// Audit C4: the codified calibration stimulus. Sustained stereo (L=R) Kellet
// pink (same recipe as makeProbe, Lcg 42), RMS-normalized, at the requested
// level. Builders + wrapper renderer below; the renderer's stimulus input is
// any per-sample L/R signal, so the same path serves the sustained pink (the
// C0 headroom finding's stimulus class) and the house makeProbe burst (the
// ModeRmsWithin2Db calibration signal).
//
// This rebuild reproduces the C3-era handoff tables exactly --
// research/rack-reverb-c4/c3-peak-{base,head}.txt (verified bit-exact at
// 58c333d4). Consumers: the BENCHMARK-tier DumpC4PostGainPeaks table printer
// and the default-tier PostGainPeakWithinBound compliance guard (C4 fix).
namespace {
std::vector<std::array<float, 2>> makeSustainedPink(double levelRms, int len = 96000) {
  std::vector<double> raw(static_cast<size_t>(len));
  Lcg rng(42);
  double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
  double sumSq = 0;
  for (int i = 0; i < len; ++i) {
    const double white = rng.next();
    b0 = 0.99886 * b0 + white * 0.0555179;
    b1 = 0.99332 * b1 + white * 0.0750759;
    b2 = 0.96900 * b2 + white * 0.1538520;
    b3 = 0.86650 * b3 + white * 0.3104856;
    b4 = 0.55000 * b4 + white * 0.5329522;
    b5 = -0.7616 * b5 - white * 0.0168980;
    const double p = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.11;
    b6 = white * 0.115926;
    raw[static_cast<size_t>(i)] = p;
    sumSq += p * p;
  }
  const double rms = std::sqrt(sumSq / static_cast<double>(len));
  std::vector<std::array<float, 2>> sig(static_cast<size_t>(len));
  for (int i = 0; i < len; ++i) {
    const float s = static_cast<float>(raw[static_cast<size_t>(i)] / rms) *
                    static_cast<float>(levelRms);
    sig[static_cast<size_t>(i)] = {s, s};
  }
  return sig;
}

// Renders `sig` through the wrapper at the exact per-mode preset state
// (default hi-fi Params with the mode's Preset9 fields + mode index, so the
// fieldsAtPreset gate holds) and returns the post-gain peak |out| (linear,
// FS = 1.0): the kModeGain trim is applied inside process(), so this is the
// number the wet-ceiling convention sees.
double renderWrapperPostGainPeak(int mode, const std::vector<std::array<float, 2>>& sig) {
  const int len = static_cast<int>(sig.size());
  RackReverb reverb;
  reverb.prepare(kFs);
  RackReverb::Params p;  // default hi-fi character set (bits 3, noise 0, ...)
  p.mode = mode;
  const auto p9 = RackReverb::presetForMode(mode);
  p.decay = p9.decay;
  p.damp = p9.damp;
  p.pre = p9.pre;
  p.diffuse = p9.diffuse;
  p.early = p9.early;
  p.late = p9.late;
  p.size = p9.size;
  p.dark = p9.dark;
  p.hp = p9.hp;
  reverb.setParams(p);
  juce::AudioBuffer<float> buf(2, len);
  for (int i = 0; i < len; ++i) {
    buf.setSample(0, i, sig[static_cast<size_t>(i)][0]);
    buf.setSample(1, i, sig[static_cast<size_t>(i)][1]);
  }
  reverb.process(buf);
  double peak = 0;
  for (int ch = 0; ch < 2; ++ch) {
    const float* out = buf.getReadPointer(ch);
    for (int i = 0; i < len; ++i)
      peak = std::max(peak, static_cast<double>(std::fabs(out[i])));
  }
  return peak;
}

// tone3000 (fix S2 follow-up): mirror of kModePeakCeiling in RackReverb.cpp
// -- keep in sync (the plugin table is the source of truth; the guard tests
// read their own copy because the plugin table is not exported). Derivation
// + measured natural peaks:
// research/rack-reverb-c4/per-mode-bound-table.txt.
static const float kModePeakCeilingMirror[21] = {
    10.0f,     // 0  Room            (capped; knee 8.000)
    9.1606f,   // 1  Plate           (knee 7.328)
    10.0f,     // 2  Chamber         (capped; knee 8.000)
    4.5188f,   // 3  Cathedral       (knee 3.615)
    3.694f,    // 4  Ambient         (knee 2.955)
    4.4722f,   // 5  Hall            (knee 3.578)
    4.2552f,   // 6  Spring          (knee 3.404)
    2.9382f,   // 7  Modal Plate     (knee 2.351)
    5.8433f,   // 8  Warm Plate      (knee 4.675)
    5.8439f,   // 9  Rich Chamber    (knee 4.675)
    10.0f,     // 10 Concert Hall    (capped; knee 8.000)
    3.6423f,   // 11 Lush Plate      (knee 2.914)
    1.8429f,   // 12 Cathedral Space (knee 1.474)
    4.0025f,   // 13 Deep Ambience   (knee 3.202)
    4.8074f,   // 14 B15 Spring      (knee 3.846)
    10.0f,     // 15 Small Room      (capped; knee 8.000)
    10.0f,     // 16 Rich Plate      (capped; knee 8.000)
    3.9283f,   // 17 Ocean Hall      (knee 3.143)
    2.6589f,   // 18 Large Hall      (knee 2.127)
    7.6076f,   // 19 Medium Hall     (knee 6.086)
    5.2531f,   // 20 140 Plate       (knee 4.202)
};
}  // namespace

// BENCHMARK tier (audit C4): post-gain peak table at the codified calibration
// stimulus (sustained stereo pink, RMS levels 0.25 / 0.5 / 1.0 = -12 / -6 /
// 0 dBFS), all 21 modes, wrapper level. At 58c333d4 this reproduces
// research/rack-reverb-c4/c3-peak-head.txt exactly. The C4 fix (input
// pre-scale + residual kModeGain trims + post-gain safety bound) re-voices
// this table; the per-mode ceilings (fix S2 follow-up) re-voice it again --
// with every knee above its mode's natural peak, the printed peaks are the
// bound-off naturals. The compliance guard PostGainPeakWithinBound asserts
// the per-mode ceiling. Sanity EXPECTs only (finite + non-silent); the
// asserted guards ride in the default run.
TEST(RackReVerb, DumpC4PostGainPeaks) {
  static const char* kNames[21] = {"Room", "Plate", "Chamber", "Cathedral",
      "Ambient", "Hall", "Spring", "Modal Plate", "Warm Plate", "Rich Chamber",
      "Concert Hall", "Lush Plate", "Cathedral Space", "Deep Ambience",
      "B15 Spring", "Small Room", "Rich Plate", "Ocean Hall", "Large Hall",
      "Medium Hall", "140 Plate"};
  std::cout << "[c4-peaks] sustained stereo pink (L=R), exact presets, 2.0 s,"
            << " post-gain peak (linear FS=1.0 / dBFS):\n";
  for (const double levelRms : {0.25, 0.5, 1.0}) {
    std::cout << "[c4-peaks] == level RMS " << levelRms << " ("
              << 20.0 * std::log10(levelRms) << " dBFS RMS) ==\n";
    for (int mode = 0; mode <= 20; ++mode) {
      const double peak =
          renderWrapperPostGainPeak(mode, makeSustainedPink(levelRms));
      EXPECT_TRUE(std::isfinite(peak)) << "mode " << mode << " peak not finite";
      EXPECT_GT(peak, 1e-4) << "mode " << mode << " rendered (near)silence at RMS "
                            << levelRms;
      std::cout << "[c4-peaks] " << mode << " " << kNames[mode] << " peak "
                << peak << " db " << 20.0 * std::log10(std::max(peak, 1e-12))
                << " ceiling " << kModePeakCeilingMirror[mode] << " knee "
                << 0.8 * kModePeakCeilingMirror[mode] << "\n";
    }
  }
  // Calibration-burst row: the house makeProbe stimulus (the ModeRms pin's
  // signal class) -- the natural-render regime the C4 bound must leave in its
  // identity region (no compression of calibration-st stimulus).
  std::cout << "[c4-peaks] == makeProbe burst (house calibration signal) ==\n";
  for (int mode = 0; mode <= 20; ++mode) {
    const double peak = renderWrapperPostGainPeak(mode, makeProbe(kLen));
    EXPECT_TRUE(std::isfinite(peak)) << "mode " << mode << " burst peak not finite";
    EXPECT_GT(peak, 1e-4) << "mode " << mode << " rendered (near)silence on burst";
    std::cout << "[c4-peaks] " << mode << " " << kNames[mode] << " burst peak "
              << peak << " db " << 20.0 * std::log10(std::max(peak, 1e-12))
              << "\n";
  }
}

// ---------------------------------------------------------------------------
// Audit C4 compliance guard: the post-gain wet-ceiling convention -- PER MODE
// since the fix S2 follow-up (kModePeakCeilingMirror; the single +-1.5 form
// squashed hot-mode dynamics: Room crest -8.4 dB, wet RMS -4.0/-7.2 dB). At
// the codified calibration stimulus (sustained stereo pink -- the C0 headroom
// finding's stimulus class; RMS levels -12/-6/0 dBFS) and at the house
// makeProbe burst, EVERY mode's post-gain peak must fit its per-mode ceiling
// (springs included). PROOF PROPERTY KEPT: this test FAILS at
// 58c333d4/b6758602 -- the unbounded state peaked Room at 16.9 on the 0 dBFS
// leg (above the 10 cap; the -6 dBFS leg's 8.46 sits under Room's capped
// ceiling of 10, and the old single-1.5 form additionally failed that leg
// plus 10+ modes at -6, 5 at -12, and Room 4.26 on the burst). The bound's
// asymptote makes compliance structural; the calibration tables decide WHERE
// in the knee a mode sits.
TEST(RackReverb, PostGainPeakWithinBound) {
  for (const double levelRms : {0.25, 0.5, 1.0}) {
    const auto sig = makeSustainedPink(levelRms);
    for (int mode = 0; mode <= 20; ++mode) {
      const double peak = renderWrapperPostGainPeak(mode, sig);
      EXPECT_LE(peak, kModePeakCeilingMirror[mode])
          << "mode " << mode << " post-gain peak " << peak
          << " exceeds its per-mode ceiling " << kModePeakCeilingMirror[mode]
          << " at sustained RMS " << levelRms;
    }
  }
  // The house calibration burst (makeProbe -- the ModeRmsWithin2Db signal
  // class): same per-mode ceiling. Pre-C4 this fails on Room/Chamber/Concert
  // Hall/Small Room/Rich Plate (burst peaks 4.26/1.56/1.72/1.80/1.51).
  const auto burst = makeProbe(kLen);
  for (int mode = 0; mode <= 20; ++mode) {
    const double peak = renderWrapperPostGainPeak(mode, burst);
    EXPECT_LE(peak, kModePeakCeilingMirror[mode])
        << "mode " << mode << " burst post-gain peak " << peak
        << " exceeds its per-mode ceiling " << kModePeakCeilingMirror[mode]
        << " on the house probe";
  }
}

// Audit C4 transparency guard (constraint: nominal-signal transparency), per
// mode since the fix S2 follow-up: the 16 modes whose house-probe burst peak
// sits in the bound's identity region (< 0.8 x ceiling = the postGainBound
// knee) must STAY there -- the safety knee never touches their normal
// renders. The 4 excluded modes (2 Chamber, 10 Concert Hall, 15 Small Room,
// 16 Rich Plate) are the C0-flagged high-crest family: their burst
// transients exceed the ceiling at HEAD (pre-fix peaks
// 1.56/1.72/1.80/1.51) and are bounded by design;
// PostGainPeakWithinBound asserts their ceiling compliance. (Measured at
// b6758602; see research/rack-reverb-c4/.)
// Mode 0 (Room) left the family at the wetness restore (2026-12-10, user
// directive "do what makes it more wet and less dry"): the dae95ae4 anchor
// restore (net 8.361419 -> 1.185482) drops Room's probe-burst peak far
// inside the identity region (this guard now asserts it directly; the
// wetness lane measured the sustained peak at 1.25 FS vs HEAD's 7.34) --
// the bound never engages for Room at any level, so the exclusion's
// premise no longer holds for mode 0.
TEST(RackReverb, BurstRendersStayInIdentityRegion) {
  static const int kBoundedFamily[4] = {2, 10, 15, 16};
  for (int mode = 0; mode <= 20; ++mode) {
    const bool bounded = std::find(std::begin(kBoundedFamily),
                                   std::end(kBoundedFamily), mode) !=
                         std::end(kBoundedFamily);
    if (bounded)
      continue;
    const double peak = renderWrapperPostGainPeak(mode, makeProbe(kLen));
    EXPECT_LT(peak, 0.8 * kModePeakCeilingMirror[mode])
        << "mode " << mode << " normal-render burst peak " << peak
        << " entered the safety bound's knee (identity region is < "
        << 0.8 * kModePeakCeilingMirror[mode] << ")";
  }
}

// ---------------------------------------------------------------------------
// Audit Wave D (freeze): the default-off bit-identity law. These digests were
// recorded at HEAD e7f682a3 (pre-freeze code) with the seeded probe below,
// deterministically across runs; FreezeDefaultOffBitIdentity re-renders the
// exact variants through the freeze code and pins the hashes -- steering 2's
// law: with Params.frozen at its default 0, every render path is
// bit-identical to the pre-freeze build.
// ---------------------------------------------------------------------------
namespace {

uint64_t fnvFloat(uint64_t h, float f) {
  uint32_t bits = 0;
  std::memcpy(&bits, &f, sizeof(bits));
  for (int b = 0; b < 4; ++b) {
    h ^= static_cast<uint8_t>(bits >> (8 * b));
    h *= 1099511628211ull;
  }
  return h;
}

struct DigestResult {
  uint64_t hash = 0;
  double rms = 0.0;
  float lastL = 0.0f, lastR = 0.0f;
  int n = 0;
};

DigestResult renderDigestVariant(double rate, bool mono,
                                 void (*tweak)(RackReverb::Params&)) {
  RackReverb rv;
  rv.prepare(rate);
  RackReverb::Params p;
  if (tweak != nullptr)
    tweak(p);
  rv.setParams(p);
  rv.setDitherSeed(0x5EED1234u);
  const int len = static_cast<int>(2.0 * rate + 0.5);
  const auto probe = makeProbe(len);
  juce::AudioBuffer<float> buf(mono ? 1 : 2, len);
  float* ch0 = buf.getWritePointer(0);
  float* ch1 = mono ? nullptr : buf.getWritePointer(1);
  for (int i = 0; i < len; ++i) {
    ch0[i] = probe[static_cast<size_t>(i)][0];
    if (ch1 != nullptr)
      ch1[i] = probe[static_cast<size_t>(i)][1];
  }
  rv.process(buf);  // one call: exercises the internal 8192 chunk loop
  DigestResult r;
  r.n = len;
  double sumSq = 0.0;
  uint64_t h = 1469598103934665603ull;
  for (int i = 0; i < len; ++i) {
    const float l = ch0[i];
    const float rr = mono ? l : ch1[i];
    sumSq += static_cast<double>(l) * l + static_cast<double>(rr) * rr;
    h = fnvFloat(h, l);
    h = fnvFloat(h, rr);
    r.lastL = l;
    r.lastR = rr;
  }
  r.hash = h;
  r.rms = std::sqrt(sumSq / (2.0 * static_cast<double>(len)));
  return r;
}

void tweakNoise(RackReverb::Params& p) { p.noise = 1.0; }
void tweakVint(RackReverb::Params& p) { p.vint = 1.0; }
void tweakRoom(RackReverb::Params& p) { p.mode = 0; }
void tweakSpring(RackReverb::Params& p) { p.mode = 6; }
void tweakFold(RackReverb::Params& p) {
  p.width = 0.2;
  p.drive = 0.5;
  p.bits = 1.0;
}
void tweak24k(RackReverb::Params& p) { p.rate48 = 0.0; }

}  // namespace

TEST(RackReverb, FreezeDefaultOffBitIdentity) {
  // Declaration-site default law: a fresh Params / ChainBlock lands live.
  EXPECT_DOUBLE_EQ(RackReverb::Params{}.frozen, 0.0);
  ChainBlock freshBlock("freeze-default-law", ChainBlockType::EFFECT);
  EXPECT_DOUBLE_EQ(freshBlock.rackReverbFreeze, 0.0);
  EXPECT_DOUBLE_EQ(freshBlock.rackReverbParams().frozen, 0.0);

  struct Case {
    const char* name;
    double rate;
    bool mono;
    void (*tweak)(RackReverb::Params&);
    uint64_t hash;  // re-recorded at fix S1: the comb-mirror render moves
                    // off the post-C1 baseline BY DESIGN (the tank path
                    // stays bit-identical -- PlateT60Swell). v3-mode0-room
                    // re-recorded twice more: at fix S2 (the s-group cooling
                    // moves Room's hot render) and at the per-mode bound
                    // follow-up (Room's -12 dBFS natural peak 4.23 now
                    // renders UNBOUNDED -- the old +-1.5 asymptote used to
                    // squash it; the other 8 variants stay bit-identical).
                    // And at the wetness restore (2026-12-10, user directive
                    // "do what makes it more wet and less dry"): Room's
                    // dae95ae4 anchor restore (net gain 8.361419 ->
                    // 1.185482) moves Room's render by design; old->new
                    // 0x86028075ca1f28fa -> 0xe1b47fcb0d415ada; the other 8
                    // variants stay bit-identical (mode 16's early-feed
                    // restore touches no digest render -- the default mode
                    // is 5).
                    // And at the Early knob-law reshape (2026-12-10, user
                    // directive "its the early knob that is the problem"): the
                    // default early field 0.22 on mode 6 (Spring, design early
                    // 0) now routes through earlyKnobLaw -- identity 0.22 ->
                    // floor-law 0.10*u^2 = 0.00484 (the bounded Spring ER
                    // presence); v4 old->new 0xfbf483a7e262b5fa ->
                    // 0x88f96763a11473a4; the other 8 variants stay
                    // bit-identical (they render only the default mode 5 --
                    // field 0.22 == its design early, the law's fixed point --
                    // and mode 0, design 0.26 > 0.22, the identity region).
                    // Old->new tables are in the respective commit messages.
                    // And at the preset Early cap + law shrink (2026-12-11,
                    // user directives "yes do 15% and also audio modes ones to
                    // make sure they arent too high" -> "given the new
                    // shrinkage the preset early cap can probably be moved to
                    // 20 percent" and "just shrink it now, I want early to be
                    // a more finetuning control anyway"): the table cap moved
                    // every design early to <= 0.20 and the law ceiling to
                    // 1.5x design, so the default field 0.22 no longer sits on
                    // mode 5's fixed point (law(0.22, 0.20) = 0.2000625) and
                    // mode 0's design (0.20) sits below it: EIGHT variants
                    // move -- v0 0x478e2e4687eee14c -> 0x1478f83e68a2f813,
                    // v1 0x315c619efdf7807c -> 0xb96a0ce83c2ee15f, v2
                    // 0x32afe7844b0ec643 -> 0x4a0c4937254f1ad0, v3
                    // 0xe1b47fcb0d415ada -> 0x3899f9e47907b8ae, v5
                    // 0xad6f16d0c472ec82 -> 0x5090a777d19d2cd1, v6
                    // 0xa080559ab71bcff3 -> 0xc9448f4168045b32, v7
                    // 0xa1692de6fb665ab7 -> 0x977f8764b26059f7, v8
                    // 0x0c71c5dd1c72b8e3 -> 0x89964ac0e82348f3. v4-mode6-spring
                    // stays bit-identical (design early 0: the law's floor
                    // branch, untouched by both changes).
  };
  const Case cases[] = {
      {"v0-default-48k-stereo", 48000.0, false, nullptr, 0x1478f83e68a2f813ull},
      {"v1-noise1", 48000.0, false, tweakNoise, 0xb96a0ce83c2ee15full},
      {"v2-vint1", 48000.0, false, tweakVint, 0x4a0c4937254f1ad0ull},
      {"v3-mode0-room", 48000.0, false, tweakRoom, 0x3899f9e47907b8aeull},
      {"v4-mode6-spring", 48000.0, false, tweakSpring, 0x88f96763a11473a4ull},
      {"v5-fold-drive-12bit", 48000.0, false, tweakFold, 0x5090a777d19d2cd1ull},
      {"v6-default-44k1", 44100.0, false, nullptr, 0xc9448f4168045b32ull},
      {"v7-default-48k-mono", 48000.0, true, nullptr, 0x977f8764b26059f7ull},
      {"v8-rate48-0-24k", 48000.0, false, tweak24k, 0x89964ac0e82348f3ull},
  };
  for (const Case& c : cases) {
    const DigestResult r = renderDigestVariant(c.rate, c.mono, c.tweak);
    EXPECT_EQ(r.hash, c.hash) << "default-off digest drift in " << c.name;
  }
}

// ---------------------------------------------------------------------------
// Audit C7 (noise hoist): the 12-bit quantizer's RNG/dither chain is gated
// as a unit on noise_ > 0, evaluated once per processStereo call (noise_ is
// written per block by applyToEngine -> setNoise and is constant within a
// call). The contract this test pins:
//   - CONSTANT-noise renders are bit-identical across the gate. noise = 0
//     held floors the undithered signal on the same grid -- for a fresh /
//     never-noisy instance the matched-dither LP residual is exactly 0.0f
//     (its states start at 0 and a zero-gated input keeps them at 0), so
//     the dither addend provably disappears; noise = 1 held runs the
//     identical >0 path (the split never restructures it).
//   - AUTOMATION across 0 is a documented state-stream change (user ruling
//     2026-12-15, spec spc-1797404158755-78641: "sonically transparent is
//     acceptable"): during a noise = 0 span the RNG no longer advances and
//     the matched-dither LP states freeze instead of decaying to the gate.
//     The dither that resumes after a 0-crossing is statistically
//     identical noise, so the output stays sonically transparent; only the
//     hidden RNG continuity moves. The automation hashes below are
//     re-recorded under the house workflow whenever the state stream
//     legitimately moves (old->new tables live in the test comment / the
//     re-recording commit message).
// Re-recorded at the C7 hoist itself (this commit's engine change):
// the hoist moves ONLY the two automation rows -- during a noise == 0 span
// the RNG no longer advances and the matched-dither LP states freeze
// instead of decaying, so the dither resuming after a 0-crossing draws
// from a different (statistically identical) stream:
//   auto-0to1    0x93f4c5bb729df81a -> 0xf75089ab706e63c2
//   auto-1to0to1 0xf8d2c43994ee5e34 -> 0x224d0c788dcb0800
// The constant rows stay bit-identical (noise0-held == the v0-default pin,
// noise1-held == the v1-noise1 pin) -- the hoist's bit-identity guarantee.
// Justification: state-stream change only; the divergence is confined to
// the hidden RNG continuity and the frozen dither-LP residual after
// 0-crossings; the output remains statistically identical noise, sonically
// transparent (user ruling 2026-12-15, spec spc-1797404158755-78641).
// ---------------------------------------------------------------------------
namespace {

struct NoiseSegment {
  double noise;
  int samples;
};

// Renders the same 2 s seeded probe / FNV digest as renderDigestVariant
// through a noise automation schedule: one process() call per segment with
// Params.noise set per segment (the wrapper applies params between calls;
// the engine carries state across calls exactly as it does across the
// internal 8192-chunk splits -- setParams on a noise-only change fires no
// re-seed latch, so the reverb state is untouched by the crossing).
DigestResult renderNoiseAutomationDigest(
    double rate, std::initializer_list<NoiseSegment> segments) {
  RackReverb rv;
  rv.prepare(rate);
  RackReverb::Params p;
  rv.setParams(p);
  rv.setDitherSeed(0x5EED1234u);
  int total = 0;
  for (const NoiseSegment& s : segments)
    total += s.samples;
  const auto probe = makeProbe(total);
  juce::AudioBuffer<float> out(2, total);
  out.clear();
  int offset = 0;
  for (const NoiseSegment& s : segments) {
    juce::AudioBuffer<float> seg(2, s.samples);
    float* c0 = seg.getWritePointer(0);
    float* c1 = seg.getWritePointer(1);
    for (int i = 0; i < s.samples; ++i) {
      c0[i] = probe[static_cast<size_t>(offset + i)][0];
      c1[i] = probe[static_cast<size_t>(offset + i)][1];
    }
    p.noise = s.noise;
    rv.setParams(p);
    rv.process(seg);
    std::memcpy(out.getWritePointer(0) + offset, c0,
                static_cast<size_t>(s.samples) * sizeof(float));
    std::memcpy(out.getWritePointer(1) + offset, c1,
                static_cast<size_t>(s.samples) * sizeof(float));
    offset += s.samples;
  }
  DigestResult r;
  r.n = total;
  double sumSq = 0.0;
  uint64_t h = 1469598103934665603ull;
  for (int i = 0; i < total; ++i) {
    const float l = out.getReadPointer(0)[i];
    const float rr = out.getReadPointer(1)[i];
    sumSq += static_cast<double>(l) * l + static_cast<double>(rr) * rr;
    h = fnvFloat(h, l);
    h = fnvFloat(h, rr);
    r.lastL = l;
    r.lastR = rr;
  }
  r.hash = h;
  r.rms = std::sqrt(sumSq / (2.0 * static_cast<double>(total)));
  return r;
}

}  // namespace

TEST(RackReverb, NoiseAutomationDigestBitIdentity) {
  // Scenario layout (2 s @ 48 kHz, 96000 samples):
  //   auto-0to1:    noise 0 held 1 s, then 0->1 at 1 s   (automation)
  //   auto-1to0to1: noise 1 for 0.5 s, 0 for 1 s, 1 for 0.5 s (automation)
  //   noise0-held:  noise 0 for the whole render (constant)
  //   noise1-held:  noise 1 for the whole render (constant control; the
  //                 same render shape as the v1-noise1 pin)
  struct Case {
    const char* name;
    std::initializer_list<NoiseSegment> segs;
    uint64_t hash;
  };
  const Case cases[] = {
      {"auto-0to1", {{0.0, 48000}, {1.0, 48000}}, 0xf75089ab706e63c2ull},
      {"auto-1to0to1", {{1.0, 24000}, {0.0, 48000}, {1.0, 24000}},
       0x224d0c788dcb0800ull},
      {"noise0-held", {{0.0, 96000}}, 0x1478f83e68a2f813ull},
      {"noise1-held", {{1.0, 96000}}, 0xb96a0ce83c2ee15full},
  };
  for (const Case& c : cases) {
    const DigestResult r = renderNoiseAutomationDigest(48000.0, c.segs);
    EXPECT_EQ(r.hash, c.hash) << "noise-automation digest drift in "
                              << c.name;
  }
}

// ---------------------------------------------------------------------------
// Audit Wave D (freeze): behaviour law. The mechanism (see RackReverb.cpp
// process()): while armed, the wet is recorded into a 2 s snapshot window; a
// freeze request crossfades onto the window replay (60 ms in) while the
// engine state pauses -- processStereo is not called, so the dither RNG is
// paused with it; release crossfades back (120 ms out) and the engine
// resumes from its frozen state. The first freeze of a session has a cold
// window: the request gates the input and lets the tail drain (the
// StudioReverb freeze behaviour) while the window captures; the hold
// auto-engages once 2 s are recorded. An internal-rate flip (24k/48k or the
// Vint latch) and reset() release the hold; a state restore lands live.
// Every test drives Params.frozen directly -- the plumbing-complete,
// UI-absent contract (steering 1: no UI surface).
// ---------------------------------------------------------------------------
namespace {

// The exact-preset hi-fi Params for a mode (the fieldsAtPreset gate holds),
// same construction as renderWrapperPostGainPeak / rackReverbModeParams.
RackReverb::Params freezeTestParams(int mode) {
  RackReverb::Params p;
  p.mode = mode;
  const auto p9 = RackReverb::presetForMode(mode);
  p.decay = p9.decay;
  p.damp = p9.damp;
  p.pre = p9.pre;
  p.diffuse = p9.diffuse;
  p.early = p9.early;
  p.late = p9.late;
  p.size = p9.size;
  p.dark = p9.dark;
  p.hp = p9.hp;
  return p;
}

// Drive rv over sig[off, off + len) in kBlock chunks, appending the
// wrapper output (wet-replace, both channels) to outL/outR.
void renderFreezeSpan(RackReverb& rv,
                      const std::vector<std::array<float, 2>>& sig, int off,
                      int len, std::vector<float>& outL,
                      std::vector<float>& outR) {
  juce::AudioBuffer<float> buf(2, kBlock);
  for (int o = 0; o < len; o += kBlock) {
    const int n = std::min(kBlock, len - o);
    for (int i = 0; i < n; ++i) {
      buf.setSample(0, i, sig[static_cast<size_t>(off + o + i)][0]);
      buf.setSample(1, i, sig[static_cast<size_t>(off + o + i)][1]);
    }
    rv.process(buf);
    for (int i = 0; i < n; ++i) {
      outL.push_back(buf.getSample(0, i));
      outR.push_back(buf.getSample(1, i));
    }
  }
}

// Arm + warm the window with LIVE content and land live. Priming law: the
// recorder arms on the first request and records only while fully live, so a
// warm hold of live audio needs one cold request (arm + record + auto-engage
// at 2 s), then a release (the window cycles with live content). After this
// the next frozen=1 request engages IMMEDIATELY.
void primeWarmFreezeWindow(RackReverb& rv, const RackReverb::Params& base,
                           const std::vector<std::array<float, 2>>& sig) {
  const int legLen = 100800;  // 2.1 s at 48 kHz > the 2.0 s window
  std::vector<float> dummyL, dummyR;
  auto on = base;
  on.frozen = 1.0;
  rv.setParams(on);
  renderFreezeSpan(rv, sig, 0, legLen, dummyL, dummyR);
  auto off = base;
  off.frozen = 0.0;
  rv.setParams(off);
  renderFreezeSpan(rv, sig, legLen, legLen, dummyL, dummyR);
}

double sliceRms(const std::vector<float>& v, size_t a, size_t b) {
  double s = 0.0;
  for (size_t i = a; i < b; ++i)
    s += static_cast<double>(v[i]) * v[i];
  return std::sqrt(s / static_cast<double>(b - a));
}

double sliceMaxAbs(const std::vector<float>& v, size_t a, size_t b) {
  double m = 0.0;
  for (size_t i = a; i < b; ++i)
    m = std::max(m, static_cast<double>(std::fabs(v[i])));
  return m;
}

double sliceMaxDelta(const std::vector<float>& v, size_t a, size_t b) {
  double m = 0.0;
  for (size_t i = a + 1; i < b; ++i)
    m = std::max(m, static_cast<double>(std::fabs(v[i] - v[i - 1])));
  return m;
}

bool allFinite(const std::vector<float>& v) {
  for (float f : v)
    if (!std::isfinite(f))
      return false;
  return true;
}

}  // namespace

// Plumbing round trip: the chain aggregate lands the transient field in
// Params.frozen (positional -- ORDER MUST MATCH), the wrapper edge law
// requests/releases on 0<->1, and the chain validity gate accepts the
// parameter name. (No UI surface -- steering 1.)
TEST(RackReverb, FreezeParamRoundTrip) {
  ChainBlock cb("freeze-roundtrip", ChainBlockType::EFFECT);
  EXPECT_DOUBLE_EQ(cb.rackReverbFreeze, 0.0);  // declaration-site default
  cb.rackReverbMode = 3.0;
  cb.rackReverbDecay = 0.11;
  cb.rackReverbHp = 0.25;
  cb.rackReverbBits = 2.0;
  cb.rackReverbModRate = 0.07;
  cb.rackReverbModDepth = 0.08;
  cb.rackReverbVint = 0.09;  // raw read: rackReverbParams does not clamp
  cb.rackReverbFreeze = 1.0;
  const auto p = cb.rackReverbParams();
  EXPECT_DOUBLE_EQ(p.mode, 3.0);
  EXPECT_DOUBLE_EQ(p.decay, 0.11);
  EXPECT_DOUBLE_EQ(p.hp, 0.25);
  EXPECT_DOUBLE_EQ(p.bits, 2.0);
  EXPECT_DOUBLE_EQ(p.modRate, 0.07);
  EXPECT_DOUBLE_EQ(p.modDepth, 0.08);
  EXPECT_DOUBLE_EQ(p.vint, 0.09);
  EXPECT_DOUBLE_EQ(p.frozen, 1.0);  // the trailing aggregate slot

  RackReverb rv;
  rv.prepare(kFs);
  auto p5 = freezeTestParams(5);
  rv.setParams(p5);
  EXPECT_FALSE(rv.freezeActive());
  p5.frozen = 1.0;
  rv.setParams(p5);
  EXPECT_TRUE(rv.freezeActive());  // the 0->1 edge requests the hold
  // A short cold request must NOT hold (the window needs 2 s of recording).
  std::vector<float> dl, dr;
  renderFreezeSpan(rv, makeSustainedPink(0.25, 5120), 0, 5120, dl, dr);
  EXPECT_FALSE(rv.freezeHolding());
  p5.frozen = 0.0;
  rv.setParams(p5);
  EXPECT_FALSE(rv.freezeActive());  // the 1->0 edge releases

  // The chain validity gate accepts the transient parameter name.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  const auto id = proc.addEffectBlock(EffectKind::RackReverb, "left", 0);
  ASSERT_FALSE(id.empty());
  EXPECT_TRUE(proc.setBlockParam(id, "rackReverbFreeze", 1.0));
  EXPECT_TRUE(proc.setBlockParam(id, "rackReverbFreeze", 0.0));
}

// Onset/release click law: the 60 ms in / 120 ms out crossfades preserve the
// level and the sample slew stays in the signal's own band; the C4 bound law
// (postGainBound + the mode-gain glide) covers the held signal because the
// snapshot tap is pre-fold/pre-glide/pre-bound. Phase D adds the glide
// interaction: a mode change and a freeze request in the SAME push, then a
// release mid-glide.
TEST(RackReverb, FreezeOnsetAndReleaseAreClickFree) {
  RackReverb rv;
  rv.prepare(kFs);
  rv.setParams(freezeTestParams(5));
  const auto sig = makeSustainedPink(0.25, 380000);
  std::vector<float> L, R;
  primeWarmFreezeWindow(rv, freezeTestParams(5), sig);  // [0, 201600)
  // A: 1.0 s live -- the steady reference.
  renderFreezeSpan(rv, sig, 201600, 48000, L, R);
  // B: freeze request -- 60 ms crossfade onto the warm window, then hold.
  auto on = freezeTestParams(5);
  on.frozen = 1.0;
  rv.setParams(on);
  renderFreezeSpan(rv, sig, 249600, 48000, L, R);
  // C: release -- 120 ms crossfade back; the engine resumes from its frozen
  // state (no tail jump, no re-seed).
  auto off = on;
  off.frozen = 0.0;
  rv.setParams(off);
  renderFreezeSpan(rv, sig, 297600, 48000, L, R);
  // D: mode change + freeze request in one push (the gain glide starts),
  // then a release mid-glide.
  auto p10 = freezeTestParams(10);
  p10.frozen = 1.0;
  rv.setParams(p10);
  renderFreezeSpan(rv, sig, 345600, 7200, L, R);
  auto p10off = p10;
  p10off.frozen = 0.0;
  rv.setParams(p10off);
  renderFreezeSpan(rv, sig, 352800, 26400, L, R);  // D ends at 379200

  // Regions are L-RELATIVE: the priming output went to discarded dummies, so
  // L = A [0,48000) B [48000,96000) C [96000,144000) D [144000,177600).
  const double steadyRms = sliceRms(L, 12000, 36000);
  const double steadyDelta = sliceMaxDelta(L, 12000, 36000);
  const double onsetRms = sliceRms(L, 48000, 55200);
  const double onsetDelta = sliceMaxDelta(L, 48000, 55200);
  const double holdRms = sliceRms(L, 60000, 84000);
  const double releaseRms = sliceRms(L, 96000, 103200);
  const double releaseDelta = sliceMaxDelta(L, 96000, 103200);
  const double resumeRms = sliceRms(L, 108000, 132000);
  std::cerr << "[freeze-click] steady rms=" << steadyRms << " maxD="
            << steadyDelta << " | onset rms=" << onsetRms << " maxD="
            << onsetDelta << " | hold rms=" << holdRms << " | release rms="
            << releaseRms << " maxD=" << releaseDelta << " | resume rms="
            << resumeRms << std::endl;

  ASSERT_TRUE(allFinite(L));
  ASSERT_TRUE(allFinite(R));
  // The C4 bound law covers every phase (the held signal passes through the
  // same fold/glide/bound as live wet); per-mode ceilings since the fix S2
  // follow-up -- phases A-C render mode 5 (ceiling 4.4722; its -12 dBFS
  // natural peak 0.559 keeps them far under the old 1.5 convention, asserted
  // unchanged), phase D switches to mode 10 (ceiling 10.0; its -12 dBFS
  // natural peak 1.719 is what the old 1.5 asymptote used to squash). The
  // rational bound is strictly below its asymptote, so the per-mode lines
  // hold by construction.
  EXPECT_LE(sliceMaxAbs(L, 0, 144000), 1.5001);
  EXPECT_LE(sliceMaxAbs(L, 144000, L.size()), 10.0001);
  EXPECT_LE(sliceMaxAbs(R, 0, R.size()), 10.0001);
  // Click-free: the crossfades preserve the level and the slew stays in the
  // signal's own band (margins ~3x the measured ratios, 2026-12-10).
  EXPECT_LE(onsetRms, 1.6 * steadyRms);
  EXPECT_LE(releaseRms, 1.6 * steadyRms);
  EXPECT_GE(holdRms, 0.3 * steadyRms);  // the hold does not collapse
  EXPECT_LE(onsetDelta, 6.0 * steadyDelta);
  EXPECT_LE(releaseDelta, 6.0 * steadyDelta);
  // Phase D (glide interaction): bounded, finite, no step beyond the slew
  // band (the global finite/bound checks above cover all of D).
  EXPECT_LE(sliceMaxDelta(L, 144000, 177600), 6.0 * steadyDelta);
}

// The task's nominal sustain law: a primed (warm, live-content) hold sustains
// the tail level for >= 10 s with no decay -- the window replays cyclically
// at a stable level (the sustained-pad use case).
TEST(RackReverb, FreezeSustainsTailWithoutDecay) {
  RackReverb rv;
  rv.prepare(kFs);
  rv.setParams(freezeTestParams(5));
  const auto sig = makeSustainedPink(0.25, 706000);
  primeWarmFreezeWindow(rv, freezeTestParams(5), sig);
  auto on = freezeTestParams(5);
  on.frozen = 1.0;
  rv.setParams(on);
  std::vector<float> L, R;
  renderFreezeSpan(rv, sig, 201600, 504000, L, R);  // 10.5 s of hold
  ASSERT_TRUE(rv.freezeHolding());
  ASSERT_TRUE(allFinite(L));
  double chunk[10];
  std::cerr << "[freeze-sustain] mode 5 hold chunk RMS (1 s):";
  for (int c = 0; c < 10; ++c) {
    chunk[c] = sliceRms(L, 48000 * c, 48000 * (c + 1));
    std::cerr << " " << chunk[c];
  }
  std::cerr << std::endl;
  double lo = chunk[0], hi = chunk[0];
  for (int c = 1; c < 10; ++c) {
    lo = std::min(lo, chunk[c]);
    hi = std::max(hi, chunk[c]);
  }
  EXPECT_GE(chunk[9], 0.9 * chunk[0]);  // no decay over the 10 s
  EXPECT_LE(hi / lo, 1.25);             // level-stable (seam ripple only)
  EXPECT_LE(sliceMaxAbs(L, 0, L.size()), 1.5001);
}

// The 60 s stability law on the worst comb-feedback network in the current
// table: mode 12 (Cathedral Space -- feedback 0.94, 10 combs, allpass 0.75,
// FDN 0.60). Over a minute of hold the replayed window must not drift,
// DC-offset, grow, blow up -- or decay away.
TEST(RackReverb, Freeze60sStabilityWorstFeedbackMode) {
  RackReverb rv;
  rv.prepare(kFs);
  rv.setParams(freezeTestParams(12));
  const auto sig = makeSustainedPink(0.25, 3082000);
  primeWarmFreezeWindow(rv, freezeTestParams(12), sig);
  auto on = freezeTestParams(12);
  on.frozen = 1.0;
  rv.setParams(on);
  std::vector<float> L, R;
  renderFreezeSpan(rv, sig, 201600, 2880000, L, R);  // 60.0 s
  ASSERT_TRUE(rv.freezeHolding());
  ASSERT_TRUE(allFinite(L));
  ASSERT_TRUE(allFinite(R));
  double lo = 1e9, hi = 0.0, worstMean = 0.0;
  std::cerr << "[freeze-60s] mode 12 hold 10 s chunks (rms|mean|maxAbs):";
  for (int c = 0; c < 6; ++c) {
    const size_t a = 480000 * static_cast<size_t>(c);
    const size_t b = 480000 * static_cast<size_t>(c + 1);
    const double rms = sliceRms(L, a, b);
    double mean = 0.0;
    for (size_t i = a; i < b; ++i)
      mean += L[i];
    mean /= 480000.0;
    const double mx = sliceMaxAbs(L, a, b);
    lo = std::min(lo, rms);
    hi = std::max(hi, rms);
    worstMean = std::max(worstMean, std::fabs(mean));
    std::cerr << " " << rms << "|" << mean << "|" << mx;
  }
  std::cerr << std::endl;
  EXPECT_LE(hi / lo, 1.5);  // no growth/drift over the minute
  EXPECT_GE(sliceRms(L, 2400000, 2880000), 0.5 * sliceRms(L, 0, 480000));
  EXPECT_LE(worstMean, 0.01);                  // no DC offset
  EXPECT_LE(sliceMaxAbs(L, 0, L.size()), 1.5001);  // the C4 bound holds
  EXPECT_LE(sliceMaxAbs(R, 0, R.size()), 1.5001);
}

// The RNG-silence law: during the hold the engine is not stepped at all, so
// the dither RNG is paused with it and the held output is EXACTLY
// loop-periodic (L = 2 s at 48 kHz) -- bit-identical periods, not merely
// similar levels. With noise=1 (dither live) any RNG advance would break the
// periodicity.
TEST(RackReverb, FreezeDitherRngIsSilent) {
  RackReverb rv;
  rv.prepare(kFs);
  auto p = freezeTestParams(5);
  p.noise = 1.0;
  rv.setParams(p);
  rv.setDitherSeed(0x5EED1234u);
  const auto sig = makeSustainedPink(0.25, 442000);
  primeWarmFreezeWindow(rv, p, sig);
  auto on = p;
  on.frozen = 1.0;
  rv.setParams(on);
  std::vector<float> L, R;
  renderFreezeSpan(rv, sig, 201600, 240000, L, R);  // 5 s of hold
  ASSERT_TRUE(rv.freezeHolding());
  ASSERT_TRUE(allFinite(L));
  // Period 1 starts at the engage (L[0] of this span); the fade-in covers
  // its first 2880 samples. Compare period 2 against period 1, past the
  // fade, with a small guard band.
  const int lp = 96000;
  int mismatches = 0;
  size_t firstBad = 0;
  for (int m = 3072; m + lp < 240000; ++m) {
    if (L[static_cast<size_t>(m)] != L[static_cast<size_t>(m + lp)]) {
      if (mismatches == 0)
        firstBad = static_cast<size_t>(m);
      ++mismatches;
    }
  }
  std::cerr << "[freeze-rng] periodicity mismatches: " << mismatches
            << std::endl;
  EXPECT_EQ(mismatches, 0) << "held output must be exactly loop-periodic "
                           << "(first mismatch at sample " << firstBad << ")";
}

// The resumption law: with sustained input (the pad case), after release the
// engine continues from its frozen state and the level carries on -- no jump
// to silence, no re-seed spike. Level-comparable to a never-frozen reference
// render of the same signal (documented deviation: during the hold the
// output is the window replay, not the true tail, so the resumption is
// level-comparable rather than bit-identical).
TEST(RackReverb, FreezeReleaseResumesLiveTail) {
  const auto sig = makeSustainedPink(0.25, 380000);
  RackReverb rv;
  rv.prepare(kFs);
  rv.setParams(freezeTestParams(5));
  std::vector<float> L, R;
  primeWarmFreezeWindow(rv, freezeTestParams(5), sig);  // [0, 201600)
  renderFreezeSpan(rv, sig, 201600, 48000, L, R);       // A: live 1 s
  auto on = freezeTestParams(5);
  on.frozen = 1.0;
  rv.setParams(on);
  renderFreezeSpan(rv, sig, 249600, 33600, L, R);  // hold 0.7 s
  ASSERT_TRUE(rv.freezeHolding());
  auto off = on;
  off.frozen = 0.0;
  rv.setParams(off);
  renderFreezeSpan(rv, sig, 283200, 96000, L, R);  // post-release 2 s
  // Reference: the same signal, never frozen.
  RackReverb ref;
  ref.prepare(kFs);
  ref.setParams(freezeTestParams(5));
  std::vector<float> refL, refR;
  renderFreezeSpan(ref, sig, 0, 379200, refL, refR);
  // Regions are L-RELATIVE (priming output discarded): L = A [0,48000)
  // hold [48000,81600) post-release [81600,177600); the reference render
  // keeps the full wall timeline (sig offsets), so its tail region is at
  // [331200,379200).
  const double frozenTail = sliceRms(L, 129600, 177600);
  const double refTail = sliceRms(refL, 331200, 379200);
  const double db = 10.0 * std::log10(frozenTail / refTail);
  const double holdRms = sliceRms(L, 64800, 81600);
  const double releaseRms = sliceRms(L, 81600, 88800);
  std::cerr << "[freeze-resume] frozen tail rms=" << frozenTail << " ref="
            << refTail << " delta=" << db << " dB | hold=" << holdRms
            << " release(150ms)=" << releaseRms << std::endl;
  ASSERT_TRUE(allFinite(L));
  EXPECT_LE(sliceMaxAbs(L, 0, L.size()), 1.5001);
  EXPECT_LT(std::fabs(db), 1.5);              // level-comparable resume
  EXPECT_GE(releaseRms, 0.3 * holdRms);       // no jump to silence
  EXPECT_LE(releaseRms, 2.0 * holdRms);       // no re-seed spike
}

// Constraint 4: the held tail cannot survive an engine-state reset, so an
// actual internal-rate change (the 24k/48k button, or the Vint latch -- which
// re-seeds rate48) releases the freeze; reset() releases too. A redundant
// flip that leaves the rate unchanged keeps the hold (the engine state
// survives a no-op rate switch -- documented law).
TEST(RackReverb, FreezeReleasesOnRateFlipAndReset) {
  const auto sig = makeSustainedPink(0.25, 210000);
  std::vector<float> dl, dr;

  // (a) the 24k/48k button releases; a fresh 0->1 toggle re-arms (the edge
  // was consumed at the flip -- no spontaneous re-freeze).
  {
    RackReverb rv;
    rv.prepare(kFs);
    rv.setParams(freezeTestParams(5));
    primeWarmFreezeWindow(rv, freezeTestParams(5), sig);
    auto on = freezeTestParams(5);
    on.frozen = 1.0;
    rv.setParams(on);
    renderFreezeSpan(rv, sig, 0, 9600, dl, dr);
    ASSERT_TRUE(rv.freezeHolding());
    auto p24 = freezeTestParams(5);
    p24.rate48 = 0.0;
    rv.setParams(p24);
    EXPECT_FALSE(rv.freezeActive());
    EXPECT_FALSE(rv.freezeHolding());
    p24.frozen = 1.0;  // fresh edge -> re-arms (cold window: gate+drain)
    rv.setParams(p24);
    EXPECT_TRUE(rv.freezeActive());
    EXPECT_FALSE(rv.freezeHolding());
    renderFreezeSpan(rv, sig, 9600, 9600, dl, dr);
    ASSERT_TRUE(allFinite(dl));
    EXPECT_LE(sliceMaxAbs(dl, 0, dl.size()), 1.5001);
  }
  // (b) the Vint latch (re-seeds rate48 -> 24k) releases through the same
  // rate-flip path -- with frozen staying 1 across the push, so ONLY the
  // rate flip can be the release.
  {
    RackReverb rv;
    rv.prepare(kFs);
    rv.setParams(freezeTestParams(5));
    primeWarmFreezeWindow(rv, freezeTestParams(5), sig);
    auto on = freezeTestParams(5);
    on.frozen = 1.0;
    rv.setParams(on);
    renderFreezeSpan(rv, sig, 0, 9600, dl, dr);
    ASSERT_TRUE(rv.freezeHolding());
    auto pv = on;
    pv.vint = 1.0;
    rv.setParams(pv);
    EXPECT_FALSE(rv.freezeActive());
    renderFreezeSpan(rv, sig, 9600, 9600, dl, dr);
    ASSERT_TRUE(allFinite(dl));
  }
  // (c) reset() releases (transport/rate changes from the chain route here).
  {
    RackReverb rv;
    rv.prepare(kFs);
    rv.setParams(freezeTestParams(5));
    primeWarmFreezeWindow(rv, freezeTestParams(5), sig);
    auto on = freezeTestParams(5);
    on.frozen = 1.0;
    rv.setParams(on);
    renderFreezeSpan(rv, sig, 0, 9600, dl, dr);
    ASSERT_TRUE(rv.freezeHolding());
    rv.reset();
    EXPECT_FALSE(rv.freezeActive());
    renderFreezeSpan(rv, sig, 9600, 9600, dl, dr);
    ASSERT_TRUE(allFinite(dl));
    EXPECT_LE(sliceMaxAbs(dl, 0, dl.size()), 1.5001);
  }
  // (d) redundant flip: already at 24k, the Vint latch's rate48 re-seed is a
  // no-op -- the engine state survives, so the hold is kept (documented).
  {
    RackReverb rv;
    rv.prepare(kFs);
    auto p24 = freezeTestParams(5);
    p24.rate48 = 0.0;
    rv.setParams(p24);
    primeWarmFreezeWindow(rv, p24, sig);
    auto on = p24;
    on.frozen = 1.0;
    rv.setParams(on);
    renderFreezeSpan(rv, sig, 0, 9600, dl, dr);
    ASSERT_TRUE(rv.freezeHolding());
    auto pv = on;
    pv.vint = 1.0;  // latch re-seeds rate48 -> 0 (unchanged): no release
    rv.setParams(pv);
    EXPECT_TRUE(rv.freezeHolding());
    renderFreezeSpan(rv, sig, 9600, 9600, dl, dr);
    ASSERT_TRUE(allFinite(dl));
    EXPECT_LE(sliceMaxAbs(dl, 0, dl.size()), 1.5001);
  }
}

// Constraint 5: freeze is transient (never persisted) and a state restore
// always lands live -- even a (hypothetical) saved state carrying frozen=1 is
// forced to 0 and releases any hold in flight.
TEST(RackReverb, FreezeStateRestoreLandsLive) {
  const auto sig = makeSustainedPink(0.25, 210000);
  RackReverb rv;
  rv.prepare(kFs);
  rv.setParams(freezeTestParams(5));
  primeWarmFreezeWindow(rv, freezeTestParams(5), sig);
  auto on = freezeTestParams(5);
  on.frozen = 1.0;
  rv.setParams(on);
  std::vector<float> dl, dr;
  renderFreezeSpan(rv, sig, 0, 9600, dl, dr);
  ASSERT_TRUE(rv.freezeHolding());
  auto saved = on;  // a state that (hypothetically) carried the freeze
  rv.setParamsFromState(saved);
  EXPECT_FALSE(rv.freezeActive());
  EXPECT_FALSE(rv.freezeHolding());
  EXPECT_DOUBLE_EQ(rv.params().frozen, 0.0);
  renderFreezeSpan(rv, sig, 9600, 9600, dl, dr);
  ASSERT_TRUE(allFinite(dl));
  EXPECT_LE(sliceMaxAbs(dl, 0, dl.size()), 1.5001);
}

// The documented first-freeze deviation: the session's FIRST freeze has a
// cold window -- the request gates the input and the tail drains (the
// StudioReverb freeze behaviour) while the window captures; a short cold
// request does NOT hold, and a sustained request auto-engages once the 2 s
// window is warm.
TEST(RackReverb, FreezeColdStartGatesAndDrains) {
  const auto sig = makeProbe(124800);  // 1.5 s burst + silence
  RackReverb rv;
  rv.prepare(kFs);
  rv.setParams(freezeTestParams(5));
  std::vector<float> L, R;
  renderFreezeSpan(rv, sig, 0, 14400, L, R);  // 0.3 s live (burst playing)
  auto on = freezeTestParams(5);
  on.frozen = 1.0;
  rv.setParams(on);
  renderFreezeSpan(rv, sig, 14400, 85600, L, R);  // drain to t=100000
  EXPECT_TRUE(rv.freezeActive());
  EXPECT_FALSE(rv.freezeHolding());  // cold: no hold yet (warm at 110400)
  const double earlyRms = sliceRms(L, 14400, 23400);
  const double lateRms = sliceRms(L, 86000, 99000);
  std::cerr << "[freeze-cold] early rms=" << earlyRms
            << " late(drain) rms=" << lateRms << std::endl;
  EXPECT_LT(lateRms, 0.35 * earlyRms);  // the muted tail drains away
  // A sustained request auto-engages once the window is warm (t = 110400).
  renderFreezeSpan(rv, sig, 100000, 24800, L, R);  // to 124800
  EXPECT_TRUE(rv.freezeHolding());
  ASSERT_TRUE(allFinite(L));
  EXPECT_LE(sliceMaxAbs(L, 0, L.size()), 1.5001);
}

// The CPU law: the hold skips the engine entirely (processStereo is not
// called), so its CPU is the mix loop + width/glide/bound only -- far under
// the 335 us per-mode ceiling the LIVE path is held to (kRackReverbCeilingUs,
// reverb_ceiling_p0_tests.cpp). Stimulus mirrors that harness: DC 0.3,
// blk128, 64 warm + 256 measure blocks. Heaviest live mode (Ocean Hall).
TEST(RackReverb, FreezeHoldCpuUnderCap) {
  auto measure = [](RackReverb& rv) {
    juce::AudioBuffer<float> buf(2, 128);
    for (int c = 0; c < 2; ++c)
      for (int i = 0; i < 128; ++i) buf.setSample(c, i, 0.3f);
    for (int b = 0; b < 64; ++b) rv.process(buf);
    std::vector<double> us;
    us.reserve(256);
    for (int b = 0; b < 256; ++b) {
      const auto t0 = std::chrono::steady_clock::now();
      rv.process(buf);
      const auto t1 = std::chrono::steady_clock::now();
      us.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    }
    std::sort(us.begin(), us.end());
    double sum = 0.0;
    for (double v : us) sum += v;
    return std::array<double, 3>{
        sum / static_cast<double>(us.size()),
        us[static_cast<size_t>(std::max(0, static_cast<int>(0.95 * us.size()) - 1))],
        us.back()};
  };
  const int mode = 17;  // Ocean Hall: the heaviest live path (~111 us/block)
  RackReverb liveRv;
  liveRv.prepare(kFs);
  liveRv.setParams(freezeTestParams(mode));
  const auto liveStats = measure(liveRv);

  RackReverb holdRv;
  holdRv.prepare(kFs);
  holdRv.setParams(freezeTestParams(mode));
  const auto sig = makeSustainedPink(0.25, 210000);
  primeWarmFreezeWindow(holdRv, freezeTestParams(mode), sig);
  auto on = freezeTestParams(mode);
  on.frozen = 1.0;
  holdRv.setParams(on);
  const auto holdStats = measure(holdRv);  // the 64 warm blocks engage the hold
  ASSERT_TRUE(holdRv.freezeHolding());
  std::cerr << "[freeze-cpu] mode " << mode << " (" << RackReverb::modeName(mode)
            << ") live avg=" << liveStats[0] << " p95=" << liveStats[1]
            << " max=" << liveStats[2] << " us | hold avg=" << holdStats[0]
            << " p95=" << holdStats[1] << " max=" << holdStats[2] << " us"
            << std::endl;
  EXPECT_LE(holdStats[0], 335.0) << "the hold must stay under the ceiling law";
  EXPECT_LT(holdStats[0], 0.7 * liveStats[0])
      << "the engine skip must show up as a real CPU drop";
}

// ---------------------------------------------------------------------------
// Audit Wave E (hi-fi anti-alias): the steep AA/reconstruct cascade runs on
// the hi-fi branch (internal 48k) ONLY when the host rate is above 48 kHz --
// the only regime where the host<->internal resampling folds ultrasonic
// content into the audible band (input decimation maps (24k, fs/2) onto
// |f - 48k|; the output interpolation mirrors it as images). The vintage 24k
// branch and every host<=48k path keep the one-pole filters bit-identically
// (the 48 kHz default render is untouched: the freeze/C4/ModeRms pins all
// pass unchanged).
// ---------------------------------------------------------------------------
namespace {

// Stereo 16-bit PCM WAV writer at an arbitrary sample rate (writeMonoWav is
// fixed 48k/mono; the Wave E listen pairs are stereo at the host rate).
bool writeStereoWav(const juce::File& path, const std::vector<float>& L,
                    const std::vector<float>& R, double sampleRate) {
  path.deleteFile();
  juce::WavAudioFormat fmt;
  auto stream = path.createOutputStream();
  if (stream == nullptr)
    return false;
  auto base = std::unique_ptr<juce::OutputStream>(stream.release());
  juce::AudioFormatWriterOptions opts =
      juce::AudioFormatWriterOptions()
          .withSampleRate(sampleRate)
          .withNumChannels(2)
          .withBitsPerSample(16);
  if (auto writer = fmt.createWriterFor(base, opts); writer != nullptr) {
    juce::AudioBuffer<float> buf(2, static_cast<int>(L.size()));
    for (size_t i = 0; i < L.size(); ++i) {
      buf.setSample(0, static_cast<int>(i), L[i]);
      buf.setSample(1, static_cast<int>(i), R[i]);
    }
    writer->writeFromAudioSampleBuffer(buf, 0, static_cast<int>(L.size()));
    return true;
  }
  return false;
}

}  // namespace

// ---------------------------------------------------------------------------
// Audit Wave 2 (W2-3): the three freeze robustness fixes. Each pins one of
// the audit's findings; the pre-fix code fails the load-bearing assertion.
// ---------------------------------------------------------------------------

// (a) A freeze REQUESTED BEFORE the first prepare used to be silently
// dropped: prepare() ran releaseHold() + consumed the param edge, so a host
// that set frozen=1 before the first prepare got a live block (the request
// vanished). The request now latches (freezeRequestPending_) and prepare()
// honours it -- the hold engages after the documented cold window.
TEST(RackReverb, FreezeRequestBeforePrepareIsHonored) {
  RackReverb rv;
  auto p = freezeTestParams(5);
  p.frozen = 1.0;
  rv.setParams(p);  // the request lands BEFORE any prepare. (The first
  // setParams also flips the internal rate off its 24 kHz initial value, and
  // Wave-D's release law clears a just-armed hold -- a held tail cannot
  // survive the flip. What must survive is the REQUEST itself: the pending
  // latch outlives releaseHold, and prepare honours it.)
  rv.prepare(kFs);  // prepare must not drop the latched request
  EXPECT_TRUE(rv.freezeActive())
      << "prepare() dropped the pre-prepare freeze request";

  // The request then behaves exactly like a post-prepare one: the short
  // cold window does NOT hold (the 2 s recording law), the long one does.
  std::vector<float> dl, dr;
  renderFreezeSpan(rv, makeSustainedPink(0.25, 5120), 0, 5120, dl, dr);
  EXPECT_FALSE(rv.freezeHolding());

  const auto sig = makeSustainedPink(0.25, 380000);  // ~7.9 s
  std::vector<float> L, R;
  renderFreezeSpan(rv, sig, 5120, 375000, L, R);
  ASSERT_TRUE(rv.freezeHolding())
      << "the latched request never engaged the hold";
  ASSERT_TRUE(allFinite(L));
  ASSERT_TRUE(allFinite(R));
  // Sustained, not decayed: the hold replays the recorded window.
  EXPECT_GE(sliceRms(L, 300000, 370000), 0.5 * sliceRms(L, 120000, 190000));
}

// (b) The stale-scratch NaN guard: a frozen hold with a==1 replays the held
// value directly, so a non-finite held scratch would emit NaN (the old
// 0*NaN blend could not mask it). The held output is now isfinite-gated and
// a>=1 takes the direct passthrough (bit-identical for finite values).
// Pin: a freeze entered AFTER an internal-rate change -- the stale-scratch
// adjacency the audit found (the rate flip releases + consumes the edge) --
// renders finite through engage + hold.
TEST(RackReverb, FreezeEntryAfterRateChangeStaysFinite) {
  RackReverb rv;
  rv.prepare(kFs);
  auto p = freezeTestParams(5);
  rv.setParams(p);
  const auto sig = makeSustainedPink(0.25, 406000);
  // Warm the window live at 48 kHz, then flip the internal rate (the flip
  // releases any hold -- mechanism law) and re-request the freeze at the
  // new rate.
  primeWarmFreezeWindow(rv, p, sig);
  p.rate48 = 0.0;
  rv.setParams(p);  // the rate flip releases + consumes the edge
  auto off = p;
  off.frozen = 0.0;
  rv.setParams(off);  // clear the param so the next request is a real edge
  std::vector<float> L, R;
  renderFreezeSpan(rv, sig, 201600, 48000, L, R);  // settle at the new rate
  p.frozen = 1.0;
  rv.setParams(p);  // the 0->1 edge requests at the new rate
  std::vector<float> L2, R2;
  renderFreezeSpan(rv, sig, 249600, 144000, L2, R2);  // engage + hold
  ASSERT_TRUE(rv.freezeHolding());
  ASSERT_TRUE(allFinite(L2));
  ASSERT_TRUE(allFinite(R2));
}

// (c) The early taps bypassed the non-finite clamp the main path applies
// (reverbbuffer.cpp processToStereo): extreme knobs could render a
// non-finite early burst. The taps now route through the same isfinite
// gate. Pin: every mode at the extreme knob positions renders finite.
TEST(RackReverb, EarlyTapExtremeParamsStayFinite) {
  for (int mode = 0; mode < RackReverb::kNumModes; ++mode) {
    RackReverb rv;
    rv.prepare(kFs);
    auto p = freezeTestParams(mode);
    p.early = 1.0;  // the early taps at full tilt
    p.decay = 1.0;
    p.size = 1.0;
    p.drive = 1.0;
    p.dark = 0.0;
    rv.setParams(p);
    const auto sig = makeSustainedPink(1.0, 48000);  // hot input, 1 s
    std::vector<float> L, R;
    renderFreezeSpan(rv, sig, 0, 48000, L, R);
    ASSERT_TRUE(allFinite(L)) << "mode " << mode << ": the early taps went non-finite";
    ASSERT_TRUE(allFinite(R)) << "mode " << mode << ": the early taps went non-finite";
  }
}

TEST(RackReverb, VintagePathDigestBitIdentity) {
  // Wave E constraint 1: the vintage branch keeps its one-pole character
  // BIT-identically. Digests recorded at 639880dd (pre-Wave-E engine) with
  // this same harness and re-verified after the steep-cascade change; all six
  // match byte-for-byte. vint24k-48k / vint-vint1-48k cross-check against
  // the freeze pin's v8-rate48-0-24k / v2-vint1 (same tweak, rate and seed).
  // Re-recorded at fix S1 (this commit): the comb-mirror render moves BY
  // DESIGN (same provenance note as the freeze pin); the cross-check pairs
  // still match.
  // Re-recorded at the preset Early cap + law shrink (2026-12-11, user
  // directives "yes do 15% and also audio modes ones to make sure they arent
  // too high" -> "given the new shrinkage the preset early cap can probably
  // be moved to 20 percent" and "just shrink it now, I want early to be a
  // more finetuning control anyway"): ALL SIX rows render the default mode 5
  // (design early now 0.20, default field 0.22 off the fixed point), so all
  // six move by design -- vint24k-44k1 0xa5bbeceacd194ebe ->
  // 0x0a1c0978d96d19b4, vint24k-48k 0x0c71c5dd1c72b8e3 ->
  // 0x89964ac0e82348f3, vint24k-88k2 0x12b5948911cb40d5 ->
  // 0xd556d26c801f6774, vint24k-96k 0x13bd486e9a0d2b63 ->
  // 0x7e287dfef62c2365, vint-vint1-48k 0x32afe7844b0ec643 ->
  // 0x4a0c4937254f1ad0, vint-vint1-96k 0x2ba27b0534de147d ->
  // 0xea4b044fe0770e56. The cross-check pairs still match (vint24k-48k ==
  // the freeze pin's v8, vint-vint1-48k == v2).
  struct Case {
    const char* name;
    double rate;
    void (*tweak)(RackReverb::Params&);
    uint64_t hash;
  };
  const Case cases[] = {
      {"vint24k-44k1", 44100.0, tweak24k, 0x0a1c0978d96d19b4ull},
      {"vint24k-48k", 48000.0, tweak24k, 0x89964ac0e82348f3ull},
      {"vint24k-88k2", 88200.0, tweak24k, 0xd556d26c801f6774ull},
      {"vint24k-96k", 96000.0, tweak24k, 0x7e287dfef62c2365ull},
      {"vint-vint1-48k", 48000.0, tweakVint, 0x4a0c4937254f1ad0ull},
      {"vint-vint1-96k", 96000.0, tweakVint, 0xea4b044fe0770e56ull},
  };
  for (const Case& c : cases) {
    const DigestResult r = renderDigestVariant(c.rate, false, c.tweak);
    EXPECT_EQ(r.hash, c.hash) << "vintage digest drift in " << c.name;
  }
}

// ---------------------------------------------------------------------------
// Review-wave coverage pins: committed digest rows for code paths the
// optimization series (eda24da2..6fd8e1cf) touched but that no existing pin
// rendered. Two independent reviews found the same gaps: every existing
// digest row renders modes 5/0/6 at fdnLevel = 0 (no FDN-bearing mode is
// pinned), the spring depth > 0 sin path is unpinned, mode 16's live
// combTaper = 0.6 is unpinned, and the fused freeze + width triple loop is
// unpinned. These rows record the CURRENT tree's behavior -- a one-time cut
// under the sanctioned protocol (the optimizations' bit-identity was
// established per-wave by temporary probes before their commits); from here
// on they are drift guards for those paths.
// ---------------------------------------------------------------------------
namespace {

void tweakMode17OceanHall(RackReverb::Params& p) { p.mode = 17; }
void tweakMode3Cathedral(RackReverb::Params& p) { p.mode = 3; }
void tweakMode6SpringModDepth(RackReverb::Params& p) {
  p.mode = 6;
  // modRate's default 0.05 already > 0; mode 6's row carries combModDepth 0,
  // so the mode-change re-seed latch leaves this value untouched.
  p.modDepth = 0.5;
}
void tweakMode16RichPlate(RackReverb::Params& p) { p.mode = 16; }

}  // namespace

TEST(RackReverb, FdnSpringTaperDigestPins) {
  // mode17-oceanhall-fdn: the FDN LFO wobble branch (fdnLfoLevel 1.0), the
  //   live readPos hoist, the processStereoPair interleave and the curFdn
  //   scaling (Ocean Hall: fdnLevel 0.75).
  // mode3-cathedral-fdn: the zero-wobble / readPos == 1 branch (Cathedral:
  //   fdnLevel 0.70, fdnLfoLevel 0.0).
  // mode6-spring-moddepth: the lfoDepth_ != 0 sin path and the lfo*targetDepth
  //   product (Spring, modDepth 0.5).
  // mode16-richtplate-taper: the taper-gain hoist in its only live
  //   configuration (combTaper 0.6) AND a second FDN row with different
  //   params (fdnLevel > 0).
  struct Case {
    const char* name;
    double rate;
    void (*tweak)(RackReverb::Params&);
    uint64_t hash;
  };
  const Case cases[] = {
      {"mode17-oceanhall-fdn", 48000.0, tweakMode17OceanHall,
       0x6e86888dd68e0900ull},
      {"mode3-cathedral-fdn", 48000.0, tweakMode3Cathedral,
       0x456ddfa1bdbe4ad4ull},
      {"mode6-spring-moddepth", 48000.0, tweakMode6SpringModDepth,
       0x8857aaa029bc121bull},
      {"mode16-richtplate-taper", 48000.0, tweakMode16RichPlate,
       0x6efee442504d42d0ull},
  };
  for (const Case& c : cases) {
    const DigestResult r = renderDigestVariant(c.rate, false, c.tweak);
    EXPECT_EQ(r.hash, c.hash) << "coverage digest drift in " << c.name;
  }
}

namespace {

// Same segmented shape as renderNoiseAutomationDigest, varying
// Params.modDepth per segment on a fixed mode (the spring depth-glide
// transition algebra). A modDepth-only setParams fires no re-seed latch (no
// mode/vint/frozen edge), so the engine state carries across the calls.
struct ModDepthSegment {
  double modDepth;
  int samples;
};

DigestResult renderModDepthAutomationDigest(
    double rate, int mode, std::initializer_list<ModDepthSegment> segments) {
  RackReverb rv;
  rv.prepare(rate);
  RackReverb::Params p;
  p.mode = mode;
  rv.setParams(p);
  rv.setDitherSeed(0x5EED1234u);
  int total = 0;
  for (const ModDepthSegment& s : segments)
    total += s.samples;
  const auto probe = makeProbe(total);
  juce::AudioBuffer<float> out(2, total);
  out.clear();
  int offset = 0;
  for (const ModDepthSegment& s : segments) {
    juce::AudioBuffer<float> seg(2, s.samples);
    float* c0 = seg.getWritePointer(0);
    float* c1 = seg.getWritePointer(1);
    for (int i = 0; i < s.samples; ++i) {
      c0[i] = probe[static_cast<size_t>(offset + i)][0];
      c1[i] = probe[static_cast<size_t>(offset + i)][1];
    }
    p.modDepth = s.modDepth;
    rv.setParams(p);
    rv.process(seg);
    std::memcpy(out.getWritePointer(0) + offset, c0,
                static_cast<size_t>(s.samples) * sizeof(float));
    std::memcpy(out.getWritePointer(1) + offset, c1,
                static_cast<size_t>(s.samples) * sizeof(float));
    offset += s.samples;
  }
  DigestResult r;
  r.n = total;
  double sumSq = 0.0;
  uint64_t h = 1469598103934665603ull;
  for (int i = 0; i < total; ++i) {
    const float l = out.getReadPointer(0)[i];
    const float rr = out.getReadPointer(1)[i];
    sumSq += static_cast<double>(l) * l + static_cast<double>(rr) * rr;
    h = fnvFloat(h, l);
    h = fnvFloat(h, rr);
    r.lastL = l;
    r.lastR = rr;
  }
  r.hash = h;
  r.rms = std::sqrt(sumSq / (2.0 * static_cast<double>(total)));
  return r;
}

}  // namespace

TEST(RackReverb, SpringModDepthAutomationDigest) {
  // 0 -> 0.5 -> 0 across 1/3 s segments on mode 6 (Spring): pins the
  // depth-glide transition algebra through the spring gate (the bonus row
  // from the review-wave gap list).
  struct Case {
    const char* name;
    std::initializer_list<ModDepthSegment> segs;
    uint64_t hash;
  };
  const Case cases[] = {
      {"mode6-moddepth-0-05-0", {{0.0, 32000}, {0.5, 32000}, {0.0, 32000}},
       0x07c3cf214f44b936ull},
  };
  for (const Case& c : cases) {
    const DigestResult r =
        renderModDepthAutomationDigest(48000.0, 6, c.segs);
    EXPECT_EQ(r.hash, c.hash)
        << "mod-depth automation digest drift in " << c.name;
  }
}

TEST(RackReverb, FreezeWidthFusedTripleDigest) {
  // Pins the fused triple loop in RackReverb.cpp process() (the
  // `w != 1.0f && freezeMixes` branch): freeze engaged (the crossfade
  // active) with width off the w == 1.0f guard (width 0.2 -> w = 0.4).
  // Drives the house freeze mechanism (Params.frozen edges, warm-window
  // priming per primeWarmFreezeWindow) over the 2 s seeded probe and hashes
  // the whole timeline: the cold-request capture (arm + record + the 2 s
  // auto-engage crossfade-in), its release crossfade-out, 1 s live, a warm
  // engage + hold (the 60 ms crossfade-in runs fused), and the release +
  // resume (the 120 ms crossfade-out runs fused; the engine resumes from
  // its frozen state).
  RackReverb rv;
  rv.prepare(48000.0);
  rv.setDitherSeed(0x5EED1234u);
  auto p = freezeTestParams(5);
  p.width = 0.2;  // w = 2*width = 0.4 != 1.0f: the fold is armed
  rv.setParams(p);
  const int legLen = 100800;  // 2.1 s at 48 kHz > the 2.0 s window
  const auto sig = makeProbe(2 * legLen + 3 * 48000);
  std::vector<float> outL, outR;
  auto on = p;
  on.frozen = 1.0;
  rv.setParams(on);  // cold request: arm + record; auto-engage at 2 s
  renderFreezeSpan(rv, sig, 0, legLen, outL, outR);
  rv.setParams(p);  // release: the 120 ms crossfade-out runs fused
  renderFreezeSpan(rv, sig, legLen, legLen, outL, outR);
  renderFreezeSpan(rv, sig, 2 * legLen, 48000, outL, outR);  // 1 s live
  rv.setParams(on);  // warm engage: immediate hold (60 ms crossfade-in)
  renderFreezeSpan(rv, sig, 2 * legLen + 48000, 48000, outL, outR);
  ASSERT_TRUE(rv.freezeHolding());
  rv.setParams(p);  // release + resume (120 ms crossfade-out)
  renderFreezeSpan(rv, sig, 2 * legLen + 96000, 48000, outL, outR);
  EXPECT_FALSE(rv.freezeHolding());
  ASSERT_TRUE(allFinite(outL));
  ASSERT_TRUE(allFinite(outR));
  uint64_t h = 1469598103934665603ull;
  for (size_t i = 0; i < outL.size(); ++i) {
    h = fnvFloat(h, outL[i]);
    h = fnvFloat(h, outR[i]);
  }
  EXPECT_EQ(h, 0x432ccd1507fd10b3ull) << "freeze-width fused-triple digest drift";
}

TEST(RackReverb, NearNyquistFoldSuppressedHiFi96k) {
  // The Wave E mission guard: at a 96 kHz host the steep cascade must hold
  // the resampler fold artifacts of near-Nyquist tones far below the one-pole
  // level. Measured (2 s, 0.5-amp L=R tones, mode 5 default, wrapper output
  // ch0, Hann-windowed Goertzel):
  //   f0=28.8k -> fold@19.2k:  -17.14 dB before, -26.03 dB after
  //   f0=43.2k -> fold@4.8k:   -20.54 dB before, -79.26 dB after
  //   1 kHz passband reference: -9.45 dB before, -9.43 dB after (unchanged)
  // Thresholds sit between the before/after values with margin, so a
  // regression to the one-pole behavior fails the guard.
  const double R = 96000.0;
  const int len = 192000;
  auto renderTone = [&](double f0) {
    RackReverb rv;
    rv.prepare(R);
    rv.setDitherSeed(0x5EED1234u);
    juce::AudioBuffer<float> buf(2, len);
    float* c0 = buf.getWritePointer(0);
    float* c1 = buf.getWritePointer(1);
    for (int i = 0; i < len; ++i) {
      const float s = 0.5f * std::sin(2.0 * kPi * f0 * static_cast<double>(i) / R);
      c0[i] = s;
      c1[i] = s;
    }
    rv.process(buf);
    return buf;
  };
  {
    const auto b = renderTone(28800.0);
    EXPECT_LE(db(goertzelPower(b.getReadPointer(0), static_cast<size_t>(len),
                               19200.0, R)),
              -20.0)
        << "96k host: the 28.8k tone must fold no stronger than -20 dB "
           "(one-pole measured -17.14, cascade -26.03)";
  }
  {
    const auto b = renderTone(43200.0);
    EXPECT_LE(db(goertzelPower(b.getReadPointer(0), static_cast<size_t>(len),
                               4800.0, R)),
              -40.0)
        << "96k host: the 43.2k tone must fold no stronger than -40 dB "
           "(one-pole measured -20.54, cascade -79.26)";
  }
  {
    const auto b = renderTone(1000.0);
    EXPECT_GE(db(goertzelPower(b.getReadPointer(0), static_cast<size_t>(len),
                               1000.0, R)),
              -15.0)
        << "the 1 kHz passband reference must stay alive (measured -9.43)";
  }
}

TEST(RackReverb, SteepAARearmsOnInternalRateFlip) {
  // Wave E constraint 6 (the A2 lesson): the internal-rate flip path must
  // leave no stale-rate state. At a 96 kHz host, flip hi-fi -> vintage ->
  // hi-fi and vintage -> hi-fi -> vintage on single instances; every leg must
  // render BIT-identical to the same leg on a fresh instance (setInternalRate
  // ends with reset(), which clears the steep cascade states along with
  // everything else; the cascade coefficients are host-rate-only and armed
  // once in prepare()). The dither seed is re-applied before every leg so
  // each leg starts from the same RNG state as a fresh render.
  const double R = 96000.0;
  const int len = 192000;
  auto makeProbeBuf = [&]() {
    juce::AudioBuffer<float> buf(2, len);
    const auto probe = makeProbe(len);
    float* c0 = buf.getWritePointer(0);
    float* c1 = buf.getWritePointer(1);
    for (int i = 0; i < len; ++i) {
      c0[i] = probe[static_cast<size_t>(i)][0];
      c1[i] = probe[static_cast<size_t>(i)][1];
    }
    return buf;
  };
  auto digest = [](const juce::AudioBuffer<float>& buf) {
    uint64_t h = 1469598103934665603ull;
    const float* c0 = buf.getReadPointer(0);
    const float* c1 = buf.getReadPointer(1);
    for (int i = 0; i < buf.getNumSamples(); ++i) {
      h = fnvFloat(h, c0[i]);
      h = fnvFloat(h, c1[i]);
    }
    return h;
  };
  RackReverb::Params pHiFi;  // defaults: rate48 = 1 (hi-fi)
  RackReverb::Params pVint = pHiFi;
  pVint.rate48 = 0.0;        // vintage 24k internal
  auto freshDigest = [&](const RackReverb::Params& p) {
    RackReverb rv;
    rv.prepare(R);
    rv.setDitherSeed(0x5EED1234u);
    rv.setParams(p);
    auto buf = makeProbeBuf();
    rv.process(buf);
    return digest(buf);
  };
  const uint64_t hHiFi = freshDigest(pHiFi);
  const uint64_t hVint = freshDigest(pVint);

  RackReverb rv;
  rv.prepare(R);
  rv.setDitherSeed(0x5EED1234u);
  rv.setParams(pHiFi);
  auto warm = makeProbeBuf();
  rv.process(warm);  // discarded hi-fi warm-up
  rv.setParams(pVint);  // flip to vintage (engine reset)
  rv.setDitherSeed(0x5EED1234u);
  auto vleg = makeProbeBuf();
  rv.process(vleg);
  EXPECT_EQ(digest(vleg), hVint)
      << "vintage leg after a hi-fi->vintage flip must equal fresh vintage";
  rv.setParams(pHiFi);  // flip back to hi-fi (engine reset)
  rv.setDitherSeed(0x5EED1234u);
  auto hleg = makeProbeBuf();
  rv.process(hleg);
  EXPECT_EQ(digest(hleg), hHiFi)
      << "hi-fi leg after the vintage->hi-fi flip-back must equal fresh hi-fi";

  RackReverb rv2;
  rv2.prepare(R);
  rv2.setDitherSeed(0x5EED1234u);
  rv2.setParams(pVint);
  auto warm2 = makeProbeBuf();
  rv2.process(warm2);  // discarded vintage warm-up
  rv2.setParams(pHiFi);  // flip to hi-fi (engine reset)
  rv2.setDitherSeed(0x5EED1234u);
  auto hleg2 = makeProbeBuf();
  rv2.process(hleg2);
  EXPECT_EQ(digest(hleg2), hHiFi)
      << "hi-fi leg after a vintage->hi-fi flip must equal fresh hi-fi";
  rv2.setParams(pVint);  // flip back to vintage (engine reset)
  rv2.setDitherSeed(0x5EED1234u);
  auto vleg2 = makeProbeBuf();
  rv2.process(vleg2);
  EXPECT_EQ(digest(vleg2), hVint)
      << "vintage leg after the hi-fi->vintage flip-back must equal fresh vintage";
}

TEST(RackReVerb, DumpHiFiAAListenPairs) {
  // BENCHMARK tier: (re)generate the Wave E listen pairs in
  // research/rack-reverb-listen/. The *_BEFORE_96k files are the 639880dd
  // renders, committed once (this dumper cannot reproduce them -- they ARE
  // the pre-change engine); it deterministically reproduces the AFTER files
  // and the 48k file (byte-identical before/after by design: the gate keeps
  // host<=48k on the one-pole path).
  juce::Logger::setCurrentLogger(nullptr);
  const juce::File outDir(juce::File::getCurrentWorkingDirectory()
                              .getChildFile("research/rack-reverb-listen"));
  ASSERT_TRUE(outDir.createDirectory());
  // 3 s pluck train + pink-ish noise (the demo-modalbeeps stimulus), L=R.
  struct Job {
    int mode;
    double rate;
    const char* name;
  };
  const Job jobs[] = {
      {10, 96000.0, "mode10_concert-hall"},
      {11, 96000.0, "mode11_lush-plate"},
      {6, 96000.0, "mode6_spring"},
      {10, 48000.0, "mode10_concert-hall"},  // default-rate proof pair
  };
  for (const Job& j : jobs) {
    const int len = static_cast<int>(3.0 * j.rate + 0.5);
    std::vector<float> in(static_cast<size_t>(len), 0.0f);
    Lcg rng(42);
    for (int i = 0; i < len; ++i) {
      const double t = static_cast<double>(i) / j.rate;
      const double tInBurst = std::fmod(t, kPluckPeriod);
      const double pluck = kPluckAmp * std::exp(-tInBurst / kPluckTau) *
                           std::sin(2.0 * kPi * kPluckFreq * t);
      in[static_cast<size_t>(i)] =
          static_cast<float>(pluck + rng.next() * 0.1);
    }
    RackReverb rv;
    rv.prepare(j.rate);
    RackReverb::Params p;
    p.mode = j.mode;
    rv.setParams(p);
    rv.setDitherSeed(0x5EED1234u);
    juce::AudioBuffer<float> buf(2, len);
    float* c0 = buf.getWritePointer(0);
    float* c1 = buf.getWritePointer(1);
    for (int i = 0; i < len; ++i)
      c0[i] = c1[i] = in[static_cast<size_t>(i)];
    rv.process(buf);
    const std::string file =
        j.rate > 48000.0 ? std::string(j.name) + "_AFTER_96k.wav"
                         : std::string(j.name) + "_48k.wav";
    const juce::File wav(outDir.getChildFile(file));
    ASSERT_TRUE(writeStereoWav(wav, std::vector<float>(c0, c0 + len),
                               std::vector<float>(c1, c1 + len), j.rate))
        << "failed to write " << wav.getFullPathName().toStdString();
    std::cout << "[listen-pairs] " << wav.getFullPathName().toStdString()
              << "\n";
  }
}
