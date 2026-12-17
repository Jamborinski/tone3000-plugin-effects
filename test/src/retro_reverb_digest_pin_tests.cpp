// retro_reverb_digest_pin_tests.cpp — PIN-FIRST render-digest + latency pins
// for all 28 RetroReverb programs (6 base + 22 extended characters).
//
// Why these pins exist (re-record protocol, binding law 1): the RetroReverb
// CPU-optimization campaign (WAVE 1 of the series that follows the 2026-12
// RackReverb + BudgetConvolver, StudioReverb and StudioCompressor CPU
// campaigns) may only touch RetroReverb engine code through the pin-first ->
// re-record protocol: the hashes below were recorded on the UNMODIFIED engine
// (WAVE 0 measurement gate: PROCEED — every one of the 22 extended programs
// exceeds the 60 us per-block gate at x1, 86.6-106.0 us vs the 29-30 us base
// programs; worst mode 27 Rich Split 106.0 us; the ChainOversampler island
// adds <=13.5% at x8), and a later engine commit is PROVEN digest-neutral
// when every row is unchanged, or re-recorded through the sanctioned
// protocol with the old->new table + measured max-rel-delta + isolation
// statement in the test comment and commit body (the exact law
// conv_digest_pin_tests.cpp / studio_reverb_digest_pin_tests.cpp /
// studio_comp_digest_pin_tests.cpp established).
//
// House digest pattern (studio_reverb_digest_pin_tests.cpp makeDrive +
// conv_digest_pin_tests.cpp): FNV-1a 64-bit over the raw float bits of every
// rendered sample (channel 0 then channel 1), plus rms and last-sample
// echoes. Deterministic LCG band-noise drive (seed 0x1234567 +
// 0x9E3779B9*channel, 0.1 amplitude, one stream per channel), generated at
// the CHAIN rate; a 2 s window at chain rate (96000*factor samples) fed as
// 128*factor-frame blocks; fresh engine per render; engine-level in-place
// processing (process() replaces the buffer with wet — the house contract);
// prepare(chainRate, 128) then setParams(NSDMI-default Params + mode) — the
// WAVE 0 harness construction order, which is also the idiom
// test/src/retro_reverb_tests.cpp uses (prepare, then setParams).
//
// Protocol uniformity note (WAVE 0 harness, verbatim renderDigest): the four
// WAVE 0 legacy rows (mode 0 x1, mode 0 x8, mode 27 x1, mode 27 x8) and all
// extended rows below are computed under ONE protocol — the WAVE 0 audio
// protocol. At x1 that protocol is bit-identical to the house pin convention
// (block-128 feeds at 48 kHz, 2 s drive, same LCG drive shape); at x2/x4/x8
// the window extends to 2 s at chain rate with 128*factor feeds, per the WAVE
// 0 harness. Both facts are recorded here and in the WAVE 1 commit body.
//
// Determinism attestation: grep-verified ZERO RNG in the whole retroreverb
// tree plus the ChainOversampler island (no juce::Random / random_device /
// mt19937 / srand / rand() / dither, case-insensitive) — no noise/dither
// parameter and no setDitherSeed seam exists, so no seed handling is needed.
// The shared program banks are load-once function-local statics
// (loadSharedBank/loadSharedXlBank, RetroReVerb.cpp) and every XL set-control
// path takes the bank as const Bank& — no process-shared mutable render
// state. FreshInstanceStabilityAcrossConstructions pins the no-leak contract
// empirically; WAVE 0 re-rendered every legacy row twice on fresh engines
// (all stable), and the WAVE 1 matrix tool re-rendered every row below twice
// (all stable, all finite).
//
// Reproducibility scope: the recorded hashes are valid under the pin
// machine's baseline codegen (GCC 15.3.0, Release, repo flags — no
// -march=native / FMA / fast-math overrides). A toolchain or flag change can
// legitimately move float results; that routes through the sanctioned
// re-record protocol, not a silent re-pin. Unlike the conv pins there is NO
// runtime engine dispatch here (no FFT backend resolution); the only
// ISA-conditional code is the FTZ|DAZ denormal guard (RRDenormals.hpp),
// which sets deterministic FPU control state, not a data path.
//
// Engine facts pinned: RetroReverb::latencySamples() returns 0 for every
// mode at every supported factor (island minimum-phase —
// ChainOversampler getLatencySamples()=0), so the 28-mode latency digest is
// constant zero by contract and identical at x1/x2/x4/x8. The internal
// transport latency (base engine 70 samples; XL per-graph 32..48) is
// reference-only and NOT reported through the wrapper — a future change that
// surfaces it moves the latency digest and is a PDC-visible change needing
// an owner ruling (StudioCompLatencyPin precedent).
//
// v0 BASELINE TABLE (FIRST pin wave — no old->new column applies; recorded on
// the unmodified engine at HEAD 60861df3, pin machine GCC 15.3.0 Release):
//
//   stimulus legend  LCG.1@CR = deterministic LCG band noise, 0.1 amplitude,
//     one stream per channel (seed 0x1234567 + 0x9E3779B9*ch), generated at
//     the CHAIN rate; win legend 2s@CR = 2 s window at chain rate
//     (96000*factor samples) fed as 128*factor-frame blocks.
//
//   mode  program             factor  stim      win     hash
//   0     Small Hall B        x1      LCG.1@CR  2s@CR   0xdeafd42d643a9da *
//   1     Vocal Plate         x1      LCG.1@CR  2s@CR   0x2079f47d69ef8a74
//   2     Large Hall B        x1      LCG.1@CR  2s@CR   0xdeafd42d643a9da *
//   3     Acoustic Chamber    x1      LCG.1@CR  2s@CR   0xa758d77cdfabb4f3
//   4     Percussion Plate A  x1      LCG.1@CR  2s@CR   0xeb8a729087efb19
//   5     Small Hall A        x1      LCG.1@CR  2s@CR   0x98bc62bcfb9bd395
//   6     Concert Hall        x1      LCG.1@CR  2s@CR   0x511a54f86d35ade0
//   7     Bright Hall         x1      LCG.1@CR  2s@CR   0x58895f7d2384966a
//   8     Dark Hall           x1      LCG.1@CR  2s@CR   0xddcc928adbac048
//   9     Plate               x1      LCG.1@CR  2s@CR   0xd6bf169211ef1d3c
//   10    Room                x1      LCG.1@CR  2s@CR   0x38d4ab844ef0f1e9
//   11    Rich Chamber        x1      LCG.1@CR  2s@CR   0x734cfcd941343591
//   12    Small Room          x1      LCG.1@CR  2s@CR   0xcf71fd43f96aed92
//   13    Chamber             x1      LCG.1@CR  2s@CR   0xdc18396f11fe359b
//   14    Dark Chamber        x1      LCG.1@CR  2s@CR   0xe45b55391112dc97
//   15    Inverse Room        x1      LCG.1@CR  2s@CR   0xd8e8593e0c707829
//   16    Small Plate         x1      LCG.1@CR  2s@CR   0xfc51aaae6517dd82
//   17    CD Plate A          x1      LCG.1@CR  2s@CR   0x91c1452537a529f3
//   18    CD Plate B          x1      LCG.1@CR  2s@CR   0xf382c2874d45ad4b
//   19    Rich Plate          x1      LCG.1@CR  2s@CR   0xef49bae39056fe29
//   20    Chorus & Echo       x1      LCG.1@CR  2s@CR   0xd2cd62c582eb79a5
//   21    Resonant Chords     x1      LCG.1@CR  2s@CR   0xa515ff660bda79b6
//   22    Multiband Delay     x1      LCG.1@CR  2s@CR   0x99a938ae7fccad22
//   23    Hall / Hall         x1      LCG.1@CR  2s@CR   0x720ffe08ad544344
//   24    Plate / Plate       x1      LCG.1@CR  2s@CR   0x481337de2d80b727
//   25    Plate / Hall        x1      LCG.1@CR  2s@CR   0x18eece705b3f0960
//   26    Plate / Chorus      x1      LCG.1@CR  2s@CR   0x50717d0f7d5d9408
//   27    Rich Split          x1      LCG.1@CR  2s@CR   0xbda888aaa16cc60b *
//   0     Small Hall B        x8      LCG.1@CR  2s@CR   0x68f4afccc87564e7 *
//   27    Rich Split          x2      LCG.1@CR  2s@CR   0x15138d671751918b
//   27    Rich Split          x4      LCG.1@CR  2s@CR   0xc479f5e3f12f051e
//   27    Rich Split          x8      LCG.1@CR  2s@CR   0xeb85c19f00fdc8ce *
//   (*) = WAVE 0 legacy row — pinned value reproduced EXACTLY by this wave's
//   tool on the clean baseline (and re-verified here as standing pins).
//
//   Latency digest table (FNV-1a-64 over the 28-mode latencySamples vector,
//   fresh prepared engine per mode, no render):
//   factor  hash                note
//   x1      0x43899d1d0dde10c3  constant zero by contract (every mode)
//   x2      0x43899d1d0dde10c3  identical — the tripwire catches any mode-
//   x4      0x43899d1d0dde10c3  or factor-dependent latency appearing
//   x8      0x43899d1d0dde10c3
//
// Finding recorded (not fixed, out of scope — StudioComp WAVE 0 precedent:
// identical hashes are recorded as-is): modes 0 and 2 (Small Hall B / Large
// Hall B) render BIT-IDENTICALLY at default Params — both run network 0
// (program_networks={0,1,0,2,1,3}, program_bank.hpp) with identical predelay
// minima/spans (24/128), so at the default knob positions the resolved
// control set coincides. The duplicate hash is a routing fact of the bank,
// not a pin error.

#include <gtest/gtest.h>

#include "RetroReverb.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

constexpr int kBaseBlock = 128;      // the pinned base-rate feed block
constexpr double kFsBase = 48000.0;  // native engine / chain base rate

uint64_t fnvFloat(uint64_t h, float f) {
  uint32_t bits = 0;
  std::memcpy(&bits, &f, sizeof(bits));
  for (int b = 0; b < 4; ++b) {
    h ^= static_cast<uint8_t>(bits >> (8 * b));
    h *= 1099511628211ull;
  }
  return h;
}

uint64_t fnvU32(uint64_t h, uint32_t v) {
  for (int b = 0; b < 4; ++b) {
    h ^= static_cast<uint8_t>(v >> (8 * b));
    h *= 1099511628211ull;
  }
  return h;
}

// Deterministic drive: LCG band noise (the house makeDrive shape, generated
// at the CHAIN rate so every factor gets a band-limited-at-its-own-rate
// drive), 0.1 amplitude, one stream per channel.
std::vector<float> makeChainDrive(int len, int feedCh) {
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

struct DigestResult {
  uint64_t hash = 0;
  double rms = 0.0;
  float lastA = 0.0f;
  float lastB = 0.0f;
  bool allFinite = true;
};

struct RetroCase {
  const char* name;
  int mode;
  int factor;  // chain oversampling x1/x2/x4/x8 (prepare accepts these only)
  uint64_t hash;  // recorded pre-change (pin-first, v0 baseline); re-recorded
                  // ONLY through the sanctioned protocol (see header).
  bool alt = false;  // Alt voicing ON (stage-1 Alt matrix); NSDMI keeps the
                     // existing 4-field positional initializers valid.
};

// WAVE 0 harness render protocol, verbatim: fresh engine, chain-rate prepare
// with the base-rate block capacity, NSDMI-default Params + mode, in-place
// chain-block feeds over a 2 s chain-rate drive, FNV-1a-64 over the float
// bits (L then R).
DigestResult renderRetro(const RetroCase& c) {
  const double chainRate = kFsBase * static_cast<double>(c.factor);
  const int chainBlock = kBaseBlock * c.factor;
  const int driveLen =
      static_cast<int>(2.0 * chainRate + 0.5);  // 2 s at chain rate

  RetroReverb r;
  r.prepare(chainRate, kBaseBlock);
  RetroReverb::Params p;  // house defaults (the factory knob state)
  p.mode = c.mode;
  p.alt = c.alt ? 1.0 : 0.0;
  r.setParams(p);

  const std::vector<float> drive = makeChainDrive(driveLen, 2);
  juce::AudioBuffer<float> blk(2, chainBlock);
  DigestResult out;
  uint64_t h = 1469598103934665603ull;  // FNV-1a 64 offset basis
  double sumSq = 0.0;
  for (int pos = 0; pos < driveLen; pos += chainBlock) {
    const int n = std::min(chainBlock, driveLen - pos);
    for (int ch = 0; ch < 2; ++ch)
      std::memcpy(blk.getWritePointer(ch),
                  drive.data() + static_cast<size_t>(ch) * driveLen + pos,
                  sizeof(float) * static_cast<size_t>(n));
    r.process(blk);
    for (int i = 0; i < n; ++i) {
      const float a = blk.getSample(0, i);
      const float b = blk.getSample(1, i);
      if (!std::isfinite(a) || !std::isfinite(b)) out.allFinite = false;
      sumSq += static_cast<double>(a) * a + static_cast<double>(b) * b;
      h = fnvFloat(h, a);
      h = fnvFloat(h, b);
      out.lastA = a;
      out.lastB = b;
    }
  }
  out.hash = h;
  out.rms =
      std::sqrt(sumSq / (2.0 * static_cast<double>(driveLen)));
  return out;
}

void checkCase(const RetroCase& c) {
  const DigestResult r = renderRetro(c);
  std::cerr << "[retro-reverb-digest-pin] " << c.name << "  hash=0x"
            << std::hex << r.hash << std::dec << "  rms=" << r.rms
            << "  last=(" << r.lastA << ", " << r.lastB << ")" << std::endl;
  EXPECT_TRUE(r.allFinite) << "non-finite output in " << c.name;
  EXPECT_EQ(r.hash, c.hash) << "digest drift in " << c.name;
}

// FNV-1a-64 over the 28-mode latencySamples() vector (fresh prepared engine
// per mode — the WAVE 0 protocol), at one chain factor.
uint64_t latencyDigest(int factor, int* firstNonZeroMode) {
  uint64_t h = 1469598103934665603ull;
  *firstNonZeroMode = -1;
  for (int m = 0; m < RetroReverb::kNumModes; ++m) {
    RetroReverb r;
    r.prepare(kFsBase * static_cast<double>(factor), kBaseBlock);
    const int lat = r.latencySamples();
    if (lat != 0 && *firstNonZeroMode < 0) *firstNonZeroMode = m;
    h = fnvU32(h, static_cast<uint32_t>(lat));
  }
  return h;
}

// Display-name slugs of record (RetroReverb::modeName, de-spaced). Namespace
// scope: shared by the off-state matrix and the Alt matrix (one spelling).
static const char* const kSlug[RetroReverb::kNumModes] = {
    "smallhallb", "vocalplate",  "largehallb",   "acousticchamber",
    "percussionplatea", "smallhalla", "concearthall", "brighthall",
    "darkhall",   "plate",       "room",         "richchamber",
    "smallroom",  "chamber",     "darkchamber",  "inverseroom",
    "smallplate", "cdplatea",    "cdplateb",     "richplate",
    "chorusecho", "resonantchords", "multibanddelay", "hallhall",
    "plateplate", "platehall",   "platechorus",  "richsplit"};

}  // namespace

// ---------------------------------------------------------------------------
// Pin 1 — latency tripwire: the 28-mode latencySamples() digest must stay
// 0x43899d1d0dde10c3 (constant zero by contract) at every supported factor.
// A mode- or factor-dependent latency appearing here is a PDC-visible change.
// ---------------------------------------------------------------------------
TEST(RetroReverbDigestPin, LatencySamplesDigestTripwire) {
  constexpr uint64_t kLatencyPin = 0x43899d1d0dde10c3ull;
  for (int factor : {1, 2, 4, 8}) {
    int firstNonZero = -1;
    const uint64_t d = latencyDigest(factor, &firstNonZero);
    std::cerr << "[retro-reverb-latency-pin] x" << factor << "  digest=0x"
              << std::hex << d << std::dec << std::endl;
    EXPECT_EQ(d, kLatencyPin) << "latency digest drift at x" << factor;
    EXPECT_EQ(firstNonZero, -1)
        << "non-zero latencySamples() at x" << factor << " mode "
        << firstNonZero << " — the wrapper reports 0 for every mode by "
           "contract (island minimum-phase)";
  }
}

// ---------------------------------------------------------------------------
// Pin 2 — the 28-mode x1 render matrix at default Params. Hashes recorded
// PRE-CHANGE on the unmodified engine (v0 baseline table in the header).
// ---------------------------------------------------------------------------
TEST(RetroReverbDigestPin, ModeRenderDigestsAtDefaults) {
  // kSlug lives at namespace scope (shared with the Alt matrix below).

  // Recorded hashes (pin-first v0 baseline; re-record ONLY through the
  // sanctioned protocol — see the header). Rows 0 and 27 at x1 are the WAVE 0
  // legacy pins, reproduced exactly on the clean baseline before this commit.
  // Plain C array (lesson P2): std::size() of it is the INITIALIZER count, so
  // the coverage static_assert below is compile-time-REAL (a std::array sized
  // by kNumModes would make the assert tautological).
  static const uint64_t kHash[] = {
      0xdeafd42d643a9daull,  // 0  Small Hall B      (WAVE 0 legacy)
      0x2079f47d69ef8a74ull,  // 1  Vocal Plate
      0xdeafd42d643a9daull,  // 2  Large Hall B      (bit-identical to mode 0 —
                             //     both network 0; recorded as-is, see header)
      0xa758d77cdfabb4f3ull,  // 3  Acoustic Chamber
      0xeb8a729087efb19ull,  // 4  Percussion Plate A
      0x98bc62bcfb9bd395ull,  // 5  Small Hall A
      0x511a54f86d35ade0ull,  // 6  Concert Hall
      0x58895f7d2384966aull,  // 7  Bright Hall
      0xddcc928adbac048ull,  // 8  Dark Hall
      0xd6bf169211ef1d3cull,  // 9  Plate
      0x38d4ab844ef0f1e9ull,  // 10 Room
      0x734cfcd941343591ull,  // 11 Rich Chamber
      0xcf71fd43f96aed92ull,  // 12 Small Room
      0xdc18396f11fe359bull,  // 13 Chamber
      0xe45b55391112dc97ull,  // 14 Dark Chamber
      0xd8e8593e0c707829ull,  // 15 Inverse Room
      0xfc51aaae6517dd82ull,  // 16 Small Plate
      0x91c1452537a529f3ull,  // 17 CD Plate A
      0xf382c2874d45ad4bull,  // 18 CD Plate B
      0x2f80fa8ea5a20e77ull,  // 19 Rich Plate     (v3 re-record, m19 rework wave:
                             //     was 0xef49bae39056fe29 the pre-Alt classic 0.88
                             //     render — DISCONTINUED by owner FINAL ruling
                             //     2026-12-17: "replace the current rich plate
                             //     default with the current lush". The new default
                             //     IS the former lush Alt render — empirically
                             //     bit-identical to the old kAltHash m19 row
                             //     0x2f80fa8ea5a20e77 (the runtime cap path at
                             //     0.93 is value-identical, campaign-confirmed);
                             //     dual_state mechanism, alt_voicing.hpp m19 row.)
      0xd2cd62c582eb79a5ull,  // 20 Chorus & Echo
      0xa515ff660bda79b6ull,  // 21 Resonant Chords
      0x99a938ae7fccad22ull,  // 22 Multiband Delay
      0x720ffe08ad544344ull,  // 23 Hall / Hall
      0x481337de2d80b727ull,  // 24 Plate / Plate
      0x18eece705b3f0960ull,  // 25 Plate / Hall
      0x50717d0f7d5d9408ull,  // 26 Plate / Chorus
      0xbda888aaa16cc60bull,  // 27 Rich Split       (WAVE 0 legacy)
  };

  int row = 0;
  for (int m = 0; m < RetroReverb::kNumModes; ++m, ++row) {
    char name[64];
    std::snprintf(name, sizeof(name), "rr-m%02d-%s-x1", m, kSlug[m]);
    RetroCase c{name, m, 1, kHash[static_cast<size_t>(row)]};
    checkCase(c);
  }
  static_assert(RetroReverb::kNumModes ==
                    static_cast<int>(std::size(kHash)),
                "the pin matrix must cover every one of the 28 programs");
}

// ---------------------------------------------------------------------------
// Pin 5 — Alt voicing digests (stage 1): the 22 extended programs with the
// alternate voicing ON at x1, house-default Params otherwise (same render
// protocol as Pin 2: fresh engine, 2 s chain-rate drive, FNV-1a-64 over the
// float bits). NEW surface — no pre-change baseline exists — so these hashes
// are a v1 record taken post-implementation (the pin-first protocol's
// identity-table end state, see the header). Determinism attestation: the
// stage-1 campaign double-rendered all 22 Alt rows in fresh instances
// (22/22 bit-identical, mism=0) and the retroreverb engine carries no RNG.
// The OFF-state rows (Pins 1-4) are the bit-identity proof that the Alt
// hard-skip leaves every shipped render untouched.
// ---------------------------------------------------------------------------
TEST(RetroReverbDigestPin, AltRenderDigests) {
  // Recorded hashes (v1 record, stage-1 Alt wave; see the block comment).
  // Taken on the implemented tree with the FINAL locked table (campaign
  // run6): m8 cap_alt=0.99, m19 cap_alt=0.93, m21 wet_gain_alt=0.35,
  // m22 fb_cell_push=128; all other rows per the approved 22-row set.
  //
  // v2 re-record (audition-fix wave): m8 "Deeper" 0x0c6c09147a462d10 ->
  // 0x6af3d0d5a3ac7ee2. Owner ruling after the first audition: "dark halls
  // alt oscilates" — the campaign-measured cap_alt=0.99 was bounded but not
  // musical; reverted to 0 (constexpr cap 0.98 path), keeping the decay
  // remap + diffusion floor. The m8 OFF row is unmoved (off-state law); the
  // other 21 Alt rows verified unchanged in the same run.
  // v3 re-record (m19 rework wave, owner FINAL ruling 2026-12-17: "replace
  // the current rich plate default with the current lush" + "make an even
  // lusher mode for its alt Lush mode"): m19 "Lush" is now the DUAL-STATE
  // even-lush voicing (cap 0.98 + diffusion floor 48, campaign-locked; the
  // lush set 0.93/floor 24 moved to the OFF/default state): 0x2f80fa8ea5a20e77
  // -> 0x2c94eb837f14d1e9. The m19 OFF row moved in the same wave (see
  // ModeRenderDigestsAtDefaults); the other 21 Alt rows verified unchanged
  // in the same run.
  // v4 (m8 oscillation-fix wave, owner 2nd-audition ruling 2026-12-17: "dark
  // hall still oscillates at high decay levels (about 95% and higher)" — "for
  // dark halls alt mode only that is"): the m8 "Deeper" row is RE-CURATED
  // (decay remap band narrowed 127/254 -> 127/225 to cap the decay raw below
  // the floor-24 limit-cycle onset ~raw230; see alt_voicing.hpp + the
  // AltHighDecayDoesNotLimitCycle guard). The m8 ALT digest hash is UNCHANGED
  // (0x6af3d0d5a3ac7ee2): renderRetro uses house-default Params (decay 0.5),
  // and at decay 0.5 the old raw 190 and the new raw 176 land in the SAME flat
  // 176-190 decay-curve region -> bit-identical render -> identical hash. The
  // re-curation only manifests at decay >= 0.90 (old raw 241-254 limit-cycles;
  // new raw 215-225 is clean), which the decay-0.5 digest pin is blind to —
  // AltHighDecayDoesNotLimitCycle is the pin that protects it. m8 OFF row
  // unmoved (0xddcc928adbac048); the other 21 Alt rows verified unchanged in
  // the same run.
  static const uint64_t kAltHash[] = {
      0xdeda97a3463f5ef7ull,  // 6  Concert Hall   "Grand"
      0x2621ae08d94adb51ull,  // 7  Bright Hall    "Warm"
      0x6af3d0d5a3ac7ee2ull,  // 8  Dark Hall      "Deeper"   (v4 re-curated band 127/225 — hash UNCHANGED, dead zone at decay 0.5; see v4 note + AltHighDecayDoesNotLimitCycle)
      0xf40f1e23b3d070ceull,  // 9  Plate          "Lush"
      0xf343354b8ee1ea12ull,  // 10 Room           "Bigger"
      0xc974a67a3958e9a6ull,  // 11 Rich Chamber   "Huge"
      0x9b6c803eba8ee86dull,  // 12 Small Room     "Larger"
      0x36602847cc1edb43ull,  // 13 Chamber        "Airy"
      0xeceb5f5696bf16d9ull,  // 14 Dark Chamber   "Deep"
      0x5ae3770255aacc28ull,  // 15 Inverse Room   "Inverted Lush" (E3 floor-only row — owner
                             //     decision; re-recorded post-decision, run10)
      0xb7880663b431334eull,  // 16 Small Plate    "Grand Plate"
      0x3c72fdaffede7b3cull,  // 17 CD Plate A     "Motion+"
      0xf8122eb18f6f58e5ull,  // 18 CD Plate B     "Wide"
      0x2c94eb837f14d1e9ull,  // 19 Rich Plate     "Lush"     (v3: dual-state even-lush cap 0.98 + floor 48, campaign-locked; was 0x2f80fa8ea5a20e77 the lush render, now the OFF/default state)
      0xe3659163cf4ad5c6ull,  // 20 Chorus & Echo  "Echo+"
      0x40363deaf850ccd1ull,  // 21 Resonant Chords "Ring+"   (wet_gain_alt=0.35 campaign)
      0xd6428264194025faull,  // 22 Multiband Delay "Dub"    (fb_cell_push=128 campaign)
      0xde9c43200c24522eull,  // 23 Hall / Hall    "Lush Dual"
      0x980d66ac18785c53ull,  // 24 Plate / Plate  "Grand Dual"
      0xd2ee62fd5c701d91ull,  // 25 Plate / Hall   "Wet Hall"
      0xe260b96490ab15eeull,  // 26 Plate / Chorus "Chorus+"
      0x43ce892020b74741ull,  // 27 Rich Split     "Split Wide"
  };
  static_assert(std::size(kAltHash) ==
                    static_cast<size_t>(RetroReverb::kNumModes - 6),
                "the Alt matrix must cover every one of the 22 extended programs");

  int row = 0;
  for (int m = 6; m < RetroReverb::kNumModes; ++m, ++row) {
    char name[64];
    std::snprintf(name, sizeof(name), "rr-alt-m%02d-%s-x1", m, kSlug[m]);
    RetroCase c{name, m, 1, kAltHash[static_cast<size_t>(row)], true};
    checkCase(c);
  }
}

// ---------------------------------------------------------------------------
// Pin 3 — island-path (chain-oversampled) rows: mode 0 x8 (legacy) plus the
// heaviest XL program, mode 27 Rich Split, at x2/x4/x8. The island lives
// INSIDE RetroReverb::process(), so these rows pin the decimate/interpolate
// cascade output, not just the native engine. Rows x8 are WAVE 0 legacy pins.
// ---------------------------------------------------------------------------
TEST(RetroReverbDigestPin, IslandPathRenderDigests) {
  const RetroCase cases[] = {
      // name, mode, factor, hash (pin-first v0 baseline; (*) = WAVE 0 legacy)
      {"rr-m00-smallhallb-x8", 0, 8, 0x68f4afccc87564e7ull},
      {"rr-m27-richsplit-x2", 27, 2, 0x15138d671751918bull},
      {"rr-m27-richsplit-x4", 27, 4, 0xc479f5e3f12f051eull},
      {"rr-m27-richsplit-x8", 27, 8, 0xeb85c19f00fdc8ceull},
  };
  for (const RetroCase& c : cases) checkCase(c);
}

// ---------------------------------------------------------------------------
// Pin 4 — standing determinism guard: the same config rendered in two fresh
// instances (with intervening constructions) must produce identical hashes.
// RetroReverb carries no RNG and no ctor counter (grep attestation in the
// header; the shared banks are load-once statics), so this pins the
// no-process-shared-state contract empirically — the house pattern's
// FreshInstanceStabilityAcrossConstructions role.
// ---------------------------------------------------------------------------
TEST(RetroReverbDigestPin, FreshInstanceStabilityAcrossConstructions) {
  const RetroCase configs[] = {
      {"stability-m27-x1", 27, 1, 0x0ull},  // heaviest XL program, native rate
      {"stability-m00-x8", 0, 8, 0x0ull},   // base program through the island
  };
  for (const RetroCase& cfg : configs) {
    const DigestResult r1 = renderRetro(cfg);
    {
      for (int k = 0; k < 5; ++k) RetroReverb dummy;  // intervening constructions
    }
    const DigestResult r2 = renderRetro(cfg);
    EXPECT_TRUE(r1.allFinite && r2.allFinite) << cfg.name;
    EXPECT_EQ(r1.hash, r2.hash)
        << cfg.name
        << " render depends on prior engine constructions (state leak)";
  }
}