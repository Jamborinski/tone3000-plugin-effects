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
//   - Phase invert: sign flip baked into the IR at load (offline; the
//     cabinet's Phase-Time delay is NOT ported — it adds sample latency,
//     which the house zero-latency law forbids; polarity alignment is the
//     zero-latency equivalent);
//   - Gain: smoothed 0.5 = 0 dB over a +-24 dB span on the slot's wet.
//
// Blend: out = (1-b)*A*gA + b*B*gB, b smoothed. An empty slot contributes
// silence (blending toward an empty cab ducks the other), so a block with
// no IRs loaded is a silent wet and the chain's Mix yields the dry path —
// the same contract as ConvolutionReverb.
//
// House threading contract (same as ConvolutionReverb.h): loadBuffer /
// setBlend / setSlotGain on the message thread under chainMutex; process()
// on the audio thread, zero allocation in steady state. A load builds the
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
  // phaseInvert bakes the sign flip into the stored raw IR, so a later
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
  // EQ) -> LP -> Pan (constant-power), all zero-latency 2-pole IIR, + a live
  // 3-detent Phase (-180/0/+180 = a sign flip). Params are 0..1 knob
  // positions (Phase is the -1/0/+1 detent); the .cpp maps them to the
  // physical law:
  //   Smooth: 0..1 -> 5 kHz..24 kHz (log) anti-alias LP (1 = full-open).
  //   HP: 0..1 -> 20 Hz..5 kHz (log) high-pass (0 = full-open).
  //   LP: 0..1 -> 200 Hz..20 kHz (log) low-pass (1 = full-open).
  //   Low/Mid/High: 0..1 -> -12..+12 dB shelf/peak (0.5 = 0 dB = flat).
  //   Pan: 0..1 -> hard-left..hard-right constant-power (0.5 = centre).
  //   Phase: -1/0/+1 = -180/0/+180 (±180 = a sign flip; a true half-sample
  //     shift would add latency the house zero-latency rule forbids).
  // Re-setting the coefficients is O(1) on the message thread; the audio
  // thread just runs the filters (zero allocation, zero added latency).
  void setSlotPan(int slot, double p01);
  void setSlotSmooth(int slot, double f01);
  void setSlotLowpass(int slot, double f01);
  void setSlotHighpass(int slot, double f01);
  void setSlotEqLow(int slot, double f01);
  void setSlotEqMid(int slot, double f01);
  void setSlotEqHigh(int slot, double f01);
  void setSlotPunch(int slot, double p01);  // 0..1; the reference-IR blend
  // message thread: the LIVE 3-detent phase (-1/0/+1 = -180/0/+180). Applied
  // in the audio path (not baked at load), so turning it takes effect now
  // (m03712). No engine rebuild.
  void setSlotPhase(int slot, int detent) {
    if (slot >= 0 && slot < kNumSlots)
      slots_[slot].phaseDetent_ = juce::jlimit(-1, 1, detent);
  }
  // Convenience: set all per-IR params at once (ChainBlock's apply path).
  void setSlotParams(int slot, double pan01, double smooth01, double lp01,
                     double hp01, double low01, double mid01, double high01,
                     double punch01);

  // message thread: auto phase-align toggle (default on). When on, loading
  // (or re-loading) either slot re-runs realign(): a bounded cross-
  // correlation over the two IRs' transients picks the sample offset that
  // aligns them, the LATER IR's pre-onset samples are trimmed to the earlier
  // onset (zero latency — no delay is added, only leading pre-transient
  // samples are discarded), and if the best correlation is negative the
  // later slot's polarity is flipped (auto-polarity). The manual Inv A/B
  // toggle remains an override on top. Mirrors the reference's
  // ParallelIRAlignment "Auto Phase Align (offset alignment of parallel
  // IRs)" which runs when loading/unloading IRs.
  void setAutoAlign(bool on) { autoAlign_ = on; }
  bool autoAlign() const { return autoAlign_; }
  // The last computed offset (samples, + = B later than A). 0 if never
  // aligned or the IRs were already aligned.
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
  bool hasIr(int i) const { const auto* s = slot(i); return s ? s->rawLen_ > 0 : false; }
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
    return (s && s->rawLen_ > 0 && s->rawRate_ > 0.0)
               ? static_cast<double>(s->rawLen_) / s->rawRate_
               : 0.0;
  }
  // The slot's IR's own sample rate (0 if empty). The export picks the higher
  // of the two loaded IRs' rates so the better IR isn't downsampled.
  double irRate(int i) const {
    const auto* s = slot(i);
    return (s && s->rawLen_ > 0) ? s->rawRate_ : 0.0;
  }
  bool phaseInverted(int i) const {
    const auto* s = slot(i);
    return s ? s->phaseInverted : false;
  }
  // The LIVE 3-detent phase (-1/0/+1 = -180/0/+180, m03712): applied in the
  // audio path (not baked at load), so turning it takes effect immediately.
  // Distinct from the auto-align flip (phaseInverted).
  int phaseDetent(int i) const {
    const auto* s = slot(i);
    return s ? s->phaseDetent_ : 0;
  }
  // True zero latency by construction (both JUCE engines are zero-latency;
  // the tail split's kernel delay is the IR's own, inherent to the file).
  int wetLatencySamples() const { return 0; }
  juce::String lastError(int slot) const;

  // message thread: the slot IR's waveform envelope for the tile preview
  // strip (nullptr if the slot is empty). 1024 per-channel peak windows,
  // normalised to 1.0 peak. Same shape as ConvolutionReverb::kernelPreview.
  std::shared_ptr<const IrKernelPreview> kernelPreview(int i) const;

 private:
  // One slot's engine: the convolver (+ long-IR tail) built from the slot's
  // raw IR. Immutable once built; swapped whole under stateLock_.
  struct State {
    std::unique_ptr<juce::dsp::Convolution> conv;
    std::unique_ptr<BudgetConvolver> tail;
    int irCh = 0;            // 1 or 2 (quad folded at load)
    int fullLengthSamples = 0;
  };

  struct SlotState {
    std::vector<float> rawL_, rawR_;
    int rawLen_ = 0;
    int rawCh_ = 0;          // original file channel count (1/2/4)
    double rawRate_ = 0.0;
    bool phaseInverted = false;
    // The LIVE 3-detent phase (-1/0/+1 = -180/0/+180, m03712), applied in
    // process() (not baked at load) so turning it takes effect immediately.
    // ±180 = a sign flip (a true half-sample shift would add latency the
    // house zero-latency rule forbids). Distinct from `phaseInverted` (the
    // auto-align flip, baked at load by realign).
    int phaseDetent_ = 0;
    juce::String name;
    juce::String lastError;
    std::shared_ptr<State> state;
    // Per-IR post-chain: 6 bands x 2 channels (L/R) of 2-pole IIR filters
    // (user m02628, reverted from the m03705 single-Filter simplification):
    // [0]=Smooth (anti-alias LP) [1]=HP [2]=Low shelf [3]=Mid peak [4]=High
    // shelf [5]=LP. A mono buffer uses channel 0 (the L pair); stereo uses
    // both. Coefficients are re-set on prepare (rate change) + setSlotParams.
    juce::dsp::IIR::Filter<float> bandL[6];
    juce::dsp::IIR::Filter<float> bandR[6];
    // Per-IR param targets (0..1 knob positions), the message-thread state
    // rebuildFilters reads when it re-sets the coefficients. Defaults are the
    // NO-EFFECT positions (Pan centre, Smooth/LP full-open, HP full-open,
    // Low/Mid/High 0 dB, Punch off, Phase 0) so the post-chain bypasses and
    // the block's DSP is unchanged until a control moves.
    double pan01_ = 0.5, smooth01_ = 1.0;
    double lp01_ = 1.0, hp01_ = 0.0;
    double low01_ = 0.5, mid01_ = 0.5, high01_ = 0.5;
    double punch01_ = 0.0;  // 0..1; blend of the reference miking IR
  };

  const SlotState* slot(int i) const {
    return (i >= 0 && i < kNumSlots) ? &slots_[i] : nullptr;
  }

  // message thread: re-set a slot's 6-band filter coefficients from its
  // current param targets + the engine rate (called from prepare on a rate
  // change and from setSlotParams on a param change). No-op below 30 kHz.
  void rebuildFilters(int slot);

  // True when the slot's per-IR post-chain is at its no-effect default (pan
  // centre, Smooth/LP full-open, HP full-open, EQ 0 dB) — process() skips the
  // IIR chain then, so the default is a true bypass (keeps the block's DSP +
  // the unit-impulse tests exact; a 24 kHz LP would otherwise smear a delta).
  bool postBypass(int i) const;

  // message thread: build the Punch reference-IR convolver (the synthesized
  // close-mic miking profile) at the engine rate. See the .cpp for the shape.
  std::shared_ptr<State> makePunchState(double rate) const;

  // message thread: build the whole next engine for one slot from its raw
  // IR (engine choice + normalise law in the .cpp). On failure: nullptr +
  // the slot's lastError (the previous engine keeps serving).
  std::shared_ptr<State> makeSlotState(SlotState& s) const;

  mutable juce::CriticalSection stateLock_;  // const getters may lock it
  SlotState slots_[kNumSlots];

  double rate_ = 0.0;
  double blend_ = 0.0;
  bool autoAlign_ = true;
  int lastAlignOffset_ = 0;

  // House gain-smooth law (ConvolutionReverb's SmoothedValue idiom):
  // message-thread target + per-sample audio-thread advance at ~5 ms.
  juce::SmoothedValue<float> blendSmoother_;
  juce::SmoothedValue<float> gainSmoother_[kNumSlots];
  // Constant-power pan (per slot, L/R) — the per-IR Pan control (user m02628,
  // reverted from m03705). Centre = 0 dB, hard edge = +3 dB.
  juce::SmoothedValue<float> panSmoother_[kNumSlots][2];

  // RT scratch for the per-slot wets (sized in prepare; zero allocation in
  // steady state). 2 channels so a stereo buffer's both sides are covered;
  // a mono buffer reads channel 0 only.
  juce::AudioBuffer<float> wetScratch_[kNumSlots];
  // The Punch reference-IR convolver (the Cabinetron FRED miking profile,
  // user m02638: renamed "Punch"). Always loaded from a synthesized short
  // close-mic profile; the per-slot punch01_ blends its wet in parallel.
  std::shared_ptr<State> punchState_;
  juce::AudioBuffer<float> punchScratch_;
  juce::SmoothedValue<float> punchSmoother_[kNumSlots];
};
