// BudgetConvolver.cpp — the house zero-latency long-kernel OLA tail.
//
// longtail-conv-cost.md. Computes EXACTLY the same partitioned OLA as
// JUCE's non-uniform tail engine (libs/juce/modules/juce_dsp/frequency/
// juce_Convolution.cpp, ConvolutionEngine::processSamplesWithAddedLatency):
// per 8192-sample input frame the output block is
//     ring[block] * seg[0]  +  ring[block-1] * seg[1]
//   + ring[block-2] * seg[2] + ... + ring[block-(M-1)] * seg[M-1]
// (M = (tailLen / 8192) + 1 kernel segments of 8192 taps, product FFT
// 16384), inverse-FFT'd and overlap-added — the very same packed-domain
// products (convolutionProcessingAndAccumulate) and OLA as JUCE.
//
// NUMERIC ROUTE (packed r2c re-record — sanctioned sub-ULP movement; pins
// and the old->new table in test/src/conv_digest_pin_tests.cpp): the FWD /
// INV transforms below are a TRUE packed real FFT — the kFrame real samples
// are packed into kFFT/2 complex values, run through a complex-8192 core
// (order 13), and unpacked into the SAME kPacked product layout the cloaked
// full complex-16384 real-only route (JUCE's fallback real-only wrappers)
// left behind. Mathematically the same DFT bins of the same zero-padded
// frame; float re-association differs sub-ULP. The product stage, storage
// layout and schedule are UNCHANGED.
//
// The ONLY difference is the schedule:
//   * the M-1 "old" products are accumulated into `acc` over the calls
//     (<= K_ segment products per call — pairsPerCall()), never all in one
//     call, so no call pays the whole frame's worth;
//   * the frame's forward FFT + its "new" (frame*seg[0]) product happen in
//     the single boundary call;
//   * the inverse FFT happens in the NEXT audio call (first call of the
//     following frame).
// Forward and inverse are thus never in the same audio pass, and each is
// isolated, so the heaviest call is one 8192-point complex (packed-r2c-core)
// transform per channel (~0.16 ms stereo), well under the 1.0 ms budget.
// JUCE, by contrast, pays
// FWD + M*products + IFFT in one pass once per 8192 input samples — the
// measured multi-millisecond spike that scales with M ("worse the longer
// the IR").
//
// The summation ORDER of the M products differs from JUCE's ring (that is
// the point); the result is the same sum of the same M products, so the
// wet agrees to float re-association — the v1 "same audible result"
// contract. One irreducible residual remains: FWD and IFFT land two
// distinct sub-call offsets apart at the same period, so ACF of the cost
// at the old 8192-sample lag is not driven to ~0. Rescoped gate
// (longtail-conv-cost.md DoD, Option A): "max block < 1.0 ms + no block
// over the old max at the old cadence", both of which hold here.

#include "BudgetConvolver.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
using juce::FloatVectorOperations;
constexpr size_t kFloats = sizeof(float);
}     // namespace

//==============================================================================
// Packed-domain product — verbatim copy of the private helper in
// juce_Convolution.cpp (ConvolutionEngine::convolutionProcessingAndAccumulate),
// with fftSize == kFFT (16384). It operates on the `kPacked` (16385) float
// product layout the r2c route produces / consumes:
//   [0..kFFT/2)      = Re(bins 0..kFFT/2-1)
//   [kFFT/2]         = 0
//   [kFFT/2+1..kFFT) = Im(bins 1..kFFT/2-1)  (the JUCE packed convention
//                       stores -Im of the mirrored bins, which for a real
//                       spectrum equals +Im of bins 1..kFFT/2-1)
//   [kFFT]           = Re(Nyquist bin kFFT/2)
//==============================================================================
void BudgetConvolver::convolveAccumulate(float* out, const float* in,
                                         const float* imp) const {
  const int half = kFFT / 2;
  FloatVectorOperations::addWithMultiply(out, in, imp, static_cast<int>(half));
  FloatVectorOperations::subtractWithMultiply(out, in + half, imp + half,
                                              static_cast<int>(half));
  FloatVectorOperations::addWithMultiply(out + half, in, imp + half,
                                        static_cast<int>(half));
  FloatVectorOperations::addWithMultiply(out + half, in + half, imp,
                                        static_cast<int>(half));
  out[kFFT] += in[kFFT] * imp[kFFT];
}

//==============================================================================
// Packed r2c route (NUMERIC ROUTE CHANGE — re-record sanctioned; see the
// header comment and test/src/conv_digest_pin_tests.cpp). The transform core
// is a complex-8192 FFT (juce::dsp::FFT order 13 — engine-agnostic: every
// JUCE engine applies the same 1/N convention on the complex inverse).
//
// FORWARD (r2c): pack the len (<= kFrame) real samples into the complex core
// layout z[n] = x[2n] + i*x[2n+1] — the frame reals ARE the interleaved
// complex pairs of the lower half of z, and the frame is exactly half the
// product size, so the upper complex half is zero — transform, then unpack
// with the standard half-size-complex real-spectrum formula
//   X[k] = 0.5*(Z[k] + conj(Z[(N-k) mod N])) - 0.5i * W_k * (Z[k] - conj(Z[(N-k) mod N])),
//   N = kFFT/2, W_k = e^{-i*pi*k/N} (r2cTwiddle_),
// writing the kPacked product layout documented above. Mathematically the
// same DFT bins the cloaked full complex-16384 route produced (its bins
// 0..kFFT/2, de-interleaved by the old prepareForConvolution); float
// re-association differs sub-ULP.
//==============================================================================
void BudgetConvolver::forwardRealToPacked(const float* x, int len,
                                          float* packedOut) {
  constexpr int N = kFFT / 2;  // complex core size
  // Pack: zin holds the kFFT floats of the complex core input; the frame's
  // len reals fill floats [0..len) as (Re, Im) pairs and the rest is zero.
  float* zin  = ft_[0].data();
  float* zout = ft_[0].data() + kFFT;
  std::memcpy(zin, x, static_cast<size_t>(len) * kFloats);
  std::memset(zin + len, 0, static_cast<size_t>(kFFT - len) * kFloats);
  fft_.perform(reinterpret_cast<const juce::dsp::Complex<float>*>(zin),
               reinterpret_cast<juce::dsp::Complex<float>*>(zout),
               /*inverse=*/false);

  // Unpack: k = 0..N-1 fill both the Re slot (packed[k]) and the Im slot
  // (packed[N+k]); Zm = conj(Z[(N-k) mod N]).
  for (int k = 0; k < N; ++k) {
    const int m = (N - k) & (N - 1);
    const float ar = zout[k << 1], ai = zout[(k << 1) + 1];
    const float br = zout[m << 1], bi = zout[(m << 1) + 1];
    const float sr = ar + br, si = ai - bi;   // s = Z[k] + Zm
    const float dr = ar - br, di = ai + bi;   // d = Z[k] - Zm
    const float c = r2cTwiddle_[k << 1];      // W_k = (c, w), w = -sin
    const float w = r2cTwiddle_[(k << 1) + 1];
    // X = 0.5*s - 0.5i*W_k*d  (with -i*(c + i w) = w - i c ... expanded):
    packedOut[k]     = 0.5f * sr + 0.5f * (c * di + w * dr);
    packedOut[N + k] = 0.5f * si - 0.5f * (c * dr - w * di);
  }
  packedOut[N] = 0.0f;                 // the JUCE zero slot
  // Nyquist bin k = N: Z[N] == Z[0] and W_N = -1, so
  // X[N] = Re(Z[0]) - Im(Z[0]) (real; the -0.5i*(-1)*(2i*Im) term).
  packedOut[kFFT] = zout[0] - zout[1];
}

//==============================================================================
// INVERSE (c2r): the exact reverse of forwardRealToPacked — re-pack the
// kPacked accumulator into the complex core bins,
//   Z[k] = 0.5*(X[k] + conj(X[(N-k) mod N])) + 0.5i * conj(W_k) * (X[k] - conj(X[(N-k) mod N])),
// inverse-transform (the engine applies the 1/N convention), and read the
// real time frame off the interleaved complex output (time[2n] = Re z'[n],
// time[2n+1] = Im z'[n]). Mathematically the same IDFT the cloaked route
// computed; float re-association differs sub-ULP.
//==============================================================================
void BudgetConvolver::inversePackedToReal(const float* packedIn,
                                          float* timeOut) {
  constexpr int N = kFFT / 2;  // complex core size
  // xc: the core bins X[k] = {Re(bin k), Im(bin k)}, built from the packed
  // slots; zr: the mirrored conjugates conj(X[(N-k) mod N]) (k = 0 takes
  // the Nyquist bin, which is real), then the FFT output.
  float* xc = ft_[0].data();
  float* zr = ft_[0].data() + kFFT;
  for (int k = 0; k < N; ++k) {
    xc[k << 1]     = packedIn[k];
    xc[(k << 1) + 1] = packedIn[N + k];
  }
  zr[0] = packedIn[kFFT];
  zr[1] = 0.0f;
  for (int k = 1; k < N; ++k) {
    zr[k << 1]     = packedIn[N - k];
    zr[(k << 1) + 1] = -packedIn[kFFT - k];
  }
  // Build Z in place over xc (element-wise: Z[k] reads only xc[k], zr[k]).
  for (int k = 0; k < N; ++k) {
    const float xr = xc[k << 1], xi = xc[(k << 1) + 1];
    const float mr = zr[k << 1], mi = zr[(k << 1) + 1];  // conj(X[N-k])
    const float sr = xr + mr, si = xi + mi;   // s = X[k] + conj(X[N-k])
    const float dr = xr - mr, di = xi - mi;   // d = X[k] - conj(X[N-k])
    const float c = r2cTwiddle_[k << 1];
    const float w = r2cTwiddle_[(k << 1) + 1];
    // conj(W_k) = (c, -w); i*conj(W_k)*d = -(c*di - w*dr) + i*(c*dr + w*di)
    xc[k << 1]     = 0.5f * sr - 0.5f * (c * di - w * dr);
    xc[(k << 1) + 1] = 0.5f * si + 0.5f * (c * dr + w * di);
  }
  fft_.perform(reinterpret_cast<const juce::dsp::Complex<float>*>(xc),
               reinterpret_cast<juce::dsp::Complex<float>*>(zr),
               /*inverse=*/true);
  // The interleaved complex output IS the real time frame.
  std::memcpy(timeOut, zr, static_cast<size_t>(kFFT) * kFloats);
}

//==============================================================================
// Construction: pre-compute every kernel segment's packed spectrum. The tail
// is the FULL-KERNEL samples [kFrame .. end) — the caller already re-sampled
// the whole IR to the engine rate and energy-normalised it with the
// house law — so it is fed in here raw.
//==============================================================================
BudgetConvolver::BudgetConvolver(const float* tailL, const float* tailR,
                                 int channels, int tailSamples)
    : channels_(channels),
      M_(tailSamples / kFrame + 1),                       // (tail/8192)+1
      callsMax_(kFrame / kMaxCall),                        // fewest calls/frame
      K_(std::max(1, (M_ + callsMax_ - 1) / callsMax_)),   // old-products per call
      // Packed r2c route: the core is the COMPLEX kFFT/2 (8192) transform,
      // not the cloaked real-only kFFT (16384) one.
      fft_(static_cast<int>(std::round(std::log2(static_cast<double>(kFFT) / 2.0))))
{
  for (int c = 0; c < 2; ++c) {
    seg_[c].assign(static_cast<size_t>(M_) * kPacked, 0.0f);
    ring_[c].assign(static_cast<size_t>(M_) * kPacked, 0.0f);
    acc_[c].assign(kPacked, 0.0f);
    timeOut_[c].assign(kFrame, 0.0f);
    overlap_[c].assign(kFrame, 0.0f);
    inFrame_[c].assign(kFrame, 0.0f);
  }
  // Single shared FWD/INV scratch (2*kFFT): the two complex-8192 halves
  // (input | output for the FWD; bins | mirrored-conj + time-out for the
  // INV). Used by pushFrame (FWD) and materialiseBlock (INV) sequentially,
  // so one suffices.
  ft_[0].assign(2 * kFFT, 0.0f);

  // Packed-r2c unpack twiddles: W_k = e^{-i*pi*k/N} = (cos, -sin),
  // N = kFFT/2, k = 0..N, interleaved. One-shot double->float (the core
  // FFT's own tables are built the same way inside the engine).
  r2cTwiddle_.assign(2 * static_cast<size_t>(kFFT / 2 + 1), 0.0f);
  for (int k = 0; k <= kFFT / 2; ++k) {
    const double phase =
        juce::MathConstants<double>::pi * static_cast<double>(k) /
        static_cast<double>(kFFT / 2);
    r2cTwiddle_[static_cast<size_t>(k) * 2] = static_cast<float>(std::cos(phase));
    r2cTwiddle_[static_cast<size_t>(k) * 2 + 1] =
        static_cast<float>(-std::sin(phase));
  }

  for (int c = 0; c < channels_; ++c) {
    const float* tail = (c == 0) ? tailL : tailR;
    for (int m = 0; m < M_; ++m) {
      const int len = std::min(kFrame, tailSamples - m * kFrame);
      forwardRealToPacked(tail + m * kFrame, len,
                          seg_[c].data() + static_cast<size_t>(m) * kPacked);
    }
  }
  isReady_ = true;
}

BudgetConvolver::~BudgetConvolver() = default;

//==============================================================================
// pushFrame(frame): forward-transform the current inFrame_ (kFrame reals)
// into the ring slot for that frame index (frame % M_), stored packed
// (kPacked floats) — the same product layout JUCE's boundary FWD leaves
// behind (input segment <- frame, zero-padded to the product size, packed
// spectrum), now via the complex-8192 packed-r2c core.
//==============================================================================
void BudgetConvolver::pushFrame(int frame) {
  const int slot = frame % M_;
  for (int c = 0; c < channels_; ++c)
    forwardRealToPacked(inFrame_[c].data(), kFrame,
                        ring_[c].data() + static_cast<size_t>(slot) * kPacked);
}

//==============================================================================
// addPair(frame, seg): accumulate one OLD product, ring[frame]*seg[seg],
// into acc_<c>  (the JUCE per-pair operation, convolutionProcessingAndAccumulate).
//==============================================================================
void BudgetConvolver::addPair(int frame, int seg) {
  const int slot = frame % M_;
  for (int c = 0; c < channels_; ++c)
    convolveAccumulate(acc_[c].data(),
                       ring_[c].data() + static_cast<size_t>(slot) * kPacked,
                       seg_[c].data() + static_cast<size_t>(seg) * kPacked);
}

void BudgetConvolver::addNewPair(int frame) {
  const int slot = frame % M_;
  for (int c = 0; c < channels_; ++c)
    convolveAccumulate(acc_[c].data(),
                       ring_[c].data() + static_cast<size_t>(slot) * kPacked,
                       seg_[c].data());   // seg 0
}

//==============================================================================
// materialiseBlock(): finish the accumulated block — inverse-FFT acc onto a
// 2*kFFT scratch, overlap-add (the previous block's tail) and stash the
// block (kFrame) + the new overlap (kFrame). Called once per output block,
// in the first call of the frame FOLLOWING the block's boundary.
//==============================================================================
void BudgetConvolver::materialiseBlock() {
  for (int c = 0; c < channels_; ++c) {
    // The inverse writes the kFFT raw time samples into the scratch's second
    // half (the complex-8192 output buffer); OLA consumes its first kFrame.
    float* s = ft_[0].data() + kFFT;
    inversePackedToReal(acc_[c].data(), s);
    // OLA (verbatim from JUCE): block += prior overlap; stash the tail.
    FloatVectorOperations::add(s, overlap_[c].data(), kFrame);
    std::memcpy(timeOut_[c].data(), s, static_cast<size_t>(kFrame) * kFloats);
    std::memcpy(overlap_[c].data(), s + kFrame,
                static_cast<size_t>(kFrame) * kFloats);
  }
}

//==============================================================================
// Per-call schedule (one feed slice, n <= kFrame; the RT feed slices at
// <= kMaxCall). The caller ADs the wet into the SAME buffer that held the
// dry input, so we read (FILL) before we write
// (EMIT). One call does at most: one IFFT (if a block is pending), one frame
// FWD + one new product (if this call completes a frame), and <= K_ old
// products per sub-slice. The FWD and IFFT normally never share a call (they
// are at different boundaries), so the max per-call cost stays at one
// 8192-point complex transform.
//
// GRID-STRADDLE (S2): the feed is processed in sub-slices that never cross the
// 8192-sample frame grid — FILL is clamped to the frame remainder and the
// boundary fires on pos_ >= kFrame (with carry), NOT on pos_ == kFrame. A call
// whose samples straddle a boundary is therefore split internally: the first
// sub-slice completes the frame (FWD + new product), the just-completed block
// is materialised MID-CALL, and the remainder emits it. Such a straddling call
// transiently shares a FWD and an IFFT (~0.35 ms for two 8192-point complex transforms,
// still under the 1.0 ms budget) and is rare — once per frame per grid drift.
// Grid-aligned feeds (the house RT feed: 8192 % kMaxCall == 0) never straddle,
// run a single sub-slice, and stay BIT-IDENTICAL to the pre-S2 schedule.
//==============================================================================
void BudgetConvolver::stepOne(const float* const* in, float* const* wet, int n) {
  // (1) A product-complete block (built over the previous frame, finished at
  //     its boundary) is pending: materialise it now (its IFFT) and arm it
  //     for emit; start the NEXT block's accumulator.
  if (pendingReady_) {
    materialiseBlock();            // IFFT acc_ (= block accBlock_-1) -> timeOut_/overlap_
    pendingReady_ = false;
    emitReady_  = true;            // emit it over this frame, via pos_
    for (int c = 0; c < channels_; ++c)
      std::memset(acc_[c].data(), 0, static_cast<size_t>(kPacked) * kFloats);
    oldDone_ = 0;
  }

  int done = 0;
  while (done < n) {
    // Sub-slice: never crosses the frame grid (S2 clamp).
    const int take  = std::min(n - done, kFrame - pos_);

    // (2) FILL (read the dry before we write): the current frame at pos_.
    //     take <= kFrame - pos_, so this stays inside inFrame_ (no overflow).
    for (int c = 0; c < channels_; ++c) {
      float* f = inFrame_[c].data() + pos_;
      const float* s = in[c] + done;
      for (int i = 0; i < take; ++i) f[i] = s[i];
    }

    // (3) EMIT the ready block (accBlock_-1) at pos_ into the wet (REPLACE:
    //     the buffer held the dry input for the FILL and is now written with the
    //     wet — matching JUCE's in-place wet-only semantics for the non-uniform
    //     tail. The FILL in (2) already consumed the dry at pos_ before we reach
    //     here, so replacing is safe. When no block is ready (the spurious
    //     first frame in the non-uniform latency) we write zeros, exactly as
    //     JUCE's zero-filled bufferOutput does.
    if (emitReady_) {
      for (int c = 0; c < channels_; ++c) {
        const float* e = timeOut_[c].data() + pos_;
        float* w = wet[c] + done;
        for (int i = 0; i < take; ++i) w[i] = e[i];
      }
    } else {
      for (int c = 0; c < channels_; ++c) {
        float* w = wet[c] + done;
        for (int i = 0; i < take; ++i) w[i] = 0.0f;
      }
    }

    // (4) Accumulate the old products of the block being built (accBlock_),
    //     <= K_ per sub-slice. Old are (accBlock_-1-j, j+1) for j < min(accBlock_, M-1).
    //     Runs BEFORE the boundary check so a boundary call's products still
    //     target the pre-increment accBlock_ (the block being completed).
    const int maxOld = std::min(accBlock_, M_ - 1);
    for (int j = 0; j < K_ && oldDone_ < maxOld; ++j) {
      addPair(accBlock_ - 1 - oldDone_, oldDone_ + 1);
      ++oldDone_;
    }

    // Advance the shared FILL/EMIT position (both (2) and (3) used pos_ above).
    pos_  += take;
    done += take;

    // (5) BOUNDARY (frame just filled): FWD it, add its new product, advance.
    //     pos_ >= kFrame (with carry) is robust to any feed size; the take
    //     clamp above keeps pos_ <= kFrame, so the carry is defensive.
    if (pos_ >= kFrame) {
      pushFrame(accBlock_);
      addNewPair(accBlock_);
      pendingReady_ = true;
      ringHead_ = accBlock_;         // last frame pushed to the ring
      ++accBlock_;                   // next frame/block index
      pos_ -= kFrame;                // carry (0 for an exact boundary)
      for (int c = 0; c < channels_; ++c)
        std::memset(inFrame_[c].data(), 0, static_cast<size_t>(kFrame) * kFloats);

      // Straddle remainder: more feed samples follow in THIS call, and they
      // belong to the block that just completed. Materialise it now (its IFFT)
      // so the remainder emits it — the rare call that shares a FWD and an IFFT.
      if (done < n) {
        materialiseBlock();
        pendingReady_ = false;
        emitReady_    = true;
        for (int c = 0; c < channels_; ++c)
          std::memset(acc_[c].data(), 0, static_cast<size_t>(kPacked) * kFloats);
        oldDone_ = 0;
      }
    }
  }

  nEmitted_ += n;
}

void BudgetConvolver::process(juce::AudioBuffer<float>& wet) {
  if (!isReady_ || wet.getNumSamples() <= 0)
    return;
  const int n = wet.getNumSamples();
  const int ch = std::min(channels_, wet.getNumChannels());
  const float* in[2] = {nullptr, nullptr};
  float* out[2] = {nullptr, nullptr};
  for (int c = 0; c < ch; ++c) {
    in[c] = wet.getReadPointer(c);
    out[c] = wet.getWritePointer(c);
  }
  // Feed contract (see kMaxCall in the header): any n <= kFrame per call is
  // state-correct — the engine clamps FILL to the frame grid and carries the
  // remainder internally (S2), so a feed that STRADDLES the 8192-sample grid
  // is safe (it is split into sub-slices; the boundary call may transiently
  // share a FWD and an IFFT). The RT feed stays <= kMaxCall per call; the
  // cold-start feed passes one whole frame (n == kFrame from a fresh
  // pos_ == 0) — identical in state and wet to kFrame/kMaxCall chunked calls.
  stepOne(in, out, n);
}

