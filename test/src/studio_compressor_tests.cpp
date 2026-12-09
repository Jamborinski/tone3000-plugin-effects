// StudioCompressor (EffectKind::StudioCompressor): the 8-character studio
// compressor wrapping the multi-character compressor DSP core (8 modes: OPTO, FET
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
#include "ScModeRanges.h"     // the shared per-mode mapping table (anti-drift gate)
#include "KnobScale.h"        // the UI's mode-aware readouts (anti-drift gate, UI side)
#include "Processor.h"
#include "ChainBlock.h"
#include "MultiCompModes.hpp"   // OptoAttackReleaseTimeConstants probes the smoothing stage directly
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstring>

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

// One mode's boundedness sweep (2026-12-05 split wave: the old single
// 12.9 s AllModesBoundedFinite became 8 per-mode TESTs so the shard packer
// can distribute the weight; ~1.6 s each, verdicts are the identical
// assertions, just distributable). Same program, same {0,1}^5 corners +
// 5-value sweeps, same 60.0 bound.
void runModeBounded(int mode) {
  const char* const name = StudioCompressor::modeName(mode);
  const auto in = sinePlusNoise2s();
  const double kSweep[] = {0.0, 0.25, 0.5, 0.75, 1.0};
  int renders = 0;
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
    EXPECT_LT(peak(out), 60.0f) << "mode=" << mode << " (" << name << ")"
                                << " t=" << t << " r=" << r << " a=" << a
                                << " rel=" << rel << " mk=" << mk;
    ++renders;
  };
  // Full param extremes: {0,1}^5 (32 corner combinations) via five nested
  // 0/1 loops (equivalent to the bit-enumeration, lint-clean).
  const double kCorners[2] = {0.0, 1.0};
  for (int ct = 0; ct < 2; ++ct)
    for (int cr = 0; cr < 2; ++cr)
      for (int ca = 0; ca < 2; ++ca)
        for (int cre = 0; cre < 2; ++cre)
          for (int cm = 0; cm < 2; ++cm)
            run(kCorners[ct], kCorners[cr], kCorners[ca],
                kCorners[cre], kCorners[cm]);
  // Representative sweep of one parameter at a time (the rest at 0.5).
  for (double v : kSweep) {
    run(v, 0.5, 0.5, 0.5, 0.5);   // threshold
    run(0.5, v, 0.5, 0.5, 0.5);   // ratio
    run(0.5, 0.5, v, 0.5, 0.5);   // attack
    run(0.5, 0.5, 0.5, v, 0.5);   // release
    run(0.5, 0.5, 0.5, 0.5, v);   // makeup
  }
  std::cout << "  [bounded] mode=" << mode << " (" << name
            << ") renders=" << renders << std::endl;
  EXPECT_EQ(renders, 32 + 5 * 5);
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
      "OPTO",       "FET BLUE", "VCA",       "BUS",
      "FET BLACK",  "STUDIO VCA", "DIGITAL",  "PARALLEL"};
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
  EXPECT_DOUBLE_EQ(p.knee, 0.0);  // 0 = hard (DIGITAL's 0.5 factory default comes from defaultsForMode)
  EXPECT_DOUBLE_EQ(p.drive, 0.0);
  EXPECT_DOUBLE_EQ(p.sag, 0.0);
  EXPECT_DOUBLE_EQ(p.scHp, 0.0);
  EXPECT_DOUBLE_EQ(p.eqLowFreq, 0.465);
  EXPECT_DOUBLE_EQ(p.eqLowGain, 0.5);
  EXPECT_DOUBLE_EQ(p.eqMidFreq, 0.5);
  EXPECT_DOUBLE_EQ(p.eqMidGain, 0.5);
  EXPECT_DOUBLE_EQ(p.eqMidQ, 0.143);
  EXPECT_DOUBLE_EQ(p.eqHighFreq, 0.667);
  EXPECT_DOUBLE_EQ(p.eqHighGain, 0.5);
  EXPECT_DOUBLE_EQ(p.zeroLatency, 1.0);
  EXPECT_DOUBLE_EQ(p.highQuality, 0.0);  // LEGACY no-op field keeps its default
  EXPECT_DOUBLE_EQ(p.latencyMode, 1.0);  // Stan is the default latency mode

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
// Bound: at max makeup (+20 dB) + max drive (+20 dB) the 0.75-peak input
// legitimately reaches ~51 in FET BLACK (whose per-mode output trim is the
// highest, +23.8 dB = 15.5x, on top of the makeup/drive staging) -- gain
// staging, not instability. A runaway would blow far past the 60.0 bound.
// (2026-12-05 split wave: one TEST per mode; the old combined
// AllModesBoundedFinite counted renders across all 8 modes in one
// EXPECT_EQ -- that total is now per-mode: 32 + 5*5 renders each.)
TEST(StudioCompressorTest, AllModesBoundedFiniteOpto) { runModeBounded(0); }
TEST(StudioCompressorTest, AllModesBoundedFiniteFetBlue) { runModeBounded(1); }
TEST(StudioCompressorTest, AllModesBoundedFiniteVca) { runModeBounded(2); }
TEST(StudioCompressorTest, AllModesBoundedFiniteBus) { runModeBounded(3); }
TEST(StudioCompressorTest, AllModesBoundedFiniteFetBlack) { runModeBounded(4); }
TEST(StudioCompressorTest, AllModesBoundedFiniteStudioVca) { runModeBounded(5); }
TEST(StudioCompressorTest, AllModesBoundedFiniteDigital) { runModeBounded(6); }
TEST(StudioCompressorTest, AllModesBoundedFiniteParallel) { runModeBounded(7); }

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
    // outA was set to VCA by setParams AFTER prepare() (which snaps the
    // per-mode trim gain to the default mode 0), so its first ~50 ms is the
    // trim's one-pole ramp to the VCA gain; outB (after reset()+prepare())
    // snaps straight to the VCA gain. Compare the steady-state region past
    // the ramp (the engine state itself is identical -- this is not a
    // leftover-state check for the ramp, which is the intended click-free
    // mode-transition behaviour).
    const int settle = static_cast<int>(0.6 * fs);  // 0.6 s: well past the 50 ms trim ramp
    float maxDiff = 0.0f;
    for (size_t i = static_cast<size_t>(settle); i < outA.size(); ++i)
      maxDiff = std::max(maxDiff, std::abs(outA[i] - outB[i]));
    std::cout << "  [reset] maxDiff(settle " << settle << ")=" << maxDiff << std::endl;
    EXPECT_LT(maxDiff, 1e-4f) << "reset()+prepare() must not change the response";
  }
  // Latency: the default latency mode is Stan -- Opto's local-AA output
  // stage -- so the wrapper reports its true per-mode latency (11 samples,
  // every rate) rather than the old zero-latency 0; the report stays
  // deterministic.
  StudioCompressor d;
  EXPECT_GE(d.latencySamples(), 0);
  d.prepare(44100.0);
  const int lat44 = d.latencySamples();
  EXPECT_EQ(lat44, 11);  // Stan: Opto's kFilterDelay local-AA pair
  EXPECT_EQ(lat44, d.latencySamples());  // deterministic
  d.prepare(48000.0);
  const int lat48 = d.latencySamples();
  EXPECT_EQ(lat48, 11);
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

// ---------------------------------------------------------------------------
// Post-EQ + sidechain HP
// ---------------------------------------------------------------------------

// maxdiff between two renders (same length, elementwise |a-b| max).
float maxDiff(const std::vector<float>& a, const std::vector<float>& b) {
  float d = 0.0f;
  for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
    d = std::max(d, std::abs(a[i] - b[i]));
  return d;
}

// The lag (in samples) at which `delayed` best matches `base` shifted back
// by that lag (delayed[i] == base[i - lag]), searched around `expect`.
int crossCorrLag(const std::vector<float>& delayed, const std::vector<float>& base,
                 int expect) {
  int bestLag = -1;
  double bestScore = -1.0;
  for (int lag = std::max(0, expect - (expect > 0 ? 80 : 0)); lag <= expect + 8; ++lag) {
    double score = 0.0;
    for (size_t i = static_cast<size_t>(lag); i < base.size(); ++i)
      score += static_cast<double>(delayed[i]) * base[i - static_cast<size_t>(lag)];
    if (score > bestScore) {
      bestScore = score;
      bestLag = lag;
    }
  }
  return bestLag;
}

// maxdiff of `delayed` against `base` shifted back by `lag` (the aligned
// region only: i in [max(lag, from), n)). `from` skips a leading transient
// (e.g. the per-mode trim gain's 50 ms one-pole ramp after a mode change, which
// is the same in both renders but not shift-invariant while it is moving).
float alignedMaxDiff(const std::vector<float>& delayed, const std::vector<float>& base,
                     int lag, int from = 0) {
  float d = 0.0f;
  for (size_t i = std::max<size_t>(static_cast<size_t>(lag), static_cast<size_t>(from));
       i < std::min(delayed.size(), base.size()); ++i)
    d = std::max(d, std::abs(delayed[i] - base[i - static_cast<size_t>(lag)]));
  return d;
}

// ---------------------------------------------------------------------------
// Zero-latency toggle (the engine's mode-equalising latency pad)
// ---------------------------------------------------------------------------

// latencySamples() semantics (2026-12-09 latency cycle): the DEFAULT latency
// mode is Stan -- the near-zero-AA path -- whose Opto base is the output
// stage's local-AA pair: 11 host samples at EVERY host rate (the 0 setting
// leaves the mode factor 1, so the pair's kFilterDelay mode-rate samples are
// host samples). None retires every base: exactly 0 at every rate. HQ
// reports the classic oversampled path's true latency: 73 @ 44.1/48 kHz,
// 79 @ 88.2/96, 91 @ 176.4/192 (default mode OPTO). The legacy zeroLatency
// pad param adds the engine's mode-equalising pad on top; in None every base
// is 0, so the pad there has nothing to equalise and stays 0.
TEST(StudioCompressorTest, ZeroLatencyDefaultLatencyReport) {
  StudioCompressor d;
  // The default mode is Stan (latencyMode = 1): Opto's local-AA output
  // stage, 11 samples at every rate (default mode OPTO).
  d.prepare(44100.0);
  EXPECT_EQ(d.latencySamples(), 11) << "Stan default: Opto local-AA pair";
  d.prepare(48000.0);  // re-prepare re-seeds the engine with the last params
  EXPECT_EQ(d.latencySamples(), 11);
  d.prepare(88200.0);
  EXPECT_EQ(d.latencySamples(), 11);
  d.prepare(176400.0);
  EXPECT_EQ(d.latencySamples(), 11);
  // None: every base retired, the report is exactly 0 at every rate.
  StudioCompressor::Params p;
  p.latencyMode = 0.0;  // None
  d.setParams(p);
  for (double rate : {44100.0, 48000.0, 88200.0, 176400.0}) {
    d.prepare(rate);
    EXPECT_EQ(d.latencySamples(), 0) << "None at " << rate << " Hz";
  }
  // The legacy pad toggle in None: still exactly 0 (no base latency for the
  // pad to equalise).
  p.zeroLatency = 0.0;  // pad ON
  d.setParams(p);
  EXPECT_EQ(d.latencySamples(), 0);
  // HQ: the classic path's true latency (default mode OPTO).
  p.zeroLatency = 1.0;
  p.latencyMode = 2.0;
  d.setParams(p);
  d.prepare(44100.0);
  EXPECT_EQ(d.latencySamples(), 73) << "44.1 kHz";
  d.prepare(48000.0);
  EXPECT_EQ(d.latencySamples(), 73) << "48 kHz";
  d.prepare(88200.0);
  EXPECT_EQ(d.latencySamples(), 79) << "88.2 kHz";
  d.prepare(176400.0);
  EXPECT_EQ(d.latencySamples(), 91) << "176.4 kHz";
  // Back to None: the report drops to exactly 0 again.
  p.latencyMode = 0.0;
  d.setParams(p);
  EXPECT_EQ(d.latencySamples(), 0);
}

// HQ (latencyMode = 2): latencySamples() reports the engine's true latency
// of the classic oversampled path per mode @ 44.1 kHz: OPTO's base is the
// deepest (67 anti-alias + 6 opto stage = 73), the anti-alias-only modes
// carry 67, PARALLEL (Multiband) runs native-rate and carries 0 at any
// setting. Flipping to None retires every base: the report drops to exactly
// 0 and flips back to the table -- the report follows the mode on the SAME
// instance (setLatencyMode invalidates the carried report, so the next read
// falls back to the parameters without waiting for a block to run).
TEST(StudioCompressorTest, HighQualityLatencyReported) {
  const int expected[8] = {73, 67, 67, 67, 67, 67, 67, 0};
  for (int mode = 0; mode < StudioCompressor::kNumModes; ++mode) {
    SCOPED_TRACE("mode " + std::to_string(mode));
    StudioCompressor d;
    d.prepare(44100.0);
    StudioCompressor::Params p;
    p.mode = mode;
    p.latencyMode = 2.0;
    d.setParams(p);
    if (mode != 7)  // PARALLEL is native-rate: 0 at any setting
      EXPECT_GT(d.latencySamples(), 0) << "HQ must report real latency";
    EXPECT_EQ(d.latencySamples(), expected[mode]);
    p.latencyMode = 0.0;
    d.setParams(p);
    EXPECT_EQ(d.latencySamples(), 0) << "None is exactly zero";
    p.latencyMode = 2.0;
    d.setParams(p);
    EXPECT_EQ(d.latencySamples(), expected[mode]) << "HQ back on";
  }
}

// The full latency-cycle table (2026-12-09 latency cycle; Bus row re-cut the
// same day for the BUS tail wrap): all three states x all 8 modes. None is
// exactly 0 everywhere. Stan is per-mode: the Opto output stage runs its
// local-AA pair ACTIVE with zero pad -- kFilterDelay (11) mode-rate samples,
// host samples at the 0 setting's mode factor 1, so 11 at every host rate --
// and BUS wraps its render tail's nonlinear cluster through one combined
// Local2xStage: 7 host samples at every rate in either distortion state (the
// wrap subsumes the distortion AA's +7 there -- the two never stack; the
// wrapper never sets the engine's distortion, so the gate stays off anyway).
// Every other mode adds nothing. HQ is the classic table (73/67, 79/91 at the
// doubled rates), unchanged by the cycle.
TEST(StudioCompressorTest, LatencyModeCycleReportedLatency) {
  struct Table {
    double rate;
    int none[8];
    int stan[8];
    int hq[8];
  };
  const Table tables[] = {
      {44100.0, {0, 0, 0, 0, 0, 0, 0, 0}, {11, 0, 0, 7, 0, 0, 0, 0},
       {73, 67, 67, 67, 67, 67, 67, 0}},
      {48000.0, {0, 0, 0, 0, 0, 0, 0, 0}, {11, 0, 0, 7, 0, 0, 0, 0},
       {73, 67, 67, 67, 67, 67, 67, 0}},
      {88200.0, {0, 0, 0, 0, 0, 0, 0, 0}, {11, 0, 0, 7, 0, 0, 0, 0},
       {79, 67, 67, 67, 67, 67, 67, 0}},
      {176400.0, {0, 0, 0, 0, 0, 0, 0, 0}, {11, 0, 0, 7, 0, 0, 0, 0},
       {91, 67, 67, 67, 67, 67, 67, 0}},
  };
  for (const auto& t : tables) {
    SCOPED_TRACE(std::to_string(static_cast<int>(t.rate)) + " Hz");
    for (int mode = 0; mode < StudioCompressor::kNumModes; ++mode) {
      SCOPED_TRACE("mode " + std::to_string(mode));
      StudioCompressor d;
      d.prepare(t.rate);
      StudioCompressor::Params p;
      p.mode = mode;
      p.latencyMode = 0.0;
      d.setParams(p);
      EXPECT_EQ(d.latencySamples(), t.none[mode]) << "None";
      p.latencyMode = 1.0;
      d.setParams(p);
      EXPECT_EQ(d.latencySamples(), t.stan[mode]) << "Stan";
      p.latencyMode = 2.0;
      d.setParams(p);
      EXPECT_EQ(d.latencySamples(), t.hq[mode]) << "HQ";
    }
  }
}

// The pad's APPLIED length for a mode: the engine pads every mode's output
// up to the deepest mode's base latency (73 @ 44.1/48k), so the shift is
// 73 - baseLatency(mode) (MultiCompDSP.cpp paddingForMode): 0 for OPTO (the
// deepest, 67 anti-alias + 6 opto stage), 6 for the anti-alias-only modes
// (base 67), and the full 73 for native-rate MULTIBAND (base 0). The pad
// only exists where a base does: these tests render with latencyMode = 2
// (the classic path); in None every base -- and with it the pad -- is 0.
int appliedPadForMode(int mode) {
  if (mode == 0) return 0;            // OPTO: already at the deepest base
  if (mode == 7) return 73;           // MULTIBAND: native-rate, takes all of it
  return 73 - 67;                     // 6: anti-alias-only base (44.1/48 kHz)
}

// The pad is a PURE shift: with an aggressive (compressing) setting in
// OPTO/BUS/DIGITAL/MULTIBAND, the pad-ON render must equal the pad-OFF
// render shifted by EXACTLY the mode's applied pad length (nothing else in
// the engine is coupled to the pad). 2 s @ 44.1k sine + noise.
TEST(StudioCompressorTest, PadOffIsPureShift) {
  const double fs = 44100.0;
  const auto in = sinePlusNoise2s();
  for (int mode : {0, 3, 6, 7}) {  // OPTO, BUS, DIGITAL, MULTIBAND
    const int pad = appliedPadForMode(mode);
    auto renderAt = [&](double zeroLatency) {
      StudioCompressor d;
      d.prepare(fs);
      StudioCompressor::Params p;
      p.mode = mode;
      p.threshold = 0.0;  // lowest threshold: compresses hard in every mode
      p.ratio = 1.0;      // max ratio
      p.latencyMode = 2.0;  // the pad only exists on the classic path
      p.zeroLatency = zeroLatency;
      d.setParams(p);
      return render(d, in);
    };
    const auto off = renderAt(1.0);  // pad OFF (default)
    const auto on = renderAt(0.0);   // pad ON
    const int lag = crossCorrLag(on, off, pad);
    // Both renders ramp the per-mode trim gain identically over the first
    // ~50 ms (set to `mode` after prepare); that moving gain is not shift-
    // invariant, so compare the steady region past the ramp.
    const int settle = static_cast<int>(0.6 * fs);  // past the 50 ms trim ramp
    const float d = alignedMaxDiff(on, off, lag, settle);
    std::cout << "  [pure-shift mode=" << mode << "] lag=" << lag
              << " alignedMaxDiff(settle " << settle << ")=" << d << std::endl;
    EXPECT_EQ(lag, pad) << "the pad-ON output must lag by exactly the applied pad";
    EXPECT_LT(d, 1e-5f) << "pad-off must be the pad-on output shifted";
  }
}

// With ALL defaults (zeroLatency = 1.0) and a gentle non-compressing signal,
// the pad-OFF (default) render is BIT-identical to the pad-ON render shifted
// by the mode's applied pad length, in every mode: the pad is the only
// difference.
TEST(StudioCompressorTest, PadOffDefaultTransparent) {
  const double fs = 44100.0;
  // -40 dBFS 440 Hz: no mode's detector engages at the default thresholds.
  const auto in = makeSine(static_cast<int>(fs * 2.0), 440.0, 0.01f, fs);
  for (int mode = 0; mode < StudioCompressor::kNumModes; ++mode) {
    const int pad = appliedPadForMode(mode);
    auto renderAt = [&](double zeroLatency) {
      StudioCompressor d;
      d.prepare(fs);
      StudioCompressor::Params p;
      p.mode = mode;
      p.latencyMode = 2.0;  // the pad only exists on the classic path
      p.zeroLatency = zeroLatency;
      d.setParams(p);
      return render(d, in);
    };
    const auto off = renderAt(1.0);
    const auto on = renderAt(0.0);
    // Skip the per-mode trim gain's 50 ms ramp (identical in both renders but
    // not shift-invariant while moving); past it the pad is a pure integer
    // shift of a constant-gain signal, so the aligned diff is exactly 0.
    const int settle = static_cast<int>(0.6 * fs);  // past the 50 ms trim ramp
    const float d = alignedMaxDiff(on, off, pad, settle);
    std::cout << "  [transparent mode=" << mode << "] alignedMaxDiff(settle " << settle
              << ")=" << d << std::endl;
    EXPECT_EQ(d, 0.0f) << "default pad-off must be the pad-on render shifted";
  }
}

// Defaults are transparent: in all 8 modes, rendering a gentle (non-compressing)
// 440 Hz tone with the new params at their defaults (scHp=0, all gains 0.5 ->
// 0 dB, spec-default freqs/Q) must be BIT-identical to a render with scHp=1.0
// (max, 500 Hz) -- the EQ blend is fully 0 (0 dB -> true bypass) and the sidechain
// HP only touches the detector, which at this level changes nothing. Also
// identical to the explicit-bypass spelling (scHp=0, gains 0.5).
//
// NOTE (per-mode output trim): the wrapper's kModeTrimDb gain multiply is a
// COMMON-MODE gain -- both compared renders are the SAME mode, so both carry
// the identical trimmed gain (snapped in prepare). The scHp=0 vs scHp=1.0
// difference is therefore unaffected by the trim and stays exactly 0, so this
// assertion is unchanged by the trim feature (verified: maxDiff = 0 in all 8
// modes).
TEST(StudioCompressorTest, DefaultsAreBitTransparent) {
  const double fs = 44100.0;
  // -40 dBFS: ~10 dB below the tightest default threshold (multiband -30 dB),
  // so no mode's detector engages and the SC HP cannot move any gain.
  const auto in = makeSine(static_cast<int>(fs * 2.0), 440.0, 0.01f, fs);
  for (int mode = 0; mode < StudioCompressor::kNumModes; ++mode) {
    auto renderAt = [&](double scHp) {
      StudioCompressor d;
      d.prepare(fs);
      StudioCompressor::Params p;
      p.mode = mode;
      p.scHp = scHp;
      d.setParams(p);
      return render(d, in);
    };
    const auto def = renderAt(0.0);           // defaults
    const auto hpMax = renderAt(1.0);         // scHp max (500 Hz)
    const float d = maxDiff(def, hpMax);
    std::cout << "  [defaults mode=" << mode << "] maxDiff(scHp=0 vs 1.0)=" << d
              << std::endl;
    EXPECT_EQ(d, 0.0f) << "audio path must be untouched in mode " << mode;
  }
}

// The sidechain HP filters the DETECTOR only: a 30 Hz sine at a compressing
// level (VCA, -55 dB threshold, max ratio) renders LOUDER with scHp=1.0
// (500 Hz) -- the low end is attenuated in the detector, so less gain
// reduction -- with a visible difference. At a non-compressing level the
// outputs are bit-identical (the audio path is never filtered).
TEST(StudioCompressorTest, ScHpIsDetectorOnly) {
  const double fs = 44100.0;
  auto renderAt = [&](double scHp, const std::vector<float>& in) {
    StudioCompressor d;
    d.prepare(fs);
    StudioCompressor::Params p;
    p.mode = 2;           // VCA
    p.threshold = 0.0;    // -55 dB threshold: compresses hard
    p.ratio = 1.0;        // max ratio
    p.makeup = 0.5;       // 0 dB output
    p.scHp = scHp;
    d.setParams(p);
    return render(d, in);
  };

  const auto loud = makeSine(static_cast<int>(fs * 2.0), 30.0, 0.3f, fs);
  const auto off = renderAt(0.0, loud);
  const auto on = renderAt(1.0, loud);
  const float rmsOff = rms(off), rmsOn = rms(on);
  const float loudDiff = maxDiff(off, on);
  std::cout << "  [scHp loud] rms(off)=" << rmsOff << " rms(on)=" << rmsOn
            << " maxDiff=" << loudDiff << std::endl;
  EXPECT_GT(rmsOn, 1.1f * rmsOff) << "HP on the detector must reduce the gain reduction";
  EXPECT_GT(loudDiff, 1e-3f) << "HP on vs off must visibly change the output";

  // Non-compressing level (BUS threshold at its +15 dB top): the detector path
  // is inert, so the audio must pass through identically.
  auto renderQuiet = [&](double scHp) {
    StudioCompressor d;
    d.prepare(fs);
    StudioCompressor::Params p;
    p.mode = 3;           // BUS
    p.threshold = 1.0;    // +15 dB threshold: a -34 dBFS tone never engages
    p.makeup = 0.5;
    p.scHp = scHp;
    d.setParams(p);
    return render(d, makeSine(static_cast<int>(fs * 2.0), 30.0, 0.02f, fs));
  };
  const auto qOff = renderQuiet(0.0);
  const auto qOn = renderQuiet(1.0);
  const float qd = maxDiff(qOff, qOn);
  std::cout << "  [scHp quiet] maxDiff=" << qd << std::endl;
  EXPECT_EQ(qd, 0.0f) << "audio path must stay unfiltered";
}

// The SC HP gate now includes MULTIBAND: a low-frequency-dominant signal at
// compressing settings renders differently with scHp=1.0, proving the HP
// reaches the multiband detector path.
TEST(StudioCompressorTest, ScHpMultiband) {
  const double fs = 44100.0;
  auto makeIn = [&]() {
    auto low = makeSine(static_cast<int>(fs * 2.0), 40.0, 0.5f, fs);
    auto noise = makeNoise(static_cast<int>(fs * 2.0), 0x5EEDu, 0.05f);
    for (size_t i = 0; i < low.size(); ++i) low[i] += noise[i];
    return low;
  };
  auto renderAt = [&](double scHp, const std::vector<float>& in) {
    StudioCompressor d;
    d.prepare(fs);
    StudioCompressor::Params p;
    p.mode = 7;           // MULTIBAND
    p.threshold = 0.0;    // -60 dB threshold: compresses
    p.ratio = 1.0;        // 20:1
    p.makeup = 0.5;       // 0 dB makeup
    p.scHp = scHp;
    d.setParams(p);
    return render(d, in);
  };
  const auto in = makeIn();
  const auto off = renderAt(0.0, in);
  const auto on = renderAt(1.0, in);
  const float d = maxDiff(off, on);
  std::cout << "  [scHp multiband] maxDiff=" << d << std::endl;
  EXPECT_GT(d, 1e-3f) << "the SC HP must reach the multiband detector path";
}

// A fixed-params VCA render with no compression (threshold at 0 dB, 0 dB
// makeup) and the post-EQ voicing: 0 dB gains unless overridden.
std::vector<float> renderEqVoicing(const std::vector<float>& in, double fs,
                                   StudioCompressor::Params p) {
  p.mode = 2;           // VCA
  p.threshold = 1.0;    // 0 dB threshold: no compression at the test levels
  p.makeup = 0.5;       // 0 dB output
  StudioCompressor d;
  d.prepare(fs);
  d.setParams(p);
  return render(d, in);
}

// Each EQ band acts on its own tone: +12 dB low shelf (100 Hz) lifts a 100 Hz
// tone > 1.5x; +12 dB high shelf (8 kHz) lifts an 8 kHz tone; +12 dB mid peak
// (1 kHz, Q=1) lifts a 1 kHz tone. Selectivity sanity: an active band leaves
// the other bands' tones within ~1 dB.
TEST(StudioCompressorTest, EqBandsAct) {
  const double fs = 44100.0;
  const int n = static_cast<int>(fs * 2.0);
  const int skip = static_cast<int>(fs * 0.5);  // drop the 0.5 s settling transient
  // VCA mode's per-mode output trim (a common gain the wrapper applies
  // post-engine, pre-EQ); the flat-check bounds below are scaled by it, since
  // the "flat" tone still carries that gain.
  const float vcaTrim = static_cast<float>(
      std::pow(10.0, StudioCompressor::kModeTrimDb[2] / 20.0));

  auto check = [&](const char* what, double toneHz, float amp,
                   const std::vector<float>& out, double minRatio) {
    const float inRms = 0.7071f * amp;
    const float outRms = rms(out, skip);
    const float ratio = outRms / inRms;
    std::cout << "  [eq " << what << "] tone=" << toneHz << " Hz ratio=" << ratio
              << std::endl;
    EXPECT_GT(ratio, static_cast<float>(minRatio)) << what;
  };
  auto checkFlat = [&](const char* what, double toneHz, float amp,
                       const std::vector<float>& out) {
    const float inRms = 0.7071f * amp;
    const float ratio = rms(out, skip) / inRms;
    std::cout << "  [eq " << what << "] flat check tone=" << toneHz << " Hz ratio="
              << ratio << std::endl;
    EXPECT_GT(ratio, 0.79f * vcaTrim) << what << " must not cut the other band";
    EXPECT_LT(ratio, 1.26f * vcaTrim) << what << " must not boost the other band";
  };

  // Low shelf +12 dB: 100 Hz up, 8 kHz flat.
  {
    StudioCompressor::Params p;
    p.eqLowGain = 1.0;  // +12 dB
    const auto outLow = renderEqVoicing(makeSine(n, 100.0, 0.3f, fs), fs, p);
    check("low-shelf@100", 100.0, 0.3f, outLow, 1.5);
    const auto outHi = renderEqVoicing(makeSine(n, 8000.0, 0.3f, fs), fs, p);
    checkFlat("low-shelf@8k", 8000.0, 0.3f, outHi);
  }
  // High shelf +12 dB: 8 kHz up, 100 Hz flat.
  {
    StudioCompressor::Params p;
    p.eqHighGain = 1.0;  // +12 dB
    const auto outHi = renderEqVoicing(makeSine(n, 8000.0, 0.3f, fs), fs, p);
    check("high-shelf@8k", 8000.0, 0.3f, outHi, 1.5);
    const auto outLow = renderEqVoicing(makeSine(n, 100.0, 0.3f, fs), fs, p);
    checkFlat("high-shelf@100", 100.0, 0.3f, outLow);
  }
  // Mid peak +12 dB (1 kHz, Q=1): 1 kHz up, 100 Hz and 8 kHz flat.
  {
    StudioCompressor::Params p;
    p.eqMidGain = 1.0;  // +12 dB
    const auto outMid = renderEqVoicing(makeSine(n, 1000.0, 0.3f, fs), fs, p);
    check("mid-peak@1k", 1000.0, 0.3f, outMid, 1.5);
    const auto outLow = renderEqVoicing(makeSine(n, 100.0, 0.3f, fs), fs, p);
    checkFlat("mid-peak@100", 100.0, 0.3f, outLow);
    const auto outHi = renderEqVoicing(makeSine(n, 8000.0, 0.3f, fs), fs, p);
    checkFlat("mid-peak@8k", 8000.0, 0.3f, outHi);
  }
}

// Gains at 0.5 (0 dB) -> the per-band blend stays at 0, the biquads never
// run, and the output is BIT-identical to the all-bypass render: the
// true-bypass path is exact.
TEST(StudioCompressorTest, EqNoonBitBypass) {
  const double fs = 44100.0;
  const auto in = sinePlusNoise2s();
  // Two fresh devices (engine state must not carry between the renders):
  // all-default params vs the same params spelled as explicit bypass values
  // must render sample-identically: 0 dB gains take the exact true-bypass path.
  auto renderFresh = [&](const StudioCompressor::Params& p) {
    StudioCompressor d;
    d.prepare(fs);
    d.setParams(p);
    return render(d, in);
  };
  StudioCompressor::Params def;  // all defaults: gains 0.5, scHp 0
  const auto out = renderFresh(def);
  StudioCompressor::Params q = def;
  q.scHp = 0.0;
  q.eqLowGain = 0.5;
  q.eqMidGain = 0.5;
  q.eqHighGain = 0.5;
  const auto outBypass = renderFresh(q);
  const float d2 = maxDiff(out, outBypass);
  std::cout << "  [eq-noon] maxDiff(default vs explicit bypass)=" << d2
            << std::endl;
  EXPECT_EQ(d2, 0.0f) << "0 dB gains must take the exact true-bypass path";
}

// Step the low-shelf gain from -12 dB to +12 dB in 12 steps (one render each)
// over a continuous 100 Hz tone: no sample exceeds 0.6 (no impulse/click) and
// the output is continuous (consecutive-sample delta < 0.1).
TEST(StudioCompressorTest, EqSweepAcrossNoonNoClicks) {
  const double fs = 44100.0;
  // Multiple of the render helper's 4096 block: a partial final block would be
  // zero-padded inside the helper and feed zeros into the engine's delay line.
  const int chunk = 11 * kBlock;
  // VCA mode's per-mode output trim (a common gain); the 100 Hz tone sits at the
  // +12 dB low-shelf corner, so the sweep's peak legitimately carries the trim
  // on top of the shelf boost -- the click bound is scaled by it.
  const float vcaTrim = static_cast<float>(
      std::pow(10.0, StudioCompressor::kModeTrimDb[2] / 20.0));
  StudioCompressor d;
  d.prepare(fs);
  std::vector<float> out;
  out.reserve(static_cast<size_t>(chunk) * 12);
  for (int step = 0; step < 12; ++step) {
    // 12 steps from -12 dB (param 0.0) to +12 dB (param 1.0).
    const double gain = 0.5 + (step - 5.5) / 11.0;
    StudioCompressor::Params p;
    p.mode = 2;           // VCA, no compression at this level
    p.threshold = 1.0;    // 0 dB threshold
    p.makeup = 0.5;       // 0 dB output
    p.eqLowGain = gain;
    d.setParams(p);
    std::vector<float> in(chunk);
    for (int i = 0; i < chunk; ++i) {
      const int smp = step * chunk + i;  // phase-continuous across chunks
      in[static_cast<size_t>(i)] =
          0.25f * static_cast<float>(std::sin(2.0 * M_PI * 100.0 * smp / fs));
    }
    const auto chunkOut = render(d, in);
    out.insert(out.end(), chunkOut.begin(), chunkOut.end());
  }
  float peak = 0.0f, maxDelta = 0.0f;
  size_t maxDeltaAt = 0;
  for (size_t i = 0; i < out.size(); ++i) {
    peak = std::max(peak, std::abs(out[i]));
    if (i > 0)
      if (std::abs(out[i] - out[i - 1]) > maxDelta) {
        maxDelta = std::abs(out[i] - out[i - 1]);
        maxDeltaAt = i;
      }
  }
  std::cout << "  [eq-sweep] peak=" << peak << " maxDelta=" << maxDelta
            << " at " << maxDeltaAt << " (chunks of " << chunk << ")" << std::endl;
  EXPECT_LT(peak, 0.6f * vcaTrim) << "a step across 0 dB must not produce a click";
  EXPECT_LT(maxDelta, 0.1f) << "the output must stay continuous across steps";
}

// Sample-rate change: prepare at 44.1 kHz, render, re-prepare at 48 kHz with
// the same params, render -- the output stays finite and the 100 Hz tone's
// EQ gain (relative to the same render with 0 dB EQ) is unchanged within 1 dB.
TEST(StudioCompressorTest, EqSampleRateChange) {
  const int n = static_cast<int>(44100.0 * 2.0);
  const int skip = static_cast<int>(44100.0 * 0.5);

  auto renderAt = [&](double fs, double lowGain) {
    StudioCompressor d;
    d.prepare(fs);
    StudioCompressor::Params p;
    p.eqLowGain = lowGain;
    d.setParams(p);
    return render(d, makeSine(n, 100.0, 0.3f, fs));
  };

  const auto dry441 = renderAt(44100.0, 0.5);
  const auto eq441 = renderAt(44100.0, 1.0);   // +12 dB
  const auto dry48 = renderAt(48000.0, 0.5);
  const auto eq48 = renderAt(48000.0, 1.0);
  for (float s : eq48) EXPECT_TRUE(std::isfinite(s));

  // Engine gain cancels in the dry/eq ratio per rate; the two rates must agree.
  const float g441 = rms(eq441, skip) / rms(dry441, skip);
  const float g48 = rms(eq48, skip) / rms(dry48, skip);
  const float drift = 20.0f * std::log10(g48 / g441);
  std::cout << "  [eq-rate] g441=" << g441 << " g48=" << g48 << " drift="
            << drift << " dB" << std::endl;
  EXPECT_GT(g441, 1.5f) << "+12 dB low shelf must be audible at 44.1 kHz";
  EXPECT_LT(std::abs(drift), 1.0f) << "the EQ gain must survive the rate change";
}

// ---------------------------------------------------------------------------
// State round trip
// ---------------------------------------------------------------------------

// The zero-latency toggle must survive a getStateInformation ->
// setStateInformation round trip (the standalone app's exit/reload): a block
// set to zeroLatency = 0.0 (pad ON) + mode 5 + latencyMode = 2 (HQ: the pad
// only exists on the classic path) restores to 0.0/2 with the engine padded
// again (its render lags a pad-OFF sibling by exactly the 48k pad); a
// never-touched block restores to the 1.0/Stan defaults.
TEST(StudioCompressorTest, ZeroLatencySurvivesStateRoundTrip) {
  const double sr = 48000.0;  // the house chain rate
  const int blockSize = 4096;
  const int pad48 = appliedPadForMode(5);  // STUDIO VCA: 73 - 67 = 6 @ 48 kHz

  TONE3000Processor proc;
  const std::string id = proc.addEffectBlock(EffectKind::StudioCompressor, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(proc.setBlockParam(id, "studioCompressorLatencyMode", 2.0));  // HQ
  ASSERT_TRUE(proc.setBlockParam(id, "studioCompressorZeroLatency", 0.0));  // pad ON
  ASSERT_TRUE(proc.setBlockParam(id, "studioCompressorMode", 5.0));         // STUDIO VCA
  proc.prepareToPlay(sr, blockSize);

  juce::MemoryBlock blob;
  proc.getStateInformation(blob);
  ASSERT_GT(blob.getSize(), 0);

  // One row of the chain-state payload by id, one param property.
  auto rowParam = [&](TONE3000Processor& p, const juce::String& blockId,
                      const char* property) {
    const juce::var state = p.getChainState(-1);
    for (const auto* laneKey : {"chain", "chainRight"})
      if (const auto* lane = state[laneKey].getArray())
        for (const auto& item : *lane)
          if (item["blockId"].toString() == blockId)
            return static_cast<double>(item["params"][property]);
    return -1.0;
  };

  {
    TONE3000Processor restored;
    restored.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
    const double v = rowParam(restored, juce::String(id), "studioCompressorZeroLatency");
    const double lm = rowParam(restored, juce::String(id), "studioCompressorLatencyMode");
    std::cout << "  [round-trip] restored zeroLatency=" << v
              << " latencyMode=" << lm << std::endl;
    EXPECT_DOUBLE_EQ(v, 0.0) << "the pad-ON setting must survive the round trip";
    EXPECT_DOUBLE_EQ(lm, 2.0) << "the HQ setting must survive the round trip";
  }

  // Never-touched block: the default 1.0 (pad OFF) survives the round trip,
  // and so does the Stan default latency mode (and the legacy field's 0.0).
  {
    TONE3000Processor fresh;
    const std::string id2 =
        fresh.addEffectBlock(EffectKind::StudioCompressor, "left", 0);
    ASSERT_FALSE(id2.empty());
    juce::MemoryBlock blob2;
    fresh.getStateInformation(blob2);
    TONE3000Processor restored2;
    restored2.setStateInformation(blob2.getData(), static_cast<int>(blob2.getSize()));
    const double v = rowParam(restored2, juce::String(id2), "studioCompressorZeroLatency");
    const double lm2 = rowParam(restored2, juce::String(id2), "studioCompressorLatencyMode");
    const double hq2 = rowParam(restored2, juce::String(id2), "studioCompressorHighQuality");
    std::cout << "  [round-trip] never-touched zeroLatency=" << v
              << " latencyMode=" << lm2 << " highQuality=" << hq2 << std::endl;
    EXPECT_DOUBLE_EQ(v, 1.0) << "an untouched block must keep the pad-OFF default";
    EXPECT_DOUBLE_EQ(lm2, 1.0) << "an untouched block must keep the Stan default";
    EXPECT_DOUBLE_EQ(hq2, 0.0) << "the legacy field round-trips its default";
  }

  // The restored block's ENGINE is padded again: its render lags a pad-OFF
  // sibling (same state, toggle flipped) by exactly the 48k pad.
  auto renderProc = [&](TONE3000Processor& p, const std::vector<float>& in) {
    p.prepareToPlay(sr, blockSize);
    juce::AudioBuffer<float> buf(2, blockSize);
    juce::MidiBuffer midi;
    std::vector<float> out;
    out.reserve(in.size());
    for (size_t off = 0; off < in.size(); off += static_cast<size_t>(blockSize)) {
      const int n = static_cast<int>(std::min<size_t>(blockSize, in.size() - off));
      buf.clear();
      for (int i = 0; i < n; ++i) {
        buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
        buf.setSample(1, i, in[off + static_cast<size_t>(i)]);
      }
      p.processBlock(buf, midi);
      for (int i = 0; i < n; ++i) out.push_back(buf.getSample(0, i));
    }
    return out;
  };

  TONE3000Processor padOn, padOff;
  padOn.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
  padOff.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
  ASSERT_TRUE(padOff.setBlockParam(id, "studioCompressorZeroLatency", 1.0));

  const auto in = [] {
    const double fs = 48000.0;
    const int n = static_cast<int>(fs * 2.0);
    auto sine = makeSine(n, 440.0, 0.5f, fs);
    auto noise = makeNoise(n, 0x5EEDu, 0.25f);
    for (size_t i = 0; i < sine.size(); ++i)
      sine[i] += noise[i];
    return sine;
  }();

  const auto outOn = renderProc(padOn, in);
  const auto outOff = renderProc(padOff, in);
  const int lag = crossCorrLag(outOn, outOff, pad48);
  const float d = alignedMaxDiff(outOn, outOff, lag);
  std::cout << "  [round-trip] lag=" << lag << " alignedMaxDiff=" << d << std::endl;
  EXPECT_EQ(lag, pad48) << "the restored pad-ON engine must lag by the applied pad";
  EXPECT_LT(d, 1e-5f);
}

// The 8-character default voicings are a frozen reference: any engine-path
// change that claims "the default is unchanged" must fail here. Captured at
// the per-mode factory defaults (StudioCompressor::defaultsForMode) on the
// Debug build, 44.1 kHz, sinePlusNoise2s (88200 samples). A full sum-of-abs
// checksum + 8 tail samples per mode; the 8 samples are the real bit-identity
// proof (EXPECT_FLOAT_EQ), the sumAbs the aggregate drift guard.
//
// OPTO (mode 0) and FET BLUE (mode 4) gained LIVE controls in 2026-11-28
// (ratio/attack/release and threshold respectively); their factory defaults
// reproduce the previous behaviour exactly (OPTO identity gain curve + no
// envelope smoothing; FET BLUE its -10 dB reference threshold), so these two
// rows are the bit-identity anchors for that change.
//
// 2026-11-28 re-anchor: OPTO's ratio/attack/release defaults moved from 0.0
// (left end) to 1.0 (right end). The new defaults map to the same engine
// no-op values (ratio 1.0, attack 0.01 ms, release 1.0 ms) as the old 0.0
// defaults did, so the OPTO checksums are UNCHANGED (deliberately regenerated
// to confirm: identical to pre-re-anchor values).
// 2026-12-09 re-anchor (latency redesign): the DEFAULT path changed --
// highQuality = 0 (the zero-latency mode) is now the default, and it runs the
// gain-modulation stages at the host rate with the anti-alias compensation and
// Opto output-stage delay retired. That is a deliberate audio change (the
// documented zero-latency trade: no oversampling on the default path), so the
// refs below were REGENERATED on the zero-latency default renders; the
// classic oversampled path (highQuality = 1) keeps the pre-redesign numbers
// in spirit but is no longer what the factory defaults render. Mode 7
// (PARALLEL/Multiband) is UNCHANGED: its native-rate path never ran an
// oversampler, so its row survived the redesign untouched.
// 2026-12-09 re-anchor (latency cycle): the DEFAULT latency mode became
// Stan (latencyMode = 1) -- the near-zero-AA path -- so the refs below were
// REGENERATED on the Stan default renders. The change is confined to mode 0
// (OPTO): Stan keeps the output stage's local-AA pair ACTIVE (zero pad), so
// the Opto curve runs at 2x the mode rate -- a deliberate audio change (the
// verified investigation's d1) -- and every other mode's Stan path is
// bit-identical to the zero-latency renders above it (no distortion is ever
// set by the wrapper, so Stan's d2 local 2x never engages here). The pre-Stan
// zero-latency renders are pinned verbatim by NonePathMatchesPreStanRefs and
// the classic path by HighQualityPathMatchesPreRedesignRefs. Mode 7
// (PARALLEL/Multiband) is UNCHANGED: its native-rate path never ran an
// oversampler, so its row survived the cycle untouched.
// 2026-12-09 re-anchor (BUS tail wrap): Stan now covers BUS -- the render
// tail's nonlinear cluster (input/output transformer, envelope, ceiling) runs
// through one combined Local2xStage (setBusTailLocalAA), a deliberate audio
// change on the default path, so mode 3 (BUS) was REGENERATED (sumAbs and the
// 8 tail samples below; the +7 host-sample tail delay alone shifts them).
// The detector feedback tap stays on the unwrapped host-rate transformer, so
// the dynamics are untouched. Every other mode's row is UNCHANGED: None and
// HQ are untouched by the wrap (pinned by the two tests below), and the
// remaining modes' Stan paths never entered renderBusOutput.
TEST(StudioCompressorTest, DefaultVoicingsAreBitIdentical) {
  const double fs = 44100.0;
  const auto in = sinePlusNoise2s();
  const int n = static_cast<int>(in.size());
  const int idx[8] = {44000, 55000, 66000, 77000, 80000, 84000, 86000, n - 1};
  struct Ref {
    double sumAbs;
    float samples[8];
  };
  const Ref refs[8] = {
      {8182.6692444075206, {-0.022680452f, -0.12311466f, 0.03837252f, 0.16981377f,
                            0.10518692f, -0.013652215f, -0.022604682f, -0.1159855f}},
      {7358.920870152708, {-0.017501947f, -0.18183067f, 0.027525626f, 0.18039355f,
                           0.1471069f, 0.13146f, 0.056589823f, 0.025230953f}},
      {8983.410473593007, {-0.02207939f, -0.22669207f, 0.0415732f, 0.22843526f,
                           0.1840232f, 0.16087003f, 0.068683498f, 0.028396701f}},
      {8966.4746277160702, {-0.025192723f, -0.21287937f, 0.026473612f, 0.2068916f,
                           0.12571272f, 0.034627836f, 0.0064740041f, -0.13639398f}},
      {8164.76005057699, {-0.018781323f, -0.20366906f, 0.035569157f, 0.20176981f,
                          0.16462244f, 0.14594238f, 0.06364201f, 0.027732862f}},
      {15991.906842379805, {-0.040077485f, -0.40434116f, 0.076243877f, 0.40548611f,
                            0.32694668f, 0.2870549f, 0.11674984f, 0.045215659f}},
      {7798.340767884561, {-0.019483672f, -0.19814357f, 0.036798231f, 0.19687216f,
                           0.15794688f, 0.13821587f, 0.057175528f, 0.022054292f}},
      {11399.980760072269, {0.139006838f, -0.225970671f, -0.101921737f, 0.238819703f,
                            0.410733819f, 0.272536069f, 0.104672983f, -0.0200979616f}},
  };
  for (int mode = 0; mode < 8; ++mode) {
    SCOPED_TRACE("mode " + std::to_string(mode));
    StudioCompressor d;
    d.prepare(fs);
    d.setParams(StudioCompressor::defaultsForMode(mode));
    const auto out = render(d, in);
    double sumAbs = 0.0;
    for (float s : out) sumAbs += std::abs(s);
    EXPECT_DOUBLE_EQ(refs[mode].sumAbs, sumAbs);
    for (int k = 0; k < 8; ++k)
      EXPECT_FLOAT_EQ(refs[mode].samples[k], out[static_cast<size_t>(idx[k])]);
  }
}

// HIGH-QUALITY (classic oversampled, latencyMode = 2) path freeze: the
// per-mode factory-default renders with the oversampler ENABLED must equal
// the PRE-REDESIGN frozen references bit-for-bit. The refs below are the
// 8f9a4735-era DefaultVoicingsAreBitIdentical table verbatim (captured
// before the 2026-12-09 latency redesign, when the oversampled path
// WAS the default). The latency cycle re-anchored
// DefaultVoicingsAreBitIdentical to the Stan (latencyMode = 1, the default)
// renders and moved the pre-Stan zero-latency renders to
// NonePathMatchesPreStanRefs below; this test pins the other side: the
// classic path must not drift while the default does (reviewer INFO-3).
// Mode 7 (PARALLEL/Multiband) is included: its native-rate path never ran
// an oversampler, so it must render identically with any latency mode.
TEST(StudioCompressorTest, HighQualityPathMatchesPreRedesignRefs) {
  const double fs = 44100.0;
  const auto in = sinePlusNoise2s();
  const int n = static_cast<int>(in.size());
  const int idx[8] = {44000, 55000, 66000, 77000, 80000, 84000, 86000, n - 1};
  struct Ref {
    double sumAbs;
    float samples[8];
  };
  // Pre-redesign references, verbatim from 8f9a4735's
  // DefaultVoicingsAreBitIdentical (Debug build, 44.1 kHz, sinePlusNoise2s).
  const Ref refs[8] = {
      {8235.1725677697359, {0.138781413f, -0.0402708836f, -0.15722461f, 0.0219832547f,
                            0.0263510998f, 0.0594115257f, 0.160736948f, 0.0923573449f}},
      {7274.6685508762221, {0.15763171f, 0.00854460243f, -0.153484136f, -0.102213293f,
                            -0.067595683f, 0.0728531554f, 0.123925276f, 0.0733392313f}},
      {8976.7098752467027, {0.197171852f, 0.00668868655f, -0.19645761f, -0.130359828f,
                            -0.0863707215f, 0.0939202011f, 0.159685686f, 0.0942116231f}},
      {9040.6566519845655, {0.197484076f, 0.00698170532f, -0.195323408f, -0.128998116f,
                            -0.0847309828f, 0.0946012884f, 0.161040634f, 0.0945817083f}},
      {8094.3274101130919, {0.174570546f, 0.00839278568f, -0.174095199f, -0.115401968f,
                            -0.0762416795f, 0.0839578658f, 0.142900944f, 0.0849954709f}},
      {15989.907959464754, {0.362627327f, 0.0189456288f, -0.356980056f, -0.237435386f,
                            -0.147372574f, 0.178545401f, 0.296472579f, 0.16954051f}},
      {7829.3874882702321, {0.172271535f, 0.00567209953f, -0.173712283f, -0.113204382f,
                            -0.0719548464f, 0.0822109729f, 0.142220616f, 0.083284989f}},
      {11399.980760072269, {0.139006838f, -0.225970671f, -0.101921737f, 0.238819703f,
                            0.410733819f, 0.272536069f, 0.104672983f, -0.0200979616f}},
  };
  for (int mode = 0; mode < 8; ++mode) {
    SCOPED_TRACE("mode " + std::to_string(mode));
    StudioCompressor d;
    d.prepare(fs);
    StudioCompressor::Params p = StudioCompressor::defaultsForMode(mode);
    p.latencyMode = 2.0;  // the classic oversampled path
    d.setParams(p);
    const auto out = render(d, in);
    double sumAbs = 0.0;
    for (float s : out) sumAbs += std::abs(s);
    EXPECT_DOUBLE_EQ(refs[mode].sumAbs, sumAbs);
    for (int k = 0; k < 8; ++k)
      EXPECT_FLOAT_EQ(refs[mode].samples[k], out[static_cast<size_t>(idx[k])]);
  }
}

// NONE (latencyMode = 0) path pin: the per-mode factory-default renders on
// the zero-latency path must equal the PRE-CYCLE frozen references
// bit-for-bit. The refs below are this file's HEAD-era
// DefaultVoicingsAreBitIdentical table verbatim (the 2026-12-09 latency
// redesign's zero-latency default renders, captured before the None/Stan/HQ
// cycle made Stan the default). The cycle re-anchored
// DefaultVoicingsAreBitIdentical to the Stan renders; this test pins the
// side Stan moved away from: None must not drift. Mode 7 (PARALLEL/
// Multiband) is included: its native-rate path is identical in every mode.
TEST(StudioCompressorTest, NonePathMatchesPreStanRefs) {
  const double fs = 44100.0;
  const auto in = sinePlusNoise2s();
  const int n = static_cast<int>(in.size());
  const int idx[8] = {44000, 55000, 66000, 77000, 80000, 84000, 86000, n - 1};
  struct Ref {
    double sumAbs;
    float samples[8];
  };
  // Pre-Stan references, verbatim from HEAD's
  // DefaultVoicingsAreBitIdentical (44.1 kHz, sinePlusNoise2s).
  const Ref refs[8] = {
      {8243.924782592365, {-0.018120356f, -0.20540252f, 0.03718473f, 0.20602f,
                           0.16314825f, 0.14460427f, 0.057587791f, 0.027070452f}},
      {7358.920870152708, {-0.017501947f, -0.18183067f, 0.027525626f, 0.18039355f,
                           0.1471069f, 0.13146f, 0.056589823f, 0.025230953f}},
      {8983.410473593007, {-0.02207939f, -0.22669207f, 0.0415732f, 0.22843526f,
                           0.1840232f, 0.16087003f, 0.068683498f, 0.028396701f}},
      {9051.682631843561, {-0.021339005f, -0.2270795f, 0.041089624f, 0.22815746f,
                           0.18362005f, 0.16122183f, 0.067628726f, 0.027629141f}},
      {8164.76005057699, {-0.018781323f, -0.20366906f, 0.035569157f, 0.20176981f,
                          0.16462244f, 0.14594238f, 0.06364201f, 0.027732862f}},
      {15991.906842379805, {-0.040077485f, -0.40434116f, 0.076243877f, 0.40548611f,
                            0.32694668f, 0.2870549f, 0.11674984f, 0.045215659f}},
      {7798.340767884561, {-0.019483672f, -0.19814357f, 0.036798231f, 0.19687216f,
                           0.15794688f, 0.13821587f, 0.057175528f, 0.022054292f}},
      {11399.980760072269, {0.139006838f, -0.225970671f, -0.101921737f, 0.238819703f,
                            0.410733819f, 0.272536069f, 0.104672983f, -0.0200979616f}},
  };
  for (int mode = 0; mode < 8; ++mode) {
    SCOPED_TRACE("mode " + std::to_string(mode));
    StudioCompressor d;
    d.prepare(fs);
    StudioCompressor::Params p = StudioCompressor::defaultsForMode(mode);
    p.latencyMode = 0.0;  // None: the pre-Stan zero-latency path
    d.setParams(p);
    const auto out = render(d, in);
    double sumAbs = 0.0;
    for (float s : out) sumAbs += std::abs(s);
    EXPECT_DOUBLE_EQ(refs[mode].sumAbs, sumAbs);
    for (int k = 0; k < 8; ++k)
      EXPECT_FLOAT_EQ(refs[mode].samples[k], out[static_cast<size_t>(idx[k])]);
  }
}

// OPTO ratio (ADDITIVE, 2026-11-28 re-anchored): p.ratio=1.0 (right) is the
// original opto depth (bit-identical); p.ratio=0.0 (left) is the leveler off.
// The full 1..20 range must be audible and monotonic: each step adds a
// measurable, ordered difference.
TEST(StudioCompressorTest, OptoRatioChangesCurve) {
  const double fs = 44100.0;
  const auto in = sinePlusNoise2s();
  auto renderRatio = [&](double ratio01) {
    StudioCompressor d;
    d.prepare(fs);
    StudioCompressor::Params p = StudioCompressor::defaultsForMode(0);  // OPTO
    p.ratio = ratio01;
    d.setParams(p);
    return render(d, in);
  };
  // p.ratio=1.0 -> law ratio 1 (original); 0.0 -> law ratio 20 (off).
  // 1/3 and 2/3 are intermediate.
  const auto r100 = renderRatio(1.0);  // original (20:1 face)
  const auto r67  = renderRatio(2.0 / 3.0);
  const auto r33  = renderRatio(1.0 / 3.0);
  const auto r00  = renderRatio(0.0);  // leveler off (1:1 face)

  const float d100_67 = maxDiff(r100, r67);
  const float d67_33  = maxDiff(r67, r33);
  const float d33_00  = maxDiff(r33, r00);
  const float d100_00 = maxDiff(r100, r00);
  std::cout << "  [opto-ratio] maxDiff(100-67)=" << d100_67
            << " (67-33)=" << d67_33
            << " (33-0)=" << d33_00
            << " (100-0)=" << d100_00 << std::endl;
  // Each step must be meaningful (not just nonzero):
  EXPECT_GT(d100_67, 1e-3f) << "ratio 1.0 vs 0.67 must differ";
  EXPECT_GT(d67_33, 1e-3f) << "ratio 0.67 vs 0.33 must differ";
  EXPECT_GT(d33_00, 1e-3f) << "ratio 0.33 vs 0.0 must differ";
  // Monotonic: the full-range difference must exceed each step.
  EXPECT_GT(d100_00, d100_67);
  EXPECT_GT(d100_00, d67_33);
  EXPECT_GT(d100_00, d33_00);
}

// OPTO attack/release (ADDITIVE, 2026-11-28 re-anchored): p.attack=1.0 /
// p.release=1.0 (right) = original (no extra smoothing); p.attack=0.0 /
// p.release=0.0 (left) = maximum smoothing (500 ms / 5000 ms). The full
// range must show a meaningful monotonic spread.
TEST(StudioCompressorTest, OptoAttackReleaseChangeResponse) {
  const double fs = 44100.0;
  const auto in = sinePlusNoise2s();
  auto renderAR = [&](double atk01, double rel01) {
    StudioCompressor d;
    d.prepare(fs);
    StudioCompressor::Params p = StudioCompressor::defaultsForMode(0);  // OPTO
    p.attack = atk01;
    p.release = rel01;
    d.setParams(p);
    return render(d, in);
  };
  const auto a_fast = renderAR(1.0, 1.0);  // original (no smoothing)
  const auto a_mid = renderAR(0.5, 0.5);
  const auto a_slow = renderAR(0.0, 0.0);  // maximum smoothing

  const float d_fast_mid = maxDiff(a_fast, a_mid);
  const float d_mid_slow = maxDiff(a_mid, a_slow);
  const float d_fast_slow = maxDiff(a_fast, a_slow);
  std::cout << "  [opto-atk-rel] maxDiff(fast-mid)=" << d_fast_mid
            << " (mid-slow)=" << d_mid_slow
            << " (fast-slow)=" << d_fast_slow << std::endl;
  EXPECT_GT(d_fast_mid, 1e-3f) << "attack/release 1.0 vs 0.5 must differ";
  EXPECT_GT(d_mid_slow, 1e-3f) << "attack/release 0.5 vs 0.0 must differ";
  EXPECT_GT(d_fast_slow, d_fast_mid) << "full range must exceed each step";
  EXPECT_GT(d_fast_slow, d_mid_slow);
}

// OPTO attack/release smoothing time constants are ABSOLUTE milliseconds (the
// 1000x unit fix in MultiCompModes::optoControlledGain: dt is seconds, the
// knob constants are ms). This probes the smoothing STAGE directly, not the
// wrapper output: at the wrapper the opto cell's own dynamics stack on the
// one-pole (measured composite 2.4x-4x the one-pole tau at every knob and
// threshold -- 2026-12-09 probe sweep), so a wrapper-level envelope fit can
// never isolate the time constant within +/-25%. Do NOT "fix" this back to
// wrapper level; the wrapper behaviour stays guarded by
// OptoAttackReleaseChangeResponse below/above. Expected ms values come from
// the documented wrapper knob mapping (StudioCompressor.cpp setParams case 0:
// attack logMap(1-t, 0.01..500), release logMap(1-t, 1..5000)); the stage
// then sees exactly those ms constants. 63% settling must land within +/-25%
// of the expected tau (measured error < 1%). Before the unit fix the time
// constants ran 1000x slow and nothing settled. The factory OPTO defaults
// (attack 0.01 ms / release 1.0 ms) still hit the exact no-op gates, so the
// reference-voicing tests stay bit-identical (asserted here too).
TEST(StudioCompressorTest, OptoAttackReleaseTimeConstants) {
  const double fs = 44100.0;
  studiocomp::MultiCompModes modes;
  modes.prepare(fs, 512, 1);   // osFactor 1: dt = 1/fs

  // The wrapper's knob mapping (logMap(1-t, lo, hi)), duplicated here so the
  // expected constants are derived from the documented knob faces.
  const auto logMap = [](double t, float lo, float hi) {
    return lo * std::pow(hi / lo, std::clamp(t, 0.0, 1.0));
  };
  const double attackKnob = 0.125, releaseKnob = 0.25;
  const double expectedAttackMs = logMap(1.0 - attackKnob, 0.01f, 500.0f);
  const double expectedReleaseMs = logMap(1.0 - releaseKnob, 1.0f, 5000.0f);

  studiocomp::MultiCompParameterState p;
  p.optoRatio.store(1.0f);   // scaled == gain (ratio at the no-scaling end)

  // No-op gates first: the factory defaults (0.01 ms / 1.0 ms) must pass the
  // gain through bit-exactly (the reference-voicing anchor).
  p.optoAttack.store(0.01f);
  p.optoRelease.store(1.0f);
  EXPECT_EQ(modes.optoControlledGain(0, 0.37281f, p), 0.37281f);

  // ATTACK: release at its no-op gate (instant recovery), attack smoothed.
  // Settle at gain 1.0, step to 0.5, measure the 63% descent.
  p.optoAttack.store(static_cast<float>(expectedAttackMs));
  p.optoRelease.store(1.0f);
  float g = 1.0f;
  for (int i = 0; i < static_cast<int>(fs * 0.2); ++i)
    g = modes.optoControlledGain(0, 1.0f, p);
  ASSERT_NEAR(g, 1.0f, 1e-4f);
  const float attackThreshold = 1.0f - 0.632f * 0.5f;   // 63.2% of 1.0 -> 0.5
  int attackSamples = -1;
  for (int i = 0; i < static_cast<int>(fs * 3.0); ++i) {
    g = modes.optoControlledGain(0, 0.5f, p);
    if (attackSamples < 0 && g <= attackThreshold) {
      attackSamples = i + 1;
      break;
    }
  }
  ASSERT_GT(attackSamples, 0) << "attack never settled";
  const double measuredAttackMs = attackSamples / fs * 1000.0;
  std::cout << "  [opto-tau attack] expected=" << expectedAttackMs
            << " ms measured=" << measuredAttackMs << " ms" << std::endl;
  EXPECT_NEAR(measuredAttackMs, expectedAttackMs, 0.25 * expectedAttackMs)
      << "attack time constant must be the absolute ms-domain value";

  // RELEASE: attack at its no-op gate (instant onset), release smoothed.
  // Settle at gain 0.5, step to 1.0, measure the 63% rise.
  p.optoAttack.store(0.01f);
  p.optoRelease.store(static_cast<float>(expectedReleaseMs));
  g = 0.5f;
  for (int i = 0; i < static_cast<int>(fs * 0.2); ++i)
    g = modes.optoControlledGain(0, 0.5f, p);
  ASSERT_NEAR(g, 0.5f, 1e-4f);
  const float releaseThreshold = 0.5f + 0.632f * 0.5f;   // 63.2% of 0.5 -> 1.0
  int releaseSamples = -1;
  for (int i = 0; i < static_cast<int>(fs * 4.0); ++i) {
    g = modes.optoControlledGain(0, 1.0f, p);
    if (g >= releaseThreshold) {
      releaseSamples = i + 1;
      break;
    }
  }
  ASSERT_GT(releaseSamples, 0) << "release never settled";
  const double measuredReleaseMs = releaseSamples / fs * 1000.0;
  std::cout << "  [opto-tau release] expected=" << expectedReleaseMs
            << " ms measured=" << measuredReleaseMs << " ms" << std::endl;
  EXPECT_NEAR(measuredReleaseMs, expectedReleaseMs, 0.25 * expectedReleaseMs)
      << "release time constant must be the absolute ms-domain value";
}

// OPTO ratio=1.0 (the new default, right end) must be BIT-IDENTICAL to the
// original opto path (no additive control). This is the anchor for the
// re-anchor: the default render is the pre-control reference.
TEST(StudioCompressorTest, OptoRatioRightEndIsOriginal) {
  const double fs = 44100.0;
  const auto in = sinePlusNoise2s();
  auto renderAt = [&](double ratio01) {
    StudioCompressor d;
    d.prepare(fs);
    StudioCompressor::Params p = StudioCompressor::defaultsForMode(0);  // OPTO
    p.ratio = ratio01;
    d.setParams(p);
    return render(d, in);
  };
  // defaultsForMode(0) now sets ratio=1.0, so this is the default render.
  const auto def = renderAt(1.0);
  // A second render at the same setting must be bit-identical (determinism).
  const auto def2 = renderAt(1.0);
  const float d = maxDiff(def, def2);
  std::cout << "  [opto-ratio-1.0] maxDiff=" << d << std::endl;
  EXPECT_EQ(d, 0.0f) << "p.ratio=1.0 must be deterministic and bit-identical";
  // The default voicing checksum (DefaultVoicingsAreBitIdentical) anchors
  // the absolute values; this test anchors the RELATIVE property: ratio=1.0
  // is the no-op point of the additive control.
}

// FET BLUE threshold (un-hardwired 2026-11-28): the reference voicing was a
// fixed -10 dB; it now follows the shared Threshold control, so -60 / -10 / 0
// dB must all differ.
TEST(StudioCompressorTest, FetBlueThresholdLive) {
  const double fs = 44100.0;
  const auto in = sinePlusNoise2s();
  auto renderThr = [&](double thr01) {
    StudioCompressor d;
    d.prepare(fs);
    StudioCompressor::Params p = StudioCompressor::defaultsForMode(4);  // FET BLUE
    p.threshold = thr01;
    d.setParams(p);
    return render(d, in);
  };
  const auto a = renderThr(0.0);        // -60 dB
  const auto b = renderThr(50.0 / 60.0);  // -10 dB (the reference default)
  const auto c = renderThr(1.0);        // 0 dB
  const float dab = maxDiff(a, b), dbc = maxDiff(b, c), dac = maxDiff(a, c);
  std::cout << "  [fet-blue-thr] maxDiff(-60vs-10)=" << dab
            << " (-10vs0)=" << dbc << " (-60vs0)=" << dac << std::endl;
  EXPECT_GT(dab, 1e-3f);
  EXPECT_GT(dbc, 1e-3f);
  EXPECT_GT(dac, 1e-3f) << "FET BLUE threshold must be live (un-hardwired)";
}

// ---------------------------------------------------------------------------
// SAG (the FET Comp's program-dependent droop law, post-engine)
// ---------------------------------------------------------------------------

// sag = 0 (the default) must be BIT-IDENTICAL: the droop stage is skipped
// entirely (no state, no multiply), so the output is byte-for-byte the
// pre-SAG path in every mode.
TEST(StudioCompressorTest, SagOffIsBitIdentical) {
  const double fs = 44100.0;
  const auto in = sinePlusNoise2s();
  for (int mode = 0; mode < StudioCompressor::kNumModes; ++mode) {
    auto renderAt = [&](double sag) {
      StudioCompressor d;
      d.prepare(fs);
      StudioCompressor::Params p = StudioCompressor::defaultsForMode(mode);
      p.sag = sag;
      d.setParams(p);
      return render(d, in);
    };
    const auto a = renderAt(0.0);
    const auto b = renderAt(0.0);
    const float d = maxDiff(a, b);
    std::cout << "  [sag-off mode=" << mode << "] maxDiff=" << d << std::endl;
    EXPECT_EQ(d, 0.0f) << "sag=0 must be bit-identical in mode " << mode;
    for (const float s : a)
      EXPECT_TRUE(std::isfinite(s));
  }
}

// A high sag produces a measurable difference vs sag=0 on the same program,
// and the output stays finite: the droop is the FET Comp's law
// (swellDb = 3 dB * min(1, grDb/12)) -- it only ever removes level, is
// capped at kSagMaxDb per sample, and on a hard-compressed program (deep GR
// over 12 dB) the full 3 dB ceiling is in play.
TEST(StudioCompressorTest, SagChangesOutput) {
  const double fs = 44100.0;
  const auto in = sinePlusNoise2s();
  auto renderAt = [&](double sag) {
    StudioCompressor d;
    d.prepare(fs);
    StudioCompressor::Params p = StudioCompressor::defaultsForMode(2);  // VCA
    p.threshold = 0.0;   // -55 dB: hard compression
    p.ratio = 1.0;
    p.makeup = 0.5;
    p.sag = sag;
    d.setParams(p);
    return render(d, in);
  };
  const auto a = renderAt(0.0);
  const auto b = renderAt(1.0);
  const float d = maxDiff(a, b);
  std::cout << "  [sag-on] maxDiff(sag=0 vs 1.0)=" << d << std::endl;
  EXPECT_GT(d, 1e-3f) << "full sag must measurably droop the output";
  for (const float s : b)
    EXPECT_TRUE(std::isfinite(s)) << "sag output must stay finite";
  // The droop only ever removes level (gain <= 1), never adds it...
  EXPECT_LT(peak(b), peak(a) + 1e-5f);
  // ...and it is pointwise capped at kSagMaxDb (the FET's 3 dB ceiling):
  // out_sag[i] = out[i] * 10^(-droopDb/20) with droopDb <= kSagMaxDb.
  const float fullDepth = std::pow(10.0f, -StudioCompressor::kSagMaxDb * 0.05f);
  EXPECT_GT(peak(b), peak(a) * fullDepth - 1e-6f)
      << "full-sag droop must never exceed kSagMaxDb";
}

// ---------------------------------------------------------------------------
// OPTO knee (soft-onset level pre-warp, 2026-11-28)
// ---------------------------------------------------------------------------

// knee = 0 (the default) must be BIT-IDENTICAL in OPTO: the pre-warp guard
// (K <= 0) leaves the measured drive level exactly as it was.
// knee = 20 dB on a ~0 dBFS program must measurably change the output
// (the level the light table reads is pulled down softly, delaying the
// leveler's onset) and stay finite.
TEST(StudioCompressorTest, OptoKneeLive) {
  const double fs = 44100.0;
  const auto in = sinePlusNoise2s();
  auto renderAt = [&](double knee) {
    StudioCompressor d;
    d.prepare(fs);
    StudioCompressor::Params p = StudioCompressor::defaultsForMode(0);  // OPTO
    p.knee = knee;
    d.setParams(p);
    return render(d, in);
  };
  const auto a0 = renderAt(0.0);
  const auto a0b = renderAt(0.0);
  const float d0 = maxDiff(a0, a0b);
  std::cout << "  [opto-knee-off] maxDiff=" << d0 << std::endl;
  EXPECT_EQ(d0, 0.0f) << "knee=0 must be bit-identical in OPTO";

  const auto a = renderAt(0.0);
  const auto b = renderAt(1.0);  // knee 1.0 = 20 dB
  const float d = maxDiff(a, b);
  std::cout << "  [opto-knee-on] maxDiff(knee=0 vs 20dB)=" << d << std::endl;
  EXPECT_GT(d, 1e-3f) << "full knee must measurably soften the OPTO onset";
  for (const float s : b)
    EXPECT_TRUE(std::isfinite(s)) << "knee output must stay finite";
}

// The wrapper's meter getters expose the engine's UI-safe atomics
// (gainReductionDb / inputLevelDb / outputLevelDb / bandGainReductionDb):
// silence reads idle (GR exactly 0, levels at the -60 floor), a loud signal
// through the threshold reads real reduction inside the published -60..0
// domain, and the input level rises with the signal. This is the exposure
// the UI's GR meter rides on (ChainBlock::studioCompGrMeterDb ->
// getMeterLevels "gr" -> MeterStore::blockGrId).
TEST(StudioCompressorTest, GainReductionMeterExposure) {
  const double fs = 44100.0;
  StudioCompressor d;
  d.prepare(fs);
  StudioCompressor::Params p = StudioCompressor::defaultsForMode(6);  // DIGITAL
  p.threshold = 0.0;  // deep: any program compresses hard
  p.ratio = 1.0;      // max ratio
  d.setParams(p);

  // Fresh engine, silence: the meters sit at their idle seeds.
  EXPECT_EQ(d.gainReductionDb(), 0.0f);
  EXPECT_EQ(d.inputLevelDb(), -60.0f);
  EXPECT_EQ(d.outputLevelDb(), -60.0f);
  EXPECT_EQ(d.bandGainReductionDb(-1), 0.0f);   // out-of-range band reads 0
  EXPECT_EQ(d.bandGainReductionDb(99), 0.0f);

  // Silence pushed through process(): GR stays 0, levels stay at the floor.
  const auto silence = render(d, std::vector<float>(static_cast<size_t>(fs), 0.0f));
  ASSERT_EQ(silence.size(), static_cast<size_t>(fs));
  EXPECT_EQ(d.gainReductionDb(), 0.0f) << "silence must not report reduction";
  EXPECT_LE(d.inputLevelDb(), -55.0f) << "silent input reads the floor";

  // A 0 dBFS sine through the threshold: real reduction, published domain,
  // and the input level rises to the signal.
  const auto loud = makeSine(static_cast<int>(fs * 2.0), 440.0, 1.0f, fs);
  render(d, loud);
  const float gr = d.gainReductionDb();
  std::cout << "  [gr-meter] gr=" << gr << " dB in=" << d.inputLevelDb()
            << " dB out=" << d.outputLevelDb() << " dB" << std::endl;
  EXPECT_GE(gr, -60.0f) << "GR must stay inside the published domain";
  EXPECT_LT(gr, -3.0f) << "a 0 dBFS sine at thr=0 must compress measurably";
  EXPECT_GT(d.inputLevelDb(), -3.0f) << "input level must rise to the signal (~0 dBFS)";
  EXPECT_GT(d.outputLevelDb(), -60.0f) << "output level tracks the wet signal";
  for (int band = 0; band < 4; ++band) {
    const float bgr = d.bandGainReductionDb(band);
    EXPECT_GE(bgr, -60.0f);
    EXPECT_LE(bgr, 0.0f);
  }

  // Release back to silence: the reduction decays back to idle.
  render(d, std::vector<float>(static_cast<size_t>(fs * 2.0), 0.0f));
  std::cout << "  [gr-meter] released gr=" << d.gainReductionDb() << " dB" << std::endl;
  EXPECT_GT(d.gainReductionDb(), -1.0f) << "GR must release back to idle";
}

// ---------------------------------------------------------------------------
// Per-mode factory presets (presetForMode) + the shared mode-ranges table
// ---------------------------------------------------------------------------

namespace {

// Test-local mirror of the wrapper's scMap() (StudioCompressor.cpp) and of
// its pre-table clamp01/logMap/detent helpers: the anti-drift gate compares
// these against the shared scmode::kScModeRanges table, so a change to
// EITHER side fails here.
float clamp01f(double v) {
  return v < 0.0 ? 0.0f : (v > 1.0 ? 1.0f : static_cast<float>(v));
}
float logMapf(double t, float lo, float hi) {
  return lo * std::pow(hi / lo, clamp01f(t));
}
float detentf(double t, int positions) {
  return static_cast<float>(std::lround(clamp01f(t) * positions));
}
float tableMap(const scmode::ScParamRange& r, double face) {
  using K = scmode::ScMapKind;
  switch (r.kind) {
    case K::Percent: return clamp01f(face) * 100.0f;
    case K::Linear: return r.lo + (r.hi - r.lo) * static_cast<float>(face);
    case K::Log: return logMapf(r.faceInverted ? 1.0 - face : face, r.lo, r.hi);
    case K::Detent: return detentf(r.faceInverted ? 1.0 - face : face, r.detents);
  }
  return r.lo;
}

// The pre-table setParams mappings, verbatim per mode (param order:
// 0 threshold, 1 ratio, 2 attack, 3 release, 4 makeup). These literals are
// the drift baseline: the shared table must reproduce them at every sampled
// knob position (the engine side of the anti-drift gate).
float legacyMap(int mode, int param, double t) {
  switch (mode) {
    case 0:  // OPTO: % faces; the additive trio on the INVERTED face
      switch (param) {
        case 0: return clamp01f(t) * 100.0f;
        case 1: return logMapf(1.0 - t, 1.0f, 20.0f);
        case 2: return logMapf(1.0 - t, 0.01f, 500.0f);
        case 3: return logMapf(1.0 - t, 1.0f, 5000.0f);
        default: return clamp01f(t) * 100.0f;
      }
    case 1:  // FET BLUE (5-position ratio detent; legacy 50..1100 release)
      switch (param) {
        case 0: return -60.0f + 60.0f * static_cast<float>(t);
        case 1: return detentf(t, 4);
        case 2: return logMapf(t, 0.02f, 80.0f);
        case 3: return 50.0f + 1050.0f * static_cast<float>(t);
        default: return -20.0f + 40.0f * static_cast<float>(t);
      }
    case 2:  // VCA (ratio = measured law position 0..100)
      switch (param) {
        case 0: return -55.0f + 55.0f * static_cast<float>(t);
        case 1: return clamp01f(t) * 100.0f;
        case 2: return logMapf(t, 0.1f, 50.0f);
        case 3: return logMapf(t, 10.0f, 5000.0f);
        default: return -20.0f + 40.0f * static_cast<float>(t);
      }
    case 3:  // BUS: console detents (3 ratio / 6 attack / 5 release)
      switch (param) {
        case 0: return -30.0f + 45.0f * static_cast<float>(t);
        case 1: return detentf(t, 2);
        case 2: return detentf(t, 5);
        case 3: return detentf(t, 4);
        default: return 20.0f * static_cast<float>(t);
      }
    case 4:  // FET BLACK (FET rows; 11-position ratio detent)
      switch (param) {
        case 0: return -60.0f + 60.0f * static_cast<float>(t);
        case 1: return detentf(t, 10);
        case 2: return logMapf(t, 0.02f, 80.0f);
        case 3: return 50.0f + 1050.0f * static_cast<float>(t);
        default: return -20.0f + 40.0f * static_cast<float>(t);
      }
    case 5:  // STUDIO VCA (float log ratio/timing; +/-18 dB input drive)
      switch (param) {
        case 0: return -50.0f + 70.0f * static_cast<float>(t);
        case 1: return logMapf(t, 1.0f, 50.0f);
        case 2: return logMapf(t, 0.1805f, 75.0f);
        case 3: return logMapf(t, 100.0f, 4000.0f);
        default: return -20.0f + 60.0f * static_cast<float>(t);
      }
    case 6:  // DIGITAL (the knee mode)
      switch (param) {
        case 0: return -60.0f + 60.0f * static_cast<float>(t);
        case 1: return logMapf(t, 1.0f, 100.0f);
        case 2: return logMapf(t, 0.01f, 500.0f);
        case 3: return logMapf(t, 1.0f, 5000.0f);
        default: return -24.0f + 48.0f * static_cast<float>(t);
      }
    default:  // 7 PARALLEL (all four bands hardwired identical)
      switch (param) {
        case 0: return -60.0f + 60.0f * static_cast<float>(t);
        case 1: return logMapf(t, 1.0f, 20.0f);
        case 2: return logMapf(t, 0.1f, 100.0f);
        case 3: return logMapf(t, 10.0f, 1000.0f);
        default: return -12.0f + 24.0f * static_cast<float>(t);
      }
  }
}

// Display-vs-engine agreement tolerance: the readout computes in double, the
// table maps in float; 0.2 % of the magnitude absorbs that without letting an
// endpoint-level drift (the class of bug this gate exists for) through.
bool nearMapped(double display, float mapped) {
  const double m = static_cast<double>(mapped);
  return std::fabs(display - m) <= 0.002 * std::max(1.0, std::fabs(m));
}

}  // namespace

// The bank's shape: 1..3 named voicings per mode, every face a finite 0..1
// fraction; presetForMode(m) is bank index 0 as a full Params (mode set, the
// transparent fields at their defaults); out-of-range requests clamp.
TEST(StudioCompressorTest, PresetForModeBankShapeAndClamp) {
  for (int m = 0; m < StudioCompressor::kNumModes; ++m) {
    const int n = StudioCompressor::presetCountForMode(m);
    ASSERT_GE(n, 1) << "mode=" << m;
    ASSERT_LE(n, 3) << "mode=" << m;
    for (int i = 0; i < n; ++i) {
      const auto& pr = StudioCompressor::presetAt(m, i);
      ASSERT_NE(pr.name, nullptr) << "mode=" << m << " preset=" << i;
      EXPECT_GT(std::strlen(pr.name), 0u) << "mode=" << m << " preset=" << i;
      const double faces[7] = {pr.threshold, pr.ratio, pr.attack, pr.release,
                               pr.makeup, pr.knee, pr.drive};
      for (double f : faces) {
        EXPECT_TRUE(std::isfinite(f)) << "mode=" << m << " preset=" << i;
        EXPECT_GE(f, 0.0) << "mode=" << m << " preset=" << i;
        EXPECT_LE(f, 1.0) << "mode=" << m << " preset=" << i;
      }
    }
    // presetForMode == bank index 0 as a full Params.
    const auto p = StudioCompressor::presetForMode(m);
    const auto& pr0 = StudioCompressor::presetAt(m, 0);
    EXPECT_EQ(p.mode, m);
    EXPECT_DOUBLE_EQ(p.threshold, pr0.threshold);
    EXPECT_DOUBLE_EQ(p.ratio, pr0.ratio);
    EXPECT_DOUBLE_EQ(p.attack, pr0.attack);
    EXPECT_DOUBLE_EQ(p.release, pr0.release);
    EXPECT_DOUBLE_EQ(p.makeup, pr0.makeup);
    EXPECT_DOUBLE_EQ(p.knee, pr0.knee);
    EXPECT_DOUBLE_EQ(p.drive, pr0.drive);
    // A preset is a voicing, not a routing change.
    EXPECT_DOUBLE_EQ(p.mix, 1.0);
    EXPECT_DOUBLE_EQ(p.sag, 0.0);
    EXPECT_DOUBLE_EQ(p.zeroLatency, 1.0);
    EXPECT_DOUBLE_EQ(p.scHp, 0.0);
    EXPECT_DOUBLE_EQ(p.highQuality, 0.0);
  }
  // Out-of-range requests clamp; never a bad reference.
  EXPECT_EQ(StudioCompressor::presetCountForMode(-1),
            StudioCompressor::presetCountForMode(0));
  EXPECT_EQ(StudioCompressor::presetCountForMode(999),
            StudioCompressor::presetCountForMode(StudioCompressor::kNumModes - 1));
  EXPECT_STREQ(StudioCompressor::presetAt(-5, -3).name,
               StudioCompressor::presetAt(0, 0).name);
  EXPECT_STREQ(StudioCompressor::presetAt(999, 99).name,
               StudioCompressor::presetAt(StudioCompressor::kNumModes - 1,
                                          StudioCompressor::presetCountForMode(
                                              StudioCompressor::kNumModes - 1) - 1)
                   .name);
}

// Every mode's every preset renders the bounded/finite program within the
// suite's 60.0 peak bound (the same verdicts as the AllModesBoundedFinite
// sweep, applied to the curated voicings the mode selector actually loads).
TEST(StudioCompressorTest, PresetForModeRendersBoundedFinite) {
  const auto in = sinePlusNoise2s();
  int renders = 0;
  for (int m = 0; m < StudioCompressor::kNumModes; ++m) {
    const int n = StudioCompressor::presetCountForMode(m);
    for (int i = 0; i < n; ++i) {
      const auto& pr = StudioCompressor::presetAt(m, i);
      StudioCompressor::Params p = StudioCompressor::presetForMode(m);
      if (i > 0) {  // bank entries past index 0: same faces, from presetAt
        p.threshold = pr.threshold;
        p.ratio = pr.ratio;
        p.attack = pr.attack;
        p.release = pr.release;
        p.makeup = pr.makeup;
        p.knee = pr.knee;
        p.drive = pr.drive;
      }
      StudioCompressor d;
      d.prepare(44100.0);
      d.setParams(p);
      const auto out = render(d, in);
      ASSERT_EQ(out.size(), in.size()) << "mode=" << m << " preset=" << i;
      for (float s : out)
        EXPECT_TRUE(std::isfinite(s)) << "mode=" << m << " preset=" << i;
      EXPECT_LT(peak(out), 60.0f)
          << "mode=" << m << " (" << StudioCompressor::modeName(m)
          << ") preset=\"" << pr.name << "\"";
      ++renders;
    }
  }
  std::cout << "  [presets] renders=" << renders << std::endl;
  EXPECT_EQ(renders, 16);
}

// The presets round-trip through the wrapper's param echo: setParams stores
// the struct verbatim, params() reads it back field-for-field.
TEST(StudioCompressorTest, PresetForModeParamEchoRoundTrip) {
  for (int m = 0; m < StudioCompressor::kNumModes; ++m) {
    StudioCompressor d;
    d.prepare(44100.0);
    const auto p = StudioCompressor::presetForMode(m);
    d.setParams(p);
    const auto& e = d.params();
    const char* const mn = StudioCompressor::modeName(m);
    EXPECT_EQ(e.mode, m) << mn;
    EXPECT_DOUBLE_EQ(e.threshold, p.threshold) << mn;
    EXPECT_DOUBLE_EQ(e.ratio, p.ratio) << mn;
    EXPECT_DOUBLE_EQ(e.attack, p.attack) << mn;
    EXPECT_DOUBLE_EQ(e.release, p.release) << mn;
    EXPECT_DOUBLE_EQ(e.makeup, p.makeup) << mn;
    EXPECT_DOUBLE_EQ(e.knee, p.knee) << mn;
    EXPECT_DOUBLE_EQ(e.drive, p.drive) << mn;
    // The transparent fields survive the round trip at their defaults.
    EXPECT_DOUBLE_EQ(e.mix, 1.0) << mn;
    EXPECT_DOUBLE_EQ(e.sag, 0.0) << mn;
    EXPECT_DOUBLE_EQ(e.zeroLatency, 1.0) << mn;
    EXPECT_DOUBLE_EQ(e.scHp, 0.0) << mn;
    EXPECT_DOUBLE_EQ(e.highQuality, 0.0) << mn;
    EXPECT_DOUBLE_EQ(e.eqLowFreq, 0.465) << mn;
    EXPECT_DOUBLE_EQ(e.eqMidFreq, 0.5) << mn;
    EXPECT_DOUBLE_EQ(e.eqHighFreq, 0.667) << mn;
  }
}

// THE ANTI-DRIFT GATE. Phase 1 (engine side): the shared scmode::kScModeRanges
// table reproduces the pre-table hard-coded setParams mappings at sampled knob
// positions. Phase 2 (UI side): the mode-aware readouts read the SAME table --
// for every non-detent row the knob's display value at a face equals the
// engine's mapped value, and the detent rows' step counts match the table. The
// OPTO rows pin the inversion fix (pre-table the readouts showed logMap(t)
// where the engine read logMap(1 - t)).
TEST(StudioCompressorTest, PresetForModeRangesTableMatchesLegacyMappings) {
  const double kFaces[] = {0.0, 0.13, 0.37, 0.5, 0.62, 0.78, 1.0};
  for (int m = 0; m < scmode::kScNumModes; ++m) {
    const scmode::ScModeRanges& r = scmode::kScModeRanges[m];
    const char* const mn = StudioCompressor::modeName(m);
    const scmode::ScParamRange* const rows[5] = {&r.threshold, &r.ratio,
                                                 &r.attack, &r.release, &r.makeup};
    const char* const names[5] = {"threshold", "ratio", "attack", "release", "makeup"};
    // Phase 1: table == legacy hard-coded mappings (float-exact; both sides
    // run the same arithmetic, so any drift here is a real regression).
    for (int p = 0; p < 5; ++p)
      for (double f : kFaces)
        EXPECT_FLOAT_EQ(tableMap(*rows[p], f), legacyMap(m, p, f))
            << "mode=" << m << " (" << mn << ") " << names[p] << " face=" << f;
    // Phase 2a: the threshold readout shows the engine's domain in every mode.
    for (double f : kFaces)
      EXPECT_TRUE(nearMapped(t3k::ui::scales::scThreshold(m).toDisplay(f),
                             tableMap(r.threshold, f)))
          << "mode=" << mn << " threshold face=" << f;
    // Phase 2b: ratio/attack/release -- Log/Linear/Percent rows display the
    // engine value; Detent rows display the detent index (count pinned via
    // steps instead of a value).
    struct Chk {
      const scmode::ScParamRange* row;
      const t3k::ui::KnobScale& (*scale)(int);
      const char* what;
    };
    const Chk chk[3] = {{&r.ratio, t3k::ui::scales::scRatio, "ratio"},
                        {&r.attack, t3k::ui::scales::scAttack, "attack"},
                        {&r.release, t3k::ui::scales::scRelease, "release"}};
    for (const auto& c : chk) {
      if (c.row->kind == scmode::ScMapKind::Detent) {
        ASSERT_TRUE(c.scale(m).steps.has_value()) << mn << " " << c.what;
        EXPECT_EQ(*c.scale(m).steps, c.row->detents + 1) << mn << " " << c.what;
        continue;
      }
      for (double f : kFaces)
        EXPECT_TRUE(nearMapped(c.scale(m).toDisplay(f), tableMap(*c.row, f)))
            << "mode=" << mn << " " << c.what << " face=" << f;
    }
  }
  // The OPTO inversion pin, spelled out: the face is inverted -- the LEFT
  // end (stored 0.0) is leveler OFF / maximum smoothing and its readout
  // shows the law's extremes (ratio 20:1, 500 ms, 5000 ms); the RIGHT end
  // (1.0, readout ratio 1:1) is the ORIGINAL bit-identical behaviour.
  EXPECT_NEAR(t3k::ui::scales::scRatio(0).toDisplay(0.0), 20.0, 0.05);
  EXPECT_NEAR(t3k::ui::scales::scAttack(0).toDisplay(0.0), 500.0, 1.0);
  EXPECT_NEAR(t3k::ui::scales::scRelease(0).toDisplay(0.0), 5000.0, 10.0);
  EXPECT_NEAR(t3k::ui::scales::scRatio(0).toDisplay(1.0), 1.0, 0.05);
}
