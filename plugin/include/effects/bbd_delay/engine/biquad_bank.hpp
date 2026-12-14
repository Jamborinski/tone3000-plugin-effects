#pragma once
// 16-entry monotonic lowpass damper bank for the BBD delay feedback path.
//
// Tone = brightness (house semantics, aligned with Help.cpp and the P20 tone
// test): tone 0 = dark (the 400 Hz lowpass entry damps the repeats), tone 1 =
// bright (the 12 kHz entry passes them). The bank is one RBJ Butterworth
// lowpass (Q = 1/sqrt(2)) per index, cutoff sweeping geometrically
// 400 Hz -> 12 kHz -- strictly monotonic, |H| <= 1 everywhere, exact null at
// Nyquist (see BiquadBankCoeffs::build() in coeff_store.hpp for the design
// and for why the old tan-based RHP-zero bank had to go).
//
// There is NO separate damping scalar (P2): the Feedback knob alone owns the
// loop decay. Each entry's |H| <= 1 plus the 0.99 feedback cap bound the loop
// gain below 1 at every Tone.
//
// W10 (lessons.md:46): switching bank entries resets the newly activated
// filter's DF2T state, so a live Tone move can never inject a stale-state pop
// into the feedback loop.

#include "coeff_store.hpp"

namespace bbd {

// Single biquad filter (Direct Form II transposed).
struct Biquad {
  float b0 = 1, b1 = 0, b2 = 0;
  float a1 = 0, a2 = 0;
  float x1 = 0, x2 = 0;  // DF2T state

  void setCoeffs(float _b0, float _b1, float _b2, float _a1, float _a2) {
    b0 = _b0; b1 = _b1; b2 = _b2;
    a1 = _a1; a2 = _a2;
  }

  void reset() { x1 = 0; x2 = 0; }

  float process(float x) {
    const float y = b0 * x + x1;
    x1 = b1 * x - a1 * y + x2;
    x2 = b2 * x - a2 * y;
    return y;
  }
};

// The 16-biquad damping bank.
class BiquadBank {
 public:
  void prepare(const BiquadBankCoeffs& coeffs) {
    for (int i = 0; i < kBiquadBankSize; ++i) {
      filters_[i].setCoeffs(coeffs.bank[i].b0, coeffs.bank[i].b1,
                            coeffs.bank[i].b2, coeffs.bank[i].a1,
                            coeffs.bank[i].a2);
    }
  }

  void reset() {
    for (int i = 0; i < kBiquadBankSize; ++i)
      filters_[i].reset();
  }

  void setTone(double tone) {
    // Tone = brightness: tone 0..1 maps monotonically to the bank index
    // (0 = dark/400 Hz lowpass, 15 = bright/12 kHz). No damping scalar:
    // the Fb knob owns the decay (P2).
    //
    // 2026-12 repeat-retune (user: the repeats "seem weak vs the first sound
    // and vs the other effects' feedback knobs"): the map is a cubic ease-out,
    // NOT the old linear tone*15. The old linear mid (tone 0.5 -> idx 8,
    // fc 2.45 kHz) ate the FIRST recirculation ~-13 dB on broadband material
    // (cross-effect bench: r2-r1 -13.0 dB vs the -0.9..-2.5 dB sibling band),
    // while a real BBD holds repeat LEVEL and degrades only COLOR per
    // generation. The curve keeps both endpoints EXACT (0 -> idx 0 dark,
    // 1 -> idx 15 bright), stays strictly monotonic, keeps a dark region
    // below tone ~0.1 (0.1 -> idx 4, fc 991 Hz), and lands the factory mid
    // at idx 13 (first bite ~-4.5 dB, sibling band; |H(8 kHz)| -3.5 dB/pass
    // keeps the per-generation darkening). Per-entry |H| <= 1 is untouched:
    // the 0.99 feedback cap still bounds the loop at every tone.
    const double t = tone < 0.0 ? 0.0 : (tone > 1.0 ? 1.0 : tone);
    const double u = 1.0 - t;
    int idx =
        static_cast<int>((1.0 - u * u * u) * (kBiquadBankSize - 1) + 0.5);
    if (idx < 0) idx = 0;
    if (idx >= kBiquadBankSize) idx = kBiquadBankSize - 1;
    if (idx != bankIndex_) {
      // W10 (lessons.md:46): the newly activated entry's DF2T state is stale
      // from whenever it last ran -- zero it before it enters the loop so a
      // live Tone move can never inject a state pop. The entry being reset is
      // idle (bankIndex_ still points at the old filter), so this is safe
      // against process().
      filters_[idx].reset();
      bankIndex_ = idx;
    }
  }

  // Process a sample through the active lowpass. Damping ≡ 1.0 (P2): the
  // feedback scalar was removed from the multiplicative loop. The ±10 clamp
  // and isfinite guard remain as a last-resort safety net.
  float process(float x) {
    float y = filters_[bankIndex_].process(x);
    // Safety clamp: prevent the feedback from running away.
    if (y > 10.0f) y = 10.0f;
    if (y < -10.0f) y = -10.0f;
    if (!std::isfinite(y)) y = 0.0f;
    return y;
  }

 private:
  Biquad filters_[kBiquadBankSize]{};
  int bankIndex_ = 0;
};

}  // namespace bbd
