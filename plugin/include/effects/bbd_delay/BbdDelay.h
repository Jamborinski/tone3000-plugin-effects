#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <cmath>
#include <cstdint>

#include "engine/coeff_store.hpp"
#include "engine/allpass.hpp"
#include "engine/modulation.hpp"
#include "engine/delay_kernel.hpp"
#include "engine/biquad_bank.hpp"

/**
 * BbdDelay: a ChainBlockType::EFFECT block (EffectKind::BbdDelay).
 *
 * An analog BBD delay: a delay line with the time-warble,
 * high-frequency loss and saturation of a BBD analog device. The wet
 * signal is the delayed (echo) path only — the surrounding Mix on the block
 * blends it against the dry copy (wet-only output contract, like the other
 * effect blocks).
 *
 * Signal flow (modes 0/1):
 *   Input(L,R) → write allpass (coloration) → delay line write
 *     → mod generator (read-position perturbation)
 *     → 64-tap FIR fractional read + 16-tap post-filter
 *     → feedback tap (× feedback gain)
 *     → biquad damping bank (tone)
 *     → soft-clip (dirt)
 *     → stereo width (cross-feed)
 *     → wet output
 *
 * Threading: prepare() from prepareToPlay sizes the delay line and arms the
 * modulation state; setParams() on the message thread under chainMutex;
 * process() on the audio thread with zero allocation.
 */
class BbdDelay {
 public:
  static constexpr int kNumModes = 4;

  // Wet level trim: the wet path is the delayed (echo) copy only; the house Mix
  // blends it against the dry copy, so the wet must sit at a NOMINAL level
  // (not a boost) like the other blocks. The allpass + biquad bank darken it
  // slightly, so a gain of ~1.8 restores it to nominal: a full-scale sustained
  // drive at the user's setting (Time 50%, Fb 74%, tone/mod 50%, dirt 0) peaks
  // at ~0.8 (it clipped at 3.73 with the old 8× boost, which accumulated with
  // the 74% feedback). The soft-clip SHAPE is unchanged; this only sets the
  // wet's base level before the block Mix.
  static constexpr float kWetLevel = 1.8f;

  // Delay-line headroom (samples) added on top of 2·sampleRate when sizing
  // the 2 s line in prepare(): covers the 64-tap FIR ±31 window, the ±4-sample
  // mod perturbation, and write margin so the read never wraps into the
  // current write position.
  static constexpr int kDelayLineHeadroom = 256;

  // Haas width: the L/R lanes read the delay line ±this many samples apart at
  // width=1 (~12 smp ≈ 0.25 ms per side ≈ 0.5 ms L/R split at 48 kHz, inside
  // the Haas precedence window). The width knob scales the offset linearly
  // (width=0 → haasOff=0 → L and R read the same position); the read shift is
  // applied by the per-lane DelayKernel::read, which clamps to line bounds.
  static constexpr int kMaxHaasSamples = 12;

  struct Params {
    int mode = 0;        // 0..3 (kNumModes)
    double time = 0.5;   // 0..1 -> delay ms
    double feedback = 0.4; // 0..1 -> loop gain
    double tone = 0.5;   // 0..1 -> damping
    double modRate = 0.5; // 0..1 -> BBD warble rate
    double modDepth = 0.5; // 0..1 -> BBD warble depth
    double width = 0.5;  // 0..1 -> stereo width
    double grain = 1.0;  // 0..1 -> allpass coloration (0 = bypassed, 1 = full BBD smear)
    double dirt = 0.0;   // 0..1 -> saturation
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Lane hint (0 = left, 1 = right): picks the ±Haas read offset so the two
      stereo-chain lanes produce genuinely different L/R wet signals. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }
  const Params& params() const { return params_; }
  bool ready() const { return prepared_; }

 private:
  // --- DSP state (all pre-allocated in prepare()) ---
  bbd::CoeffStore coeffs_;
  bbd::WriteAllpass allpassL_, allpassR_;
  bbd::DelayKernel kernelL_, kernelR_;
  bbd::ModulationGenerator modL_, modR_;
  bbd::BiquadBank biquadBank_;
  bbd::BiquadBank biquadBankR_;  // separate bank for R channel (stereo independence)

  // --- Control values (mapped from Params in setParams()) ---
  float delaySamples_ = 480.0f;   // delay time in samples
  float feedbackGain_ = 0.4f;     // loop gain
  int lane_ = 0;                  // 0 = left, 1 = right (setLane hint)
  int haasOff_ = 0;               // Haas read offset in samples (0..kMaxHaasSamples)
  float allpassScale_ = 1.0f;     // 0..1 allpass coloration (0 = true bypass)
  float dirtDrive_ = 0.0f;        // soft-clip drive amount

  // Soft-clip state (tanh saturation).
  // measured law: out = tanh(x * 4.0 * drive) * 0.1
  static float softClip(float x, float drive) {
    if (drive <= 0.0f) return x;
    const float scaled = x * 4.0f * drive;
    return std::tanh(scaled) * 0.1f;
  }

  Params params_;
  bool prepared_ = false;
  double sampleRate_ = 48000.0;
};
