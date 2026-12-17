// studio_reverb_digest_pin_tests.cpp — PIN-FIRST render-digest pins for all
// 25 StudioReverb voices.
//
// Why these pins exist (re-record protocol, binding law 1): the
// StudioReverb CPU-optimization campaign (WAVE 0 of the series that follows
// the 2026-12-15/16 RackReverb + BudgetConvolver CPU series) may only touch
// StudioReverb engine code through the pin-first -> re-record protocol: the
// hashes below were recorded on the UNMODIFIED engine (pre-change, at the
// pin-first commit of WAVE 0), and a later engine commit is PROVEN
// digest-neutral when every row is unchanged, or re-recorded through the
// sanctioned protocol with the old->new table + measured max-rel-delta +
// isolation statement in the test comment and commit body (the exact law
// conv_digest_pin_tests.cpp / rack_reverb_tests.cpp FreezeDefaultOffBitIdentity
// established).
//
// House digest pattern (rack_reverb_tests.cpp FreezeDefaultOffBitIdentity +
// conv_digest_pin_tests.cpp): FNV-1a 64-bit over the raw float bits of every
// rendered sample, plus rms and last-sample echoes. Deterministic LCG drive
// (conv_digest_pin makeDrive shape: xorshift-seeded LCG band noise, 0.1
// amplitude, one stream per channel), block-128 feeds at 48 kHz, 2 s drive.
//
// Determinism attestation (the setDitherSeed question, answered for THIS
// effect): StudioReverb has NO noise/dither parameter and NO setDitherSeed
// seam — grep-verified: the whole studioreverb tree contains no
// juce::Random / random_device / std::mt19937 / dither RNG. Every internal
// generator is fixed-seed: DspUtils::RandomWalkLFO (xorshift32, default seed
// 0xC0FFEE), FDNReverb LFOs (kFixedBaseSeed 0x5A3C9E71 + i*1847),
// SectionReverbEngine (LCG rng_ = 1u, reseeded on reset), VelvetTail
// (fixed field seeds). The ONE piece of process-shared state is the FDN
// Householder ctor counter (FDNReverb.cpp kHouseholderSeedCounter, a static
// atomic incremented per construction) — empirically verified NOT to reach
// any voice's render (FreshInstanceStabilityAcrossConstructions below pins
// that contract: renders are identical with intervening constructions), so
// no seed seam is needed and the digests are reproducible in ANY test
// order / filter context.
//
// Case matrix: all 25 voices at DEFAULT Params (only `mode` varies — the
// NSDMI face), plus the house edge states mirroring the rack/conv pin
// precedent: a 44.1 kHz render (rate path), a mono-feed render (the Haas
// lane path), a Tight-space render (space 0 law), and a width=0 render
// (mono stereo image). Recorded PRE-CHANGE at the WAVE 0 pin-first commit.
//
// Reproducibility scope: the hashes below are recorded on the pin machine's
// GCC/Release toolchain at the repo's baseline codegen (no -march, no FMA,
// no fast-math — same scope note as conv_digest_pin_tests.cpp:39-45, minus
// its FFT-backend clause: StudioReverb picks no numeric backend at runtime).
// A toolchain or compiler-flag change that alters codegen may legitimately
// move these rows; such a move goes through the sanctioned re-record
// protocol above (old->new table + justification), never a silent edit.
//
// RE-RECORD RESULT (WAVE 1 COMMIT 2, VelvetTail kTapLanes=4 enablement,
// 2026-12-16): exactly ONE row moved — sr-voice24-reverseswell (the only
// voice that runs VelvetTail; per-variant isolation verified: the other 24
// default rows and all 4 edge rows are UNMOVED).
//   old 0x0862678d802c2267 -> new 0x9f0fde60c3fcf668
// Cause: the dormant 4-lane batched tap path (kTapLanes=4) was enabled for
// GCC/SSE2 builds (it was gated behind __FAST_MATH__, which this repo never
// defines). It re-associates the per-sample tap sum into four interleaved
// lane accumulators folded pairwise — a numeric reorder, NOT a semantic
// change (same gains/positions; VelvetTail has no clamp/NaN/runaway path).
// Measured B-vs-C per-sample over the full 2 s pinned render (192000
// samples, identical LCG drive): max abs delta 1.79e-5 (-94.1 dBFS; at
// t=1.4 s where |B|=3.1e-2, rel 5.8e-4); rms identical to 7 digits
// (0.0196679); all samples finite on both engines; the delta grows smoothly
// over the render (~6x, bounded — accumulated rounding noise, no chaotic
// blowup). No-worse axis: identical rms, last-sample delta 6.4e-6,
// allFinite asserted on every harness block (constant-drive) and in every
// pin render; StudioReverb family + CPU guard green on the new engine.
// Interleaved A/B (5 rounds, alternating side order, median-of-medians):
// mode 24 49.13 -> 46.37 us/block (-2.76, -5.6%; C faster in 5/5 rounds,
// -2.5..-3.1 us) — above the 2 us resolvability bar.
//
// RE-RECORD RESULT (PRODUCT FIX, owner ruling "fix it" 2026-12-16, campaign
// report): exactly FOUR rows moved — sr-voice20/21/22/23 (the NonLinBurst
// voices; per-row isolation verified: the other 21 default rows, all 4 edge
// rows and all 4 sr-dhgate rows are UNMOVED, FreshInstanceStability green).
//   sr-voice20  old 0x4baec7d7708667af -> new 0x8bd1123f53d03c5a
//   sr-voice21  old 0x4baec7d7708667af -> new 0x312b6bb88ab8e598
//   sr-voice22  old 0x77bc82d93d59e3b0 -> new 0x9f41095b91d7252e
//   sr-voice23  old 0x3340bf55c80a1fb7 -> new 0x6564dee975b24bed
// Cause: the NonLinBurst Decay-clamp degeneracy fix (this commit). The wrapper
// overwrote the installed factory row's Decay with the absolute knob value and
// kneeForDecaySeconds clamped every setting from kMaxDecaySeconds (2.5 s) up
// onto kMaxKneeMs (2316.84 ms): the default knob landed past the clamp for all
// four voices, so 20/21 rendered BIT-IDENTICALLY (the two pinned rows above
// were the same hash before this fix — flagged, not a pin defect) and the
// factory rows' distinct burst decays (0.27/0.29/0.36/0.46 s) were unreachable.
// The Decay knob is now ROW-ANCHORED (NonLinBurstEngine::decaySecondsForKnob:
// noon = the row's own burst, the ends the engine's honoured kMinKneeMs..
// kMaxDecaySeconds range), fixing all three campaign symptoms: full knob
// travel = distinct bursts (no clamp plateau), kMaxKneeMs remains the hard CPU
// ceiling (knob max = the old clamped worst case, guard cap 325 untouched),
// and voices 20-23 render distinctly at defaults (four distinct hashes above,
// pinned by StudioReverbNonLinDecayKnob in studio_reverb_nonlin_decay_tests.cpp).
// BEHAVIOR CHANGE for existing projects: any saved NonLinBurst voice whose
// Decay knob sat above ~0.36 (host coordinate) played the clamped max burst;
// it now plays its row-anchored position — audibly different at every knob
// position, by design (the owner ruling covers the mapping change).

#include <gtest/gtest.h>

#include "StudioReverb.h"
#include "legacy/DenseHallReverb.h"  // FINAL WAVE 3b: engine-level gated-stage pins

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

constexpr int kBlock = 128;  // the pinned feed block size

// House digest (verbatim pattern from rack_reverb_tests.cpp).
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
  float lastA = 0.0f, lastB = 0.0f;
  int n = 0;
  bool allFinite = true;
};

// Deterministic drive: LCG band noise (conv_digest_pin_tests.cpp makeDrive
// shape), 0.1 amplitude, one stream per channel.
std::vector<float> makeDrive(int len, int feedCh) {
  std::vector<float> buf(static_cast<size_t>(len) *
                         static_cast<size_t>(std::max(feedCh, 1)), 0.0f);
  for (int c = 0; c < feedCh; ++c) {
    unsigned x = 0x1234567u + 0x9E3779B9u * static_cast<unsigned>(c);
    float* p = buf.data() + static_cast<size_t>(c) * len;
    for (int i = 0; i < len; ++i) {
      x = x * 1103515245u + 12345u;
      p[i] = (((float)((x >> 9) & 0xffff) / 32768.0f) - 1.0f) * 0.1f;
    }
  }
  return buf;
}

struct VoiceCase {
  const char* name;
  int mode;
  double rate;
  int feedCh;
  void (*tweak)(StudioReverb::Params&);  // nullptr = defaults
  uint64_t hash;  // recorded pre-change (pin-first commit); re-recorded
                  // ONLY through the sanctioned protocol (see header).
};

DigestResult renderVoice(const VoiceCase& c) {
  StudioReverb fx;
  fx.prepare(c.rate);
  StudioReverb::Params p;  // house defaults; only mode/tweak vary
  p.mode = c.mode;
  if (c.tweak != nullptr)
    c.tweak(p);
  fx.setParams(p);

  const int driveLen = static_cast<int>(2.0 * c.rate + 0.5);  // 2 s of drive
  const std::vector<float> drive = makeDrive(driveLen, c.feedCh);
  juce::AudioBuffer<float> blk(c.feedCh, kBlock);
  uint64_t h = 1469598103934665603ull;
  double sumSq = 0.0;
  DigestResult r;
  r.n = driveLen;
  for (int pos = 0; pos < driveLen; pos += kBlock) {
    const int n = std::min(kBlock, driveLen - pos);
    for (int ch = 0; ch < c.feedCh; ++ch)
      std::memcpy(blk.getWritePointer(ch),
                  drive.data() + static_cast<size_t>(ch) * driveLen + pos,
                  sizeof(float) * static_cast<size_t>(n));
    fx.process(blk);
    for (int i = 0; i < n; ++i) {
      const float a = blk.getSample(0, i);
      const float b = (c.feedCh > 1) ? blk.getSample(1, i) : a;
      if (!std::isfinite(a) || !std::isfinite(b)) r.allFinite = false;
      sumSq += static_cast<double>(a) * a + static_cast<double>(b) * b;
      h = fnvFloat(h, a);
      if (c.feedCh > 1) h = fnvFloat(h, b);
      r.lastA = a;
      r.lastB = b;
    }
  }
  r.hash = h;
  r.rms = std::sqrt(sumSq /
                    (static_cast<double>(c.feedCh) *
                     static_cast<double>(driveLen)));
  return r;
}

void checkCase(const VoiceCase& c) {
  const DigestResult r = renderVoice(c);
  std::cerr << "[studio-reverb-digest-pin] " << c.name << "  hash=0x"
            << std::hex << r.hash << std::dec << "  rms=" << r.rms
            << "  last=(" << r.lastA << ", " << r.lastB << ")" << std::endl;
  EXPECT_TRUE(r.allFinite) << "non-finite output in " << c.name;
  EXPECT_EQ(r.hash, c.hash) << "digest drift in " << c.name;
}

// Non-default tweaks (the house edge-state spirit: rate path, mono lane,
// space law, stereo image).
void tweakWidth0(StudioReverb::Params& p) { p.width = 0.0; }
void tweakTight(StudioReverb::Params& p) { p.space = 0.0; }

}  // namespace

// ---------------------------------------------------------------------------
// Pins — the 25-voice default matrix. Hashes recorded PRE-CHANGE on the
// unmodified engine at the WAVE 0 pin-first commit (FNV-1a 64 over the
// drive-phase float bits, block-128 feeds, 2 s LCG-noise drive, defaults =
// the Params NSDMI face with only `mode` varying).
// ---------------------------------------------------------------------------
TEST(StudioReverbDigestPin, VoiceRenderDigestsAtDefaults) {
  const VoiceCase cases[] = {
      // name, mode, rate, feedCh, tweak, hash
      {"sr-voice00-plate", 0, 48000.0, 2, nullptr, 0x55222bb97a75494bull},
      {"sr-voice01-vintageplate", 1, 48000.0, 2, nullptr, 0xef1ed0ea7dac3e7dull},
      {"sr-voice02-darkplate", 2, 48000.0, 2, nullptr, 0xfea70baf1e7ff91dull},
      {"sr-voice03-goldplate", 3, 48000.0, 2, nullptr, 0x833f0e3e8ea7a76eull},
      {"sr-voice04-surf63spring", 4, 48000.0, 2, nullptr, 0xfcce625d71c402b7ull},
      {"sr-voice05-brighthall", 5, 48000.0, 2, nullptr, 0xab70d2a37f1f3886ull},
      {"sr-voice06-hall", 6, 48000.0, 2, nullptr, 0xa227020721df17eeull},
      {"sr-voice07-cathedral", 7, 48000.0, 2, nullptr, 0xdaf12b07c27c87ffull},
      {"sr-voice08-78digital", 8, 48000.0, 2, nullptr, 0x296d355da4a15a39ull},
      {"sr-voice09-79chamber", 9, 48000.0, 2, nullptr, 0x1e2930c8b6fb194cull},
      {"sr-voice10-largechamber", 10, 48000.0, 2, nullptr, 0x514d476421c56f86ull},
      {"sr-voice11-smallroom", 11, 48000.0, 2, nullptr, 0x554ec9bb6fe9569aull},
      {"sr-voice12-mediumroom", 12, 48000.0, 2, nullptr, 0x6423418d83d3300eull},
      {"sr-voice13-liveroom", 13, 48000.0, 2, nullptr, 0xddd067cf7ebe0722ull},
      {"sr-voice14-tiledroom", 14, 48000.0, 2, nullptr, 0x224bdb98d48a11ecull},
      {"sr-voice15-ambience", 15, 48000.0, 2, nullptr, 0x315facdcc9c4e331ull},
      {"sr-voice16-80sgated", 16, 48000.0, 2, nullptr, 0xa63c3ead51129b8bull},
      {"sr-voice17-reversetaps", 17, 48000.0, 2, nullptr, 0x35bdaffe6a6356efull},
      {"sr-voice18-blackhole", 18, 48000.0, 2, nullptr, 0xe3cff2a24a12f493ull},
      {"sr-voice19-afterglow", 19, 48000.0, 2, nullptr, 0xf3b7c395a2e71d83ull},
      // Voices 20-23 re-recorded at the PRODUCT FIX (row-anchored Decay knob;
      // old 20/21 were the bit-identical 0x4baec7d7708667af pair — see the
      // header RE-RECORD RESULT block for the old->new table + justification).
      {"sr-voice20-nonlinear-small", 20, 48000.0, 2, nullptr, 0x8bd1123f53d03c5all},
      {"sr-voice21-nonlinear-medium", 21, 48000.0, 2, nullptr, 0x312b6bb88ab8e598ull},
      {"sr-voice22-nonlinear-large", 22, 48000.0, 2, nullptr, 0x9f41095b91d7252eull},
      {"sr-voice23-nonlinear-huge", 23, 48000.0, 2, nullptr, 0x6564dee975b24bedull},
      // Re-recorded at WAVE 1 COMMIT 2 (kTapLanes=4 enablement; old
      // 0x0862678d802c2267 — see the header RE-RECORD RESULT block).
      {"sr-voice24-reverseswell", 24, 48000.0, 2, nullptr, 0x9f0fde60c3fcf668ull},
  };
  static_assert(std::size(cases) == StudioReverb::kNumModes,
                "the pin matrix must cover every StudioReverb voice");
  for (const VoiceCase& c : cases) checkCase(c);
}

// House edge states (mirroring the rack/conv pin precedent — a few
// non-default states per voice family, cheap renders).
TEST(StudioReverbDigestPin, EdgeStateVariants) {
  const VoiceCase cases[] = {
      // name, mode, rate, feedCh, tweak, hash
      {"sr-edge-44k1-mode0", 0, 44100.0, 2, nullptr, 0x6cae2041f5eb5cd6ull},
      {"sr-edge-mono-feed-mode0", 0, 48000.0, 1, nullptr, 0x5feb18fcea681bd2ull},
      {"sr-edge-tight-space-mode0", 0, 48000.0, 2, tweakTight, 0x0a6a263f7996537dull},
      {"sr-edge-width0-mode5", 5, 48000.0, 2, tweakWidth0, 0x52bafd17989ad558ull},
  };
  for (const VoiceCase& c : cases) checkCase(c);
}

// Standing determinism guard: renders are identical across fresh instances
// AND across intervening engine constructions (the FDN Householder ctor
// counter is the only process-shared state; this pins that it never reaches
// a voice's render, so the digests hold in any test order/filter context).
TEST(StudioReverbDigestPin, FreshInstanceStabilityAcrossConstructions) {
  for (const int mode : {0, 15, 24}) {  // Plate, Ambience, Reverse Swell
    const VoiceCase c{"stability", mode, 48000.0, 2, nullptr, 0x0ull};
    const DigestResult r1 = renderVoice(c);
    {
      for (int k = 0; k < 5; ++k) StudioReverb dummy;  // advance ctor counters
    }
    const DigestResult r2 = renderVoice(c);
    EXPECT_TRUE(r1.allFinite && r2.allFinite);
    EXPECT_EQ(r1.hash, r2.hash)
        << "mode " << mode
        << " render depends on prior engine constructions (seed leak)";
  }
}

// ---------------------------------------------------------------------------
// Gated DenseHall stage pins (FINAL WAVE 3b — additions only; the 29 rows and
// the three tests above are untouched).
//
// WHY THESE ROWS EXIST — the WAVE 2 audit premise, REFUTED (kept as record):
// the WAVE 2 audit P2 claimed the 29 default pins never activate the gated
// DenseHall stages that 77194dc8 (stage-outer read/damping/limiter chain)
// refactored. Empirically that is WRONG for stages D+H: the factory rows bake
// per-preset gate state — EngineConfigTables kDenseHallOctaveT60ByName gives
// modes 5/7/8/10 their 9-octave T60 curves (octaveActive_ true → the 9-octave
// GEQ branch, not the 3-band fallback), and kHfSustainByName gives Bright Hall
// 1.0 dB / Cathedral Large Hall 1.5 dB / Large Chamber 1.5 dB (hfSusGain_ > 0
// → stage H). Proof (binding-law-4 flip discipline): overriding the tuning env
// moves the pinned sr-edge-width0-mode5 hash 0x52bafd17989ad558 →
// 0x3df148f5f8b334ac (SRVERB_DHOCT=0,...,0 → 3-band branch) and →
// 0xd202afb43f15449c (SRVERB_HFSUS=0,10000 → stage H skipped), so the gates
// ARE live in the default renders and sr-voice05/07/08/10 already cover D+H
// at the StudioReverb level.
// Stage S (the in-loop sustain-band limiter) is the genuine blind spot — and
// NOT because its config defaults to off: DenseHallReverb's in-loop susLim is
// unreachable through ANY public seam (grep-verified in the FINAL WAVE: zero
// callers of denseHall_.setSustainLimiter*; SharedReverbEngine::
// setSustainLimiterMid/Low configure only the engine-level wetSusLim*
// wet-input duck; ShimmerEngine::setSustainLimiter* — the one forwarder into
// a DenseHallReverb — itself has zero callers). Direct engine instantiation is
// therefore the only coverage path, which is what these engine-level rows do
// (sanctioned sr-dhgate- prefix; they are NOT VoiceCase edge rows).
//
// The gate configs mirror the production bakes (Bright Hall / Cathedral /
// Blade Runner octave curves + hfSus values from EngineConfigTables; susLim
// uses the engine-default SL laws with maxCutDb forced to 3.0 so stage S is
// ACTIVE — production never activates the in-loop copy). The WAVE-2-vs-
// baseline A/B (one-off harness, f46c0649 worktree, DspTests-identical flags
// -O3 -DNDEBUG -std=gnu++20 -fsigned-char, pin-protocol drive/hash) rendered
// all four configs BIT-IDENTICAL on both engines, all finite — retroactively
// validating the WAVE 2 stage-outer transform of DenseHallReverb::process
// INCLUDING stage S:
//   sr-dhgate-all-mode5         0x26641b0985bd3aa8
//   sr-dhgate-all-mode7         0x4e168779457be7b0
//   sr-dhgate-oct-suslim-mode8  0x568b7121c93acc14
//   sr-dhgate-control           0x95b246377855351a
// The hashes pinned below are the standing pin-first guard for future waves
// touching DenseHallReverb; render protocol = the house pattern above (same
// fnvFloat/makeDrive/block-128/2 s drive), applied to DenseHallReverb::
// process directly at 48 kHz stereo.
// ---------------------------------------------------------------------------
namespace {

struct GatedDenseHallCase {
  const char* name;
  bool gatesOn;            // false = control: no gate setters called at all
  float decay;
  const float* octaveT60;  // 9 values, nullptr = leave the engine default
  float octaveDecayRef;
  float hfSusDb, hfSusHz;  // db 0 → stage H skipped (mode 8's production state)
  float susMid[7];         // loHz hiHz threshDb maxCutDb atkMs relFastMs relSlowMs
  float susLow[7];
  uint64_t hash;  // recorded from a DspTests run of this target (see above)
};

DigestResult renderGatedDenseHall(const GatedDenseHallCase& c) {
  DenseHallReverb dh;
  dh.prepare(48000.0, kBlock);
  dh.setDecayTime(c.decay);
  dh.setSize(0.5f);
  if (c.gatesOn) {
    if (c.octaveT60 != nullptr)
      for (int b = 0; b < 9; ++b) dh.setOctaveT60(b, c.octaveT60[b]);
    if (c.octaveDecayRef > 0.0f) dh.setOctaveDecayRef(c.octaveDecayRef);
    dh.setHFSustain(c.hfSusDb, c.hfSusHz);
    dh.setSustainLimiterMid(c.susMid[0], c.susMid[1], c.susMid[2], c.susMid[3],
                            c.susMid[4], c.susMid[5], c.susMid[6]);
    dh.setSustainLimiterLow(c.susLow[0], c.susLow[1], c.susLow[2], c.susLow[3],
                            c.susLow[4], c.susLow[5], c.susLow[6]);
  }

  const int driveLen = static_cast<int>(2.0 * 48000.0 + 0.5);  // 96000 = 750 blocks
  const std::vector<float> drive = makeDrive(driveLen, 2);
  std::vector<float> inL(kBlock), inR(kBlock), outL(kBlock), outR(kBlock);
  uint64_t h = 1469598103934665603ull;
  double sumSq = 0.0;
  DigestResult r;
  r.n = driveLen;
  for (int pos = 0; pos < driveLen; pos += kBlock) {
    const int n = std::min(kBlock, driveLen - pos);
    std::memcpy(inL.data(), drive.data() + pos,
                sizeof(float) * static_cast<size_t>(n));
    std::memcpy(inR.data(), drive.data() + driveLen + pos,
                sizeof(float) * static_cast<size_t>(n));
    dh.process(inL.data(), inR.data(), outL.data(), outR.data(), n);
    for (int i = 0; i < n; ++i) {
      const float a = outL[i];
      const float b = outR[i];
      if (!std::isfinite(a) || !std::isfinite(b)) r.allFinite = false;
      sumSq += static_cast<double>(a) * a + static_cast<double>(b) * b;
      h = fnvFloat(h, a);
      h = fnvFloat(h, b);
      r.lastA = a;
      r.lastB = b;
    }
  }
  r.hash = h;
  r.rms = std::sqrt(sumSq / (2.0 * static_cast<double>(driveLen)));
  return r;
}

void checkGatedCase(const GatedDenseHallCase& c) {
  const DigestResult r = renderGatedDenseHall(c);
  std::cerr << "[studio-reverb-digest-pin] " << c.name << "  hash=0x"
            << std::hex << r.hash << std::dec << "  rms=" << r.rms
            << "  last=(" << r.lastA << ", " << r.lastB << ")" << std::endl;
  EXPECT_TRUE(r.allFinite) << "non-finite output in " << c.name;
  EXPECT_EQ(r.hash, c.hash) << "digest drift in " << c.name;
}

// Production bake values (EngineConfigTables.cpp kDenseHallOctaveT60ByName /
// kHfSustainByName) + the engine-default SL limiter laws with maxCutDb 3.0.
constexpr float kDhOctBright[9]    = {7.7700f, 7.5129f, 5.8751f, 5.3244f, 4.4570f,
                                      3.9710f, 3.3470f, 2.3000f, 2.4000f};
constexpr float kDhOctCathedral[9] = {4.4107f, 4.0227f, 3.9635f, 3.4503f, 3.2020f,
                                      2.7656f, 2.1429f, 2.0120f, 11.5917f};
constexpr float kDhOctBlade[9]     = {15.6953f, 10.5048f, 13.3874f, 11.0317f,
                                      10.7739f, 6.6164f, 4.4356f, 2.3364f, 2.2943f};

}  // namespace

TEST(StudioReverbDigestPin, GatedDenseHallStageDigests) {
  const GatedDenseHallCase cases[] = {
      // name, gatesOn, decay, octaveT60, decayRef, hfSusDb, hfSusHz, susMid[7],
      // susLow[7], hash
      // Mode-5 Bright Hall production bakes, ALL THREE gated stages active
      // (D: 9-octave GEQ, H: 1.0 dB hfSus, S: mid+low susLim maxCutDb 3.0).
      {"sr-dhgate-all-mode5", true, 5.412f, kDhOctBright, 5.412f, 1.0f, 10000.0f,
       {400.f, 1500.f, -30.f, 3.0f, 150.f, 80.f, 4000.f},
       {50.f, 300.f, -27.f, 3.0f, 8000.f, 80.f, 12000.f}, 0x26641b0985bd3aa8ull},
      // Mode-7 Cathedral production bakes (Cathedral curve + 1.5 dB hfSus),
      // all three stages active.
      {"sr-dhgate-all-mode7", true, 4.434f, kDhOctCathedral, 4.434f, 1.5f,
       10000.0f, {400.f, 1500.f, -30.f, 3.0f, 150.f, 80.f, 4000.f},
       {50.f, 300.f, -27.f, 3.0f, 8000.f, 80.f, 12000.f}, 0x4e168779457be7b0ull},
      // Mode-8 Blade Runner curve; NO hfSus bake exists in production for it,
      // so stage H is skipped exactly as the shipped preset renders (octave +
      // susLim active).
      {"sr-dhgate-oct-suslim-mode8", true, 5.277f, kDhOctBlade, 5.277f, 0.0f,
       10000.0f, {400.f, 1500.f, -30.f, 3.0f, 150.f, 80.f, 4000.f},
       {50.f, 300.f, -27.f, 3.0f, 8000.f, 80.f, 12000.f}, 0x568b7121c93acc14ull},
      // Control: all gates off (3-band damping branch, no H, no S) — pins the
      // bit-identical fallback path the audit wrongly believed the defaults hit.
      {"sr-dhgate-control", false, 5.412f, nullptr, 0.0f, 0.0f, 0.0f,
       {0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f},
       {0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f}, 0x95b246377855351aull},
  };
  for (const GatedDenseHallCase& c : cases) checkGatedCase(c);
}