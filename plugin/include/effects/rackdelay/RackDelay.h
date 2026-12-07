#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include "WetDelayBuffer.h"

/**
 * RackDelay: a ChainBlockType::EFFECT block (EffectKind::RackDelay).
 *
 * An 80s studio rack delay: a single 100% wet echo with a continuous
 * 20-400 ms time and an optional feedback loop (fbGain 0..0.95, 0 = single
 * repeat) and no dry path. The wet is built by
 * a 24 kHz / 12-bit-dithered delay line with an 80 Hz high-pass, a 9 kHz
 * low-pass and a 1% L<->R crosstalk bleed (see WetDelayBuffer.h; MIT-licensed
 * third-party derivations are attributed in THIRD-PARTY-NOTICES.md). It is a
 * send/parallel block: process() REPLACES the dry in the buffer with the wet,
 * exactly like the original, and the surrounding input-gain / Mix / Out-gain
 * machinery blends it against the dry copy the chain already made.
 * Power/bypass is the block's enabled flag + wet fade, not a param.
 *
 * Threading, like TapeEcho: prepare() from prepareToPlay sizes the buffer;
 * setParams() on the message thread under chainMutex maps the stored 0..1
 * time to the delay ms (kMinTimeMs..kMaxTimeMs); process() on the audio thread
 * with zero allocation.
 */
class RackDelay {
 public:
  // The continuous rack delay time range (ms). The stored param is a 0..1
  // normalised value; setParams() maps it linearly to the ms the engine runs at.
  // 10-1500 ms (the classic rack-delay range); the 2x button doubles the effective
  // time to 20-3000 ms in the DSP.
  static constexpr double kMinTimeMs = 10.0;
  static constexpr double kMaxTimeMs = 1500.0;

  // Feedback gain ceiling (kept below 1 for stability).
  static constexpr double kMaxFeedbackGain = 0.95;
  // Character-filter cutoff ranges (internal 24 kHz line).
  static constexpr double kMinHpHz = 20.0;
  static constexpr double kMaxHpHz = 200.0;
  static constexpr double kMinLpHz = 2000.0;
  static constexpr double kMaxLpHz = 12000.0;

  struct Params {
    // 0..1 normalised -> kMinTimeMs..kMaxTimeMs (10..1500 ms) linearly.
    // Default (260.0/1490.0) maps to 270 ms. House rule: the engine Params
    // defaults MUST stay equal to the ChainBlock rackDelay* defaults (the
    // UniMod precedent, ProcessorChain.cpp) -- a fresh block is armed by
    // prepare() with THESE values before any ChainBlock push.
    double time = 260.0 / 1490.0;
    // 0..1 -> the FIRST tap's level (its read gain). 1.0 (default) = 100%: the
    // 1.0f * r1 == r1 identity keeps the default path bit-identical to the
    // pre-level1 read; 0.0 silences the first tap (equivalent to T1 off).
    // Symmetric to level2 (the second tap's level) so both taps have a level.
    double level1 = 1.0;
    // 0..1 -> feedback gain 0.0..kMaxFeedbackGain (repeats fed back through the
    // 24 kHz/quant path). 0 = single repeat (the original behaviour); factory
    // default 0.30 (a gentle decaying tail).
    double feedback = 0.30;
    // 0..1 -> +0..+12 dB input gain, applied before the anti-alias stage.
    double drive = 0.0;
    // 0..1 -> HP cutoff kMinHpHz..kMaxHpHz (20..200 Hz). 1/3 = the 80 Hz
    // vintage floor of the Vint latch's re-seed set (vint defaults to 1).
    double high = 1.0 / 3.0;
    // 0..1 -> LP cutoff kMinLpHz..kMaxLpHz (2000..12000 Hz). 0.7 = 9 kHz.
    double dark = 0.7;
    // 0..3 detent -> 8/12/16/24-bit A/D quantization depth. 1 = 12-bit, the
    // vintage floor of the Vint latch's re-seed set (vint defaults to 1).
    double bits = 1.0;
    // 0..1 stereo WIDTH of the wet (M/S fold, scheme (a)): 0 = mono mid
    // (L == R), 0.5 = the native stereo image unchanged, 1 = extended (2x
    // side gain). Inert on a single (mono-lane) channel.
    double width = 0.5;
    // 0..1 normalised -> kMinTimeMs..kMaxTimeMs (10..1500 ms) linearly, the
    // SECOND tap's time. Default 503.0/1490.0 maps to 513 ms (the old 304 ms
    // scaled by the Time-1 160->270 ms ratio 1.6875). Shares the Time range.
    double time2 = 503.0 / 1490.0;
    // 0..1 -> the SECOND tap's level (its read gain). Default 1.0 (100%). T2 is
    // OFF by default, so the tap is gated and the output is bit-identical to
    // the single-tap original until the Tap 2 button is turned on.
    double level2 = 1.0;
    // 0/1: Tap 1 enable (the main delay). 1 (default) = on; 0 = the whole
    // output is silenced (no echoes). Button, not a knob (mirrors the
    // TapeEcho head toggles).
    double tap1 = 1.0;
    // 0/1: Tap 2 enable. 0 (default) = the tap is gated even with level2 > 0;
    // 1 = the second tap is heard at level2.
    double tap2 = 0.0;
    // 0..1 normalised -> kMinTimeMs..kMaxTimeMs (10..1500 ms) linearly, the
    // THIRD tap's time. Default 733.0/1490.0 maps to 743 ms (the old 440 ms
    // scaled by the Time-1 160->270 ms ratio 1.6875 = 742.5, rounded up).
    // Shares the Time range.
    double time3 = 733.0 / 1490.0;
    // 0..1 -> the THIRD tap's level (its read gain). Default 1.0 (100%). T3 is
    // OFF by default, so the tap is gated and the output is bit-identical to
    // the two-tap original until the Tap 3 button is turned on.
    double level3 = 1.0;
    // 0/1: Tap 3 enable. 0 (default) = the tap is gated even with level3 > 0;
    // 1 = the third tap is heard at level3.
    double tap3 = 0.0;
    // 0/1: the 2x button. 1 = the effective delay time is doubled (10-1500 ms
    // -> 20-3000 ms); the knob still shows the BASE time (like the real SDE's
    // 2x button).
    double time2x = 0.0;
    // 0/1: the 24k/48k button. 1 = the internal line runs at 48 kHz (wider
    // anti-alias band, more high end preserved); 0 = 24 kHz. Factory default 0
    // (24 kHz): part of the Vint latch's re-seed set (vint defaults to 1).
    double rate48 = 0.0;
    // LFO wobble speed in Hz (0.01..1.0, real-unit store). Default 0.05.
    double modRate = 0.05;
    // LFO wobble depth 0..1 (0 = OFF, the modulation term is skipped so the
    // output stays bit-identical). 1 = +/-10% of the tap time. Factory default
    // 0.05: a barely-there wobble (the fractional readTap + 30 ms depth glide
    // keep it click-free at any depth).
    double modDepth = 0.05;
    // Dither noise 0..1: 0 = OFF, generates NOTHING (user spec: the
    // noise_ == 0 gate in WetDelayBuffer.cpp zeroes the dither term; pinned
    // by RackDelayTest.NoiseKnobOffGeneratesNoNoise), 1 = pure TPDF dither
    // (bit-identical to the pre-noise path, the original 12-bit floor).
    // Default 0 (silent). The factory default IS the silent value, and the
    // Vint latch never touches noise in either direction (2026-12 user
    // design ruling: solely a user-dialled control).
    double noise = 0.0;
    // The Vint latch (0/1, factory default 1 = vintage). On each toggle it
    // re-seeds the three fidelity params (rate48/bits/high) to the OPPOSITE
    // preset; noise is NOT in the set (user-only, see above); after the latch
    // the knobs stay free (see setParams). 1 = 24k/12-bit/80 Hz vintage floor,
    // 0 = 48k/24-bit/20 Hz hi-fi. The UI presents the latch directly as a
    // "Vint" toggle (lit = vintage, the boot default; clicking Vint OFF runs
    // the hi-fi set; key name stays rackDelayVint for save-state
    // compatibility). The rate48/bits/high defaults above ARE the vintage
    // preset, so the latch is a no-op at boot (the fresh block boots sounding
    // vintage with the UI knobs already showing it).
    double vint = 1.0;
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Lane hint (0 = left, 1 = right). Mirrors TapeEcho: in stereo-chain mode
      each lane is mono and this picks which side of the pair the block feeds;
      in mono-chain mode the buffer carries both channels and it is inert. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }

  const Params& params() const { return params_; }

 private:
  // --- DSP state (all pre-allocated in prepare()) ---
  rackdelay::WetDelayBuffer buffer_;
  // Mono-lane downmix scratch: the stereo engine needs both L/R (for its
  // crosstalk) even when the buffer carries one channel, so the R output is
  // run into this preallocated buffer and averaged into the single channel.
  std::vector<float> monoScratch_;

  // --- Control values (mapped from Params in setParams()) ---
  int lane_ = 0;
  int delayMs_ = 20;  // mapped from params_.time in setParams()
  int delayMs2_ = 513;  // mapped from params_.time2 in setParams()
  int delayMs3_ = 743;  // mapped from params_.time3 in setParams()

  // The current internal line rate (24000/48000): tracks params_.rate48 so
  // setParams() only resets the line when the 24k<->48k switch actually flips.
  double internalRate_ = 24000.0;
  double sampleRate_ = 48000.0;
  bool prepared_ = false;
  // The Vint latch: tracks params_.vint so setParams() re-seeds the three
  // fidelity params (rate48/bits/high -- noise is user-only, never latched)
  // on an actual 0<->1 flip (the modeChanged/lastMode_ pattern)
  // while a no-op toggle leaves them alone. Initialised to the factory-default
  // vint (1 = vintage) so the boot-time setParams(params_) is a latch NO-OP:
  // the rate48/bits/high Params defaults already ARE the vintage preset.
  double lastVint_ = 1.0;
  Params params_;
};
