// studio_reverb_nonlin_decay_tests.cpp — the NonLinBurst Decay-knob degeneracy
// regression (owner ruling "fix it", 2026-12-16, campaign report).
//
// The defect: StudioReverb::setParams overwrote the installed factory row's
// Decay with the absolute knob value, and NonLinBurstEngine::kneeForDecaySeconds
// clamped every setting from kMaxDecaySeconds (2.5 s) up onto kMaxKneeMs
// (2316.84 ms). Every Decay knob position above the clamp point (host ~0.36
// Lush / ~0.52 Normal) therefore played the SAME max burst — a dead zone over
// most of the knob's travel — and the four factory rows' deliberately distinct
// burst lengths (0.27/0.29/0.36/0.46 s, PresetCalibration.hpp) were unreachable
// at defaults: voices 20/21 rendered BIT-IDENTICALLY (both pinned at
// 0x4baec7d7708667af in studio_reverb_digest_pin_tests.cpp before the fix).
//
// The fix: the wrapper row-anchors the knob (NonLinBurstEngine::
// decaySecondsForKnob — noon = the row's burst, the ends the engine's honoured
// kMinKneeMs..kMaxDecaySeconds range). These tests pin the three symptoms'
// absence through the PUBLIC wrapper path only (engineParam + renders +
// kneeForDecaySeconds), so they compile against AND fail on the pre-fix code:
//
//   1. DecayKnobTravelIsMonotonicWithoutDeadZone — the knob->knee curve is
//      strictly increasing over 41 positions (the old curve plateaued on
//      kMaxKneeMs for the top ~48 % of the Normal-space travel), and the tap
//      count (cost ∝ numTaps) has no plateau covering more than a trivial
//      epsilon of the travel, with knob 1.0 landing exactly on the old clamped
//      worst case (the CPU ceiling is preserved, not raised).
//   2. Voices20To23RenderDistinctlyAtDefaults — the four voices render with
//      four distinct digests at default knobs (old: 20 == 21 bit-identically),
//      every sample finite, and each voice's noon Decay parameter is its own
//      factory row's decay (old: 2.286 s for all four in Normal space).

#include "StudioReverb.h"
#include "PresetCalibration.hpp"  // srverb::factoryVoices
#include "dsp/NonLinBurstEngine.h"

#include <gtest/gtest.h>

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

constexpr double kFs = 48000.0;
constexpr int kBlock = 128;

// The four burst voices' modes (Nonlinear Small/Medium/Large/Huge).
const int kModes[4] = { 20, 21, 22, 23 };

// 41 knob positions across the full travel (step 1/40).
constexpr int kPositions = 41;

float knobAt (int i) { return static_cast<float> (i) / (kPositions - 1); }

// The engine param the wrapper stores for a voice at one Decay knob position
// (the public engineParam probe: the exact plain float the knob->engine range
// math produced), and the knee it feeds the burst engine through the engine's
// own public law.
struct CurveSample {
  float decay;
  float knee;
};

CurveSample sampleCurve (int mode, std::vector<CurveSample>& out) {
  StudioReverb e;
  e.prepare (kFs);
  out.clear ();
  for (int i = 0; i < kPositions; ++i) {
    StudioReverb::Params q;  // house defaults (space = Normal, decay = 0.5)
    q.mode = mode;
    q.decay = knobAt (i);
    e.setParams (q);
    const float decay = e.engineParam (srverb::Decay);
    out.push_back ({ decay, srverb::NonLinBurstEngine::kneeForDecaySeconds (decay) });
  }
  return out.back ();
}

// The tap count (the cost axis: NonLinBurst is 85 % sumTaps, cost ∝ numTaps)
// the engine reaches for each sampled knee, through the engine's public
// setKnee/process/tapCount API. A FRESH engine per position: setKnee is applied
// exactly once the request repeats (the settle rule), but a moving knee's tap
// rebuild waits out the 20 ms crossfade, so a reused engine would report the
// PREVIOUS position's counts for most positions.
std::vector<int> sampleTaps (const std::vector<CurveSample>& curve) {
  std::vector<float> zeros (static_cast<size_t> (kBlock), 0.0f);
  std::vector<int> taps;
  taps.reserve (curve.size ());
  for (const CurveSample& s : curve) {
    srverb::NonLinBurstEngine eng;
    eng.prepare (kFs, kBlock);
    eng.setKnee (s.knee);
    eng.setKnee (s.knee);
    eng.process (zeros.data (), zeros.data (), zeros.data (), zeros.data (), kBlock);
    taps.push_back (eng.tapCount (0));
  }
  return taps;
}

// House digest (the studio_reverb_digest_pin_tests.cpp pattern): FNV-1a 64 over
// the raw float bits, deterministic LCG band-noise drive, block-128 feeds.
uint64_t fnvFloat (uint64_t h, float f) {
  uint32_t bits = 0;
  std::memcpy (&bits, &f, sizeof (bits));
  for (int b = 0; b < 4; ++b) {
    h ^= static_cast<uint8_t> (bits >> (8 * b));
    h *= 1099511628211ull;
  }
  return h;
}

}  // namespace

TEST (StudioReverbNonLinDecayKnob, DecayKnobTravelIsMonotonicWithoutDeadZone) {
  for (int mode : kModes) {
    const FactoryPreset& row = srverb::factoryVoices ()[static_cast<size_t> (mode)];
    ASSERT_EQ (row.algorithm, srverb::kNonLinAlgorithm) << "mode " << mode;

    std::vector<CurveSample> curve;
    const CurveSample top = sampleCurve (mode, curve);

    // Noon is the factory row's own burst (the row distinctions become live).
    EXPECT_NEAR (curve[kPositions / 2].decay, row.decay, 1e-3f)
        << mode << ": knob noon must play the factory row's decay";
    // The ends are the engine's honoured range: the shortest knee it renders
    // and the longest (the old clamped worst case — the CPU ceiling, unchanged).
    EXPECT_NEAR (curve.front ().knee, srverb::NonLinBurstEngine::kMinKneeMs, 0.05f)
        << mode << ": knob 0 must land on the shortest honoured knee";
    EXPECT_NEAR (curve.back ().decay, srverb::NonLinBurstEngine::kMaxDecaySeconds, 1e-3f)
        << mode << ": knob 1 must land on the engine's longest honoured Decay";
    EXPECT_EQ (top.knee, srverb::NonLinBurstEngine::kMaxKneeMs)
        << mode << ": knob 1 must land exactly on the old clamped worst case";
    EXPECT_EQ (top.knee, srverb::NonLinBurstEngine::kneeForDecaySeconds (30.0f))
        << mode << ": the CPU ceiling (old clamp of ANY Decay >= 2.5 s) is unchanged";

    // (a) Strictly increasing decay AND knee over the whole travel: no clamp
    // plateau anywhere (the pre-fix curve was flat on kMaxKneeMs from host
    // ~0.52 (Normal) / ~0.36 (Lush) to the top).
    for (int i = 1; i < kPositions; ++i) {
      EXPECT_GT (curve[static_cast<size_t> (i)].decay, curve[static_cast<size_t> (i) - 1].decay)
          << mode << ": decay flat between knob " << knobAt (i - 1) << " and " << knobAt (i);
      EXPECT_GT (curve[static_cast<size_t> (i)].knee, curve[static_cast<size_t> (i) - 1].knee)
          << mode << ": knee flat between knob " << knobAt (i - 1) << " and " << knobAt (i);
    }

    // numTaps: non-decreasing, and no run of equal counts covering more than
    // 10 % of the travel (quantisation of the tap grid is bounded; a dead
    // zone is not) — and at least 20 distinct counts across the sweep.
    const std::vector<int> taps = sampleTaps (curve);
    int run = 1, worstRun = 1, distinct = 1;
    for (int i = 1; i < kPositions; ++i) {
      EXPECT_GE (taps[static_cast<size_t> (i)], taps[static_cast<size_t> (i) - 1])
          << mode << ": numTaps fell between knob " << knobAt (i - 1) << " and " << knobAt (i);
      if (taps[static_cast<size_t> (i)] == taps[static_cast<size_t> (i) - 1]) {
        if (++run > worstRun) worstRun = run;
      } else {
        run = 1;
        ++distinct;
      }
    }
    EXPECT_LE (worstRun, static_cast<int> (0.10f * kPositions) + 1)
        << mode << ": a run of " << worstRun << " knob positions shares one tap count";
    EXPECT_GE (distinct, 20) << mode << ": only " << distinct << " distinct tap counts";
    std::cout << "  [nonlin-decay] mode " << mode << " (" << row.name << "): taps "
              << taps.front () << " .. " << taps.back () << ", distinct " << distinct
              << ", worstRun " << worstRun << std::endl;
  }
}

TEST (StudioReverbNonLinDecayKnob, Voices20To23RenderDistinctlyAtDefaults) {
  // The house pin-render shape: 2 s of LCG band noise per channel, block-128
  // feeds at 48 kHz, FNV-1a over the float bits (defaults = the Params NSDMI
  // face with only `mode` varying, Normal space).
  const int driveLen = static_cast<int> (2.0 * kFs + 0.5);
  std::vector<float> drive (static_cast<size_t> (driveLen) * 2, 0.0f);
  for (int c = 0; c < 2; ++c) {
    unsigned x = 0x1234567u + 0x9E3779B9u * static_cast<unsigned> (c);
    float* p = drive.data () + static_cast<size_t> (c) * driveLen;
    for (int i = 0; i < driveLen; ++i) {
      x = x * 1103515245u + 12345u;
      p[i] = (((float) ((x >> 9) & 0xffff) / 32768.0f) - 1.0f) * 0.1f;
    }
  }

  uint64_t hashes[4] = { 0, 0, 0, 0 };
  for (int v = 0; v < 4; ++v) {
    const int mode = kModes[v];
    StudioReverb fx;
    fx.prepare (kFs);
    StudioReverb::Params p;  // defaults; only mode varies
    p.mode = mode;
    fx.setParams (p);

    // Noon is the row's own decay through the real parameter path (pre-fix:
    // 2.286 s — the Normal-space absolute knob — for all four voices).
    EXPECT_NEAR (fx.engineParam (srverb::Decay),
                 srverb::factoryVoices ()[static_cast<size_t> (mode)].decay, 1e-3f)
        << "mode " << mode << ": default Decay must be the factory row's";

    juce::AudioBuffer<float> blk (2, kBlock);
    uint64_t h = 1469598103934665603ull;
    double sumSq = 0.0;
    bool allFinite = true;
    for (int pos = 0; pos < driveLen; pos += kBlock) {
      const int n = std::min (kBlock, driveLen - pos);
      for (int c = 0; c < 2; ++c)
        std::memcpy (blk.getWritePointer (c),
                     drive.data () + static_cast<size_t> (c) * driveLen + pos,
                     sizeof (float) * static_cast<size_t> (n));
      fx.process (blk);
      for (int i = 0; i < n; ++i) {
        const float a = blk.getSample (0, i);
        const float b = blk.getSample (1, i);
        if (! std::isfinite (a) || ! std::isfinite (b)) allFinite = false;
        sumSq += static_cast<double> (a) * a + static_cast<double> (b) * b;
        h = fnvFloat (h, a);
        h = fnvFloat (h, b);
      }
    }
    hashes[v] = h;
    EXPECT_TRUE (allFinite) << "non-finite output in mode " << mode;
    EXPECT_GT (std::sqrt (sumSq / (2.0 * driveLen)), 1e-6) << "mode " << mode << " rendered silence";
    std::cout << "  [nonlin-decay] mode " << mode << " ("
              << srverb::factoryVoices ()[static_cast<size_t> (mode)].name
              << ") default hash=0x" << std::hex << h << std::dec << std::endl;
  }
  // All four render distinctly (pre-fix: 20 == 21 bit-identically, and 22/23
  // differed only via gainTrim — the burst itself was the same clamped max).
  for (int a = 0; a < 4; ++a)
    for (int b = a + 1; b < 4; ++b)
      EXPECT_NE (hashes[a], hashes[b])
          << "modes " << kModes[a] << "/" << kModes[b] << " render identically at defaults";
}