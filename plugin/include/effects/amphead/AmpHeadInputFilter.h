#pragma once
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include "AmpHeadBiquad.h"

/**
 * Input voicing filter for the "NAM Amp" block: a two-shelf (low + high)
 * pre-filter with three presets. Maps to the amp "filter" control
 * (Neutral / Warm / Bright). Runs on the signal before the amp model's input
 * gain, shaping what drives the neural head.
 *
 *   Neutral : flat (both shelves 0 dB)  → isActive() is false, process() is
 *             never called (zero audio cost, like BlockEq's flat-skip).
 *   Warm    : +2 dB low shelf @ 130 Hz, -4 dB high shelf @ 4.5 kHz (darken).
 *   Bright  : -2 dB low shelf @ 120 Hz, +4 dB high shelf @ 5.5 kHz (brighten).
 *
 * Self-contained: presets, RBJ coefficient math (via amphead::Biquad),
 * processing, and (de)serialization. Threading mirrors BlockEq: setters run
 * on the message thread under chainMutex; process() is a zero-allocation
 * TDF2 recurrence on the audio thread.
 */
class AmpHeadInputFilter {
public:
  enum class Mode { Neutral, Warm, Bright };

  AmpHeadInputFilter() = default;

  /** Message thread (under chainMutex). Recomputes coefficients; resets state. */
  void prepare(double sampleRate);

  /** Message thread (under chainMutex). Selects a preset. */
  void setMode(Mode mode);
  Mode getMode() const { return mode; }

  /** True when the filter actually shapes the signal (Neutral is flat). */
  bool isActive() const { return mode != Mode::Neutral; }

  /** Audio thread (under chainMutex). Processes up to 2 channels in place. */
  void process(juce::AudioBuffer<float>& buffer);

  juce::ValueTree toValueTree() const;
  void restoreFromValueTree(const juce::ValueTree& tree);

  static juce::String modeToString(Mode m);
  static Mode modeFromString(const juce::String& s);

private:
  void update();

  Mode mode{Mode::Neutral};
  double sampleRate{48000.0};
  amphead::Biquad lowShelf, highShelf;
};
