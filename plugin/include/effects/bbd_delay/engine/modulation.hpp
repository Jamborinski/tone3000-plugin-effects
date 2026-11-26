#pragma once
// BBD modulation generator: 16-bit PRNG + 32-entry mod LUT (4-bit indices)
// producing the per-sample read-position perturbation (wow/flutter).
//
// The PRNG is a 16-bit LFSR that yields N-bit values one bit at a time,
// using all 16 state bits. Each 4-bit value from the 32-entry mod LUT
// determines the bit depth for the PRNG read (idx+1 bits). The returned
// value is centered and scaled by the 27×64 mod LUT (from coeff_store.hpp),
// producing a random-walk-like perturbation of the delay line read position.
//
// The LFSR tap-walker tables (kLutTables) cycle through mod LUT rows.
//
// Mode 0/1: 32-entry LUT with 4-bit indices.
// The mod depth scales the LUT output amplitude; the mod rate controls how
// often the LUT is re-seeded (the "density" of the perturbation updates).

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
// For each sample:
//   1. Advance the sample counter; every `updateInterval` samples, fetch a
//      new 4-bit index from the mod LUT.
//   2. Use the index to look up a value in the 27×64 mod LUT.
//   3. Scale by the mod depth and add to the base read position.
//
// The result is a slow random-walk perturbation of the delay line read
// position, creating the BBD "wow and flutter" character.
class ModulationGenerator {
 public:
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
    // updateInterval_ and depthScale_ are control parameters set by
    // setRate()/setDepth(), not DSP state. Preserved across resets.
  }

  void setRate(double modRate) {
    // modRate 0..1 maps to an update interval.
    // Low rate = slow warble (long interval), high rate = fast warble.
    const float inv = static_cast<float>(1.0 - modRate);
    updateInterval_ = 1 + static_cast<int>(inv * 199.0f);
  }

  void setDepth(double modDepth) {
    // modDepth 0..1 scales the perturbation amplitude.
    // Max perturbation is ~4 samples of read-position shift.
    depthScale_ = static_cast<float>(modDepth) * 4.0f;
  }

  // Generate the read-position perturbation for the current sample.
  // Returns a value in [-depthScale_, +depthScale_] samples.
  //
  // Per the documented mod-LUT path:
  //   1. Cycle through the 32-entry mod LUT (4-bit indices).
  //   2. If index == 0: output 0.
  //   3. Else: read (index+1) bits from PRNG, center to signed range,
  //      scale by the 27×64 mod LUT (row selected by LFSR tap-walker).
  float next() {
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
    return currentPerturbation_ * depthScale_;
  }

 private:
  const ModLut* modLut_ = nullptr;
  double sampleRate_ = 48000.0;
  Prng16 prng_;
  ModLut32 modLut32_;
  int sampleCounter_ = 0;
  int updateInterval_ = 1;
  float currentPerturbation_ = 0.0f;
  float depthScale_ = 0.0f;
  int modIndex_ = 0;
  int tapTableIdx_ = 0;
  int tapPos_ = 0;
};

}  // namespace bbd
