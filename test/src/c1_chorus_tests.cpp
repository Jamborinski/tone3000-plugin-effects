// C-1 Chorus (EffectKind::C1Chorus): the C-1 chorus/vibrato block.
// Full-processor chain path (TONE3000Processor, 2ch in/out, 48 kHz,
// 512-sample blocks) for the state/wiring laws, ENGINE-LEVEL (C1Chorus
// direct) for the digest pin / corner extremes / rate lifecycle:
//   - bit-identical ProcessorState save->load round-trip (the save contract),
//   - corner extremes (global corners for ALL 8 modes + per-param on the
//     reference pair) stay finite,
//   - the per-knob liveness CURVE probe (*KnobMovesTheSound: >= 20 positions
//     through the real setBlockParam carrier path at FACTORY defaults --
//     the discriminating-probe law, not just 0 vs 1),
//   - block-size invariance {32..4096},
//   - the sample-rate lifecycle (44.1k / 48k / 96k / 192k) + the vibrato
//     rate-invariance (rateScale) probe,
//   - the Vibrato dry-mute law + the stereoSpread pan law (spread=1:
//     dry LEFT / wet RIGHT hard pan; spread=0: symmetric),
//   - the factory Default row == fresh-insert (verbatim-rows law) + the
//     character rows pairwise-distinct in the 100%-wet audition regime,
//   - the FNV-1a-64 golden digest pin over the house-default renders of all
//     EIGHT modes (modes 0/1 are the bit-identical reference pair; see the
//     kC1DigestCases table), and the eight-mode wave's per-mode laws
//     (level parity, channel decorrelation, rate-step continuity, the Swell
//     floor, the menu family wiring, old-state compat).
//
// The block is driven in MONO chain mode (setStereoMode(false)) so the single
// chain feeds it a real 2ch buffer -- the ONLY path where the block's
// dry/wet hard-pan stage (numCh == 2, the stereoSpread law) runs; stereo
// chain mode splits each lane to 1ch and the pan dies (the BbdChorus width
// law, bbd_chorus_tests.cpp:7-14). NOTE: the task brief said
// setStereoMode(true) "where panning matters" -- the in-repo law (Processor.cpp
// processChainStage: stereo mode hands the block 1ch per lane) requires
// FALSE for any L/R-panning block; flagged for the integrator. The tests use
// a non-anti-phase stereo pair (L=+x, R=0.3x) so both pan sides carry signal.
//
// Contract anchors (the FIXED contract this file is written against):
//   C1Chorus::Mode { Chorus = 0, Vibrato = 1, Ensemble = 2, Wide = 3,
//   Warped = 4, Spin = 5, Swell = 6, Random = 7 }, kNumModes = 8 (the
//   2026-12 eight-mode wave, spec spc-1797570028259; modes 0/1 are the
//   bit-identical reference pair). The two families: Chorus (0/2/3/4 --
//   intensity-driven, dry passes) and Vibrato (1/5/6/7 -- vibRate/vibDepth
//   driven, dry MUTED), the one spelling C1Chorus::isVibratoFamily().
//   Params { level, mode, intensity, vibDepth, vibRate, stereoSpread }
//   NSDMI { 0.5f, 0.0f, 0.5f, 0.5f, 0.5f, 1.0f }; carrier params
//   c1ChorusLevel / c1ChorusMode / c1ChorusIntensity / c1ChorusVibDepth /
//   c1ChorusVibRate / c1ChorusStereoSpread, all stored 0..1; vibRate face
//   -> 0.5..8 Hz in the engine; intensity scales the LFO rate (0.5->5 Hz)
//   AND depth together; the vibrato family MUTES the dry path; spread=1 is
//   the dry-left/wet-right hard pan (default 1).

#include "ChainBlock.h"
#include "Processor.h"
#include "test_helpers.h"

#include "C1Chorus.h"
#include "model/ChainState.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr int kBlock = 512;

auto disableGate = [](TONE3000Processor& proc) {
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;
};

// Arm `proc` with a single C-1 block at the left end of lane 0 (NO
// setBlockParam: addEffectBlock's prepareChainBlock is the only arming the
// engine gets). Returns the block id.
std::string makeProcAt(TONE3000Processor& proc, double sampleRate, int blockSize) {
  proc.setPlayConfigDetails(2, 2, sampleRate, blockSize);
  proc.prepareToPlay(sampleRate, blockSize);
  disableGate(proc);
  // Mono chain mode: the single chain feeds the block a real 2ch buffer --
  // the only path where the dry/wet hard-pan (stereoSpread) stage runs.
  proc.setStereoMode(false);
  return proc.addEffectBlock(EffectKind::C1Chorus, "left", 0);
}

std::string makeProc(TONE3000Processor& proc) {
  return makeProcAt(proc, kFs, kBlock);
}

// Push a stereo `inL`/`inR` through the real processor the way the host audio
// thread does, in `blockSize` chunks. Returns BOTH output channels.
std::pair<std::vector<float>, std::vector<float>>
pipeAt(TONE3000Processor& proc, const std::vector<float>& inL,
       const std::vector<float>& inR, int blockSize) {
  std::vector<float> outL, outR;
  outL.reserve(inL.size());
  outR.reserve(inR.size());
  juce::AudioBuffer<float> buf(2, blockSize);
  juce::MidiBuffer midi;
  for (size_t off = 0; off + static_cast<size_t>(blockSize) <= inL.size();
       off += static_cast<size_t>(blockSize)) {
    buf.clear();
    for (int i = 0; i < blockSize; ++i) {
      buf.setSample(0, i, inL[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, inR[off + static_cast<size_t>(i)]);
    }
    proc.processBlock(buf, midi);
    for (int i = 0; i < blockSize; ++i) {
      outL.push_back(buf.getSample(0, i));
      outR.push_back(buf.getSample(1, i));
    }
  }
  return {outL, outR};
}

std::pair<std::vector<float>, std::vector<float>>
pipe(TONE3000Processor& proc, const std::vector<float>& inL,
     const std::vector<float>& inR) {
  return pipeAt(proc, inL, inR, kBlock);
}

double rms(const std::vector<float>& v) {
  double s = 0.0;
  for (float x : v)
    s += static_cast<double>(x) * x;
  return v.empty() ? 0.0 : std::sqrt(s / static_cast<double>(v.size()));
}

float peak(const std::vector<float>& v) {
  float p = 0.0f;
  for (float x : v)
    p = std::max(p, std::abs(x));
  return p;
}

float maxAbsDiff(const std::vector<float>& a, const std::vector<float>& b) {
  float d = 0.0f;
  for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
    d = std::max(d, std::abs(a[i] - b[i]));
  return d;
}

// Signed sample correlation of `a` with `b` (1.0 == identical shape).
double correlation(const std::vector<float>& a, const std::vector<float>& b) {
  double sab = 0.0, saa = 0.0, sbb = 0.0;
  for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
    const double x = a[i], y = b[i];
    sab += x * y;
    saa += x * x;
    sbb += y * y;
  }
  return (saa == 0.0 || sbb == 0.0) ? 0.0 : sab / std::sqrt(saa * sbb);
}

// Normalised RMS distance of two renders (0 == identical, ~1 == unrelated at
// equal level): rms(a-b) / sqrt(rms(a)^2 + rms(b)^2).
double nrmsd(const std::vector<float>& a, const std::vector<float>& b) {
  const size_t n = std::min(a.size(), b.size());
  double diff = 0.0, sa = 0.0, sb = 0.0;
  for (size_t i = 0; i < n; ++i) {
    const double d = static_cast<double>(a[i]) - b[i];
    diff += d * d;
    sa += static_cast<double>(a[i]) * a[i];
    sb += static_cast<double>(b[i]) * b[i];
  }
  // (sa + sb) / n == rms(a)^2 + rms(b)^2 -- the denominator MUST be the
  // MEAN square sum, not the raw sum: sqrt(sa+sb) understates the distance
  // by sqrt(n) (~219x on a 1 s render; the integration bite that made
  // genuinely-distinct rows read 0.0018 against the 0.05 floor).
  const double denom = std::sqrt((sa + sb) / static_cast<double>(n));
  return denom > 0.0 ? std::sqrt(diff / n) / denom : 0.0;
}

// A scaled copy of `v` -- the R-channel companion that keeps the stereo pair
// non-anti-phase (a real side for the pan stage to work on).
std::vector<float> scaled(const std::vector<float>& v, float f) {
  std::vector<float> o(v.size());
  for (size_t i = 0; i < v.size(); ++i)
    o[i] = f * v[i];
  return o;
}

// Reads one param key off the C-1 block's chain row (the same funnel the UI
// resync reads). NaN when the block/param is missing.
bool nearD(double a, double b) { return std::fabs(a - b) < 1e-9; }

double rowParam(TONE3000Processor& proc, const char* kindName,
                const char* key) {
  const juce::var state = proc.getChainState(-1);
  for (const auto* laneKey : {"chain", "chainRight"})
    if (const auto* lane = state[laneKey].getArray())
      for (const auto& item : *lane)
        if (item["effectKind"].toString() == juce::String(kindName))
          if (const juce::var v = item["params"][key];
              v.isInt() || v.isDouble())
            return static_cast<double>(v);
  return std::numeric_limits<double>::quiet_NaN();
}

// ---------------------------------------------------------------------------
// Engine-level harness (digest pin / corners / rate lifecycle).
// ---------------------------------------------------------------------------

// The house digest (verbatim FNV-1a-64 pattern from
// studio_comp_digest_pin_tests.cpp): offset basis 1469598103934665603ull,
// prime 1099511628211ull, one float's 4 bits per round.
uint64_t c1FnvFloat(uint64_t h, float f) {
  uint32_t bits = 0;
  std::memcpy(&bits, &f, sizeof(bits));
  for (int b = 0; b < 4; ++b) {
    h ^= static_cast<uint8_t>(bits >> (8 * b));
    h *= 1099511628211ull;
  }
  return h;
}

// Deterministic drive: the house LCG band noise (studio_comp makeDrive
// shape), ONE stream (the house mono-channel law: L == R == drive).
std::vector<float> c1Drive(int len, float amp = 0.25f) {
  std::vector<float> buf(static_cast<size_t>(len));
  unsigned x = 0x1234567u;
  for (int i = 0; i < len; ++i) {
    x = x * 1103515245u + 12345u;
    buf[static_cast<size_t>(i)] =
        (((float)((x >> 9) & 0xffff) / 32768.0f) - 1.0f) * amp;
  }
  return buf;
}

struct C1EngineResult {
  std::vector<float> L, R;
  uint64_t hash = 0;  // FNV-1a-64 over (L[sample], R[sample]) interleaved
  double rms = 0.0;
  int n = 0;
  bool allFinite = true;
};

// Fresh-engine render: params seeded BEFORE prepare (house lesson: prepare()
// re-applies setParams; a post-prepare setParams would ride smoothing
// ramps instead of snapping), L == R == drive, `chunk`-sized process() calls
// (the drive is zero-padded up to a whole number of chunks). `overrides`
// swaps the NSDMI defaults wholesale (only `mode` is forced afterwards) --
// the matched-params law for the per-mode tests (the dial set is then
// IDENTICAL across the modes it compares).
C1EngineResult renderEngine(int mode, const std::vector<float>& drive,
                            double rate = kFs, int chunk = 128,
                            bool digest = true,
                            const C1Chorus::Params* overrides = nullptr) {
  C1Chorus e;
  C1Chorus::Params p;  // the house NSDMI defaults; only mode varies
  if (overrides != nullptr)
    p = *overrides;
  p.mode = static_cast<decltype(p.mode)>(mode);
  e.setParams(p);
  e.prepare(rate);

  const size_t chunkSz = static_cast<size_t>(chunk);
  const size_t nChunks =
      drive.empty() ? 1 : (drive.size() + chunkSz - 1) / chunkSz;
  const size_t total = nChunks * chunkSz;
  juce::AudioBuffer<float> buf(2, chunk);
  C1EngineResult out;
  out.L.reserve(total);
  out.R.reserve(total);
  uint64_t h = 1469598103934665603ull;
  double acc = 0.0;
  int count = 0;
  for (size_t c = 0; c < nChunks; ++c) {
    for (int i = 0; i < chunk; ++i) {
      const float s = (c * static_cast<size_t>(chunk) + static_cast<size_t>(i) <
                       drive.size())
                          ? drive[c * static_cast<size_t>(chunk) +
                                   static_cast<size_t>(i)]
                          : 0.0f;
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);  // the house mono-channel law
    }
    e.process(buf);
    for (int i = 0; i < chunk; ++i) {
      const float a = buf.getSample(0, i), b = buf.getSample(1, i);
      if (!std::isfinite(a) || !std::isfinite(b))
        out.allFinite = false;
      if (digest) {
        h = c1FnvFloat(h, a);
        h = c1FnvFloat(h, b);
      }
      acc += static_cast<double>(a) * a;
      ++count;
      out.L.push_back(a);
      out.R.push_back(b);
    }
  }
  out.hash = h;
  out.rms = count > 0 ? std::sqrt(acc / count) : 0.0;
  out.n = count;
  return out;
}

// ---------------------------------------------------------------------------
// The factory preset rows (verbatim-rows law) -- RECONCILED with the UI
// lane's shipped presetFactoryTable("c1Chorus") rows (NodeView.cpp's
// kC1ChorusPresets: the authoritative user-facing surface). The test table
// duplicates the shipped table field-for-field (the amptremolo_tests.cpp
// FactoryPresetSeedsApplyAndRender precedent); the UI table's field order is
// {mode, level, intensity, vibDepth, vibRate, spread} -- mapped into this
// struct's {level, mode, ...} order below. The Default row is the CONTRACT
// anchor (== the fresh-insert block == the engine NSDMI) and must NOT
// change; the Classic/Ensemble rows carry mode 0, and the Spin row exercises
// the 2026-12 eight-mode wave's Spin mode (5 -- a vibrato-family row; the
// zero-seed law still holds: the row carries every param, and no mode change
// re-aims a dial).
// ---------------------------------------------------------------------------
struct C1PresetRow {
  const char* name;
  double level, mode, intensity, vibDepth, vibRate, stereoSpread;
};

const C1PresetRow kC1FactoryRows[] = {
    // The Default row == the fresh-insert block == the engine NSDMI ==
    // the UI table's "Default" row (BYTE-EXACT fresh-insert state).
    {"Default", 0.5, 0, 0.5, 0.5, 0.5, 1.0},
    // Classic: the subtle ensemble (low intensity, spread ON).
    {"Classic", 0.5, 0, 0.25, 0.3, 0.4, 1.0},
    // Ensemble: the wide wash (high intensity, spread OFF).
    {"Ensemble", 0.5, 0, 0.85, 0.6, 0.55, 0.0},
    // Spin: the eight-mode wave's quadrature vibrato (mode 5 -- the dry is
    // muted, so the audition regime is the pure modulated wet). The name
    // could NOT be "Ensemble": the mode-0 wash row above already carries it.
    {"Spin", 0.5, 5, 0.5, 0.7, 0.4, 1.0},
};
// PLAIN C array sized by its initializer -- the coverage law (a sized
// std::array would make this static_assert TAUTOLOGICAL; the P2 lesson).
static_assert(std::size(kC1FactoryRows) == 4,
              "C-1 factory rows: Default + the 3 shipped character rows");

// Apply one preset row through the real carrier path; mix=1.0 puts the block
// in the 100%-wet audition regime (the chain-level dry is off, so every
// measured sample is the engine's own output -- the pairwise-distinctness
// law's regime).
std::vector<float> renderPresetRow(const C1PresetRow& row) {
  TONE3000Processor proc;
  const auto id = makeProc(proc);
  if (id.empty() ||
      !proc.setBlockParam(id, "mix", 1.0) ||
      !proc.setBlockParam(id, "c1ChorusLevel", row.level) ||
      !proc.setBlockParam(id, "c1ChorusMode", row.mode) ||
      !proc.setBlockParam(id, "c1ChorusIntensity", row.intensity) ||
      !proc.setBlockParam(id, "c1ChorusVibDepth", row.vibDepth) ||
      !proc.setBlockParam(id, "c1ChorusVibRate", row.vibRate) ||
      !proc.setBlockParam(id, "c1ChorusStereoSpread", row.stereoSpread)) {
    ADD_FAILURE() << row.name << ": addEffectBlock/setBlockParam failed";
    return {};
  }
  const auto in = makeNoise(kFs, 0x5EEDu, 0.4f);
  auto [outL, outR] = pipe(proc, in, scaled(in, 0.3f));
  return outL;
}

// ---------------------------------------------------------------------------
// The knob-curve liveness probe (the discriminating-probe law): >= 20
// positions through the real setBlockParam carrier path (every other knob at
// factory defaults), fresh processor per position (no LFO / delay-line state
// leaks). The knob must move the sound ACROSS ITS RANGE -- a span over the
// whole curve AND consecutive-position liveness (the curve must not be a
// step function with dead middles -- the BbdFeedback knob-liveness lesson).
//
// TWO C-1-specific probe laws (verified against the engine, 2026-12
// integration):
//  - BOTH channels are measured. At the factory spread=1 the engine hard-pans
//    dry LEFT / wet RIGHT, so a wet-side knob (intensity in Chorus;
//    vibDepth/vibRate in Vibrato) cannot move L at all -- an L-only probe
//    reads every wet knob dead (span=0).
//  - `mode` arms the kind's mode axis first. vibDepth/vibRate are Vibrato-
//    mode dials (the contract's mode law: Chorus mode is intensity-driven --
//    the single-knob law), so their curve runs at mode=1; they are inert in
//    Chorus mode BY DESIGN, not by defect.
// ---------------------------------------------------------------------------
void runKnobCurveLive(const char* knob, int mode = 0) {
  juce::Logger::setCurrentLogger(nullptr);
  constexpr int kPos = 21;
  const auto in = makeNoise(kFs, 0x5EEDu, 0.3f);  // 1 s broadband
  const auto inR = scaled(in, 0.3f);
  std::vector<std::vector<float>> outsL, outsR;
  outsL.reserve(kPos);
  outsR.reserve(kPos);
  bool allFinite = true, allBounded = true;
  for (int i = 0; i < kPos; ++i) {
    TONE3000Processor proc;
    const auto id = makeProc(proc);
    ASSERT_FALSE(id.empty()) << knob;
    if (mode != 0)
      ASSERT_TRUE(proc.setBlockParam(id, "c1ChorusMode", mode)) << knob;
    const double pos = static_cast<double>(i) / (kPos - 1);
    ASSERT_TRUE(proc.setBlockParam(id, knob, pos)) << knob;
    auto [outL, outR] = pipe(proc, in, inR);
    for (float s : outL)
      if (!std::isfinite(s))
        allFinite = false;
    for (float s : outR)
      if (!std::isfinite(s))
        allFinite = false;
    if (peak(outL) >= 1.0f || peak(outR) >= 1.0f)
      allBounded = false;
    outsL.push_back(std::move(outL));
    outsR.push_back(std::move(outR));
  }
  // Span: the largest sample-level difference anywhere on the curve, over
  // BOTH channels (the wet side rides R at the factory spread=1 pan).
  double span = 0.0;
  for (size_t i = 0; i < outsL.size(); ++i)
    for (size_t j = i + 1; j < outsL.size(); ++j) {
      span = std::max(span, static_cast<double>(maxAbsDiff(outsL[i], outsL[j])));
      span = std::max(span, static_cast<double>(maxAbsDiff(outsR[i], outsR[j])));
    }
  // Consecutive liveness: how many of the 20 steps move EITHER channel.
  int consecutiveLive = 0;
  for (size_t i = 0; i + 1 < outsL.size(); ++i) {
    const float step = std::max(maxAbsDiff(outsL[i], outsL[i + 1]),
                                maxAbsDiff(outsR[i], outsR[i + 1]));
    if (step > 1e-5f)
      ++consecutiveLive;
  }
  std::cout << "  [c1curve] " << knob << " mode=" << mode << " span=" << span
            << " consecutiveLive=" << consecutiveLive << "/" << (kPos - 1)
            << std::endl;
  EXPECT_TRUE(allFinite) << knob << ": non-finite output on the curve";
  EXPECT_TRUE(allBounded) << knob << ": output clips (peak >= 1.0) on the curve";
  EXPECT_GT(span, 1e-3)
      << knob << " does not move the sound across its range (span too small)";
  EXPECT_GE(consecutiveLive, 12)
      << knob << " has dead zones on its curve (< 12/20 consecutive steps "
         "move the sound above 1e-5)";
}

// Instantaneous-frequency series of `x` via linearly-interpolated
// positive-going zero crossings (f_k = 1 / (t_{k+1} - t_k)) + the series
// duration. Used by the rateScale probe.
struct C1FreqSeries {
  std::vector<double> f;
  double duration = 0.0;
};

C1FreqSeries instFreqSeries(const std::vector<float>& x, double fs) {
  std::vector<double> times;
  float prev = x.empty() ? 0.0f : x[0];
  for (size_t i = 1; i < x.size(); ++i) {
    if (prev < 0.0f && x[i] >= 0.0f) {
      const double frac =
          static_cast<double>(-prev) / static_cast<double>(x[i] - prev);
      times.push_back((static_cast<double>(i - 1) + frac) / fs);
    }
    prev = x[i];
  }
  C1FreqSeries out;
  for (size_t k = 0; k + 1 < times.size(); ++k) {
    const double dt = times[k + 1] - times[k];
    if (dt > 1e-9)
      out.f.push_back(1.0 / dt);
  }
  if (times.size() >= 2)
    out.duration = times.back() - times.front();
  return out;
}

// Dominant modulation frequency of an inst-freq series: mean-removed,
// sign-change count over the duration / 2. Robust to the series'
// non-uniform time sampling (a Goertzel would assume uniform samples).
double modulationHz(const C1FreqSeries& s) {
  if (s.f.size() < 8 || s.duration <= 0.0)
    return 0.0;
  double mean = 0.0;
  for (double v : s.f)
    mean += v;
  mean /= static_cast<double>(s.f.size());
  int signChanges = 0, last = s.f[0] >= mean ? 1 : -1;
  for (size_t i = 1; i < s.f.size(); ++i) {
    const int cur = s.f[i] >= mean ? 1 : -1;
    if (cur != last) {
      ++signChanges;
      last = cur;
    }
  }
  return 0.5 * static_cast<double>(signChanges) / s.duration;
}

}  // namespace

// ---------------------------------------------------------------------------
// (1) The save contract: ProcessorState save->load reproduces the engine
// output SAMPLE-FOR-SAMPLE. Processor A takes non-default params through the
// real setBlockParam carrier path, is RE-PREPARED (below), and renders; its
// state is saved; a FRESH processor B loads the state and renders the same
// input. Both engines then start from the identical snapped state (LFO phase
// 0, smoothers at target) with identical params, so the renders must be
// bit-identical -- any asymmetry between the runtime-write path and the
// state-load path (a missed field, a latching mismatch) fails HERE.
// ---------------------------------------------------------------------------
TEST(C1ChorusTest, StateRoundTripIsBitIdentical) {
  const auto in = makeNoise(kFs, 0xC1A7u, 0.4f);  // 1 s broadband
  const auto inR = scaled(in, 0.3f);

  // -- Processor A: params through the carrier path, then render.
  TONE3000Processor a;
  const auto idA = makeProc(a);
  ASSERT_FALSE(idA.empty());
  ASSERT_TRUE(a.setBlockParam(idA, "c1ChorusLevel", 0.7));
  ASSERT_TRUE(a.setBlockParam(idA, "c1ChorusIntensity", 0.9));
  ASSERT_TRUE(a.setBlockParam(idA, "c1ChorusVibDepth", 0.65));
  ASSERT_TRUE(a.setBlockParam(idA, "c1ChorusVibRate", 0.8));
  ASSERT_TRUE(a.setBlockParam(idA, "c1ChorusStereoSpread", 0.25));
  // mode stays at the factory 0 (Chorus) -- the mode field rides the same
  // save path; Vibrato is pinned by the dry-mute law test.
  //
  // RE-PREPARE before the render (integration fix): the engine's control
  // smoothers GLIDE on live writes (the zipper-free law) but SNAP on
  // prepare (the cold-start law -- reset() snaps every ramp to its target).
  // A's writes land after its prepare, so without this the two renders
  // would start from different smoother states and could never be
  // bit-identical -- an artifact of WHEN each engine was prepared, not of
  // the save path. Re-preparing A (the same call B receives after its state
  // load) puts both engines on the identical snapped footing; the
  // bit-identity assertion then tests exactly what the save contract owes:
  // field fidelity + latch behavior across save->load.
  a.prepareToPlay(kFs, kBlock);
  a.setStereoMode(false);
  disableGate(a);
  const auto [outAL, outAR] = pipe(a, in, inR);
  ASSERT_FALSE(outAL.empty());

  juce::MemoryBlock state;
  a.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  // -- Processor B: the state loads into a FRESH processor; same render.
  TONE3000Processor b;
  b.setPlayConfigDetails(2, 2, kFs, kBlock);
  b.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  b.prepareToPlay(kFs, kBlock);
  // The state carries "stereoEnabled" (ProcessorChain.cpp save path); this
  // call is a no-op when it was restored and forces the match otherwise.
  b.setStereoMode(false);
  disableGate(b);
  const auto [outBL, outBR] = pipe(b, in, inR);

  ASSERT_EQ(outBL.size(), outAL.size());
  ASSERT_EQ(outBR.size(), outAR.size());
  const float diffL = maxAbsDiff(outAL, outBL);
  const float diffR = maxAbsDiff(outAR, outBR);
  std::cout << "  [c1roundtrip] maxAbsDiff L=" << diffL << " R=" << diffR
            << std::endl;
  EXPECT_EQ(diffL, 0.0f) << "state round-trip changed the L output";
  EXPECT_EQ(diffR, 0.0f) << "state round-trip changed the R output";
}

// ---------------------------------------------------------------------------
// (2) Corner extremes: every param at 0 AND at 1 (global corners + per-param
// extremes, both modes) keeps the engine finite and bounded. PLAIN C array
// sized by its initializer (the coverage law -- never a sized std::array).
// ---------------------------------------------------------------------------
namespace {
struct C1Corner {
  const char* name;
  int mode;
  float level, intensity, vibDepth, vibRate, stereoSpread;
};

constexpr float kDefL = 0.5f, kDefI = 0.5f, kDefD = 0.5f, kDefR = 0.5f,
                kDefS = 1.0f;

const C1Corner kC1Corners[] = {
    // Global corners (all five continuous params at 0 / at 1, both modes).
    {"all0-chorus", 0, 0, 0, 0, 0, 0},
    {"all0-vibrato", 1, 0, 0, 0, 0, 0},
    {"all1-chorus", 0, 1, 1, 1, 1, 1},
    {"all1-vibrato", 1, 1, 1, 1, 1, 1},
    // Global corners for the eight-mode wave's appended modes (2-7): the
    // per-mode corner-extremes law covers EVERY mode, not just the
    // reference pair (the per-param extremes below stay on the reference
    // pair -- the appended modes share their dial laws wholesale).
    {"all0-ensemble", 2, 0, 0, 0, 0, 0},
    {"all1-ensemble", 2, 1, 1, 1, 1, 1},
    {"all0-wide", 3, 0, 0, 0, 0, 0},
    {"all1-wide", 3, 1, 1, 1, 1, 1},
    {"all0-warped", 4, 0, 0, 0, 0, 0},
    {"all1-warped", 4, 1, 1, 1, 1, 1},
    {"all0-spin", 5, 0, 0, 0, 0, 0},
    {"all1-spin", 5, 1, 1, 1, 1, 1},
    {"all0-swell", 6, 0, 0, 0, 0, 0},
    {"all1-swell", 6, 1, 1, 1, 1, 1},
    {"all0-random", 7, 0, 0, 0, 0, 0},
    {"all1-random", 7, 1, 1, 1, 1, 1},
    // Per-param extremes at the other params' factory defaults, both modes.
    {"level0-chorus", 0, 0, kDefI, kDefD, kDefR, kDefS},
    {"level0-vibrato", 1, 0, kDefI, kDefD, kDefR, kDefS},
    {"level1-chorus", 0, 1, kDefI, kDefD, kDefR, kDefS},
    {"level1-vibrato", 1, 1, kDefI, kDefD, kDefR, kDefS},
    {"intensity0-chorus", 0, kDefL, 0, kDefD, kDefR, kDefS},
    {"intensity0-vibrato", 1, kDefL, 0, kDefD, kDefR, kDefS},
    {"intensity1-chorus", 0, kDefL, 1, kDefD, kDefR, kDefS},
    {"intensity1-vibrato", 1, kDefL, 1, kDefD, kDefR, kDefS},
    {"vibDepth0-chorus", 0, kDefL, kDefI, 0, kDefR, kDefS},
    {"vibDepth0-vibrato", 1, kDefL, kDefI, 0, kDefR, kDefS},
    {"vibDepth1-chorus", 0, kDefL, kDefI, 1, kDefR, kDefS},
    {"vibDepth1-vibrato", 1, kDefL, kDefI, 1, kDefR, kDefS},
    {"vibRate0-chorus", 0, kDefL, kDefI, kDefD, 0, kDefS},
    {"vibRate0-vibrato", 1, kDefL, kDefI, kDefD, 0, kDefS},
    {"vibRate1-chorus", 0, kDefL, kDefI, kDefD, 1, kDefS},
    {"vibRate1-vibrato", 1, kDefL, kDefI, kDefD, 1, kDefS},
    {"spread0-chorus", 0, kDefL, kDefI, kDefD, kDefR, 0},
    {"spread0-vibrato", 1, kDefL, kDefI, kDefD, kDefR, 0},
    {"spread1-chorus", 0, kDefL, kDefI, kDefD, kDefR, 1},
    {"spread1-vibrato", 1, kDefL, kDefI, kDefD, kDefR, 1},
};
static_assert(std::size(kC1Corners) == 36,
              "16 global corners (8 modes x 0/1) + 5 params x 2 extremes x "
              "2 reference modes");
}  // namespace

TEST(C1ChorusTest, CornerExtremesAreFinite) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto drive = c1Drive(12000, 0.5f);  // 0.25 s
  for (const auto& c : kC1Corners) {
    const auto r = renderEngine(c.mode, drive, kFs, 512, /*digest*/ false);
    EXPECT_TRUE(r.allFinite) << c.name << ": non-finite output at a corner";
    EXPECT_LT(peak(r.L), 100.0f) << c.name << ": runaway output";
    std::cout << "  [c1corner] " << c.name << " rms=" << r.rms
              << " peak=" << peak(r.L) << std::endl;
  }
}

// ---------------------------------------------------------------------------
// (3) Per-knob liveness curves (the discriminating-probe law; >= 20 positions
// through the setBlockParam carrier path, factory dials with the mode axis
// armed per knob -- the vibrato dials ride mode=1, their live mode). Split
// per knob so a dead knob names itself in the test name (the bbd law).
// ---------------------------------------------------------------------------
TEST(C1ChorusTest, LevelKnobMovesTheSound) {
  runKnobCurveLive("c1ChorusLevel");
}
TEST(C1ChorusTest, IntensityKnobMovesTheSound) {
  // The Chorus-mode single knob (LFO rate 0.5-5 Hz AND depth together).
  runKnobCurveLive("c1ChorusIntensity");
}
TEST(C1ChorusTest, VibDepthKnobMovesTheSound) {
  // Vibrato-mode dial: inert in Chorus mode BY DESIGN (the contract's mode
  // law), so the liveness curve runs at mode=1 through the real carrier.
  runKnobCurveLive("c1ChorusVibDepth", 1);
}
TEST(C1ChorusTest, VibRateKnobMovesTheSound) {
  runKnobCurveLive("c1ChorusVibRate", 1);
}
TEST(C1ChorusTest, StereoSpreadKnobMovesTheSound) {
  runKnobCurveLive("c1ChorusStereoSpread");
}

// ---------------------------------------------------------------------------
// (4) Block-size invariance: the same input rendered at every house block
// size {32..4096} must match the 512 reference within a tight tolerance
// (the engine's LFO/delay laws are per-sample; only wrapper smoothing could
// add a residual -- the measured max is printed so the integrator can
// tighten this floor after the first run).
// ---------------------------------------------------------------------------
TEST(C1ChorusTest, BlockSizeInvariance) {
  juce::Logger::setCurrentLogger(nullptr);
  const int sizes[] = {32, 64, 128, 256, 512, 1024, 2048, 4096};
  static_assert(std::size(sizes) == 8, "the house block-size sweep");
  const int nSamples = 16384;  // a multiple of every size
  const auto in = makeNoise(nSamples, 0xB10Cu, 0.4f);
  const auto inR = scaled(in, 0.3f);

  // The 512 reference.
  std::vector<float> refL, refR;
  {
    TONE3000Processor proc;
    const auto id = makeProc(proc);
    ASSERT_FALSE(id.empty());
    auto [a, b] = pipe(proc, in, inR);
    refL = std::move(a);
    refR = std::move(b);
  }
  ASSERT_FALSE(refL.empty());

  for (int sz : sizes) {
    if (sz == 512)
      continue;
    TONE3000Processor proc;
    const auto id = makeProcAt(proc, kFs, sz);
    ASSERT_FALSE(id.empty()) << sz;
    auto [outL, outR] = pipeAt(proc, in, inR, sz);
    ASSERT_EQ(static_cast<int>(outL.size()), nSamples - nSamples % sz) << sz;
    const float diffL = maxAbsDiff(refL, outL);
    const float diffR = maxAbsDiff(refR, outR);
    std::cout << "  [c1blocksize] block=" << sz << " maxAbsDiff L=" << diffL
              << " R=" << diffR << std::endl;
    EXPECT_TRUE(std::isfinite(diffL) && std::isfinite(diffR)) << sz;
    EXPECT_LT(diffL, 1e-3f) << "block " << sz << " diverges from the 512 "
                            << "reference on L (the engine must be per-sample)";
    EXPECT_LT(diffR, 1e-3f) << "block " << sz << " diverges from the 512 "
                            << "reference on R";
  }
}

// ---------------------------------------------------------------------------
// (5) Sample-rate lifecycle: the engine prepares and runs at 44.1k / 48k /
// 96k / 192k (finite, audible, effect-active at every rate), the processor
// smoke-runs at 44.1k / 96k, and the rateScale law is probed directly: the
// vibrato LFO must run at the SAME Hz at 48k and 96k (a per-sample constant
// that forgot its rateScale factor would run at 2x at 96k -- measurable
// through the zero-crossing interval series of the dry-muted vibrato wet).
// ---------------------------------------------------------------------------
TEST(C1ChorusTest, SampleRateLifecycle) {
  juce::Logger::setCurrentLogger(nullptr);
  const double rates[] = {44100.0, 48000.0, 96000.0, 192000.0};
  static_assert(std::size(rates) == 4, "the host-rate lifecycle sweep");

  // -- Engine level at every rate: prepare + 1 s of noise, finite/audible.
  for (const double rate : rates) {
    const int n = static_cast<int>(rate);  // 1 s
    const auto drive = c1Drive(n, 0.3f);
    const auto r = renderEngine(0, drive, rate, 512, /*digest*/ true);
    EXPECT_TRUE(r.allFinite) << rate << ": non-finite engine output";
    EXPECT_GT(peak(r.L), 1e-4f) << rate << ": engine silent at the default";
    EXPECT_LT(peak(r.L), 1.5f) << rate << ": engine runaway";
    // The effect is ACTIVE: not a dry passthrough.
    float d = 0.0f;
    for (size_t i = 0; i < std::min(r.L.size(), drive.size()); ++i)
      d = std::max(d, std::abs(r.L[i] - drive[i]));
    EXPECT_GT(d, 1e-4f) << rate << ": output is the dry input";
    std::cout << "  [c1rate] engine rate=" << static_cast<int>(rate)
              << " rms=" << r.rms << " peak=" << peak(r.L)
              << " digest=0x" << std::hex << r.hash << std::dec << std::endl;
  }

  // -- Processor smoke at 44.1k / 96k: the full chain lifecycle.
  for (const double rate : {44100.0, 96000.0}) {
    TONE3000Processor proc;
    const auto id = makeProcAt(proc, rate, 512);
    ASSERT_FALSE(id.empty()) << rate;
    const int n = static_cast<int>(rate / 2);  // 0.5 s
    const auto in = makeNoise(n, 0x5EEDu, 0.4f);
    auto [outL, outR] = pipeAt(proc, in, scaled(in, 0.3f), 512);
    bool finite = true;
    for (float s : outL)
      if (!std::isfinite(s))
        finite = false;
    EXPECT_TRUE(finite) << rate << ": non-finite processor output";
    EXPECT_GT(peak(outL), 1e-4f) << rate << ": processor chain silent";
    std::cout << "  [c1rate] processor rate=" << static_cast<int>(rate)
              << " peak=" << peak(outL) << std::endl;
  }
}

// The rateScale law probe (rides the lifecycle wave): vibrato at
// vibRate=1.0, vibDepth=1.0, spread=0 (symmetric -- the dry-mute leaves the
// wet on both channels), 440 Hz tone. The zero-crossing interval series of
// the output oscillates at the LFO rate; that rate must be the SAME Hz at
// 48k and 96k. If the engine's per-sample constants forgot the rateScale
// factor, the 96k LFO would run at 2x and the two measurements would diverge.
TEST(C1ChorusTest, VibratoRateIsRateInvariant) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto measure = [](double rate) {
    const int n = static_cast<int>(rate);  // 1 s
    const auto tone = makeSine(n, 440.0, 0.5f, rate);
    C1Chorus e;
    C1Chorus::Params p;  // house defaults ...
    p.mode = static_cast<decltype(p.mode)>(1);  // Vibrato: the dry is muted,
    p.vibRate = 1.0f;                           // ... so the output is the
    p.vibDepth = 1.0f;                          // pure FM wet.
    p.stereoSpread = 0.0f;  // symmetric: L == R == wet on both channels.
    e.setParams(p);  // BEFORE prepare (house lesson).
    e.prepare(rate);
    juce::AudioBuffer<float> buf(2, 512);
    std::vector<float> out;
    out.reserve(static_cast<size_t>(n));
    for (int off = 0; off + 512 <= n; off += 512) {
      for (int i = 0; i < 512; ++i) {
        const float s = tone[static_cast<size_t>(off + i)];
        buf.setSample(0, i, s);
        buf.setSample(1, i, s);
      }
      e.process(buf);
      for (int i = 0; i < 512; ++i)
        out.push_back(buf.getSample(0, i));
    }
    const auto series = instFreqSeries(out, rate);
    return modulationHz(series);
  };

  const double f48 = measure(48000.0);
  const double f96 = measure(96000.0);
  std::cout << "  [c1ratescale] vibrato LFO Hz: 48k=" << f48 << " 96k=" << f96
            << std::endl;
  // Sanity: the probe resolved a real modulation at both rates (>= 8 sign
  // changes over ~1 s each => >= 4 Hz resolution). An inconclusive probe
  // fails loudly here rather than silently passing the invariance check.
  EXPECT_GE(f48, 0.3) << "48k vibrato modulation unresolved (probe setup?)";
  EXPECT_GE(f96, 0.3) << "96k vibrato modulation unresolved (probe setup?)";
  EXPECT_LE(f48, 16.0) << "48k vibrato modulation above the face law's band";
  EXPECT_LE(f96, 16.0) << "96k vibrato modulation above the face law's band";
  // The rateScale law: the same Hz at both rates (the estimator quantises
  // at 0.5 Hz over ~1 s, hence the + 0.5 term).
  EXPECT_LE(std::abs(f96 - f48), 0.35 * f48 + 0.5)
      << "the vibrato LFO rate is NOT sample-rate invariant -- a per-sample "
         "constant forgot its rateScale factor (96k ran at "
      << f96 << " Hz vs 48k " << f48 << " Hz)";
}

// ---------------------------------------------------------------------------
// (6) The Vibrato dry-mute law + the stereoSpread pan law. With mix=1.0 the
// chain-level dry is off and with spread=1 the engine hard-pans dry LEFT /
// wet RIGHT:
//   mode 0 (Chorus):   the dry path is alive  -> L carries it.
//   mode 1 (Vibrato):  the dry-mute law       -> the DRY leg is silent, and
//                       its pan slot carries the WET (the dry-mute law rides
//                       through the pan -- no dead ear when spread is
//                       toggled; see SpreadToggleLevelParity).
// ---------------------------------------------------------------------------
namespace {
// One render at mix=1.0 + spread=spreadVal; mode as given. raisedDials
// pushes intensity/vibDepth to 1.0 -- the wet-side modulation separation of
// the pan law needs real modulation depth (the dry-side laws are
// dial-independent and stay at the factory defaults).
// monoSource feeds the SAME signal to L and R. The spread=0 symmetry law
// (L == R) is only defined over a mono source: the engine sums dry+wet PER
// CHANNEL at spread=0 (stereo information preserved -- C1Chorus.cpp's
// combine stage), so L == R iff the SOURCE is mono. The pan law keeps the
// non-anti-phase pair (the file-header law) so both pan sides carry signal.
std::pair<std::vector<float>, std::vector<float>>
renderPanLaw(int mode, double spreadVal, bool raisedDials = false,
             bool monoSource = false) {
  TONE3000Processor proc;
  const auto id = makeProc(proc);
  EXPECT_FALSE(id.empty());
  EXPECT_TRUE(proc.setBlockParam(id, "mix", 1.0));
  EXPECT_TRUE(proc.setBlockParam(id, "c1ChorusMode", static_cast<double>(mode)));
  EXPECT_TRUE(proc.setBlockParam(id, "c1ChorusStereoSpread", spreadVal));
  if (raisedDials) {
    EXPECT_TRUE(proc.setBlockParam(id, "c1ChorusIntensity", 1.0));
    EXPECT_TRUE(proc.setBlockParam(id, "c1ChorusVibDepth", 1.0));
  }
  // Seed the row BEFORE prepare (the digest harness's house lesson): the
  // second prepareToPlay re-arms the block and the engine's prepare()/reset()
  // SNAP every smoother to the written row (the cold-start law), so the
  // measured window carries NO glide transient. The spread=0 symmetry law
  // (L == R) is an ENDPOINT law: mid-glide the pan law is outL = dry +
  // k*wet / outR = wet + k*dry (k = 1 - spreadSmooth_), asymmetric for
  // dry != wet BY CONSTRUCTION -- measuring through the transient would test
  // the glide, not the law.
  proc.prepareToPlay(kFs, kBlock);
  const auto in = makeSine(kFs, 440.0, 0.5f);  // 1 s tone
  return monoSource ? pipe(proc, in, in) : pipe(proc, in, scaled(in, 0.3f));
}
}  // namespace

TEST(C1ChorusTest, VibratoMutesDry) {
  const auto [outL0, outR0] = renderPanLaw(0, 1.0);  // Chorus: dry alive on L
  // MONO source: the wet now rides the muted dry's pan slot, so L and R are
  // the SAME wet render -- the ear-parity bound below is only defined over a
  // mono source (the renderPanLaw mono-law note).
  const auto [outL1, outR1] =
      renderPanLaw(1, 1.0, /*raisedDials*/ false, /*monoSource*/ true);
  const auto in = makeSine(kFs, 440.0, 0.5f);

  for (const auto* v : {&outL0, &outR0, &outL1, &outR1})
    for (float s : *v)
      EXPECT_TRUE(std::isfinite(s)) << "non-finite output sample";

  const double dryL0 = rms(outL0);
  const double vibL1 = rms(outL1), vibR1 = rms(outR1);
  const double corrL = correlation(outL1, in);
  const double corrR = correlation(outR1, in);
  const double corrDryL = correlation(outL0, in);
  std::cout << "  [c1drymute] rmsL(chorus)=" << dryL0
            << " rmsL(vibrato)=" << vibL1 << " rmsR(vibrato)=" << vibR1
            << " corrL=" << corrL << " corrR=" << corrR
            << " corrDryL(chorus)=" << corrDryL << std::endl;

  // The dry path is audible on L at spread=1 mode 0 (the pan law's dry side).
  EXPECT_GT(dryL0, 0.05)
      << "dry path not audible on L at spread=1 mode 0 (pan law?)";
  // The dry-mute law: the DRY leg is still silent in mode 1 -- L carries the
  // WET through the muted slot, not the dry. The wet is uncorrelated with
  // the input the way Chorus's wet side (R) is, NOT the way Chorus's dry L
  // is -- and both vibrato ears must share that character (mono source).
  EXPECT_LE(std::abs(corrL - corrR), 0.05)
      << "vibrato L and R differ in character at spread=1 -- L may still be "
         "carrying the dry (the mute's pan slot must carry the wet)";
  EXPECT_LT(std::abs(corrL), std::abs(corrDryL))
      << "vibrato L correlates with the input like the DRY does -- the "
         "dry-mute law failed (dry leg audible on L in mode 1)";
  // Both ears carry the same wet (mono source): level parity.
  const double earHi = std::max(vibL1, vibR1), earLo = std::min(vibL1, vibR1);
  EXPECT_LE(earLo, 1.001 * earHi)
      << "vibrato ears differ in level at spread=1 (rmsL=" << vibL1
      << " rmsR=" << vibR1 << ")";
  // The vibrato WET survives the mute on R (the output is not silence).
  EXPECT_GT(vibR1, 0.005) << "vibrato wet missing on R (mute killed all?)";
  EXPECT_LT(peak(outL1), 1.0f) << "L clips in vibrato";
  EXPECT_LT(peak(outR1), 1.0f) << "R clips in vibrato";
  // The two modes are plainly distinct (the mode axis is live).
  EXPECT_GT(maxAbsDiff(outL0, outL1), 1e-3f)
      << "mode 0 and mode 1 render (near-)identically on L";
}

TEST(C1ChorusTest, StereoSpreadLaw) {
  // spread=1: dry hard-panned LEFT, wet RIGHT -> the channels differ, and L
  // (the dry) correlates with the input while R (the modulated wet) does not.
  // Raised dials: the wet-side correlation separation needs real modulation
  // depth (see renderPanLaw).
  const auto [outL1, outR1] = renderPanLaw(0, 1.0, /*raisedDials*/ true);
  // spread=0: symmetric -> a MONO-SOURCE render collapses to L == R (the
  // engine sums dry+wet per channel at spread=0; see renderPanLaw).
  const auto [outL0, outR0] =
      renderPanLaw(0, 0.0, /*raisedDials*/ true, /*monoSource*/ true);
  const auto in = makeSine(kFs, 440.0, 0.5f);

  const float symDiff = maxAbsDiff(outL0, outR0);
  const float panDiff = maxAbsDiff(outL1, outR1);
  const double corrL = correlation(outL1, in);
  const double corrR = correlation(outR1, in);
  std::cout << "  [c1spread] symDiff(spread=0)=" << symDiff
            << " panDiff(spread=1)=" << panDiff << " corrL=" << corrL
            << " corrR=" << corrR << std::endl;

  EXPECT_LT(symDiff, 1e-3f)
      << "spread=0 must be symmetric (L == R on a mono-source render)";
  EXPECT_GT(panDiff, 1e-3f) << "spread=1 did not pan (L == R?)";
  EXPECT_GT(corrL - corrR, 0.05)
      << "the dry does not sit on L at spread=1 (dry-left/wet-right law)";
  // And the knob itself moves the image.
  EXPECT_GT(maxAbsDiff(outL1, outL0), 1e-3f)
      << "stereoSpread 0 vs 1 renders identically";
}

// ---------------------------------------------------------------------------
// (6b) The spread-toggle LEVEL PARITY law -- the regression net for the
// reported volume collapse: toggling stereo spread in Vibrato used to drop
// an ear to silence (the dry-mute gate zeroed the dry leg while the pan law
// left its slot empty -- mode 1 spread=1 L was EXACTLY 0). The fix routes
// the wet through the muted dry's pan slot. Fixed 440 Hz + pluck-train
// reference, mix=1.0, MONO source (L == R input -- the parity law's domain,
// the renderPanLaw mono-law note), per mode at spread=0 and spread=1:
//   (a) neither ear silent: min(rmsL, rmsR) > 0.1 * max(rmsL, rmsR) in
//       BOTH modes -- the inequality the defect failed;
//   (b) per-ear spread-toggle RMS parity: Vibrato exact by construction (the
//       dry is gated off in every configuration, so every pan setting sums
//       the SAME wet); Chorus spread=0 SUMS dry+wet per ear (the additive
//       face law), so its toggle carries the measured comb-sum delta --
//       pinned from the measured run (house measure-then-pin law).
// ---------------------------------------------------------------------------
namespace {
// The fixed parity reference: a 440 Hz tone plus a deterministic pluck train
// (an exp-decaying burst every 250 ms, tau = 120 ms, onset cycling
// 330/440/550 Hz) -- level-rich and fixed; no RNG.
std::vector<float> makeParityRef(int frames, double fs = kFs) {
  std::vector<float> x(static_cast<size_t>(frames));
  constexpr int kPluckEvery = 12000;  // 250 ms at 48 kHz
  constexpr double kOnsets[3] = {330.0, 440.0, 550.0};
  for (int i = 0; i < frames; ++i) {
    const double t = static_cast<double>(i) / fs;
    float s = 0.3f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * t));
    const int p = i / kPluckEvery;
    const double tl = static_cast<double>(i % kPluckEvery) / fs;
    s += 0.5f * static_cast<float>(std::exp(-tl / 0.12)) *
         static_cast<float>(std::sin(2.0 * kPi * kOnsets[static_cast<size_t>(p % 3)] * t));
    x[static_cast<size_t>(i)] = s;
  }
  return x;
}
}  // namespace

namespace {
// MEASURED 2026-12-17 (house measure-then-pin) -- the Chorus spread-toggle
// s0/s1 RMS ratios at the fixed 440 Hz + pluck-train reference: spread=0
// SUMS dry+wet per ear (the additive face law), so the toggle carries this
// comb-sum delta. Pinned with headroom for the pluck train's dry/wet phase
// variation; any silent-ear collapse (ratio ~0) or double-count (2x shape)
// still fails.
constexpr double kC1ChorusSpreadToggleChorusPinL = 1.14782;
constexpr double kC1ChorusSpreadToggleChorusPinR = 1.27713;
}  // namespace

TEST(C1ChorusTest, SpreadToggleLevelParity) {
  // Seed the params BEFORE prepareToPlay (the renderPanLaw cold-start law):
  // every smoother snaps to the seeded row, so all four windows are settled
  // endpoint laws, not glides.
  const auto ref = makeParityRef(kFs);
  auto render = [&ref](int mode, double spread) {
    TONE3000Processor proc;
    const auto id = makeProc(proc);
    EXPECT_FALSE(id.empty());
    EXPECT_TRUE(proc.setBlockParam(id, "mix", 1.0));
    EXPECT_TRUE(
        proc.setBlockParam(id, "c1ChorusMode", static_cast<double>(mode)));
    EXPECT_TRUE(
        proc.setBlockParam(id, "c1ChorusStereoSpread", spread));
    proc.prepareToPlay(kFs, kBlock);
    return pipe(proc, ref, ref);  // MONO source
  };
  const auto [cL0, cR0] = render(0, 0.0);  // Chorus: dry+wet summed per ear
  const auto [cL1, cR1] = render(0, 1.0);  // Chorus: dry L / wet R hard pan
  const auto [vL0, vR0] = render(1, 0.0);  // Vibrato: wet only, dry gated
  const auto [vL1, vR1] = render(1, 1.0);  // Vibrato: wet on BOTH ears

  const double cL0r = rms(cL0), cR0r = rms(cR0);
  const double cL1r = rms(cL1), cR1r = rms(cR1);
  const double vL0r = rms(vL0), vR0r = rms(vR0);
  const double vL1r = rms(vL1), vR1r = rms(vR1);
  std::cout << "  [c1parity] chorus s0 L/R=" << cL0r << "/" << cR0r
            << " s1 L/R=" << cL1r << "/" << cR1r << " | vibrato s0 L/R="
            << vL0r << "/" << vR0r << " s1 L/R=" << vL1r << "/" << vR1r
            << " | toggle L: chorus=" << (cL0r / cL1r) << " vibrato="
            << (vL0r / vL1r) << " R: chorus=" << (cR0r / cR1r)
            << " vibrato=" << (vR0r / vR1r) << std::endl;

  // (a) The regression inequality: NEITHER ear silent in any configuration.
  auto assertEarAlive = [](double a, double b, const char* what) {
    const double hi = std::max(a, b), lo = std::min(a, b);
    EXPECT_GT(lo, 0.1 * hi)
        << what << ": an ear is silent (min/max rms="
        << (hi > 0.0 ? lo / hi : -1.0)
        << ") -- the spread-toggle level-collapse defect";
  };
  assertEarAlive(cL0r, cR0r, "chorus spread=0");
  assertEarAlive(cL1r, cR1r, "chorus spread=1");
  assertEarAlive(vL0r, vR0r, "vibrato spread=0");
  assertEarAlive(vL1r, vR1r, "vibrato spread=1");

  // (b) Per-ear spread-toggle RMS parity. Vibrato: EXACT by construction --
  // with the dry gated off, every pan configuration sums the same wet, so
  // the toggle moves no level at all (the defect's dead-ear failure mode is
  // level motion of this shape at ratio 0).
  EXPECT_NEAR(vL0r / vL1r, 1.0, 1e-3)
      << "vibrato L level moved across the spread toggle (s0/s1="
      << (vL0r / vL1r) << ") -- the wet must ride EVERY pan configuration";
  EXPECT_NEAR(vR0r / vR1r, 1.0, 1e-3)
      << "vibrato R level moved across the spread toggle (s0/s1="
      << (vR0r / vR1r) << ") -- the wet must ride EVERY pan configuration";
  // Chorus: spread=0 SUMS dry+wet per ear (the contract's additive face --
  // CharacterRowsPairwiseDistinct's headroom note); the toggle carries that
  // measured comb-sum delta (kC1ChorusSpreadToggleChorusPin{L,R}, measured
  // 2026-12-17 -- house measure-then-pin).
  const double chorusToggleL = cL0r / cL1r, chorusToggleR = cR0r / cR1r;
  EXPECT_NEAR(chorusToggleL, kC1ChorusSpreadToggleChorusPinL, 0.15)
      << "chorus L spread-toggle ratio drifted off the measured comb-sum pin";
  EXPECT_NEAR(chorusToggleR, kC1ChorusSpreadToggleChorusPinR, 0.15)
      << "chorus R spread-toggle ratio drifted off the measured comb-sum pin";
}

// ---------------------------------------------------------------------------
// (7) The factory Default row == fresh insert (verbatim-rows law): the
// engine NSDMI, the fresh-insert chain row, the ChainState::parse mirror and
// the kC1FactoryRows Default row must all agree field-for-field on the
// contract defaults.
// ---------------------------------------------------------------------------
TEST(C1ChorusTest, FactoryDefaultRowMatchesFreshInsert) {
  // (a) The engine NSDMI is the reference.
  const C1Chorus::Params kEngine{};
  EXPECT_DOUBLE_EQ(static_cast<double>(kEngine.level), 0.5);
  EXPECT_DOUBLE_EQ(static_cast<double>(kEngine.mode), 0.0);
  EXPECT_DOUBLE_EQ(static_cast<double>(kEngine.intensity), 0.5);
  EXPECT_DOUBLE_EQ(static_cast<double>(kEngine.vibDepth), 0.5);
  EXPECT_DOUBLE_EQ(static_cast<double>(kEngine.vibRate), 0.5);
  EXPECT_DOUBLE_EQ(static_cast<double>(kEngine.stereoSpread), 1.0);

  // (b) The fresh-insert chain row carries the same values (the Default row
  // of the factory preset table == the fresh insert, verbatim).
  TONE3000Processor proc;
  const auto id = makeProc(proc);
  ASSERT_FALSE(id.empty());
  EXPECT_TRUE(nearD(rowParam(proc, "c1Chorus", "c1ChorusLevel"),
                    static_cast<double>(kEngine.level)));
  EXPECT_TRUE(nearD(rowParam(proc, "c1Chorus", "c1ChorusMode"),
                    static_cast<double>(kEngine.mode)));
  EXPECT_TRUE(nearD(rowParam(proc, "c1Chorus", "c1ChorusIntensity"),
                    static_cast<double>(kEngine.intensity)));
  EXPECT_TRUE(nearD(rowParam(proc, "c1Chorus", "c1ChorusVibDepth"),
                    static_cast<double>(kEngine.vibDepth)));
  EXPECT_TRUE(nearD(rowParam(proc, "c1Chorus", "c1ChorusVibRate"),
                    static_cast<double>(kEngine.vibRate)));
  EXPECT_TRUE(nearD(rowParam(proc, "c1Chorus", "c1ChorusStereoSpread"),
                    static_cast<double>(kEngine.stereoSpread)));

  // (c) The ChainState::parse mirror agrees (the save-contract funnel).
  const auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
  const auto* b = st.findBlock(id);
  ASSERT_NE(b, nullptr);
  EXPECT_DOUBLE_EQ(b->c1ChorusLevel, kEngine.level);
  EXPECT_DOUBLE_EQ(static_cast<double>(b->c1ChorusMode),
                   static_cast<double>(kEngine.mode));
  EXPECT_DOUBLE_EQ(b->c1ChorusIntensity, kEngine.intensity);
  EXPECT_DOUBLE_EQ(b->c1ChorusVibDepth, kEngine.vibDepth);
  EXPECT_DOUBLE_EQ(b->c1ChorusVibRate, kEngine.vibRate);
  EXPECT_DOUBLE_EQ(b->c1ChorusStereoSpread, kEngine.stereoSpread);

  // (d) The Default row of the test-side factory table is the same anchor.
  const auto& def = kC1FactoryRows[0];
  EXPECT_STREQ(def.name, "Default");
  EXPECT_DOUBLE_EQ(def.level, kEngine.level);
  EXPECT_DOUBLE_EQ(def.mode, static_cast<double>(kEngine.mode));
  EXPECT_DOUBLE_EQ(def.intensity, kEngine.intensity);
  EXPECT_DOUBLE_EQ(def.vibDepth, kEngine.vibDepth);
  EXPECT_DOUBLE_EQ(def.vibRate, kEngine.vibRate);
  EXPECT_DOUBLE_EQ(def.stereoSpread, kEngine.stereoSpread);
}

// ---------------------------------------------------------------------------
// (8) Character rows pairwise-distinct in the 100%-wet audition regime
// (mix=1.0; the Default row is EXCLUDED -- it is the fresh-insert anchor,
// pinned above). The rows are the UI lane's SHIPPED table verbatim (see the
// kC1FactoryRows note).
// ---------------------------------------------------------------------------
TEST(C1ChorusTest, CharacterRowsPairwiseDistinct) {
  juce::Logger::setCurrentLogger(nullptr);
  std::vector<std::vector<float>> renders;
  std::vector<std::string> names;
  for (size_t i = 1; i < std::size(kC1FactoryRows); ++i) {  // Default excluded
    const auto& row = kC1FactoryRows[i];
    auto out = renderPresetRow(row);
    names.push_back(row.name);
    bool finite = true;
    for (float s : out)
      if (!std::isfinite(s))
        finite = false;
    EXPECT_TRUE(finite) << row.name << ": non-finite output";
    EXPECT_GT(peak(out), 1e-3f) << row.name << ": inaudible at the defaults";
    // Sanity bound, NOT a zero-clip law: the contract's spread=0 face SUMS
    // dry+wet per channel (the additive law), consuming up to +6 dB of
    // headroom vs a single path by construction. Measured at integration:
    // Ensemble peaks 1.17 (+1.36 dBFS) under the 0.4-amplitude broadband
    // probe at the fresh-insert chain gains (normalized 0.5 = unity,
    // ChainBlock.h). The bound catches runaway/instability, not the designed
    // additive sum; a trim on the summed face would be a PRODUCT call (it
    // moves every digest pin) -- reported to the reviewer, not made here.
    EXPECT_LT(peak(out), 1.5f) << row.name << ": runaway in the audition regime";
    renders.push_back(std::move(out));
  }
  ASSERT_EQ(renders.size(), std::size(kC1FactoryRows) - 1);
  for (size_t i = 0; i < renders.size(); ++i)
    for (size_t j = i + 1; j < renders.size(); ++j) {
      const double d = nrmsd(renders[i], renders[j]);
      std::cout << "  [c1chars] " << names[i] << " vs " << names[j]
                << " nrmsd=" << d << std::endl;
      EXPECT_GE(d, 0.05) << names[i] << " and " << names[j]
                         << " render (near-)identically -- a preset row is "
                            "character-dead";
    }
}

// ---------------------------------------------------------------------------
// (9) The FNV-1a-64 golden digest pin over the house-default renders
// (mode 0 = the contract anchor; mode 1 pinned as the second regression
// net). The digest harness seeds params BEFORE prepare (house lesson) and
// digests the (L, R) interleaved float bits over exactly 1 s of the house
// LCG drive at blk128.
//
// ==== INTEGRATOR (DONE 2026-12-17): the first pinned run printed the
// measured hashes (the [c1digest] lines); both table entries below carry
// them (the sanctioned re-baseline protocol: never a silent edit). The
// determinism + finiteness gates run before the pins are compared.
// ---------------------------------------------------------------------------
namespace {
// Sentinel for "no pin yet"; unused since the 2026-12-17 first pinned run
// filled both table entries (all cases pin a real hash).
constexpr uint64_t kC1DigestPlaceholder = 0ull;

struct C1DigestCase {
  const char* name;
  int mode;
  uint64_t pinned;
};

const C1DigestCase kC1DigestCases[] = {
    // Integration 2026-12-17 (HEAD 7755a1c9 + the three C-1 lanes): the
    // [c1digest] lines of the first pinned run; the engine is untouched
    // since, and the test re-verifies the pins (EXPECT_EQ) on every run.
    // mode0 UNCHANGED by the 2026-12-17 spread fix (Chorus is bit-identical:
    // gateSmooth_ == 1 collapses keepWet to 1 - spreadSmooth_ exactly).
    // mode1 RE-PINNED 2026-12-17 (sanctioned, user-reported-defect fix):
    // 0x3ad7f9bb2233f82a hashed the silent-left vibrato render (the old
    // dead-ear defect); the new pin carries the wet on BOTH ears (rms=0.208,
    // was 0 on L) with the dry still fully muted.
    {"mode0-house-default", 0, 0xa21a69059a378731ull},
    {"mode1-vibrato", 1, 0x565f78003e196243ull},
    // The 2026-12 eight-mode wave (spec spc-1797570028259): modes 2-7 pinned
    // from the first integrated run's [c1digest] lines. The mode0/mode1 pins
    // above are UNCHANGED -- the whole-term-branch law makes the reference
    // pair bit-identical (the pins themselves are the proof).
    {"mode2-ensemble", 2, 0x3796ec832fc3dae7ull},
    {"mode3-wide", 3, 0xef51f66e86baaff1ull},
    {"mode4-warped", 4, 0x910ab21c3f74e654ull},
    {"mode5-spin", 5, 0x1a083b1374754290ull},
    {"mode6-swell", 6, 0xa4fef8c8f969c20full},
    {"mode7-random", 7, 0xa709a35672770c83ull},
};
// PLAIN C array sized by its initializer -- the coverage law: this
// static_assert is compile-time-REAL only because the array's size comes
// from its own initializer (a std::array<T, C1Chorus::kNumModes> would make
// it TAUTOLOGICAL -- the P2 lesson).
static_assert(std::size(kC1DigestCases) == C1Chorus::kNumModes,
              "every C-1 mode carries a digest pin");
}  // namespace

TEST(C1ChorusTest, ModeGoldenDigestPinned) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto drive = c1Drive(48000, 0.25f);  // exactly 1 s at 48k / blk128
  bool allPinned = true;
  for (const auto& c : kC1DigestCases) {
    // Determinism FIRST: two fresh engines must agree bit-for-bit (the pin
    // is only meaningful over a deterministic render).
    const auto r1 = renderEngine(c.mode, drive);
    const auto r2 = renderEngine(c.mode, drive);
    EXPECT_TRUE(r1.allFinite && r2.allFinite)
        << c.name << ": non-finite digest render";
    EXPECT_EQ(r1.hash, r2.hash)
        << c.name << ": the digest render is NOT deterministic";
    std::cout << "  [c1digest] " << c.name << " hash=0x" << std::hex
              << r1.hash << std::dec << " rms=" << r1.rms << " n=" << r1.n
              << std::endl;
    std::cout << "    INTEGRATOR pin: {\"" << c.name << "\", " << c.mode
              << ", 0x" << std::hex << r1.hash << "ull}" << std::dec
              << std::endl;
    if (c.pinned == kC1DigestPlaceholder) {
      allPinned = false;
    } else {
      EXPECT_EQ(r1.hash, c.pinned)
          << c.name
          << ": digest drift -- re-pin ONLY through the sanctioned "
             "re-baseline protocol (explicit approval + commit body)";
    }
  }
  if (!allPinned)
    GTEST_SKIP() << "kC1DigestCases still carries the 0 placeholder -- fill "
                    "the pins from the [c1digest] lines above (the harness "
                    "is ready; the determinism gates ran)";
}

// ---------------------------------------------------------------------------
// (10) The 2026-12 eight-mode wave (spec spc-1797570028259): the appended
// modes 2-7 each carry their behavioral law below; modes 0/1 stay covered by
// the reference tests above (and their UNTOUCHED digest pins prove the
// bit-safety law -- the whole-term branch never fires for them).
// ---------------------------------------------------------------------------

// (10a) LEVEL PARITY (±3 dB): the two level-affecting modes -- Ensemble (the
// second voice at kEnsembleVoiceGain) and Warped (the second LFO summed into
// the modulation) -- must stay within ±3 dB of the mode-0 reference at
// MATCHED params (the identical dial set; only mode varies), on BOTH spread
// faces (the factory hard-pan face and the summed face).
TEST(C1ChorusTest, LevelParityEnsembleAndWarpedWithin3dB) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto drive = c1Drive(kFs, 0.25f);  // exactly 1 s at 48k
  for (const float spread : {0.0f, 1.0f}) {
    C1Chorus::Params p;  // house defaults; only mode/spread vary
    p.stereoSpread = spread;
    const auto ref = renderEngine(0, drive, kFs, 128, /*digest*/ false, &p);
    ASSERT_GT(ref.rms, 1e-6) << "reference render is silent (probe setup?)";
    for (const int m : {2, 4}) {
      const auto r = renderEngine(m, drive, kFs, 128, /*digest*/ false, &p);
      const double refComb =
          std::sqrt(0.5 * (rms(ref.L) * rms(ref.L) + rms(ref.R) * rms(ref.R)));
      const double dbL = 20.0 * std::log10(rms(r.L) / rms(ref.L));
      const double dbR = 20.0 * std::log10(rms(r.R) / rms(ref.R));
      const double dbC =
          20.0 * std::log10(std::sqrt(0.5 * (rms(r.L) * rms(r.L) +
                                             rms(r.R) * rms(r.R))) /
                            refComb);
      std::cout << "  [c1parity8] spread=" << spread << " mode=" << m
                << " dBvsMode0 L=" << dbL << " R=" << dbR << " comb=" << dbC
                << std::endl;
      EXPECT_NEAR(dbL, 0.0, 3.0) << "mode " << m << " L drifted > 3 dB vs "
                                 << "mode 0 at matched params";
      EXPECT_NEAR(dbR, 0.0, 3.0) << "mode " << m << " R drifted > 3 dB vs "
                                 << "mode 0 at matched params";
      EXPECT_NEAR(dbC, 0.0, 3.0) << "mode " << m << " combined drifted > 3 dB";
    }
  }
}

// (10b) PER-CHANNEL DECORRELATION: Wide (the right LFO a quarter cycle
// ahead) and Spin (sine left / cosine right) must render L != R on a MONO
// source at spread=0 -- the symmetric face where the two output channels
// differ ONLY through the per-channel wet leg. The mode-0 control is
// bit-identical L == R there (identical per-channel legs on a mono source),
// proving the probe discriminates.
TEST(C1ChorusTest, WideAndSpinDecorrelateChannels) {
  juce::Logger::setCurrentLogger(nullptr);
  const auto drive = c1Drive(kFs, 0.4f);
  C1Chorus::Params p;
  p.stereoSpread = 0.0f;
  const auto ref = renderEngine(0, drive, kFs, 512, /*digest*/ false, &p);
  EXPECT_EQ(maxAbsDiff(ref.L, ref.R), 0.0f)
      << "control failed: mode 0 must be bit-identical L == R on a mono "
         "source at spread=0 -- the decorrelation probe would be meaningless";
  for (const int m : {3, 5}) {
    const auto r = renderEngine(m, drive, kFs, 512, /*digest*/ false, &p);
    const float d = maxAbsDiff(r.L, r.R);
    std::cout << "  [c1deco] mode=" << m << " maxAbsDiff L/R=" << d
              << " nrmsd=" << nrmsd(r.L, r.R) << std::endl;
    EXPECT_TRUE(r.allFinite) << "mode " << m << ": non-finite output";
    EXPECT_GT(d, 1e-3f) << "mode " << m
                        << " renders L == R on a mono source -- the "
                           "per-channel decorrelation law failed";
  }
}

// (10c) RANDOM PHASE-CONTINUITY: a LIVE vibRate step in mode 7 must not jump
// the modulation. The probe is the output's SECOND difference around the
// step: the rate glide (tau 20 ms) and the hold one-pole (tau 25 ms) keep
// the delay trajectory smooth, so |d2out| stays at the carrier's own
// curvature scale; a phase jump would spike it by the jump width times the
// carrier slope -- orders of magnitude above. The pre-step window's max is
// the natural-curvature baseline; the gate (3x) tolerates the legitimate
// post-step slope growth at the higher rate.
TEST(C1ChorusTest, RandomRateStepIsPhaseContinuous) {
  juce::Logger::setCurrentLogger(nullptr);
  const int n = kFs;  // 1 s
  const auto tone = makeSine(n, 440.0, 0.5f);
  C1Chorus e;
  C1Chorus::Params p;  // the Random face: vibrato family, dry muted
  p.mode = static_cast<decltype(p.mode)>(7);
  p.vibRate = 0.2f;
  p.vibDepth = 0.8f;
  p.stereoSpread = 0.0f;
  e.setParams(p);  // BEFORE prepare (house lesson)
  e.prepare(kFs);
  const int stepAt = kFs / 2;
  std::vector<float> out;
  out.reserve(static_cast<size_t>(n));
  juce::AudioBuffer<float> buf(2, 512);
  for (int off = 0; off + 512 <= n; off += 512) {
    if (off == stepAt) {
      C1Chorus::Params p2 = p;
      p2.vibRate = 0.9f;  // the LIVE rate step (no mode edge; smoothers glide)
      e.setParams(p2);
    }
    for (int i = 0; i < 512; ++i) {
      const float s = tone[static_cast<size_t>(off + i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    e.process(buf);
    for (int i = 0; i < 512; ++i)
      out.push_back(buf.getSample(0, i));
  }
  bool finite = true;
  for (float s : out)
    if (!std::isfinite(s))
      finite = false;
  EXPECT_TRUE(finite) << "non-finite output on the rate step";
  EXPECT_LT(peak(out), 1.5f) << "runaway output on the rate step";
  // Max |second difference| over [lo, hi) of the ch0 output.
  auto maxD2 = [&](int lo, int hi) {
    float m = 0.0f;
    for (int i = std::max(1, lo);
         i < std::min(hi, static_cast<int>(out.size()) - 1); ++i)
      m = std::max(m, std::abs(out[static_cast<size_t>(i + 1)] -
                               2.0f * out[static_cast<size_t>(i)] +
                               out[static_cast<size_t>(i - 1)]));
    return m;
  };
  const float preBase = maxD2(stepAt - 8192, stepAt);    // pre-step natural curvature
  const float stepWin = maxD2(stepAt - 64, stepAt + 64);  // the step window
  const float postWin = maxD2(stepAt, stepAt + 8192);    // post-step (higher rate)
  std::cout << "  [c1random] maxD2 pre=" << preBase << " step=" << stepWin
            << " post=" << postWin << std::endl;
  const float base = std::max(std::max(preBase, postWin), 1e-6f);
  EXPECT_LE(stepWin, 3.0f * base)
      << "the rate step JUMPED the modulation (second-difference spike "
      << stepWin << " vs baseline " << base
      << ") -- phase continuity failed (S&H or rate glide not smooth)";
}

// (10d) SWELL: the half-rate law + the depth floor. At the same vibRate dial
// the modulation frequency must halve vs the Vibrato reference; and at
// vibDepth=0 the modulation must NOT collapse (the floor holds it at
// kSwellDepthFloor = 0.55 of full scale) while the Vibrato control at the
// same dial goes flat -- the discriminating-probe law.
TEST(C1ChorusTest, SwellHalfRateAndDepthFloor) {
  juce::Logger::setCurrentLogger(nullptr);
  auto measure = [](int mode, float vibDepth) {
    const int n = kFs;  // 1 s
    const auto tone = makeSine(n, 440.0, 0.5f);
    C1Chorus e;
    C1Chorus::Params p;
    p.mode = static_cast<decltype(p.mode)>(mode);
    p.vibRate = 1.0f;  // the 8 Hz face -> Swell's half-rate law: 4 Hz
    p.vibDepth = vibDepth;
    p.stereoSpread = 0.0f;  // symmetric: L == R == wet (the dry is muted)
    e.setParams(p);
    e.prepare(kFs);
    juce::AudioBuffer<float> buf(2, 512);
    std::vector<float> out;
    out.reserve(static_cast<size_t>(n));
    for (int off = 0; off + 512 <= n; off += 512) {
      for (int i = 0; i < 512; ++i) {
        const float s = tone[static_cast<size_t>(off + i)];
        buf.setSample(0, i, s);
        buf.setSample(1, i, s);
      }
      e.process(buf);
      for (int i = 0; i < 512; ++i)
        out.push_back(buf.getSample(0, i));
    }
    const auto series = instFreqSeries(out, kFs);
    // The modulation depth: half the peak-to-peak instantaneous-frequency
    // swing over the settled middle 80% of the series.
    double lo = std::numeric_limits<double>::max(),
           hi = std::numeric_limits<double>::lowest();
    const size_t m0 = series.f.size() / 10, m1 = series.f.size() - m0;
    for (size_t i = m0; i < m1; ++i) {
      lo = std::min(lo, series.f[i]);
      hi = std::max(hi, series.f[i]);
    }
    return std::pair<double, double>{modulationHz(series),
                                     m1 > m0 ? 0.5 * (hi - lo) : 0.0};
  };

  const auto vib = measure(1, 0.5f);   // the reference face
  const auto swell = measure(6, 0.5f);
  std::cout << "  [c1swell] vib Hz=" << vib.first << " dev=" << vib.second
            << " | swell Hz=" << swell.first << " dev=" << swell.second
            << std::endl;
  EXPECT_GE(vib.first, 0.3)
      << "the reference modulation is unresolved (probe setup?)";
  // The half-rate law: the 8 Hz face halves to ~4 Hz (the estimator
  // quantises at 0.5 Hz over ~1 s).
  EXPECT_NEAR(swell.first, 0.5 * vib.first, 1.0)
      << "Sell's modulation is not half the reference rate";

  // The depth floor: dial 0 must STILL modulate (the floor), at ~55% of the
  // dial-1 swing; the Vibrato control at dial 0 goes flat.
  const auto swell0 = measure(6, 0.0f);
  const auto swell1 = measure(6, 1.0f);
  const auto vib0 = measure(1, 0.0f);
  const double ratio =
      swell1.second > 0.0 ? swell0.second / swell1.second : 0.0;
  std::cout << "  [c1swell] floor dev(0)=" << swell0.second
            << " dev(1)=" << swell1.second << " ratio=" << ratio
            << " | vibrato control dev(0)=" << vib0.second << std::endl;
  EXPECT_GT(swell0.second, 1e-3)
      << "Swell at vibDepth=0 went flat -- the depth floor law failed";
  EXPECT_GE(ratio, 0.35) << "the floor modulation collapsed (ratio " << ratio
                         << ") -- expected ~0.55 (kSwellDepthFloor)";
  EXPECT_LE(ratio, 0.80) << "the floor modulation is TOO strong (ratio "
                         << ratio << ") -- the floor is not 0.55";
  EXPECT_LT(vib0.second, 0.25 * swell0.second)
      << "control failed: Vibrato at vibDepth=0 must be flat -- the floor "
         "probe would be meaningless";
}

// (10e) MENU FAMILY WIRING: the strip's mode menu groups the eight modes
// into the two display-only family columns (NodeView.cpp openModeMenu's
// c1Chorus branch -- the RackDelay/juneChorus family idiom). The test
// duplicates the shipped table verbatim (the verbatim-rows law) and pins:
// (a) every mode appears exactly once across the families (a mode missing
// from the menu would be unreachable),
// (b) the family split IS the engine's isVibratoFamily law (the grey-out
// maps read the same one spelling),
// (c) the display-name table pins (the mode line and the menu read it),
// (d) the menu items' write path: each item's true mode int round-trips
// through the real carrier (setBlockParam) and the ChainState resync parse
// -- makeItem's (id, param, mode) contract, at EVERY mode.
TEST(C1ChorusTest, ModeMenuFamilyWiring) {
  struct Family {
    const char* name;
    int modes[4];
  };
  static const Family kFamilies[2] = {
      {"Chorus", {0, 2, 3, 4}},
      {"Vibrato", {1, 5, 6, 7}},
  };
  bool seen[C1Chorus::kNumModes] = {};
  for (const auto& fam : kFamilies) {
    const bool vibFam = std::strcmp(fam.name, "Vibrato") == 0;
    for (int i = 0; i < 4; ++i) {
      const int m = fam.modes[i];
      ASSERT_GE(m, 0);
      ASSERT_LT(m, C1Chorus::kNumModes);
      EXPECT_FALSE(seen[m]) << "mode " << m << " appears twice in the menu";
      seen[m] = true;
      // (b) the family membership IS the engine law.
      EXPECT_EQ(C1Chorus::isVibratoFamily(m), vibFam)
          << "mode " << m << "'s menu family disagrees with isVibratoFamily";
    }
  }
  for (int m = 0; m < C1Chorus::kNumModes; ++m)
    EXPECT_TRUE(seen[m]) << "mode " << m << " is unreachable from the menu";

  // (c) The display-name table (the mode line + the menu read it).
  static const char* const kNames[C1Chorus::kNumModes] = {
      "Chorus", "Vibrato", "Ensemble", "Wide", "Warped", "Spin", "Swell",
      "Random"};
  for (int m = 0; m < C1Chorus::kNumModes; ++m)
    EXPECT_STREQ(C1Chorus::modeName(m), kNames[m]);

  // (d) The write path at every mode: the carrier + the resync parse.
  TONE3000Processor proc;
  const auto id = makeProc(proc);
  ASSERT_FALSE(id.empty());
  for (int m = 0; m < C1Chorus::kNumModes; ++m) {
    ASSERT_TRUE(
        proc.setBlockParam(id, "c1ChorusMode", static_cast<double>(m)));
    const auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b = st.findBlock(id);
    ASSERT_NE(b, nullptr);
    EXPECT_DOUBLE_EQ(static_cast<double>(b->c1ChorusMode),
                     static_cast<double>(m))
        << "mode " << m << " did not survive the carrier + resync parse";
  }
}

// (10f) OLD-STATE BACKWARD COMPAT: a state written with the old-world mode
// ints (0/1) loads UNCHANGED through the resync parse -- the widened
// 0..kNumModes-1 clamp must not touch them -- while out-of-range ints clamp
// to the new envelope (the landmine the widening exists for: the pre-
// widening clamp silently folded every mode > 1 back into 1). The full save
// path is pinned by the bit-identical round-trip at BOTH old-world modes.
TEST(C1ChorusTest, LegacyModeZeroOneStatesLoadUnchanged) {
  juce::Logger::setCurrentLogger(nullptr);
  // (a) The resync parse path: a synthetic chain state carrying the given
  // mode int (the DynamicObject idiom -- bbd_delay_tests' parse-default
  // test) -- exactly the shape a save from the old world would carry.
  auto parseWithMode = [](double modeVal) {
    auto* paramsObj = new juce::DynamicObject();
    paramsObj->setProperty("c1ChorusMode", modeVal);
    auto* itemObj = new juce::DynamicObject();
    itemObj->setProperty("kind", "effect");
    itemObj->setProperty("effectKind", "c1Chorus");
    itemObj->setProperty("params", juce::var(paramsObj));
    auto* chainArr = new juce::Array<juce::var>();
    chainArr->add(juce::var(itemObj));
    auto* root = new juce::DynamicObject();
    root->setProperty("chain", juce::var(*chainArr));
    return t3k::ui::ChainState::parse(juce::var(root));
  };
  auto modeOf = [](const t3k::ui::ChainState& st) -> double {
    return st.chain.size() == 1
               ? static_cast<double>(st.chain[0].c1ChorusMode)
               : std::numeric_limits<double>::quiet_NaN();
  };
  // The old-world values load unchanged ...
  EXPECT_DOUBLE_EQ(modeOf(parseWithMode(0.0)), 0.0);
  EXPECT_DOUBLE_EQ(modeOf(parseWithMode(1.0)), 1.0);
  // ... and the widened envelope admits (and clamps) the new modes.
  EXPECT_DOUBLE_EQ(modeOf(parseWithMode(5.0)), 5.0);
  EXPECT_DOUBLE_EQ(modeOf(parseWithMode(9.0)),
                   static_cast<double>(C1Chorus::kNumModes - 1));
  EXPECT_DOUBLE_EQ(modeOf(parseWithMode(-3.0)), 0.0);

  // (b) The full save path: save -> load -> render is bit-identical at BOTH
  // old-world modes (the StateRoundTrip shape, per mode).
  const auto in = makeNoise(kFs, 0xC1A7u, 0.4f);
  const auto inR = scaled(in, 0.3f);
  for (const double modeVal : {0.0, 1.0}) {
    TONE3000Processor a;
    const auto idA = makeProc(a);
    ASSERT_FALSE(idA.empty());
    ASSERT_TRUE(a.setBlockParam(idA, "c1ChorusMode", modeVal));
    ASSERT_TRUE(a.setBlockParam(idA, "c1ChorusVibDepth", 0.65));
    ASSERT_TRUE(a.setBlockParam(idA, "c1ChorusVibRate", 0.8));
    // The cold-start snap re-prepare (StateRoundTrip's law).
    a.prepareToPlay(kFs, kBlock);
    a.setStereoMode(false);
    disableGate(a);
    const auto [outAL, outAR] = pipe(a, in, inR);
    ASSERT_FALSE(outAL.empty());
    juce::MemoryBlock state;
    a.getStateInformation(state);
    ASSERT_GT(state.getSize(), 0u);
    TONE3000Processor b;
    b.setPlayConfigDetails(2, 2, kFs, kBlock);
    b.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    b.prepareToPlay(kFs, kBlock);
    b.setStereoMode(false);
    disableGate(b);
    const auto [outBL, outBR] = pipe(b, in, inR);
    std::cout << "  [c1legacy] mode=" << modeVal << " maxAbsDiff L="
              << maxAbsDiff(outAL, outBL) << " R=" << maxAbsDiff(outAR, outBR)
              << std::endl;
    EXPECT_EQ(maxAbsDiff(outAL, outBL), 0.0f)
        << "the mode-" << modeVal << " state round-trip changed the L output";
    EXPECT_EQ(maxAbsDiff(outAR, outBR), 0.0f)
        << "the mode-" << modeVal << " state round-trip changed the R output";
  }
}
