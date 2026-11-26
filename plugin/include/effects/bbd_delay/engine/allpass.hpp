#pragma once
// 5-stage write allpass (32-sample window) for the BBD delay engine.
//
// The write allpass colors the signal before it enters the delay line,
// creating the frequency-dependent phase response characteristic of BBD
// analog devices. The 5 stages form a cascade of 1st-order allpass
// sections.
//
// Each stage is a true 1st-order allpass:
//   y[n] = c*x[n] + x[n-1] - c*y[n-1]
// The coefficient `c` for each stage is derived from the FIR prototype
// (see AllpassCoeffs in coeff_store.hpp).

#include "coeff_store.hpp"

namespace bbd {

class WriteAllpass {
 public:
  void prepare() {
    for (int s = 0; s < kAllpassStages; ++s) {
      xPrev_[s] = 0.0f;
      yPrev_[s] = 0.0f;
    }
  }

  void reset() { prepare(); }

  // Process one sample through the 5-stage allpass cascade.
  // `x` is the input sample; `scale` (0..1) sets the coloration amount:
  // scale <= 0 is a TRUE bypass (returns x untouched -- zeroing the
  // coefficients instead would turn each 1st-order stage into a 1-sample
  // delay); 0 < scale < 1 uses c·scale as the stage coefficient (|c·scale| <
  // 1 keeps every stage stable); 1 = full coloration. A 1st-order allpass
  // is unity-gain, so no level/DC shift is introduced.
  float process(float x, float scale) {
    if (scale <= 0.0f)
      return x;
    if (scale > 1.0f)
      scale = 1.0f;
    float val = x;
    for (int s = 0; s < kAllpassStages; ++s) {
      const float c = coeffs_.c[s] * scale;
      // True 1st-order allpass: y[n] = c*x[n] + x[n-1] - c*y[n-1]
      const float y = c * val + xPrev_[s] - c * yPrev_[s];
      xPrev_[s] = val;
      yPrev_[s] = y;
      val = y;
    }
    return val;
  }

  void setCoeffs(const AllpassCoeffs& c) { coeffs_ = c; }

 private:
  float xPrev_[kAllpassStages]{};
  float yPrev_[kAllpassStages]{};
  AllpassCoeffs coeffs_{};
};

}  // namespace bbd
