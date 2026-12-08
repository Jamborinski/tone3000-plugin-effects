#pragma once
#include <array>
#include <cmath>
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include "AmpHeadBiquad.h"

/**
 * Post-amp "enhancer" for the "NAM Amp" block: the block's post-EQ
 * "etc" controls (Dry/Wet, Thickness, Body, Brilliance) — a NAM
 * model + a rate-sized single-tap delay tail. Implemented as
 * a cheap zero-latency chain from the extracted code-side law:
 *
 *   Body       : low  shelf @ 200 Hz,  0-1 → 0..+8 dB
 *   Thickness  : bell   @ 1.2 kHz, 0-1 → 0..+6 dB, plus a cubic soft-clip
 *                whose blend amount is the knob (adds harmonics).
 *   Brilliance : high shelf @ 6 kHz,   0-1 → 0..+10 dB
 *   Tail       : ONE feed-forward delay tap per channel at a fixed ~12%
 *                depth — a single delayed copy (spectral ripple), NOT a
 *                pitched tail and NOT a feedback comb. The tap length is
 *                ~0.02 s rounded UP to a power of two at prepare(), so the
 *                ripple spacing is rate-invariant across oversample
 *                settings. Zero latency (reads the tap back). Known
 *                tradeoff: the Thickness soft-clip generates harmonics at
 *                the working rate, which can alias above Nyquist/2 — no
 *                oversampler is added here on purpose (the tap contribution
 *                is -18 dB and the artifact sits under the model's own
 *                distortion); an OS stage would cost more than it buys.
 *   Dry/Wet    : 0-1 crossfade between the untouched input and the enhanced
 *                signal. wet == 0 (or all three params 0) → flat-skip.
 *
 * Self-contained; threading mirrors BlockEq (setters on the message thread,
 * zero-allocation TDF2 + delay-tap process on the audio thread).
 */
class AmpHeadEnhancer {
public:
  // Tail buffer capacity: prepare() picks the power-of-two tap length from
  // the sample rate (~0.02 s, clamped to [256, 8192]); 8192 covers the
  // largest sized case (tap >= 384 kHz equivalent), so one fixed allocation
  // serves every rate and the audio path stays zero-allocation.
  static constexpr int kTailMaxSamples = 8192;
  static constexpr float kTailAmount = 0.12f;

  AmpHeadEnhancer() = default;

  /** Message thread (under chainMutex). */
  void prepare(double sampleRate);
  void setThickness(float v0to1);
  float getThickness() const { return thickness; }
  void setBody(float v0to1);
  float getBody() const { return body; }
  void setBrilliance(float v0to1);
  float getBrilliance() const { return brilliance; }
  void setDryWet(float v0to1);
  float getDryWet() const { return dryWet; }

  bool isActive() const {
    return dryWet > 0.0f && (thickness > 0.0f || body > 0.0f || brilliance > 0.0f);
  }

  /** Audio thread (under chainMutex). Only call when isActive(). */
  void process(juce::AudioBuffer<float>& buffer);

  juce::ValueTree toValueTree() const;
  void restoreFromValueTree(const juce::ValueTree& tree);

private:
  void update();
  static float softClip(float v, float knee) noexcept {
    // (1+k) v / (1 + k|v|): passes small signals, saturates to ±(1+k)/k.
    return (1.0f + knee) * v / (1.0f + knee * std::abs(v));
  }

  float thickness{0.0f};
  float body{0.0f};
  float brilliance{0.0f};
  float dryWet{0.0f};
  double sampleRate{48000.0};
  amphead::Biquad bodyShelf, thickBell, brillShelf;
  std::array<float, kTailMaxSamples> tailL{};
  std::array<float, kTailMaxSamples> tailR{};
  int tailMask{kTailMaxSamples - 1};  // power-of-two wrap mask (set in prepare)
  int headL{0}, headR{0};
};
