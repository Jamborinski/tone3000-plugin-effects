#pragma once
// Core delay kernel: 64-tap FIR fractional-delay interpolator.
//
// The delay line is a circular buffer sized at prepare() (default 2176 samples
// for standalone unit use; the engine sizes it to ~2 s at the sample rate).
// The read position is fractional: an integer part selects the start of the
// 64-tap window, and a fractional part linearly blends the two pre-computed
// 64-tap coefficient sets: out = (1-frac)*(set0 conv) + frac*(set1 conv).
//
// Both sets are windowed-sinc fractional-delay kernels (near-0 dB magnitude,
// linear phase; see FirCoeffs in coeff_store.hpp). Their inherent group delay
// is compensated by a read-index centering offset, so the net added latency is
// ≈ 0 (residual +0.5 samples, causal).
//
// Both coefficient sets are unity-DC, so the blend is unity-DC as well.
// The window only touches already-written samples (no look-ahead).

#include "coeff_store.hpp"

#include <vector>

namespace bbd {

class DelayKernel {
 public:
  // Read-index centering offset: compensates for the 64-tap FIR's inherent
  // group delay of (64-1)/2 = 31.5 samples. Using 31 (floor) keeps the
  // residual at +0.5 samples (no look-ahead).
  static constexpr int kCenteringOffset = (kFirTaps - 1) / 2;

  // Size the delay line to `size` samples and prepare the DSP components.
  // The caller sizes `size` to sampleRate + headroom for the max delay; the
  // legacy 2176-sample line is the default for standalone/knob-scale unit use.
  void prepare(size_t size, const FirCoeffs& fir) {
    fir_ = &fir;
    lineSize_ = static_cast<int>(size);
    line_.assign(lineSize_, 0.0f);
    reset();
  }
  void prepare(const FirCoeffs& fir) { prepare(kDelayLineSize, fir); }

  void reset() {
    for (int i = 0; i < lineSize_; ++i)
      line_[i] = 0.0f;
    writePos_ = 0;
  }

  // Write a sample into the delay line.
  void write(float x) {
    line_[writePos_] = x;
    writePos_ = (writePos_ + 1) % lineSize_;
  }

  // Read a sample from the delay line at a fractional delay `delay` samples
  // back from the current write position. `perturbation` is the modulation
  // perturbation added to the read position.
  float read(float delay, float perturbation) {
    const float totalDelay = delay + perturbation;
    // Clamp the delay to a safe range.
    const float maxDelay = static_cast<float>(lineSize_ - kFirTaps - 1);
    const float clamped = (totalDelay < 1.0f) ? 1.0f :
                          (totalDelay > maxDelay) ? maxDelay : totalDelay;

    // Integer and fractional parts.
    const int intPart = static_cast<int>(clamped);
    const float fracPart = clamped - static_cast<float>(intPart);

    // Read start position: centered on the delay position to compensate
    // for the FIR's group delay. The 64-tap window is centered at
    // readStart + kCenteringOffset, which aligns with writePos_ - intPart.
    int readStart = (writePos_ - intPart - 1 - kCenteringOffset) % lineSize_;
    if (readStart < 0) readStart += lineSize_;

    // Fractional read: convolve the window with both windowed-sinc
    // fractional-delay sets and linearly blend by the fractional part. Both
    // sets are unity-DC, so the blend is unity-DC; the window is causal
    // (already-written samples only).
    float acc0 = 0.0f;
    float acc1 = 0.0f;
    for (int i = 0; i < kFirTaps; ++i) {
      const int pos = (readStart + i) % lineSize_;
      const float s = line_[pos];
      acc0 += fir_->set0[i] * s;
      acc1 += fir_->set1[i] * s;
    }
    return (1.0f - fracPart) * acc0 + fracPart * acc1;
  }

 private:
  std::vector<float> line_{};
  int lineSize_ = kDelayLineSize;  // delay-line length in samples (set by prepare())
  int writePos_ = 0;
  const FirCoeffs* fir_ = nullptr;
};

}  // namespace bbd
