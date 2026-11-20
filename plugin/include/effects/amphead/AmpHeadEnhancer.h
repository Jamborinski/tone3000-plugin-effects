#pragma once
#include <array>
#include <cmath>
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include "AmpHeadBiquad.h"

/**
 * Post-amp "enhancer" for the "NAM Amp" block. Maps to the amp "etc"
 * controls (Dry/Wet, Thickness, Body, Brilliance). The measured amp Enhancer is
 * a NAM model + a 1024-sample pitched delay tail; here it is reimplemented as
 * a cheap zero-latency chain from the extracted code-side law:
 *
 *   Body       : low  shelf @ 200 Hz,  0-1 → 0..+8 dB
 *   Thickness  : bell   @ 1.2 kHz, 0-1 → 0..+6 dB, plus a cubic soft-clip
 *                whose blend amount is the knob (adds harmonics).
 *   Brilliance : high shelf @ 6 kHz,   0-1 → 0..+10 dB
 *   Tail       : 1024-sample feed-forward delay tap per channel (a "grow"),
 *                blended at ~12%. Zero latency (reads 1024 samples back).
 *   Dry/Wet    : 0-1 crossfade between the untouched input and the enhanced
 *                signal. wet == 0 (or all three params 0) → flat-skip.
 *
 * Self-contained; threading mirrors BlockEq (setters on the message thread,
 * zero-allocation TDF2 + delay-tap process on the audio thread).
 */
class AmpHeadEnhancer {
public:
  static constexpr int kTailSamples = 1024;  // power of two for the index mask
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
  std::array<float, kTailSamples> tailL{};
  std::array<float, kTailSamples> tailR{};
  int headL{0}, headR{0};
};
