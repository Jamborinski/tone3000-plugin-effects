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
 *   Input(L,R) → write allpass (coloration, grain-gated) → delay line write
 *     (+ accumulating BBD noise, grain-gated)
 *     → mod generator (slow wow LFO + slew-limited fast jitter)
 *     → 64-tap windowed-sinc fractional read → S&H grain hold (virtual clock)
 *     → feedback tap (× feedback gain)
 *     → lowpass damper bank (tone = brightness)
 *     → soft-clip (dirt)
 *     → stereo width (Haas lane offset)
 *     → wet output
 *
 * Threading: prepare() from prepareToPlay sizes the delay line and arms the
 * modulation state; setParams() on the message thread under chainMutex;
 * process() on the audio thread with zero allocation.
 */
class BbdDelay {
 public:
  // Modes 0..3 are DOCUMENTED-DEAD (P7): the signal path does not consume
  // `mode`, so all four render bit-identically today. Kept for state/preset
  // compatibility pending a product decision -- do NOT delete or wire without
  // one (AllParamsSweep's mode-distinctness check flags this honestly).
  static constexpr int kNumModes = 4;

  // Wet level trim: the wet path is the delayed (echo) copy only; the house Mix
  // blends it against the dry copy, so the wet must sit at a NOMINAL level
  // (not a boost) like the other blocks. The read path is now a near-0 dB
  // windowed-sinc pair (P1), so a single-pass echo lands at ≈ the input level
  // and only a gentle trim is needed: 0.85 keeps the sustained 74%-feedback
  // repeat-train buildup (resonance sum of the decaying echoes) below the
  // house 1.0 peak ceiling -- the old 1.8 existed solely to compensate the
  // measured read lobe's ≈ -19 dB of darkness (it clipped at 3.73 with the old
  // 8× boost). The soft-clip SHAPE is unchanged; this only sets the wet's
  // base level before the block Mix.
  static constexpr float kWetLevel = 0.85f;

  // P8 (re-tuned, user m01003 "no actual delay"): live Time-knob moves glide
  // the delay target over a FIXED house glide time -- kTimeSlewMs matches the
  // rack Delay (Delay.h kTimeSlewMs = 24.0) and StudioDelay
  // (slewSamples = sampleRate * 0.024) laws exactly: a linear ramp from the
  // current live position to the new goal, click-free, never teleporting.
  // The wave's original P8 shipped a 0.25 samples/sample RATE cap (borrowed
  // from the Chorus LFO-edge slew, which guards +-5 ms of modulation): across
  // this block's 2 s range that is up to 8 s of convergence -- measured live
  // 2000 -> 200 ms move: the echo landed at 1600 ms and took 7.2 s to settle
  // ("sounds completely broken with no actual delay"). A COLD engine (no
  // samples processed since prepare/reset) still snaps, so set-then-render
  // flows are exact and renders at rest stay bit-identical.
  static constexpr double kTimeSlewMs = 24.0;

  // P4c virtual clock for the S&H grain: the fractional read is held between
  // ticks every kVirtualClockDiv samples (12 kHz hold rate at 48 kHz) and the
  // held↔interpolated blend is gated by the Grain knob (blend law,
  // lessons.md:8 -- no gain stages). grain=0 → pure interpolated read (exact
  // bypass, bit-identical to no-S&H).
  // REGRESSION NOTE (user m01008 "its all tinny sounding"): this was 8 (a
  // 6 kHz hold). A zero-order hold at 6 kHz puts its first S&H image at
  // clock ± f — for audio content that is 5-7 kHz, the harsh band — only
  // -13.8 dB under the carrier (measured, 1 kHz tone at grain=1 -- the
  // pre-wave-3 default; the factory Grain is now 0 = clean digital, and the
  // pin sets grain=1 explicitly so the hold-image law stays guarded for
  // whenever grain is raised;
  // -16.6 dB at 7 kHz), a metallic scrape on every echo. At a 12 kHz hold the
  // first images move to 11-13 kHz and sit <= -20 dB under the carrier, out
  // of the harsh band; real BBD clocks run far above the audio band, so the
  // 6 kHz "clock" was a modelling shortcut, not chip physics. Pinned by
  // ShHoldImagesStayOutOfTheHarshBand.
  static constexpr int kVirtualClockDiv = 4;

  // P4a BBD noise: one deterministic draw per sample added at the WRITE (so
  // it recirculates and the tails get progressively noisier like a real chip).
  // Scaled by grain (grain=0 = clean digital silence) and by sqrt(1-g²) so the
  // ACCUMULATED steady-state floor stays at kBbdNoiseAmp/√3·kWet ≈ -57 dBFS at
  // every feedback setting -- at or below the sibling BbdChorus measured
  // -54 dBFS ceiling for any Fb. Uniform draw in [-1, 1).
  static constexpr float kBbdNoiseAmp = 3.0e-3f;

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

  // FACTORY DEFAULTS (user-specified wave-3 set): house rule is that these
  // equal the ChainBlock.h bbdDelay* initializers, the ChainState parse
  // defaults and the ProcessorState load fallbacks (engine-defaults ==
  // chain-defaults), so a cold engine arms itself at the same values the
  // chain face shows. Time law (BbdDelay.cpp setParams + scales::
  // bbdDelayTimeMs in plugin/ui/core/KnobScale.h): maxDelay = 2*sampleRate,
  // ms(t) = t*2000 -> 270 ms is t = 270/2000 = 0.135 (12960 samples @ 48 kHz).
  struct Params {
    int mode = 0;        // 0..3 (kNumModes) -- documented-dead, see kNumModes
    double time = 0.135; // 0..1 -> delay ms: 270 ms @ ms(t)=t*2000 (glided on live moves, P8 house law)
    double feedback = 0.3; // 0..1 -> loop gain (owns the decay, P2): 30%
    double tone = 0.5;   // 0..1 -> BRIGHTNESS (0 = dark/damped, 1 = bright)
    double modRate = 0.5; // 0..1 -> wow rate (0.5..8 Hz) + jitter density
    double modDepth = 0.5; // 0..1 -> warble depth (wow + jitter, ≈4 smp max)
    double width = 0.5;  // 0..1 -> stereo width (Haas lane offset)
    double grain = 0.0;  // 0..1 -> BBD grain: allpass coloration + S&H hold +
                         //    noise. 0 = clean digital default (user-specified);
                         //    the kVirtualClockDiv fix still guards the texture
                         //    whenever grain is raised (ShHoldImagesStayOutOfTheHarshBand).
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
  // The 480.0f initializers are never the live delay: prepare() arms
  // prepared_ before setParams(), so the goal is always mapped from the
  // stored params before the first process() (user m01721 cold-start fix).
  float delaySamples_ = 480.0f;   // live (glided) delay in samples, P8
  float delayGoalSamples_ = 480.0f;  // delay target set by setParams()
  int glideLeft_ = 0;      // glide samples remaining (0 = at rest), P8 house law
  float glideStep_ = 0.0f; // per-sample glide step while in flight
  bool delayWarm_ = false;       // true once process() has run since reset()
  float feedbackGain_ = 0.4f;     // loop gain
  int lane_ = 0;                  // 0 = left, 1 = right (setLane hint)
  int haasOff_ = 0;               // Haas read offset in samples (0..kMaxHaasSamples)
  float grain_ = 1.0f;            // 0..1 grain scale (allpass + S&H blend + noise)
  float dirtDrive_ = 0.0f;        // soft-clip drive amount
  float noiseScale_ = 0.0f;       // kBbdNoiseAmp·sqrt(1-g²), precomputed in setParams

  // --- P4c S&H grain state (virtual clock hold between ticks) ---
  int shCounter_ = 0;
  float heldL_ = 0.0f;
  float heldR_ = 0.0f;

  // --- P4a noise PRNG (xorshift32; seeded in reset() -> deterministic) ---
  uint32_t noiseState_ = 0x1234ABCDu;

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
