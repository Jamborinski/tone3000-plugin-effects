// studio_comp_digest_pin_tests.cpp — PIN-FIRST render-digest + latency pins
// for the StudioCompressor (8 modes x 3 latency modes).
//
// Why these pins exist (re-record protocol, binding law 1): the
// StudioCompressor CPU-optimization campaign (WAVE 0 of the series that
// follows the 2026-12-16 StudioReverb CPU series) may only touch
// StudioCompressor engine code through the pin-first -> re-record protocol:
// the hashes below were recorded on the UNMODIFIED engine (pre-change, at
// the pin-first commit of WAVE 0), and a later engine commit is PROVEN
// digest-neutral when every row is unchanged, or re-recorded through the
// sanctioned protocol with the old->new table + measured max-rel-delta +
// isolation statement in the test comment and commit body (the exact law
// studio_reverb_digest_pin_tests.cpp / conv_digest_pin_tests.cpp
// established).
//
// House digest pattern (verbatim from studio_reverb_digest_pin_tests.cpp):
// FNV-1a 64-bit over the raw float bits of every rendered sample (offset
// basis 1469598103934665603ull), plus rms and last-sample echoes.
// Deterministic LCG drive (makeDrive shape: xorshift-seeded LCG band noise,
// 0.1 amplitude, one stream per channel), block-128 feeds at 48 kHz, 2 s
// drive.
//
// Render level: the WRAPPER StudioCompressor (plugin/src/effects/studiocompressor/
// StudioCompressor.cpp) — the same level test/src/studio_compressor_tests.cpp's
// render() drives (wrapper process() = engine_.processBlock + the per-mode
// trimGain multiply + the transparent-default post-EQ + the finite guard).
// Params are seeded BEFORE prepare(): StudioCompressor::prepare() re-calls
// setParams(params_) internally (house lesson — a post-prepare setParams would
// ride the un-snapped trim ramp instead of the prepare-time snap).
//
// Determinism attestation (the RNG question, answered for THIS effect):
// grep-verified at the WAVE 0 pin-first commit —
//   grep -rnE "random_device|rand\(\)|srand|mt19937|dither" \
//     plugin/src/effects/studiocompressor/ plugin/include/effects/studiocompressor/
// returns ZERO hits (case-insensitive "rand|Random" also zero). The engine
// carries NO noise/dither parameter and NO RNG of any kind, so no seed seam
// is needed and the digests are reproducible in ANY test order / filter
// context. FreshInstanceStabilityAcrossConstructions below pins the
// cross-instance determinism contract empirically.
//
// Case matrix: all 8 modes x all 3 latency modes (latencyMode 0=None,
// 1=Stan, 2=HQ) at otherwise-DEFAULT Params (the NSDMI face — only `mode`
// and `latencyMode` vary), plus the house edge states mirroring the reverb/
// conv pin precedent: a 44.1 kHz render (rate path) and a mono-feed render
// (the 1-channel path), OPTO/Stan as the edge subject. Recorded PRE-CHANGE
// at the WAVE 0 pin-first commit.
//
// Reproducibility scope: the hashes below are recorded on the pin machine's
// GCC/Release toolchain at the repo's baseline codegen (no -march, no FMA,
// no fast-math — same scope note as conv_digest_pin_tests.cpp:39-45, minus
// its FFT-backend clause: StudioCompressor picks no numeric backend at
// runtime). A toolchain or compiler-flag change that alters codegen may
// legitimately move these rows; such a move goes through the sanctioned
// re-record protocol above (old->new table + justification), never a
// silent edit.
//
// Campaign protocol note (the numbers the later CPU waves must reproduce):
// blk128 @48 kHz stereo, 440 Hz sine @0.2 amplitude, engine-level in-place,
// warm 64 + 256 timed blocks, median-of-passes; the CPU baseline matrix and
// ceiling guard live in test/src/studio_comp_ceiling_tests.cpp (suite
// StudioCompCeiling, BENCHMARK tier).

#include <gtest/gtest.h>

#include "StudioCompressor.h"
#include "engine/MultiCompDSP.hpp"  // engine-level latency pins (suite 2)

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

constexpr int kBlock = 128;  // the pinned feed block size

// House digest (verbatim pattern from studio_reverb_digest_pin_tests.cpp).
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

// Deterministic drive: LCG band noise (house makeDrive shape), 0.1
// amplitude, one stream per channel.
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

struct CompCase {
  const char* name;
  int mode;
  double latencyMode;  // 0=None, 1=Stan, 2=HQ (the wrapper's Params face)
  double rate;
  int feedCh;
  uint64_t hash;  // recorded pre-change (pin-first commit); re-recorded
                  // ONLY through the sanctioned protocol (see header).
};

DigestResult renderComp(const CompCase& c) {
  StudioCompressor fx;
  StudioCompressor::Params p;  // house defaults; only mode/latencyMode vary
  p.mode = c.mode;
  p.latencyMode = c.latencyMode;
  fx.setParams(p);  // BEFORE prepare (house lesson; prepare re-applies + snaps)
  fx.prepare(c.rate);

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

void checkCase(const CompCase& c) {
  const DigestResult r = renderComp(c);
  std::cerr << "[studio-comp-digest-pin] " << c.name << "  hash=0x"
            << std::hex << r.hash << std::dec << "  rms=" << r.rms
            << "  last=(" << r.lastA << ", " << r.lastB << ")" << std::endl;
  EXPECT_TRUE(r.allFinite) << "non-finite output in " << c.name;
  EXPECT_EQ(r.hash, c.hash) << "digest drift in " << c.name;
}

// Latency-mode slug for row names / tables.
const char* latencySlug(int lm) {
  return lm == 0 ? "none" : lm == 1 ? "stan" : "hq";
}

}  // namespace

// ---------------------------------------------------------------------------
// Pins — the 8 modes x 3 latency modes matrix at otherwise-default Params.
// Hashes recorded PRE-CHANGE on the unmodified engine at the WAVE 0
// pin-first commit (FNV-1a 64 over the drive-phase float bits, block-128
// feeds, 2 s LCG-noise drive @48 kHz stereo).
// ---------------------------------------------------------------------------
TEST(StudioCompDigestPin, ModeLatencyMatrixDigestsAtDefaults) {
  // Display names of record (StudioCompressor::modeName): OPTO, FET BLUE,
  // VCA, BUS, FET BLACK, STUDIO VCA, DIGITAL, PARALLEL.
  static const char* const kSlug[StudioCompressor::kNumModes] = {
      "opto", "fetblue", "vca", "bus", "fetblack", "studiovca", "digital",
      "parallel"};
  static const char* const kLat[3] = {"none", "stan", "hq"};

  // Recorded hashes (pin-first, pre-change engine; re-record ONLY through
  // the sanctioned protocol — see the file header). Row order: mode-major,
  // latency-minor (m0-none, m0-stan, m0-hq, m1-none, ...).
  static const uint64_t kHash[StudioCompressor::kNumModes * 3] = {
      0xc266f112faab5c20ull, 0xd5c43e182e86d94eull,
      0x1e0c4c07d8ceed51ull,  // m0 OPTO       none/stan/hq
      0xe174392ff7833c7dull, 0xe174392ff7833c7dull,
      0x22de22070a76946full,  // m1 FET BLUE   none/stan/hq
      0xe61e4005f5566abfull, 0xe61e4005f5566abfull,
      0x2b5f0e4f1bcf3088ull,  // m2 VCA        none/stan/hq
      0xd8fb2f0c74c9ea44ull, 0xa69917e18f8206bbull,
      0xb937a38c63579eedull,  // m3 BUS        none/stan/hq
      0xd6571a704858468cull, 0xd6571a704858468cull,
      0x8fc2c4809ca3d36eull,  // m4 FET BLACK  none/stan/hq
      0x91a51cbb91be8936ull, 0x91a51cbb91be8936ull,
      0xb73f53e98092a12aull,  // m5 STUDIO VCA none/stan/hq
      0xc38114d24a7eef3aull, 0xc38114d24a7eef3aull,
      0x41c0e83c14e50d35ull,  // m6 DIGITAL    none/stan/hq
      0xdbe052455c4d1a0eull, 0xdbe052455c4d1a0eull,
      0xdbe052455c4d1a0eull,  // m7 PARALLEL   none/stan/hq
  };
  // Finding recorded (not fixed, out of scope — same spirit as the reverb
  // pin wave's identical-voice note): at the default Params the Stan render
  // is bit-identical to None for modes 1/2/4/5/6 (Stan's only additions are
  // the OPTO output stage's kFilterDelay, the BUS tail wrap, and the
  // distortion Local2xStage — the product never sets Distortion, so
  // distortionAAForParams() is false and those modes carry no Stan delta),
  // and PARALLEL (mode 7) is identical across ALL THREE latency modes (it
  // runs the native-rate path at any setting — the latency table's mode-7
  // zero). The identical hashes are recorded as-is.

  int row = 0;
  for (int m = 0; m < StudioCompressor::kNumModes; ++m) {
    for (int lm = 0; lm < 3; ++lm, ++row) {
      char name[64];
      std::snprintf(name, sizeof(name), "sc-m%d-%s-%s", m, kSlug[m],
                    kLat[lm]);
      CompCase c{name, m, static_cast<double>(lm), 48000.0, 2,
                 kHash[static_cast<size_t>(row)]};
      checkCase(c);
    }
  }
  static_assert(StudioCompressor::kNumModes * 3 ==
                    static_cast<int>(std::size(kHash)),
                "the pin matrix must cover every mode x latency mode");
}

// House edge states (mirroring the reverb/conv pin precedent): a 44.1 kHz
// render (rate path) and a mono-feed render (1-channel path), OPTO/Stan as
// the edge subject.
TEST(StudioCompDigestPin, EdgeStateVariants) {
  const CompCase cases[] = {
      // name, mode, latencyMode, rate, feedCh, hash (pin-first, recorded
      // on the unmodified engine at the WAVE 0 pin-first commit)
      {"sc-edge-44k1-m0-opto-stan", 0, 1.0, 44100.0, 2,
       0x88718cc76c16838dull},
      {"sc-edge-mono-feed-m0-opto-stan", 0, 1.0, 48000.0, 1,
       0xf6c092616bfddb03ull},
  };
  for (const CompCase& c : cases) checkCase(c);
}

// Standing determinism guard: the same config rendered in two fresh
// instances must produce identical hashes (no process-shared state leaks
// into a render — the engine carries no RNG at all, per the grep attestation
// in the header; this pins the contract empirically).
TEST(StudioCompDigestPin, FreshInstanceStabilityAcrossConstructions) {
  for (const int mode : {0, 4, 7}) {  // OPTO, FET BLACK, PARALLEL
    for (const double lm : {0.0, 1.0, 2.0}) {
      const CompCase c{"stability", mode, lm, 48000.0, 2, 0x0ull};
      const DigestResult r1 = renderComp(c);
      {
        // Intervening constructions must not move a later render.
        for (int k = 0; k < 3; ++k) StudioCompressor dummy;
      }
      const DigestResult r2 = renderComp(c);
      EXPECT_TRUE(r1.allFinite && r2.allFinite);
      EXPECT_EQ(r1.hash, r2.hash)
          << "mode " << mode << " latencyMode " << lm
          << " render depends on prior instances (state leak)";
    }
  }
}

// ---------------------------------------------------------------------------
// StereoLink toggle pins — the WAVE 4 C2b two-bank regression guard (P1 fix
// wave). C2b split the OPTO colour filters into two state banks for SSE2
// builds: linked blocks step the pair-lane (mirror) state inside object [0]
// (MultiCompModes.hpp optoPreStagePair -> OptoHfShelf/OptoSubsonicHighPass
// processPair), unlinked blocks step the per-object SCALAR state
// (processOptoRange's else branch -> processOptoPreStage -> process()). With
// no cross-sync on a link transition, a block whose path changed since the
// last OPTO block resumed its dormant bank from stale history — a
// click/divergence versus the pre-C2b single-bank engine and versus
// aarch64 (processPair never compiles there; every path is the scalar bank).
// The seam: stereoLink has NO wrapper mapping — StudioCompressor never sets
// Parameter::StereoLink — so the toggle is driven at the ENGINE level via
// studiocomp::MultiCompDSP::setStereoLink (the same per-block atomic the
// real host path writes), exactly like the suite-2 latency pins below
// configure the engine directly. The goldens were captured from the
// PRE-C2b engine (the WAVE 3 baseline build of 0eff09d, spot-verified
// against the WAVE 0 pin hashes above) with this exact render code, and the
// transition-sync fix reproduces them bit-for-bit: any transition
// discontinuity moves the hash.
// ---------------------------------------------------------------------------
namespace {

// The toggle render: OPTO (mode 0), Stan latency, 48 kHz stereo, block 128,
// 2 s drive — 440 Hz sine @0.2 on ch0, 660 Hz sine @0.2 on ch1 (unequal
// frequencies keep the two channels' colour-filter states genuinely
// independent, so a cross-lane contamination shows up as a channel error).
// The link schedule switches at block boundaries: `startLink` until block
// 375 (t = 1.0 s), `midLink` until block 563 (t ~ 1.5 s), then back to
// `startLink`. Every block sets the link before processBlock, the way a
// host parameter change lands between blocks.
struct ToggleDigest {
  uint64_t hash = 0;
  bool allFinite = true;
};

ToggleDigest renderStereoLinkToggle(float startLink, float midLink) {
  studiocomp::MultiCompDSP e;
  e.setMode(0);         // OPTO
  e.setLatencyMode(1);  // Stan
  e.prepare(48000.0, 2048);
  constexpr int total = 96000;  // 2 s at 48 kHz
  constexpr int kToggleLow = 375 * kBlock;   // t = 1.0 s
  constexpr int kToggleBack = 563 * kBlock;  // t ~ 1.5 s
  std::array<float, kBlock> in0{}, in1{}, out0{}, out1{};
  const float* const in[2] = {in0.data(), in1.data()};
  float* const out[2] = {out0.data(), out1.data()};
  constexpr double kTwoPi = 6.283185307179586476925286766559;
  uint64_t h = 1469598103934665603ull;
  ToggleDigest r;
  for (int pos = 0; pos < total; pos += kBlock) {
    e.setStereoLink(pos < kToggleLow ? startLink
                    : pos < kToggleBack ? midLink
                                        : startLink);
    for (int i = 0; i < kBlock; ++i) {
      const double g = static_cast<double>(pos + i);
      in0[static_cast<size_t>(i)] = static_cast<float>(
          0.2 * std::sin(kTwoPi * 440.0 * g / 48000.0));
      in1[static_cast<size_t>(i)] = static_cast<float>(
          0.2 * std::sin(kTwoPi * 660.0 * g / 48000.0));
    }
    e.processBlock(in, out, 2, kBlock);
    for (int i = 0; i < kBlock; ++i) {
      const float a = out0[static_cast<size_t>(i)];
      const float b = out1[static_cast<size_t>(i)];
      if (!std::isfinite(a) || !std::isfinite(b)) r.allFinite = false;
      h = fnvFloat(h, a);
      h = fnvFloat(h, b);
    }
  }
  r.hash = h;
  return r;
}

}  // namespace

TEST(StudioCompDigestPin, StereoLinkToggleMidRenderOpto) {
  // Goldens: PRE-C2b engine (0eff09d, the WAVE 3 baseline build, spot-verified
  // against the WAVE 0 pin hashes), captured with this exact render code; the
  // transition-sync fix reproduces them bit-for-bit. A mismatch means a link
  // transition resumed a colour filter from stale state — the C2b two-bank
  // regression this pin exists to guard. Note both rows share one hash: at
  // engine-default params the OPTO cell is an exact no-op (optoRatio 1.0,
  // peak reduction 0, unity gain), so stereoLink has no DETECTOR effect and
  // the pre-C2b single-bank output is link-schedule-independent; the pin's
  // discriminating power is the colour-filter continuity across the
  // transitions, which the pre-fix two-bank engine breaks (stale zero-state
  // resume at every switch).
  struct Row {
    const char* name;
    float startLink, midLink;
    uint64_t hash;
  };
  static const Row rows[] = {
      {"sc-toggle-opto-stan-100-0-100", 100.0f, 0.0f,
       0xbf70ef547bb2edc7ull},
      {"sc-toggle-opto-stan-0-100-0", 0.0f, 100.0f,
       0xbf70ef547bb2edc7ull},
  };
  for (const Row& row : rows) {
    const ToggleDigest d = renderStereoLinkToggle(row.startLink, row.midLink);
    std::cerr << "[studio-comp-digest-pin] " << row.name << "  hash=0x"
              << std::hex << d.hash << std::dec << std::endl;
    EXPECT_TRUE(d.allFinite) << "non-finite output in " << row.name;
    EXPECT_EQ(d.hash, row.hash) << "StereoLink toggle digest drift in "
                                << row.name;
  }
}

// ---------------------------------------------------------------------------
// Suite 2 — ENGINE-LEVEL latency pins (the PDC drift guard).
//
// MultiCompDSP::getLatencySamples() (plugin/src/effects/studiocompressor/
// engine/MultiCompDSP.cpp:3265-3275) per mode x latencyMode @48 kHz, pinned
// as FNV-1a digests over the 8 sample counts, plus a printed human-readable
// table. The wrapper relation: StudioCompressor::latencySamples()
// (StudioCompressor.cpp:570-586) returns engine_.getLatencySamples() and ADDS
// engine_.getLatencyPaddingSamples() only when params_.zeroLatency <= 0.5;
// the default zeroLatency = 1.0 keeps the pad OFF, so at defaults the
// wrapper value == the engine value pinned here. Latency law: the
// host-PDC latency must not move without an owner ruling — a mode/latency
// retune that changes any count below is a PDC-visible change and moves the
// digest.
//
// Cross-check vs the EXISTING processor-level frozen table
// LatencyModeCycleReportedLatency (test/src/studio_compressor_tests.cpp:542)
// @48 kHz: None all 0; Stan {11,0,0,7,0,0,0,0} (OPTO 11 = the Opto output
// stage's kFilterDelay, BUS 7 = its Stan tail-wrap Local2xStage); HQ
// {73,67,67,67,67,67,67,0} (OPTO 73 = 67 anti-alias + 6 opto stage, PARALLEL
// native-rate 0). The engine-level measurements below are asserted to match
// that structure (the EXPECTs in the test), so a disagreement fails loudly
// instead of being pinned as a surprise.
// ---------------------------------------------------------------------------
namespace {

// Engine-level latency per mode x latencyMode at the given rate. The engine
// is configured DIRECTLY (setMode/setLatencyMode BEFORE prepare — prepare()
// derives antiAliasLatency from latencyModeForParams() at MultiCompDSP.cpp:
// 210-215), so no wrapper param mapping sits between the pin and the engine.
std::vector<int> engineLatencies(double rate) {
  std::vector<int> out;
  out.reserve(static_cast<size_t>(StudioCompressor::kNumModes) * 3);
  for (int lm = 0; lm < 3; ++lm) {
    for (int m = 0; m < StudioCompressor::kNumModes; ++m) {
      studiocomp::MultiCompDSP e;
      e.setMode(m);
      e.setLatencyMode(lm);
      e.prepare(rate, 2048);
      out.push_back(e.getLatencySamples());
    }
  }
  return out;
}

uint64_t digestLatencies(const std::vector<int>& v) {
  uint64_t h = 1469598103934665603ull;
  for (int s : v) h = fnvFloat(h, static_cast<float>(s));
  return h;
}

}  // namespace

TEST(StudioCompLatencyPin, EngineLatencyTableAt48k) {
  const std::vector<int> lat = engineLatencies(48000.0);
  ASSERT_EQ(lat.size(), static_cast<size_t>(StudioCompressor::kNumModes) * 3);

  // Human-readable table (stderr; the [sc-latency-pin] rows are the machine-
  // readable record).
  std::cerr << "[sc-latency-pin] engine getLatencySamples @48 kHz "
               "(mode x latencyMode, engine configured directly)\n";
  for (int lm = 0; lm < 3; ++lm) {
    std::cerr << "  latencyMode=" << lm << " (" << latencySlug(lm) << "): ";
    for (int m = 0; m < StudioCompressor::kNumModes; ++m)
      std::cerr << StudioCompressor::modeName(m) << "="
                << lat[static_cast<size_t>(lm * StudioCompressor::kNumModes + m)]
                << " ";
    std::cerr << std::endl;
  }

  // Cross-check vs the frozen processor-level table structure @48 kHz
  // (LatencyModeCycleReportedLatency): engine value == wrapper value at the
  // default zeroLatency=1.0 (pad off), so the counts must match exactly.
  const int expectNone[8] = {0, 0, 0, 0, 0, 0, 0, 0};
  const int expectStan[8] = {11, 0, 0, 7, 0, 0, 0, 0};
  const int expectHq[8] = {73, 67, 67, 67, 67, 67, 67, 0};
  const int* const expects[3] = {expectNone, expectStan, expectHq};
  for (int lm = 0; lm < 3; ++lm) {
    for (int m = 0; m < StudioCompressor::kNumModes; ++m) {
      EXPECT_EQ(lat[static_cast<size_t>(lm * StudioCompressor::kNumModes + m)],
                expects[lm][m])
          << "engine latency drift vs the frozen table: mode " << m << " ("
          << StudioCompressor::modeName(m) << ") latencyMode " << lm;
    }
  }

  // The pinned digests (recorded from the measured table above; re-record
  // ONLY through the sanctioned protocol — a moved count is a PDC-visible
  // change and needs an owner ruling, see the latency law in the section
  // comment). Each digest is FNV-1a 64 over the 8 per-mode sample counts of
  // one latency mode.
  static constexpr uint64_t kPinNone = 0x171bb79dc8e18503ull;  // {0 x8}
  static constexpr uint64_t kPinStan = 0x7c942b0475a50030ull;  // {11,0,0,7,0,0,0,0}
  static constexpr uint64_t kPinHq = 0x3f0a6af4d518e8ebull;    // {73,67,67,67,67,67,67,0}
  const uint64_t measNone = digestLatencies(
      std::vector<int>(lat.begin() + 0u,
                       lat.begin() + StudioCompressor::kNumModes));
  const uint64_t measStan = digestLatencies(
      std::vector<int>(lat.begin() + StudioCompressor::kNumModes,
                       lat.begin() + 2 * StudioCompressor::kNumModes));
  const uint64_t measHq = digestLatencies(
      std::vector<int>(lat.begin() + 2 * StudioCompressor::kNumModes,
                       lat.end()));
  std::cerr << "[sc-latency-pin] digest none=0x" << std::hex << measNone
            << " stan=0x" << measStan << " hq=0x" << measHq << std::dec
            << std::endl;
  EXPECT_EQ(measNone, kPinNone) << "None-family latency digest drift";
  EXPECT_EQ(measStan, kPinStan) << "Stan-family latency digest drift";
  EXPECT_EQ(measHq, kPinHq) << "HQ-family latency digest drift";

  // Wrapper consistency: at the default zeroLatency=1.0 the wrapper's
  // latencySamples() must equal the engine value (the pad stays off).
  for (int lm = 0; lm < 3; ++lm) {
    for (int m = 0; m < StudioCompressor::kNumModes; ++m) {
      StudioCompressor d;
      StudioCompressor::Params p;
      p.mode = m;
      p.latencyMode = static_cast<double>(lm);
      d.setParams(p);
      d.prepare(48000.0);
      EXPECT_EQ(d.latencySamples(),
                lat[static_cast<size_t>(lm * StudioCompressor::kNumModes + m)])
          << "wrapper/engine latency mismatch: mode " << m << " latencyMode "
          << lm;
    }
  }
}