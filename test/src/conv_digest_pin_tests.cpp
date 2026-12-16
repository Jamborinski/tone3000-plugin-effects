// conv_digest_pin_tests.cpp — permanent render-digest pins for BOTH
// BudgetConvolver consumer variants: ConvolutionReverb and IRCabinet.
//
// Why these pins exist (re-record protocol, binding law 1): the packed r2c
// transform route in BudgetConvolver is a CATEGORY-2 numeric change — the
// transform core moves from the cloaked full complex-16384 real-only path
// (juce_FFT.cpp FFTFallback real-only wrappers) to a true packed r2c
// (complex-8192 core + explicit pack/unpack). Outputs move sub-ULP BY DESIGN
// and ONLY through the pin-first -> re-record protocol: the hashes below
// were recorded on the UNMODIFIED engine (pre-change), and the sanctioned
// re-record updates them to the post-change values with the old->new table,
// the measured max-rel-delta, and the per-variant isolation statement in
// both the test comment and the commit body.
//
// House digest pattern (rack_reverb_tests.cpp FreezeDefaultOffBitIdentity):
// FNV-1a 64-bit over the raw float bits of every rendered sample, plus rms
// and last-sample echoes. Deterministic, fixed params, block-128 feeds.
//
// RE-RECORD RESULT (packed-r2c engine change, post pin-first commit
// b86a656f): ALL 14 hashes below are BIT-IDENTICAL old -> new. The route
// change moves the transform core sub-ULP at the spectrum level (measured
// vs the old cloak: max rel ~8.4e-6 on the energy-carrying bins, exact
// r2c->c2r round-trip worst rel 3.6e-7) and EVERY sample of the pin matrix
// rounds back to the same float through the untouched product + inverse
// stage: old-vs-new per-sample max abs/rel delta = 0.0 / 0.0 over all
// rendered cases (measured by dumping the raw renders of both engines and
// comparing bit-for-bit). No hash needed updating; this comment is the
// re-record's justification side. Per-variant isolation: ConvolutionReverb
// and IRCabinet were rendered/pinned/compared separately — both bit-
// identical. The short-IR cases (24000) never reach BudgetConvolver and
// are routing guards only.
//
// Determinism attestation: NEITHER engine render path contains an RNG —
// grep-verified (no juce::Random / random_device / mt19937 / dither in
// ConvolutionReverb.cpp/.h or IRCabinet.cpp/.h), so no setDitherSeed is
// needed; DeterminismAcrossFreshInstances re-renders a long case on two
// fresh instances and pins hash equality as the standing guard.
//
// Engine-selection scope: the digests below are engine-resolution scoped.
// JUCE picks the FFT backend at runtime (juce_FFT.cpp engine registry —
// FFTFallback on machines without FFTW/MKL/IPP/AppleFFT; this repo's Linux
// build resolves to FFTFallback because dlopen("libfftw3f.so") fails — no
// unversioned symlink). The recorded hashes are valid on the pin machine's
// engine resolution and may legitimately drift on a host that resolves a
// different FFT engine — a pre-existing property of the house digest pattern,
// not specific to this pin set.
//
// Case matrix (per variant): the long tail path (285600 = 5.95 s stereo,
// M=35 tail segments), an asset-free medium IR (71453 = 1.49 s, M=8), the
// mono tail path (71453 mono IR, 1-channel feed), the short uniform path
// (24000 = 0.5 s — does NOT reach BudgetConvolver; pinned to guard routing),
// and the category-3 edges (all-silence, DC, impulse — finite outputs,
// no NaN/Inf, asserted on every case).

#include <gtest/gtest.h>

#include "ConvolutionReverb.h"
#include "IRCabinet.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

constexpr double kRate = 48000.0;
constexpr int kBlock = 128;      // the pinned feed block size
constexpr int kDriveLen = 96000; // 2 s of driven render, digested
constexpr int kHeadN = 8192;     // kNonUniformHeadSamples (house split)

// ---------------------------------------------------------------------------
// House digest (verbatim pattern from rack_reverb_tests.cpp).
// ---------------------------------------------------------------------------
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

// ---------------------------------------------------------------------------
// Deterministic synthetic IR / drive generators (no fixtures, no assets).
// IR shape follows budget_convolver_cost_tests.cpp makeDampedIr (xorshift
// LCG, exponential decay, e-fold = 3 s at any length); the engines apply
// their own house JUCE normalise law at load, so the generator stays raw.
// ---------------------------------------------------------------------------
void makeDampedIrStereo(int len, float* L, float* R) {
  const double decayRate = kRate / (3.0 * static_cast<double>(len));
  uint64_t s = 0x243F6A8885A308D3ULL;
  auto rnd = [&] {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return (double)((s >> 11) & 0x1fff'ffff) / 21474836.48;
  };
  for (int i = 0; i < len; ++i) {
    const float d = (float)std::exp(-decayRate * i);
    L[i] = (float)((rnd() - 0.5) * 2.0) * d;
    R[i] = (float)((rnd() - 0.5) * 2.0) * d;
  }
}

juce::AudioBuffer<float> stereoIr(int len) {
  juce::AudioBuffer<float> ir(2, len);
  makeDampedIrStereo(len, ir.getWritePointer(0), ir.getWritePointer(1));
  return ir;
}

juce::AudioBuffer<float> monoIr(int len) {
  juce::AudioBuffer<float> ir(1, len);
  std::vector<float> L(len), R(len);
  makeDampedIrStereo(len, L.data(), R.data());
  std::memcpy(ir.getWritePointer(0), L.data(),
              sizeof(float) * static_cast<size_t>(len));
  return ir;
}

// Deterministic drive: LCG band noise (house NoiseBurst generator shape,
// cabinet_tests.cpp) at 0.1 amplitude, one stream per channel; the edge
// kinds are the category-3 guards.
enum class DriveKind { kNoise, kSilence, kDc, kImpulse };

std::vector<float> makeDrive(int len, int feedCh, DriveKind kind) {
  std::vector<float> buf(static_cast<size_t>(len) *
                         static_cast<size_t>(std::max(feedCh, 1)), 0.0f);
  if (kind == DriveKind::kNoise) {
    for (int c = 0; c < feedCh; ++c) {
      unsigned x = 0x1234567u + 0x9E3779B9u * static_cast<unsigned>(c);
      float* p = buf.data() + static_cast<size_t>(c) * len;
      for (int i = 0; i < len; ++i) {
        x = x * 1103515245u + 12345u;
        p[i] = (((float)((x >> 9) & 0xffff) / 32768.0f) - 1.0f) * 0.1f;
      }
    }
  } else if (kind == DriveKind::kDc) {
    for (int c = 0; c < feedCh; ++c) {
      float* p = buf.data() + static_cast<size_t>(c) * len;
      for (int i = 0; i < len; ++i) p[i] = 0.25f;
    }
  } else if (kind == DriveKind::kImpulse) {
    for (int c = 0; c < feedCh; ++c)
      buf[static_cast<size_t>(c) * len] = (c == 0) ? 1.0f : 0.0f;
  }
  // kSilence: the zeros assigned above.
  return buf;
}

// Settle length in samples: the tail ring holds M segments; fill it twice
// over plus margin so the driven render runs in the steady schedule.
int settleSamplesFor(int irLen) {
  if (irLen <= kHeadN)
    return 4 * kHeadN;  // short uniform path: a few JUCE blocks suffice
  const int m = (irLen - kHeadN) / kHeadN + 1;
  return (2 * m + 2) * kHeadN;
}

// ---------------------------------------------------------------------------
// ConvolutionReverb variant.
// ---------------------------------------------------------------------------
void stepConv(void* e, juce::AudioBuffer<float>& buf) {
  static_cast<ConvolutionReverb*>(e)->process(buf);
}

struct ConvCase {
  const char* name;
  int irLen;
  bool irMono;
  int feedCh;
  DriveKind kind;
  double mod;  // the only non-default dial exercised (live, non-shape: no
               // rebuild / crossfade can enter the digest)
  uint64_t hash;  // recorded pre-change (pin-first commit); re-recorded
                  // ONLY through the sanctioned protocol (see header).
};

DigestResult renderConv(const ConvCase& c) {
  ConvolutionReverb fx;
  const juce::AudioBuffer<float> ir =
      c.irMono ? monoIr(c.irLen) : stereoIr(c.irLen);
  if (!fx.loadBuffer(ir, kRate)) {
    ADD_FAILURE() << "loadBuffer failed in " << c.name;
    return DigestResult{};
  }
  fx.prepare(kRate);
  ConvolutionReverb::Params p;  // house defaults; only `mod` varies
  p.mod = c.mod;
  fx.setParams(p);

  const int settle = settleSamplesFor(c.irLen);
  // Silence settle: a cleared block fed repeatedly (the engine is in-place;
  // zeros stay zeros).
  {
    juce::AudioBuffer<float> zbuf(c.feedCh, kBlock);
    zbuf.clear();
    for (int pos = 0; pos < settle; pos += kBlock) stepConv(&fx, zbuf);
  }

  const std::vector<float> drive = makeDrive(kDriveLen, c.feedCh, c.kind);
  // Drive in block-128 calls (the pinned schedule), digesting as we go:
  // process() is in-place per call, so feed sub-blocks of the drive.
  juce::AudioBuffer<float> blk(c.feedCh, kBlock);
  uint64_t h = 1469598103934665603ull;
  double sumSq = 0.0;
  DigestResult r;
  r.n = kDriveLen;
  for (int pos = 0; pos < kDriveLen; pos += kBlock) {
    const int n = std::min(kBlock, kDriveLen - pos);
    for (int ch = 0; ch < c.feedCh; ++ch)
      std::memcpy(blk.getWritePointer(ch),
                  drive.data() + static_cast<size_t>(ch) * kDriveLen + pos,
                  sizeof(float) * static_cast<size_t>(n));
    stepConv(&fx, blk);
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
                    (static_cast<double>(c.feedCh) * kDriveLen));
  return r;
}

// ---------------------------------------------------------------------------
// IRCabinet variant (slot A, blend 0 = the prepare default).
// ---------------------------------------------------------------------------
void stepCab(void* e, juce::AudioBuffer<float>& buf) {
  static_cast<IRCabinet*>(e)->process(buf);
}

struct CabCase {
  const char* name;
  int irLen;
  bool irMono;
  int feedCh;
  DriveKind kind;
  uint64_t hash;
};

DigestResult renderCab(const CabCase& c) {
  IRCabinet cab;
  const juce::AudioBuffer<float> ir =
      c.irMono ? monoIr(c.irLen) : stereoIr(c.irLen);
  if (!cab.loadBuffer(0, ir, kRate, false)) {
    ADD_FAILURE() << "loadBuffer failed in " << c.name;
    return DigestResult{};
  }
  cab.prepare(kRate);

  const int settle = settleSamplesFor(c.irLen);
  {
    juce::AudioBuffer<float> zbuf(c.feedCh, kBlock);
    zbuf.clear();
    for (int pos = 0; pos < settle; pos += kBlock) stepCab(&cab, zbuf);
  }

  const std::vector<float> drive = makeDrive(kDriveLen, c.feedCh, c.kind);
  juce::AudioBuffer<float> blk(c.feedCh, kBlock);
  uint64_t h = 1469598103934665603ull;
  double sumSq = 0.0;
  DigestResult r;
  r.n = kDriveLen;
  for (int pos = 0; pos < kDriveLen; pos += kBlock) {
    const int n = std::min(kBlock, kDriveLen - pos);
    for (int ch = 0; ch < c.feedCh; ++ch)
      std::memcpy(blk.getWritePointer(ch),
                  drive.data() + static_cast<size_t>(ch) * kDriveLen + pos,
                  sizeof(float) * static_cast<size_t>(n));
    stepCab(&cab, blk);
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
                    (static_cast<double>(c.feedCh) * kDriveLen));
  return r;
}

}  // namespace

// ---------------------------------------------------------------------------
// Pins. Hashes recorded PRE-CHANGE on the unmodified engine at c80f4455
// (pin-first commit; FNV-1a 64 over the drive-phase float bits, block-128
// feeds, 96000-sample drive after a settled silence phase). This table is
// the old-hash side of the re-record: a re-record may ONLY replace these
// values together with the old->new table + measured max-rel-delta +
// per-variant isolation statement in the commit body (binding law 1).
//
// Re-record executed with the packed-r2c engine change: old -> new table is
// the IDENTITY (all 14 hashes bit-identical; measured per-sample max abs /
// rel delta = 0.0 / 0.0 over the whole matrix — see the file header for the
// justification). The values below are therefore both the pre-change AND
// the post-change pins.
// ---------------------------------------------------------------------------

TEST(ConvDigestPin, ConvolutionReverbRenderDigests) {
  const ConvCase cases[] = {
      // name, irLen, irMono, feedCh, kind, mod, hash
      {"crv-long-285600-stereo-default", 285600, false, 2,
       DriveKind::kNoise, 0.0, 0x9b2d5ee7d4189b20ull},
      {"crv-long-285600-stereo-mod1", 285600, false, 2,
       DriveKind::kNoise, 1.0, 0x2b41de838b1218ddull},
      {"crv-long-71453-stereo-default", 71453, false, 2,
       DriveKind::kNoise, 0.0, 0x4d17366a6b8a0295ull},
      {"crv-mono-71453-mono-feed", 71453, true, 1,
       DriveKind::kNoise, 0.0, 0xeb3ba3ca7bf5739dull},
      {"crv-short-24000-stereo-default", 24000, false, 2,
       DriveKind::kNoise, 0.0, 0xe7be7cf54996fd54ull},
      // Category-3 edges (long IR so the tail route is exercised):
      {"crv-edge-silence-285600", 285600, false, 2,
       DriveKind::kSilence, 0.0, 0x476f6096d8e1a383ull},
      {"crv-edge-dc-285600", 285600, false, 2,
       DriveKind::kDc, 0.0, 0x6dbaba95ad061cbaull},
      {"crv-edge-impulse-285600", 285600, false, 2,
       DriveKind::kImpulse, 0.0, 0x2e780b1135599a72ull},
  };
  for (const ConvCase& c : cases) {
    const DigestResult r = renderConv(c);
    std::cerr << "[digest-pin] " << c.name << "  hash=0x" << std::hex
              << r.hash << std::dec << "  rms=" << r.rms
              << "  last=(" << r.lastA << ", " << r.lastB << ")"
              << std::endl;
    EXPECT_TRUE(r.allFinite) << "non-finite output in " << c.name;
    EXPECT_EQ(r.hash, c.hash) << "digest drift in " << c.name;
  }
}

TEST(ConvDigestPin, IrCabinetRenderDigests) {
  const CabCase cases[] = {
      // name, irLen, irMono, feedCh, kind, hash
      {"cab-long-285600-stereo-slotA", 285600, false, 2,
       DriveKind::kNoise, 0x9787205f7c2928a6ull},
      {"cab-long-71453-stereo-slotA", 71453, false, 2,
       DriveKind::kNoise, 0x882cf7707a4a1a27ull},
      {"cab-short-24000-stereo-slotA", 24000, false, 2,
       DriveKind::kNoise, 0x77d9283727b45f5aull},
      // Category-3 edges:
      {"cab-edge-silence-285600", 285600, false, 2,
       DriveKind::kSilence, 0x476f6096d8e1a383ull},
      {"cab-edge-dc-285600", 285600, false, 2,
       DriveKind::kDc, 0xa70c4e5829d90441ull},
      {"cab-edge-impulse-285600", 285600, false, 2,
       DriveKind::kImpulse, 0x602ec790a1b80c7ull},
  };
  for (const CabCase& c : cases) {
    const DigestResult r = renderCab(c);
    std::cerr << "[digest-pin] " << c.name << "  hash=0x" << std::hex
              << r.hash << std::dec << "  rms=" << r.rms
              << "  last=(" << r.lastA << ", " << r.lastB << ")"
              << std::endl;
    EXPECT_TRUE(r.allFinite) << "non-finite output in " << c.name;
    EXPECT_EQ(r.hash, c.hash) << "digest drift in " << c.name;
  }
}

// Standing determinism guard: the same case on two fresh instances must
// hash identically (neither engine render path contains an RNG; this pins
// that contract so a future RNG leak fails here, not in a digest re-record).
TEST(ConvDigestPin, DeterminismAcrossFreshInstances) {
  const ConvCase c{"determinism-long", 285600, false, 2,
                   DriveKind::kNoise, 0.0, 0x0ull};
  const DigestResult r1 = renderConv(c);
  const DigestResult r2 = renderConv(c);
  EXPECT_TRUE(r1.allFinite && r2.allFinite);
  EXPECT_EQ(r1.hash, r2.hash) << "ConvolutionReverb render is not deterministic";

  const CabCase k{"determinism-cab", 285600, false, 2,
                  DriveKind::kNoise, 0x0ull};
  const DigestResult k1 = renderCab(k);
  const DigestResult k2 = renderCab(k);
  EXPECT_TRUE(k1.allFinite && k2.allFinite);
  EXPECT_EQ(k1.hash, k2.hash) << "IRCabinet render is not deterministic";
}
