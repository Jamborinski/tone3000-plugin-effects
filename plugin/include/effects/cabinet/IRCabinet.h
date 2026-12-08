// IRCabinet.h — two-slot IR cabinet (house-pattern kernel).
//
// A cabinet block is two parallel IR convolvers (slots A/B) with a
// smoothed Blend between them and a per-slot gain. Each slot runs the
// house IR law end to end (the same chain the amp-IR path and the
// ConvolutionReverb effect use):
//   - zero latency at every IR length: JUCE's uniform OLA engine (short
//     IRs) and the head + spread-OLA tail split (long IRs) are both
//     zero-latency, so wetLatencySamples() == 0;
//   - block-size cap (kIrConvolverMaxBlockSize) + chunked RT feed so host
//     block promises can't inflate per-callback cost (house CPU law);
//   - house load sequence: load -> prepare at the chain rate (JUCE
//     resamples the IR to the engine rate) -> the long tail's +1-frame OLA
//     latency elapsed with one silence frame (the head stays fresh — a
//     fresh uniform engine feeds correctly from sample zero);
//   - amplitude law: JUCE energy normalise (0.125/sqrt of the hottest
//     channel energy) — an IR file's absolute level means nothing, which
//     is exactly what makes a blend between two files well-behaved;
//   - the 4.0 (quad) -> stereo downmix law at load, L = (c0 + c2)/sqrt(2),
//     R = (c1 + c3)/sqrt(2) — JUCE itself reads only channels 0/1.
//
// Per-slot controls (the cabinet's per-mic editing, kept to the laws that
// are meaningful on a file-loaded IR):
//   - Phase invert: sign flip applied when the working IR is derived from
//     the pristine copy at load (offline; the cabinet's Phase-Time delay is
//     NOT ported — it adds sample latency, which the house zero-latency law
//     forbids; polarity alignment is the zero-latency equivalent);
//   - Gain: smoothed 0.5 = 0 dB over a +-24 dB span on the slot's wet.
//
// Blend: out = (1-b)*A*gA + b*B*gB, b smoothed. An empty slot contributes
// silence (blending toward an empty cab ducks the other), so a block with
// no IRs loaded is a silent wet and the chain's Mix yields the dry path —
// the same contract as ConvolutionReverb.
//
// House threading contract (same as ConvolutionReverb.h): loadBuffer /
// setBlend / setSlotGain on the message thread under chainMutex; process()
// on the audio thread reusing the prepare-sized scratch — the chunked
// convolver feed runs out of prepare-sized chunk members (chunkFeed_/
// chunkHead_/chunkTail_), so it does NO per-chunk heap allocation (the
// ConvolutionReverb chunk loop still allocates its own per-chunk h/t — a
// known sibling, not ported here). The only audio-thread allocation left in
// process() is the one-time defensive re-size when a host block exceeds the
// scratch cap. A load builds the
// NEXT slot engine completely on the message thread and swaps one
// shared_ptr<State> under a critsection; the audio thread copies the
// pointer then runs unlocked, so the replaced engine outlives the
// in-flight pass (old juce::dsp::Convolution kept alive by the RT copy).
// The swap is hard (no crossfade staging): an IR load is a user-initiated
// event and the chain's block-level wet-fade machinery already covers the
// audibility (the same class as the amp-IR path's hard convolver swap).
//
// process() replaces the buffer's contents with the blended wet (the chain
// does the dry/wet Mix and Out Gain around it). Accepts 1- or 2-channel
// buffers: in dual-mono (stereo) mode each lane is a mono chain and its
// cabinet is fed a 1-channel buffer (JUCE's convolution supports mono
// input: the L kernel runs it).

#pragma once

#include <atomic>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "juce_dsp/juce_dsp.h"
#include "juce_events/juce_events.h"
#include "effects/conv/BudgetConvolver.h"

// A slot IR's waveform for the tile's preview strip: per-channel peak
// windows of the loaded (quad-folded, polarity-baked) IR, normalised so 1.0
// is the loudest window (per slot, so a quiet IR still fills the strip).
// Same shape as ConvolutionReverb::KernelPreview; built on demand on the
// message thread so the tile can draw it without the audio thread.
struct IrKernelPreview {
  int channels = 0;
  int sampleRate = 0;
  int length = 0;  // samples
  int windows = 0;
  std::vector<float> envL;
  std::vector<float> envR;  // mono: empty
};

// A per-slot phase delay line (the user-approved 0-3 ms latency exception,
// m04652): a small circular buffer with linear interpolation for the
// fractional sample. The delay is in milliseconds (0-3 ms); the sample count
// is computed from the engine rate at prepare time. At 0 ms the line is a
// true bypass (reads the sample just written). Feeds the filtered wet,
// outputs the delayed wet to a scratch buffer.
// The effective delay RAMPS toward the per-block target one sample at a time
// (house SmoothedValue idiom, ~5 ms) — a Phase Time knob step must not jump
// the read pointer (0 -> 3 ms is 144 samples at 48 kHz, a click). A settled
// 0 ms target keeps dInt = 0, so the true bypass is preserved.
struct IrPhaseDelay {
  juce::AudioBuffer<float> buf;  // 2 channels
  int write_ = 0;
  int size_ = 0;
  juce::SmoothedValue<float> delaySmoother_;
  void prepare(int rate, int numCh) {
    size_ = juce::jmin(1024, (int)(3.0 * rate / 1000.0) + 2);
    buf.setSize(numCh, size_);
    buf.clear();
    write_ = 0;
    delaySmoother_.reset((double)rate, 0.005);  // house 5 ms ramp length
    delaySmoother_.setCurrentAndTargetValue(0.0f);
  }
  void process(const juce::AudioBuffer<float>& in, juce::AudioBuffer<float>& out,
               int n, float delaySamples) {
    if (size_ <= 0) {
      // Manual copy (avoids the copyFrom 5-arg overload trap). All channels,
      // n samples.
      const int ch0 = juce::jmin(in.getNumChannels(), out.getNumChannels());
      for (int c = 0; c < ch0; ++c)
        std::copy(in.getReadPointer(c), in.getReadPointer(c) + n,
                  out.getWritePointer(c));
      return;
    }
    const int ch = juce::jmin(in.getNumChannels(), out.getNumChannels());
    const float maxD = (float)(size_ - 2);
    delaySmoother_.setTargetValue(juce::jlimit(0.0f, maxD, delaySamples));
    for (int i = 0; i < n; ++i) {
      // Write FIRST, then read: at dInt=0 the read hits the just-written
      // sample (true bypass, no 1-sample minimum delay); at dInt=k the read
      // hits the value written k samples ago (a k-sample delay).
      const float d =
          juce::jlimit(0.0f, maxD, delaySmoother_.getNextValue());
      const int dInt = (int)d;
      const float dFrac = d - dInt;
      for (int c = 0; c < ch; ++c)
        buf.getWritePointer(c)[write_] = in.getReadPointer(c)[i];
      const int r0 = (write_ - dInt + size_) % size_;
      const int r1 = (r0 - 1 + size_) % size_;
      for (int c = 0; c < ch; ++c) {
        out.getWritePointer(c)[i] =
            buf.getWritePointer(c)[r0] * (1.0f - dFrac) +
            buf.getWritePointer(c)[r1] * dFrac;
      }
      write_ = (write_ + 1) % size_;
    }
  }
};

class IRCabinet {
 public:
  // Mirror of the house IR laws (stay in step with ConvolutionReverb.h).
  // RAW-file load cap (the house mirror of the amp-IR law).
  static constexpr double kMaxIrSeconds = 30.0;
  // House engine-choice cutoff: at/under this the uniform engine, above
  // it the head + spread-OLA tail split (both zero latency).
  static constexpr double kShortIrMaxSeconds = 1.0;
  static constexpr int kNonUniformHeadSamples = 8192;

  static constexpr int kNumSlots = 2;
  static constexpr double kMinGain = -24.0, kMaxGain = 24.0;  // dB
  // The per-slot phase delay line's cap in ms (the reference's "Phase Time"
  // range, user-approved latency exception m04652).
  static constexpr double kMaxPhaseMs = 3.0;

  // Display/storage helpers (single source of the law; UI scales + the DSP
  // tests use these instead of re-deriving the mapping).
  static double gainToDb(double gain) {
    return juce::jmap(gain, 0.0, 1.0, kMinGain, kMaxGain);
  }
  static double dbToGain(double db) {
    return juce::jmap(db, kMinGain, kMaxGain, 0.0, 1.0);
  }

  // message thread: install IR data into one slot (1/2/4 ch, any rate).
  // 4 ch is folded to the documented quad->stereo law before JUCE sees it.
  // phaseInvert is stored as the load-time polarity decision
  // (baseInverted_); the working IR's sign is derived
  // (baseInverted_ != alignFlip_) on every engine build, so a later
  // prepare / rate-change rebuild inverts identically. `name` is the
  // file/label the IR came from — surfaced on the tile readout, never
  // written to state (the IR data itself is session-only; the path is the
  // persisted identity, see ChainBlock's cabIrPathA/B).
  bool loadBuffer(int slot, const juce::AudioBuffer<float>& src,
                  double srcRate, bool phaseInvert,
                  juce::String* error = nullptr, juce::String name = {});

  // message thread: live params (no engine rebuild).
  void setBlend(double b);          // 0..1; 0 = slot A, 1 = slot B
  void setSlotLevel(int slot, double g);  // 0..1; 0.5 = 0 dB (±24 dB window)

  // Per-IR post-processing (the reference's per-mic editing, user m02628
  // reverted from m03705): after the convolve, each slot's wet runs Level
  // (setSlotLevel) -> Smooth (anti-alias LP) -> HP -> Low/Mid/High (3-band
  // EQ) -> LP -> Pan (linear, unity at centre), all zero-latency 2-pole IIR,
  // + a live 0-3 ms Phase delay line (the reference's "Phase Time", user-
  // approved latency exception m04652). Params are 0..1 knob positions; the
  // .cpp maps them to the physical law:
  //   Smooth: 0..1 -> 5 kHz..24 kHz (log) anti-alias LP (1 = full-open).
  //   HP: 0..1 -> 20 Hz..5 kHz (log) high-pass (0 = full-open).
  //   LP: 0..1 -> 200 Hz..20 kHz (log) low-pass (1 = full-open).
  //   Low/Mid/High: 0..1 -> -12..+12 dB shelf/peak (0.5 = 0 dB = flat).
  //   Pan: 0..1 -> hard-left..hard-right LINEAR (unity at 0.5 centre; the
  //     far side fades linearly to zero at the hard edge — NOT constant-power:
  //     gL = pan <= 0.5 ? 1 : 2(1-pan), gR = pan >= 0.5 ? 1 : 2*pan).
  //   Phase: 0..1 -> 0..3 ms delay (0 = no delay = true bypass). The delay
  //     is a user-approved latency exception (m04652) — it adds up to 3 ms
  //     (144 samples at 48k) to the slot's wet. At 0 ms the line is a true
  //     bypass (zero added latency).
  // Re-setting the coefficients is O(1) on the message thread; the audio
  // thread just runs the filters (zero allocation).
  void setSlotPan(int slot, double p01);
  void setSlotSmooth(int slot, double f01);
  void setSlotLowpass(int slot, double f01);
  void setSlotHighpass(int slot, double f01);
  void setSlotEqLow(int slot, double f01);
  void setSlotEqMid(int slot, double f01);
  void setSlotEqHigh(int slot, double f01);
  void setSlotPunch(int slot, double p01);  // 0..1; the reference-IR blend
  // message thread: the LIVE 0-3 ms phase delay (the reference's "Phase
  // Time", user-approved latency exception m04652). Applied in the audio
  // path (not baked at load), so turning it takes effect now. No engine
  // rebuild. 0 ms = true bypass (zero added latency).
  void setSlotPhaseTime(int slot, double ms) {
    if (slot >= 0 && slot < kNumSlots)
      slots_[slot].phaseTimeMs_.store(
          juce::jlimit(0.0, kMaxPhaseMs, ms), std::memory_order_relaxed);
  }
  // Convenience: set all per-IR params at once (ChainBlock's apply path).
  void setSlotParams(int slot, double pan01, double smooth01, double lp01,
                     double hp01, double low01, double mid01, double high01,
                     double punch01);

  // message thread: auto phase-align toggle (default on). When on, loading
  // (or re-loading) either slot re-runs realign(): a bounded cross-
  // correlation over the two IRs' transients picks the sample offset that
  // aligns them — a 1/8-decimated coarse search re-correlated at FULL rate
  // over +/-8 samples, so the applied offset has 1-sample (integer)
  // resolution — the LATER IR's pre-onset samples are trimmed to the earlier
  // onset (zero latency — no delay is added, only leading pre-transient
  // samples are discarded), and if the best correlation is negative the
  // later slot's polarity is flipped (auto-polarity). The decision is
  // re-derived from the PRISTINE IR copies on every run, so re-running
  // realign() (a reload, the Align toggle turning back on) is idempotent —
  // it never compounds a previous run's trim or flip. Mirrors the reference's
  // ParallelIRAlignment "Auto Phase Align (offset alignment of parallel
  // IRs)" which runs when loading/unloading IRs.
  // (There is no manual per-IR invert control: the chain's load path always
  // passes phaseInvert=false, and polarity comes from this auto flip alone.)
  void setAutoAlign(bool on) { autoAlign_ = on; }
  bool autoAlign() const { return autoAlign_; }
  // The last computed offset (samples, + = B later than A; integer-sample
  // resolution). 0 if never aligned or the IRs were already aligned.
  int lastAlignOffset() const { return lastAlignOffset_; }
  // message thread: run the auto phase-align now (also auto-called from
  // loadBuffer when both slots hold IRs and autoAlign() is on).
  void realign();

  // message thread: render the block's current effective impulse response
  // (the (auto-aligned, normalised) A/B blend at the live blend + gains)
  // to a .wav file. This is the reference's "Export IR": export the overall
  // current state as a single IR. `sampleRate` 0 = the higher of the two
  // loaded IRs' rates; `bits` = the WAV bit depth (the caller passes the
  // source IR's captured depth). Returns the written path, or empty +
  // `error` on failure.
  juce::String exportBlendedIr(const juce::File& file, double sampleRate = 0.0,
                               int bits = 24, juce::String* error = nullptr);

  // prepareToPlay / sample-rate change: rebuilds any loaded slot's engine
  // at the new rate (JUCE re-samples the IR to the engine rate at load, so
  // a length that held in seconds keeps holding).
  void prepare(double rate);

  // audio thread: replace the buffer's contents with the blended wet.
  // No IR loaded -> wet is silence (the chain's mix then yields the dry
  // path). Accepts 1- or 2-channel buffers (see the header contract).
  void process(juce::AudioBuffer<float>& buffer);

  // --- introspection (UI + tests) -----------------------------------------
  bool hasIr(int i) const { const auto* s = slot(i); return s ? s->workingLength() > 0 : false; }
  juce::String irName(int i) const {
    const auto* s = slot(i);
    return s ? s->name : juce::String();
  }
  int rawChannelCount(int i) const {
    const auto* s = slot(i);
    return s ? s->rawCh_ : 0;
  }
  double irSeconds(int i) const {
    const auto* s = slot(i);
    return (s && s->workingLength() > 0 && s->rawRate_ > 0.0)
               ? static_cast<double>(s->workingLength()) / s->rawRate_
               : 0.0;
  }
  // The slot's IR's own sample rate (0 if empty). The export picks the higher
  // of the two loaded IRs' rates so the better IR isn't downsampled.
  double irRate(int i) const {
    const auto* s = slot(i);
    return (s && s->workingLength() > 0) ? s->rawRate_ : 0.0;
  }
  // The EFFECTIVE polarity of the slot's working IR, derived from the two
  // stored decisions (load-time invert XOR auto-align flip) — never stored
  // as its own field (F-C: the working IR is derived, not duplicated).
  bool phaseInverted(int i) const {
    const auto* s = slot(i);
    return s ? (s->baseInverted_ != s->alignFlip_) : false;
  }
  // The LIVE 0-3 ms phase delay (the reference's "Phase Time", user-approved
  // latency exception m04652): applied in the audio path (not baked at load),
  // so turning it takes effect immediately. 0 ms = true bypass (zero added
  // latency). Distinct from the auto-align flip (phaseInverted).
  double phaseTimeMs(int i) const {
    const auto* s = slot(i);
    return s ? s->phaseTimeMs_.load(std::memory_order_relaxed) : 0.0;
  }
  // Zero latency by construction for the convolve + filters; the phase delay
  // line adds up to kMaxPhaseMs (user-approved exception m04652).
  int wetLatencySamples() const {
    // The phase delay is per-slot + user-controlled; report 0 (the convolve +
    // filters are zero-latency; the delay is an explicit user choice).
    return 0;
  }
  juce::String lastError(int slot) const;

  // message thread: the slot IR's waveform envelope for the tile preview
  // strip (nullptr if the slot is empty). 1024 per-channel peak windows,
  // normalised to 1.0 peak. Same shape as ConvolutionReverb::kernelPreview.
  std::shared_ptr<const IrKernelPreview> kernelPreview(int i) const;

 private:
  // The six 2-pole IIR bands' coefficient handles, snapshotted per rebuild.
  // Built on the message thread (rebuildFilters) and swapped into SlotState
  // under stateLock_; process() copies the shared_ptr per block and
  // publishes the handles onto the audio-thread-private Filter members once
  // per block. IIR::Coefficients::Ptr is a non-atomic refcounted pointer:
  // assigning it on the message thread while process() dereferences it per
  // sample was a data race + use-after-free hazard, so the handles only ever
  // cross threads inside this immutable snapshot.
  struct BandCoeffs {
    juce::dsp::IIR::Coefficients<float>::Ptr b[6];
  };

  // One slot's engine: the convolver (+ long-IR tail) built from the slot's
  // raw IR. Immutable once built; swapped whole under stateLock_.
  struct State {
    std::unique_ptr<juce::dsp::Convolution> conv;
    std::unique_ptr<BudgetConvolver> tail;
    int irCh = 0;            // 1 or 2 (quad folded at load)
    int fullLengthSamples = 0;
  };

  struct SlotState {
    // The PRISTINE copy of the loaded (quad-folded) IR — the ONLY stored
    // waveform (F-C: the old rawL_/rawR_ working duplicates are gone; the
    // working IR is derived from these on demand). loadBuffer sets these and
    // never trims / flips them: realign() re-derives its trim + flip
    // decision from these on every run, so re-running it (a reload, the
    // Align toggle re-run) is idempotent.
    std::vector<float> origL_, origR_;
    int rawCh_ = 0;          // original file channel count (1/2/4)
    double rawRate_ = 0.0;
    bool baseInverted_ = false;  // the phaseInvert loadBuffer was called with
    // The auto-align decision currently applied, relative to the pristine
    // copies: leading samples realign() trimmed + the auto-polarity flip
    // (phaseInverted == baseInverted_ != alignFlip_). realign() skips a slot
    // whose stored decision already matches the re-derived one.
    int alignTrim_ = 0;
    bool alignFlip_ = false;

    // The WORKING length: pristine length minus the applied align trim.
    // alignTrim_ <= pristine.length()-1 always (loadBuffer resets it to 0;
    // realign clamps it), so this is >= 1 whenever an IR is loaded.
    int workingLength() const {
      return static_cast<int>(origL_.size()) - alignTrim_;
    }
    // The LIVE 0-3 ms phase delay (the reference's "Phase Time", user-approved
    // latency exception m04652), applied in process() (not baked at load) so
    // turning it takes effect immediately. 0 ms = true bypass (zero added
    // latency). Distinct from `phaseInverted` (the auto-align flip).
    // std::atomic: the message-thread setters below write it while process()
    // (audio thread) loads it once per block (house snapshot idiom).
    std::atomic<double> phaseTimeMs_{0.0};
    juce::String name;
    juce::String lastError;
    std::shared_ptr<State> state;
    // Per-IR post-chain: 6 bands x 2 channels (L/R) of 2-pole IIR filters
    // (user m02628, reverted from the m03705 single-Filter simplification):
    // [0]=Smooth (anti-alias LP) [1]=HP [2]=Low shelf [3]=Mid peak [4]=High
    // shelf [5]=LP. A mono buffer uses channel 0 (the L pair); stereo uses
    // both. Coefficients are re-set on prepare (rate change) + setSlotParams
    // via bandsSnap: rebuildFilters builds a BandCoeffs snapshot on the
    // message thread and swaps it under stateLock_; process() copies the
    // shared_ptr per block and publishes the handles onto these Filter
    // members once per block. The Filter members themselves are audio-thread
    // private — the message thread never assigns IIR::Coefficients::Ptr
    // (a non-atomic refcounted pointer) on them directly.
    juce::dsp::IIR::Filter<float> bandL[6];
    juce::dsp::IIR::Filter<float> bandR[6];
    // The latest coefficient snapshot for this slot (see the bandL comment).
    // Written by rebuildFilters under stateLock_, copied by process() under
    // the same lock. Null until the first rebuildFilters (prepare);
    // process() skips the band chain while it is null.
    std::shared_ptr<const BandCoeffs> bandsSnap;
    // Per-IR param targets (0..1 knob positions), the message-thread state
    // rebuildFilters reads when it re-sets the coefficients. Defaults are the
    // NO-EFFECT positions (Pan centre, Smooth/LP full-open, HP full-open,
    // Low/Mid/High 0 dB, Punch off, Phase 0) so the post-chain bypasses and
    // the block's DSP is unchanged until a control moves.
    // The six band targets are std::atomic<double>: the message-thread setters
    // store them while process() (audio thread) loads each once per block
    // into a local snapshot; plain doubles were a data race. pan01_ / punch01_
    // stay plain: process() only reads their SmoothedValues (the house
    // cross-thread idiom), never the mirrors.
    std::atomic<double> smooth01_{1.0}, lp01_{1.0}, hp01_{0.0};
    std::atomic<double> low01_{0.5}, mid01_{0.5}, high01_{0.5};
    double pan01_ = 0.5;
    double punch01_ = 0.0;  // 0..1; blend of the reference miking IR
    // The Level mirror (0..1, 0.5 = 0 dB) — prepare() re-seeds each slot's
    // gain smoother from this (the pan-mirror pattern), so a rate change /
    // preset re-prepare keeps the user's per-slot level instead of snapping
    // to unity. Message-thread only (the audio thread runs the SmoothedValue).
    double level01_ = 0.5;
  };

  const SlotState* slot(int i) const {
    return (i >= 0 && i < kNumSlots) ? &slots_[i] : nullptr;
  }

  // message thread: re-set a slot's 6-band filter coefficients from its
  // current param targets + the engine rate (called from prepare on a rate
  // change and from setSlotParams on a param change). No-op below 30 kHz.
  void rebuildFilters(int slot);

  // message thread: build the Punch reference-IR convolver (the synthesized
  // close-mic miking profile) at the engine rate. See the .cpp for the shape.
  std::shared_ptr<State> makePunchState(double rate) const;

  // message thread: build the whole next engine for one slot from its
  // PRISTINE IR + the working derivation (engine choice + normalise law in
  // the .cpp): drop the first `trim` leading samples (the applied auto-align
  // trim) and apply the `invert` polarity sign (baseInverted_ != alignFlip_
  // at the call site). On failure: nullptr + *error (the caller's previous
  // engine + fields keep serving — commit-after-build).
  std::shared_ptr<State> makeSlotState(const std::vector<float>& origL,
                                       const std::vector<float>& origR,
                                       int trim, bool invert, int rawCh,
                                       double fileRateIn,
                                       juce::String* error) const;

  // audio thread: run one slot engine (head + optional tail) over `in`,
  // writing the wet to `out` (same channel count, 1 or 2), chunked at
  // kIrConvolverMaxBlockSize. Reuses the prepare-sized chunkFeed_/
  // chunkHead_/chunkTail_ scratch via non-owning views — no per-chunk heap
  // allocation. See the .cpp for the feed law.
  void processSlotInChunks(juce::dsp::Convolution& head, BudgetConvolver* tail,
                           const juce::AudioBuffer<float>& in,
                           juce::AudioBuffer<float>& out, int n, int ch,
                           int engineCh);

  mutable juce::CriticalSection stateLock_;  // const getters may lock it
  SlotState slots_[kNumSlots];

  // std::atomic: prepare() (message thread) writes it; process() (audio
  // thread) loads it once per block for the phase-delay sample count.
  std::atomic<double> rate_{0.0};
  double blend_ = 0.0;
  bool autoAlign_ = true;
  int lastAlignOffset_ = 0;

  // House gain-smooth law (ConvolutionReverb's SmoothedValue idiom):
  // message-thread target + per-sample audio-thread advance at ~5 ms.
  juce::SmoothedValue<float> blendSmoother_;
  juce::SmoothedValue<float> gainSmoother_[kNumSlots];
  // Linear pan (per slot, L/R) — the per-IR Pan control (user m02628,
  // reverted from m03705). Unity at centre (0 dB on both sides); the far side
  // fades linearly to zero at the hard edge (gL = pan <= 0.5 ? 1 : 2(1-pan)).
  juce::SmoothedValue<float> panSmoother_[kNumSlots][2];

  // RT scratch for the per-slot wets (sized in prepare and reused; a host
  // block larger than kIrConvolverMaxBlockSize forces a one-time re-size —
  // see process()). 2 channels so a stereo buffer's both sides are covered;
  // a mono buffer reads channel 0 only.
  juce::AudioBuffer<float> wetScratch_[kNumSlots];
  // processSlotInChunks chunk scratch — AUDIO-THREAD EXCLUSIVE: only
  // process() (the RT audio thread) reads/writes these; prepare() sizes them
  // once at the chunk cap (2 x kIrConvolverMaxBlockSize) and they are reused
  // across chunks and blocks through non-owning views, so the chunked
  // convolver feed does no per-chunk heap allocation. chunkFeed_ is the
  // input-chunk copy (the no-tail path's in-place feed; the stereo-tail
  // path's preserved dry); chunkHead_/chunkTail_ are the two engines'
  // in-place wet scratch (out = chunkHead_ + chunkTail_).
  juce::AudioBuffer<float> chunkFeed_, chunkHead_, chunkTail_;
  // Per-slot phase delay line (the 0-3 ms "Phase Time", user-approved latency
  // exception m04652). The filtered wet is fed in, the delayed wet is read
  // out to phaseScratch_ in the blend loop.
  IrPhaseDelay phaseDelay_[kNumSlots];
  juce::AudioBuffer<float> phaseScratch_[kNumSlots];
  // The Punch reference-IR convolver (the Cabinetron FRED miking profile,
  // user m02638: renamed "Punch"). Always loaded from a synthesized short
  // close-mic profile; the per-slot punch01_ blends its wet in parallel.
  std::shared_ptr<State> punchState_;
  juce::AudioBuffer<float> punchScratch_;
  juce::SmoothedValue<float> punchSmoother_[kNumSlots];
};
