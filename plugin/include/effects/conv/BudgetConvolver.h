// BudgetConvolver.h — the house zero-latency long-kernel OLA tail.
//
// longtail-conv-cost.md: JUCE's non-uniform engine
// (libs/juce/modules/juce_dsp/frequency/juce_Convolution.cpp,
// `processSamplesWithAddedLatency`) is already a spread schedule at the
// frame level — each 8192-sample input frame pairs with every one of the
// N = tailLen/8192 kernel segments — but it executes the frame's forward
// FFT, ALL (N-1) outstanding frame/segment products, AND the inverse FFT
// in the single boundary call, once per 8192 input samples (~5.9 Hz at 48
// kHz). That is the measured multi-millisecond spike, and it scales with N
// ("worse the longer the IR").
//
// This engine does the SAME per-pair math as JUCE, with a different
// SCHEDULE only: the kPacked product layout and the 5-op convolveAccumulate
// form still mirror the JUCE NonUniform conventions (verbatim
// ConvolutionEngine::convolutionProcessingAndAccumulate). Kernel-segment
// spectrum prep once mirrored the JUCE ConvolutionEngine::
// prepareForConvolution / updateSymmetricFrequencyDomainData layout, but
// since the packed r2c re-record this engine has its own r2c/c2r route
// (forwardRealToPacked / inversePackedToReal) — those JUCE names survive as
// historical provenance only:
//
//   NUMERIC ROUTE (packed r2c re-record, sanctioned sub-ULP movement):
//   the transform core is a true packed real FFT — the kFrame real samples
//   are packed into kFFT/2 complex values and run through a complex-8192
//   core (order 13), unpacked into the SAME kPacked product layout the
//   cloaked full complex-16384 real-only route left behind (see
//   forwardRealToPacked / inversePackedToReal). Mathematically the same DFT
//   bins of the same zero-padded frame; float re-association differs sub-
//   ULP. The product stage, storage layout and OLA are UNCHANGED. Pins and
//   the old->new re-record table: test/src/conv_digest_pin_tests.cpp.
//
//   * one pending output block is accumulated into `acc` over many calls:
//     its (N-1) "old" frame/segment products are drawn at a bounded
//     per-call budget (<=K), never more than one 16384-bin product each,
//     so no call carries more than K segment products.
//   * the frame's FORWARD transform + the "new" (frame * seg 0) product
//     happen in the single boundary call; the INVERSE transform happens in
//     the NEXT call (first call of the following frame). Forward and inverse
//     are thus in different audio calls and each is isolated, so the
//     heaviest call is one 8192-point complex (packed-r2c-core) transform
//     per channel (~0.16 ms 2-ch), well under the 1.0 ms hard budget —
//     JUCE, by contrast, pays FWD + N*products + IFFT in one call.
//
// Alignment (verified verbatim against JUCE's non-uniform path): the tail
// delivers block b (b>=0) during frame (b+1); its first 8192 emitted
// samples are silent, so the zero-latency wet onset at sample 0 comes from
// the head engine (the first 8192 kernel taps, served separately by a JUCE
// uniform Convolution in ConvolutionReverb). Summation ORDER of the N pair
// products differs from JUCE's ring (that is the point); the result is the
// same sum of the same N products, so results agree to float re-association
// — the v1 "same audible result" contract. There is one irreducible
// residual: FWD and IFFT land at two distinct (but period-128-related)
// subcall offsets, so ACF of the cost at the old 8192-sample (128-call at
// n=64) lag is not driven to ~0. Rescoped gate (docs/tickets/
// longtail-conv-cost.md DoD, Option A) is "max block < 1.0 ms + no block
// over the old max at the old cadence", both of which hold.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "juce_dsp/juce_dsp.h"

class BudgetConvolver {
 public:
  // OLA grid (the house kIrNonUniformHeadSamples): input frame = kernel
  // segment = 8192 samples, product (real-transform) size = 16384 (JUCE uses
  // blockSize 8192, fftSize 16384 for the non-uniform tail with
  // headSizeInSamples 8192). The transform CORE is the complex-8192 packed
  // r2c (order 13); kFFT/kPacked remain the PRODUCT-domain sizes.
  static constexpr int kFrame = 8192;        // input frame / kernel segment
  static constexpr int kFFT = 16384;         // product (real-transform) size
  static constexpr int kPacked = kFFT + 1;   // packed product-domain length
  // The house RT feed slices at most kIrConvolverMaxBlockSize samples per
  // call (ChainBlock.h); kept here so the engine stays self-contained.
  // kMaxCall is that RT slice size (the per-call cost budget: K_ old
  // products, one transform per call) — NOT a hard engine limit. process()
  // takes any n <= kFrame per call from ANY grid position — the engine
  // clamps FILL to the frame and carries the remainder into the next call
  // (S2), so a call that straddles the 8192-sample frame grid (anchored at
  // the first sample fed) is state-correct: it is split into sub-slices
  // internally, and the boundary call may transiently share a FWD and an
  // IFFT. The cold-start feed (IRCabinet / ConvolutionReverb makeSlotState)
  // relies on the whole-frame case: one silence call of n == kFrame from a
  // fresh engine, state-identical to feeding the same frame in
  // kFrame/kMaxCall chunked calls.
  static constexpr int kMaxCall = 256;

  // `tailL`/`tailR`: the kernel TAIL (full-kernel samples headLen..end,
  // already re-sampled to the engine rate and energy-normalised with the
  // JUCE law — ConvolutionReverb / IRCabinet do both before splitting),
  // `channels` 1 or 2, `tailSamples` per channel (> 0). All per-segment
  // spectra are pre-computed here; the audio path only re-uses its small
  // fixed buffers (no per-call allocations after construction).
  BudgetConvolver(const float* tailL, const float* tailR, int channels,
                  int tailSamples);
  ~BudgetConvolver();

  // Audio thread, in-place: the buffer arrives holding the dry input (the
  // callers seed it — IRCabinet copies the dry into the tail buffer) and this
  // REPLACES that content with the tail wet (1 or `channels` channels,
  // wet.getNumSamples() <= kFrame per call — see the kMaxCall note for the
  // full feed contract); the first frame is emitted silent, exactly as JUCE's
  // zero-filled in-place wet-only bufferOutput. The head's output is not
  // touched here: the caller sums head + tail on top (IRCabinet / ConvolutionReverb).
  void process(juce::AudioBuffer<float>& wet);

  // Test/DoD hooks (longtail-conv-cost.md).
  int channels() const { return channels_; }
  int segments() const { return M_; }
  int pairsPerCall() const { return K_; }  // per-call old-product budget
  int callsPerFrame() const { return callsMax_; }
  int maxCallSlice() const { return kMaxCall; }
  // Debug: raw packed-domain access for cross-checking against JUCE.
  const float* segAt(int ch, int m) const { return seg_[ch].data() + (size_t)m * kPacked; }
  const float* ringAt(int ch, int m) const { return ring_[ch].data() + (size_t)m * kPacked; }

 private:
  BudgetConvolver(const BudgetConvolver&) = delete;
  BudgetConvolver& operator=(const BudgetConvolver&) = delete;

  // Packed-domain helpers mirroring juce_Convolution.cpp verbatim
  // (ConvolutionEngine::convolutionProcessingAndAccumulate). `s` has
  // kPacked floats: [0..kFFT/2) = Re(bins 0..kFFT/2-1), kFFT/2 = 0,
  // [kFFT/2+1..kFFT-1] = Im(bins 1..kFFT/2-1) (the JUCE packed convention
  // stores -Im of the mirrored bins), kFFT = Re(Nyquist bin kFFT/2).
  void convolveAccumulate(float* out, const float* in,
                          const float* imp) const;

  // Packed r2c route (NUMERIC ROUTE CHANGE — re-record sanctioned; pins in
  // test/src/conv_digest_pin_tests.cpp). forwardRealToPacked: pack the len
  // (<= kFrame) real samples into the complex-8192 core layout, transform,
  // unpack into the kPacked product layout above. inversePackedToReal: the
  // exact reverse — re-pack a kPacked accumulator into the core, inverse-
  // transform, and write the kFFT real time samples.
  // (Non-const: they drive the ft_ scratch, like the schedule methods.)
  void forwardRealToPacked(const float* x, int len, float* packedOut);
  void inversePackedToReal(const float* packedIn, float* timeOut);

  // Forward-FFT an input frame (stored in inFrame_<c>) and store its packed
  // spectrum into the ring cell for frame `frame`.
  void pushFrame(int frame);
  // Accumulate one old product (ring frame `frame` * segment `seg`) into
  // acc_<c>.
  void addPair(int frame, int seg);
  // Accumulate the "new" product (just-pushed frame `frame` * segment 0).
  void addNewPair(int frame);
  // Complete the accumulator for the next output block: inverse-FFT acc
  // into timeOut/overlap (one 8192-sample block + one 8192-sample overlap
  // tail), ready to be emitted starting at the call after this one.
  void materialiseBlock();

  // Per-call schedule, called for each feed slice (n <= kFrame; the RT
  // feed slices at <= kMaxCall).
  void stepOne(const float* const* in, float* const* wet, int n);

  int channels_ = 0;
  int M_ = 0;              // kernel segments = tailSamples/kFrame + 1 (JUCE)
  int callsMax_ = 1;       // kFrame / kMaxCall (fewest calls per frame)
  int K_ = 1;              // per-call old-product budget = ceil(M / callsMax)
                           // NOTE: must be declared after callsMax_ (init order
                           // = declaration order, and the ctor initializer for
                           // K_ reads callsMax_).

  // Per-channel, flat: index (cell) * kPacked + bin. Two arrays because we
  // support at most 2 channels; slot 1 is unused when mono.
  std::vector<float> seg_[2];     // M x kPacked kernel segment spectra
  std::vector<float> ring_[2];    // M x kPacked completed input-frame spectra
  std::vector<float> acc_[2];     // kPacked: the accumulating output block
  std::vector<float> timeOut_[2]; // kFrame: current output block (+ overlap)
  std::vector<float> overlap_[2]; // kFrame: OLA tail carry
  std::vector<float> inFrame_[2]; // kFrame: current input frame fill
  std::vector<float> ft_[2];      // 2*kFFT: complex-8192 transform scratch
                                  // (FWD: z-in | Z-out halves; INV: Xc-in |
                                  //  mirrored-Zr / time-out halves)
  // Packed-r2c unpack twiddles: W_k = e^{-i*pi*k/(kFFT/2)} = (cos, -sin),
  // k = 0..kFFT/2, interleaved (2 floats per k); built once in the ctor.
  std::vector<float> r2cTwiddle_;

  // Shared stream state (one position drives emit + accumulate, JUCE-style).
  int pos_ = 0;            // samples advanced into the current frame (0..kFrame); also the emit position
  int accBlock_ = 0;       // block index the accumulator is building (== the current frame)
  int oldDone_ = 0;        // old products added to acc_ (cap min(accBlock_,M-1))
  bool pendingReady_ = false;  // acc_ ready for inverse-FFT (next stepOne)
  bool emitReady_ = false;     // a block is IFFT'd: emit timeOut_ over this frame, via pos_
  int ringHead_ = 0;       // last frame pushed to the ring (>= 0)
  uint64_t nEmitted_ = 0;   // total output samples delivered (debug/limits)

  juce::dsp::FFT fft_;      // complex core, order log2(kFFT/2) = 13
                            // (packed r2c route — see forwardRealToPacked)

  bool isReady_ = false;
};
