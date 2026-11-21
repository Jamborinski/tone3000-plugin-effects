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
  void setSlotGain(int slot, double g);  // 0..1; 0.5 = 0 dB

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
  // True zero latency by construction (both JUCE engines are zero-latency;
  // the tail split's kernel delay is the IR's own, inherent to the file).
  int wetLatencySamples() const { return 0; }
  juce::String lastError(int slot) const;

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
    juce::String name;
    juce::String lastError;
    std::shared_ptr<State> state;
  };

  const SlotState* slot(int i) const {
    return (i >= 0 && i < kNumSlots) ? &slots_[i] : nullptr;
  }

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

  // RT scratch for the per-slot wets (sized in prepare; zero allocation in
  // steady state). 2 channels so a stereo buffer's both sides are covered;
  // a mono buffer reads channel 0 only.
  juce::AudioBuffer<float> wetScratch_[kNumSlots];
};
