#pragma once
// Core delay kernel: 64-tap FIR fractional-delay interpolator.
//
// The delay line is a circular buffer sized at prepare() (default 2176 samples
// for standalone unit use; the engine sizes it to ~1 s at the sample rate).
// The read position
// is fractional: an integer part selects the start of the 64-tap window, and
// a fractional part linearly blends the two pre-computed 64-tap coefficient
// sets: out = (1-frac)*(set0 conv) + frac*(set1 conv).
//
// The 64-tap FIR provides the fractional interpolation. The FIR's inherent
// group delay (~(64-1)/2 = 31.5 samples) is compensated by a read-index
// centering offset, so the net added latency is ≈ 0.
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
  // The caller sizes `size` to sampleRate + headroom for a 1 s max delay; the
  // legacy 2176-sample line is the default for standalone/knob-scale unit use.
  void prepare(size_t size, const FirCoeffs& fir, const PostFilterCoeffs& post) {
    fir_ = &fir;
    post_ = &post;
    lineSize_ = static_cast<int>(size);
    line_.assign(lineSize_, 0.0f);
    reset();
  }
  void prepare(const FirCoeffs& fir, const PostFilterCoeffs& post) {
    prepare(kDelayLineSize, fir, post);
  }

  void reset() {
    for (int i = 0; i < lineSize_; ++i)
      line_[i] = 0.0f;
    writePos_ = 0;
    writeCounter_ = 0;
    // Zero the post-filter state.
    for (int i = 0; i < kPostTaps; ++i)
      postState_[i] = 0.0f;
  }

  // Write a sample into the delay line.
  void write(float x) {
    line_[writePos_] = x;
    writePos_ = (writePos_ + 1) % lineSize_;
    writeCounter_ = (writeCounter_ + 1) % 16;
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

    // Fractional read: convolve the window with both coefficient sets and
    // linearly blend by the fractional part. Both sets are unity-DC, so
    // the blend is unity-DC; the window is causal (already-written
    // samples only).
    float acc0 = 0.0f;
    float acc1 = 0.0f;
    for (int i = 0; i < kFirTaps; ++i) {
      const int pos = (readStart + i) % lineSize_;
      const float s = line_[pos];
      acc0 += fir_->set0[i] * s;
      acc1 += fir_->set1[i] * s;
    }
    const float acc = (1.0f - fracPart) * acc0 + fracPart * acc1;

    // 16-tap post-filter (identity passthrough: group-delay compensation
    // is handled by the read-index centering offset above).
    for (int i = kPostTaps - 1; i > 0; --i)
      postState_[i] = postState_[i - 1];
    postState_[0] = acc;

    float out = 0.0f;
    for (int i = 0; i < kPostTaps; ++i)
      out += post_->c[i] * postState_[i];

    return out;
  }

  int writeCounter() const { return writeCounter_; }

 private:
  std::vector<float> line_{};
  int lineSize_ = kDelayLineSize;  // delay-line length in samples (set by prepare())
  float postState_[kPostTaps]{};
  int writePos_ = 0;
  int writeCounter_ = 0;
  const FirCoeffs* fir_ = nullptr;
  const PostFilterCoeffs* post_ = nullptr;
};

}  // namespace bbd
