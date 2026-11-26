#pragma once
// 16 RHP-zero biquad damping bank for the BBD delay feedback path.
//
// The bank provides frequency-selective damping in the feedback loop.
// Each biquad is a 1st-order resonant filter with a right-half-plane zero,
// spaced at 15° (π/12) frequency steps.
//
// The `tone` parameter selects which biquad in the bank is active and how
// much damping it applies. Higher tone = less damping (brighter feedback).
//
// Coefficients are the 1st-order RHP-zero shape built in
// BiquadBankCoeffs::build() (coeff_store.hpp):
//   t = tan(w0), scale = 1/(t+1)
//   b0 = scale*t, b1 = scale, b2 = scale*t*sqrt(2)
//   a1 = scale*sqrt(2), a2 = 0
// With a2 = 0 the single pole sits at z = -a1, and a pole-radius guard
// keeps |a1| < 1 so every entry of the bank is stable. Indices with
// w0 >= 90° are mapped to w_stable = |pi - w0| before the tan-based
// shape is applied, since tan is negative/undefined there.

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
    // tone 0..1 maps to a bank index (0..15) and a damping amount.
    // tone=0 (dark) → low bank index (low-frequency damping),
    //   strong damping.
    // tone=1 (bright) → high bank index (high-frequency damping),
    //   weak damping.
    bankIndex_ = static_cast<int>(tone * (kBiquadBankSize - 1) + 0.5);
    if (bankIndex_ < 0) bankIndex_ = 0;
    if (bankIndex_ >= kBiquadBankSize) bankIndex_ = kBiquadBankSize - 1;
    // Damping amount: tone=0 → 0.3 (strong), tone=1 → 0.05 (weak).
    // The damping is multiplied into the feedback signal before the biquad,
    // ensuring the loop gain stays < 1 for stability.
    damping_ = static_cast<float>(0.3 - tone * 0.25);
  }

  // Process a sample through the active biquad with the current damping.
  // Includes a safety clamp to prevent feedback runaway.
  float process(float x) {
    const float damped = x * damping_;
    float y = filters_[bankIndex_].process(damped);
    // Safety clamp: prevent the feedback from running away.
    if (y > 10.0f) y = 10.0f;
    if (y < -10.0f) y = -10.0f;
    if (!std::isfinite(y)) y = 0.0f;
    return y;
  }

 private:
  Biquad filters_[kBiquadBankSize]{};
  int bankIndex_ = 0;
  float damping_ = 0.25f;
};

}  // namespace bbd
