#pragma once
// BBD modulation generator: slow wow LFO (dominant) + 16-bit PRNG / 32-entry
// mod LUT fast jitter (small, slew-limited) producing the per-sample
// read-position perturbation (wow/flutter).
//
// P5 layering: the dominant layer is a continuous slow wow -- a sine at
// 0.5..8 Hz (modRate maps here) with up to ~2.2 samples of depth -- because a
// real BBD's dominant warble is slow clock drift, and the old step-held
// LFSR-only perturbation (updates every 1..200 samples, ±7.1 smp max) made
// the position teleport at update edges. The measured step-held LFSR law is kept
// as the small fast-jitter layer (authenticity), scaled down to <= ~1.8 smp.
// The summed perturbation obeys the house slew law (Chorus kDelaySlew
// precedent, 0.25 smp/sample): the read position moves continuously and never
// teleports. Total max perturbation ≈ (2.2 + 1.78)·modDepth ≈ 4 samples.
//
// The PRNG is a 16-bit LFSR that yields N-bit values one bit at a time,
// using all 16 state bits. Each 4-bit value from the 32-entry mod LUT
// determines the bit depth for the PRNG read (idx+1 bits). The returned
// value is centered and scaled by the 27×64 mod LUT (from coeff_store.hpp).
//
// The LFSR tap-walker tables (kLutTables) cycle through mod LUT rows.
//
// Mode 0/1: 32-entry LUT with 4-bit indices.
// The mod depth scales both layers' amplitude; the mod rate sets the wow
// frequency AND how often the jitter LUT is re-seeded.

#include "coeff_store.hpp"
#include <cstdint>

namespace bbd {

// 16-bit PRNG (LFSR bit source).
// State is a 16-bit LFSR value; each bit read steps the LFSR once,
// so all 16 state bits are used over time (full 65535-sample period).
class Prng16 {
 public:
  void seed(uint16_t s) { state_ = s ? s : 1; }
  void reset() { seed(0x1234); }

  // Read N bits (1..16) from the PRNG by stepping the LFSR N times.
  // Returns a value in [0, 2^N).
  uint16_t readBits(int n) {
    uint16_t v = 0;
    for (int i = 0; i < n; ++i) {
      stepLfsr();
      v = static_cast<uint16_t>((v << 1) | (state_ & 1u));
    }
    return v;
  }

  // Read N bits as a centered signed value in [-2^(N-1), 2^(N-1)).
  int16_t readBitsCentered(int n) {
    const uint16_t raw = readBits(n);
    const int16_t half = static_cast<int16_t>(1u << (n - 1));
    return static_cast<int16_t>(raw - half + 1);
  }

 private:
  void stepLfsr() {
    // 16-bit Fibonacci LFSR (taps at 16, 14, 13, 11).
    const uint16_t bit = static_cast<uint16_t>(((state_ >> 15) ^ (state_ >> 13) ^
                                                (state_ >> 12) ^ (state_ >> 10)) & 1u);
    state_ = static_cast<uint16_t>((state_ << 1) | bit);
  }

  uint16_t state_ = 0x1234;
};

// The 32-entry modulation LUT for modes 0/1.
// Each entry is a pair of 4-bit indices (L, R) that select rows in the
// 27×64 mod LUT. Built from the PRNG at prepare() time.
struct ModLut32 {
  uint8_t indices[kModLutEntries * 2]{};  // 32 pairs of 4-bit values

  void build(Prng16& prng) {
    for (int i = 0; i < kModLutEntries; ++i) {
      indices[i * 2] = static_cast<uint8_t>(prng.readBits(4));     // L index
      indices[i * 2 + 1] = static_cast<uint8_t>(prng.readBits(4)); // R index
    }
  }
};

// The modulation generator: produces per-sample read-position perturbation.
//
// Two layers (P5), summed and slew-limited:
//   1. Slow wow (DOMINANT): a continuous sine at 0.5..8 Hz (modRate maps
//      here), depth up to kWowDepthSamples (~2.2) · modDepth.
//   2. Fast jitter (small, measured law): the step-held LFSR/mod-LUT process,
//      updated every `updateInterval` samples (also modRate-mapped), scaled
//      to <= ~1.8 · modDepth samples.
// The sum is slew-limited to kModSlewSamples (0.25) per sample -- the house
// Chorus precedent: the read position moves continuously, never teleports.
// Total max perturbation ≈ 4 · modDepth samples.
class ModulationGenerator {
 public:
  // Wow depth (samples at modDepth=1), jitter depth scale, and the house slew
  // cap (smp/sample) -- the P5 constants.
  static constexpr float kWowDepthSamples = 2.2f;
  static constexpr float kModJitterDepth = 1.0f;   // × LUT magnitude (<= ~1.78)
  static constexpr float kModSlewSamples = 0.25f;  // Chorus kDelaySlew precedent

  void prepare(const ModLut& modLut, double sampleRate) {
    modLut_ = &modLut;
    sampleRate_ = sampleRate;
    reset();
  }

  void reset() {
    prng_.reset();
    modLut32_.build(prng_);
    sampleCounter_ = 0;
    currentPerturbation_ = 0.0f;
    modIndex_ = 0;
    tapTableIdx_ = 0;
    tapPos_ = 0;
    wowPhase_ = 0.0;
    lastPerturbation_ = 0.0f;
    // wowPhaseInc_/updateInterval_/modDepth_ are control parameters set by
    // setRate()/setDepth(), not DSP state. Preserved across resets.
  }

  void setRate(double modRate) {
    // modRate 0..1 maps to the wow rate 0.5..8 Hz (P5: the dominant layer)
    // AND to the jitter update interval (the measured law: low rate = sparse
    // updates, high rate = per-sample updates).
    const double wowHz = 0.5 + 7.5 * modRate;
    wowPhaseInc_ = 2.0 * M_PI * wowHz / sampleRate_;
    const float inv = static_cast<float>(1.0 - modRate);
    updateInterval_ = 1 + static_cast<int>(inv * 199.0f);
  }

  void setDepth(double modDepth) {
    // modDepth 0..1 scales BOTH layers' amplitude. Max total perturbation is
    // ≈ (kWowDepthSamples + 1.78) · modDepth ≈ 4 samples of read-position
    // shift (the ~4-sample contract below is now TRUE; the old step-hold-only
    // law reached ±7.1 smp despite this comment).
    modDepth_ = static_cast<float>(modDepth);
  }

  // Generate the read-position perturbation for the current sample.
  // Returns a value in ≈ [-4·modDepth_, +4·modDepth_] samples, slew-limited
  // to kModSlewSamples per sample.
  //
  // Per the documented mod-LUT path (jitter layer):
  //   1. Cycle through the 32-entry mod LUT (4-bit indices).
  //   2. If index == 0: output 0.
  //   3. Else: read (index+1) bits from PRNG, center to signed range,
  //      scale by the 27×64 mod LUT (row selected by LFSR tap-walker).
  float next() {
    // --- slow wow layer (dominant, P5): continuous sine, 0.5..8 Hz ---
    wowPhase_ += wowPhaseInc_;
    if (wowPhase_ >= 2.0 * M_PI)
      wowPhase_ -= 2.0 * M_PI;  // inc << 2π, one wrap suffices
    const float wow = static_cast<float>(std::sin(wowPhase_)) *
                      kWowDepthSamples * modDepth_;

    // --- fast jitter layer (small, measured step-held LFSR law) ---
    if (++sampleCounter_ >= updateInterval_) {
      sampleCounter_ = 0;

      // Cycle through the 32-entry mod LUT.
      const int idx = modLut32_.indices[modIndex_ & 31];
      modIndex_ = (modIndex_ + 1) & 31;

      if (idx == 0) {
        currentPerturbation_ = 0.0f;
      } else {
        // Read (idx+1) bits from PRNG and normalise to [-1, +1) so the mod-LUT
        // magnitude (<= ~1.78) sets the perturbation in SAMPLES (a few samples
        // of warble). The old raw centred value (range ±2^(n-1), up to ±32767
        // at n=16) multiplied the LUT by tens of thousands; DelayKernel::read
        // then clamped totalDelay to its [1, max] bounds, so the read position
        // scrambled between ≈dry (1 sample) and ≈full-line delay every update
        // tick — the "darkens the sound, no repeats" bug.
        const int nBits = idx + 1;  // 2..16
        const uint16_t raw = prng_.readBits(nBits);
        const float centered = (static_cast<float>(raw) + 0.5f) / static_cast<float>(1u << (nBits - 1))
                               - 1.0f;

        // LFSR tap-walker: select mod LUT row from kLutTables.
        const int tableSize = kLutTableSizes[tapTableIdx_];
        const int row = kLutTables[tapTableIdx_][tapPos_ % tableSize];
        tapPos_++;
        if (tapPos_ >= tableSize) {
          tapPos_ = 0;
          tapTableIdx_ = (tapTableIdx_ + 1) % 3;
        }

        const int col = (idx * 4) % kModLutCols;
        if (row < kModLutRows && col < kModLutCols) {
          currentPerturbation_ = static_cast<float>(centered) * modLut_->data[row][col];
        }
      }
    }
    const float jitter = currentPerturbation_ * kModJitterDepth * modDepth_;

    // --- house slew law: the summed perturbation moves continuously ---
    // The wow's own slope (<= ~0.0023 smp/sample at 8 Hz) is far below the
    // cap; only the jitter's step edges are limited.
    float d = (wow + jitter) - lastPerturbation_;
    if (d > kModSlewSamples) d = kModSlewSamples;
    if (d < -kModSlewSamples) d = -kModSlewSamples;
    lastPerturbation_ += d;
    return lastPerturbation_;
  }

 private:
  const ModLut* modLut_ = nullptr;
  double sampleRate_ = 48000.0;
  Prng16 prng_;
  ModLut32 modLut32_;
  int sampleCounter_ = 0;
  int updateInterval_ = 1;
  float currentPerturbation_ = 0.0f;
  float modDepth_ = 0.0f;
  double wowPhase_ = 0.0;
  double wowPhaseInc_ = 0.0;
  float lastPerturbation_ = 0.0f;
  int modIndex_ = 0;
  int tapTableIdx_ = 0;
  int tapPos_ = 0;
};

}  // namespace bbd
