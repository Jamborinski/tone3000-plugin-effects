#pragma once
#include <array>
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include "AmpHeadBiquad.h"

/**
 * Three-band tone stack for the "NAM Amp" block (Bass / Mid / Treble), with a
 * selectable per-amp "style" preset and a pre/post placement flag. Maps to the
 * amp "multi-band EQ with selectable EQs based on different amp EQs / pre or
 * post EQ placement" controls.
 *
 * Bands (RBJ cookbook via amphead::Biquad):
 *   Bass   : low  shelf @ style bassFreq, 0-10 knob → ±style gainScale dB
 *   Mid    : bell   @ style midFreq,    0-10 knob → ±style gainScale dB
 *   Treble : high shelf @ style trebFreq, 0-10 knob → ±style gainScale dB
 * A knob value of 5 is flat (0 dB); 10 is full boost, 0 is full cut. The style
 * preset fixes each band's center frequency, Q, and the dB-per-knob scale so a
 * "DualRect" mid punch is deeper than a "Cali" one on the same knob.
 *
 * Pre/post: like BlockEq, the module just processes; the audio path calls it
 * before the model (pre) or after (post). Flat-skip: all three bands at 5 and
 * the module enabled → isActive() is false.
 */
class AmpHeadToneStack {
public:
  static constexpr int kNumBands = 3;  // 0 bass, 1 mid, 2 treble
  static constexpr int kNumStyles = 8;

  struct Style {
    const char* name;
    float bassFreq, midFreq, trebFreq;
    float bassQ, midQ, trebQ;
    float gainScale;  // dB at knob 10 (knob 0 → -gainScale)
  };

  AmpHeadToneStack() = default;

  static const Style& style(int index);
  static int numStyles() { return kNumStyles; }

  /** Message thread (under chainMutex). */
  void prepare(double sampleRate);
  /** band in [0,2]; value in [0,10]. Message thread. */
  bool setBandGain(int band, float value0to10);
  float getBandGain(int band) const;
  void setStyle(int styleIndex);
  int getStyle() const { return styleIndex; }
  void setPre(bool shouldBePre);
  bool isPre() const { return pre; }
  void setEnabled(bool shouldBeEnabled);
  bool isEnabled() const { return enabled; }

  bool isActive() const { return enabled && anyBandActive; }

  /** Audio thread (under chainMutex). Only call when isActive(). */
  void process(juce::AudioBuffer<float>& buffer);

  juce::ValueTree toValueTree() const;
  void restoreFromValueTree(const juce::ValueTree& tree);

private:
  static const std::array<Style, kNumStyles>& styles();
  void update();

  int styleIndex{0};
  float gains[kNumBands]{5.0f, 5.0f, 5.0f};
  bool pre{false};
  bool enabled{true};
  double sampleRate{48000.0};
  bool bandActive[kNumBands]{false, false, false};
  bool anyBandActive{false};
  amphead::Biquad bands[kNumBands];
};
