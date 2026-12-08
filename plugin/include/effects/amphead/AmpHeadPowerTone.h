#pragma once
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include "AmpHeadBiquad.h"

/**
 * Power-amp "Presence" + "Density" tone controls for the "NAM Amp" block.
 * These are GENERIC, always-post controls (independent of the tone-stack
 * pre/post position): they sit after the model and emulate the NFB-loop
 * power-amp tone of a real head, modeled on a Negative Feedback loop.
 *
 * Presence (0-10): a 1st-order high-shelf boost (6 dB/octave). At 0 it is
 * flat (0 dB); as the control rises to 10 the gain scales 0 -> +8 dB while
 * the shelf corner sweeps DOWN from ~4.5 kHz to ~1.8 kHz (the classic NFB
 * presence behaviour: more presence = the boost reaches further into the
 * mids).
 *
 * Density / Resonance (0-10): a wide low-shelf + resonant bell combo (a
 * reduced damping factor into a reactive speaker load). At 0 it is flat; as
 * the control rises to 10 a bell around ~85-100 Hz (Q ~1) boosts 0 -> +7 dB
 * while the shelf's upper shoulder sweeps from ~110 Hz to ~220 Hz. Density
 * also engages a gentle fixed 45 Hz Q0.707 sub-bass roll-off — the roll-off
 * belongs to Density ALONE; Presence never puts a high-pass in the low path.
 *
 * The exact corner / gain / Q numbers are per-circuit: real heads differ in
 * how their NFB presence behaves, so each tone-stack circuit maps to an
 * ARCHETYPE (NFB-aggressive, NFB-clean, Tweed/no-NFB, Vox, modern, baseline)
 * with its own curve. The audio path is zero-allocation: coefficients are
 * computed on the message thread (under chainMutex) and process() is a pure
 * TDF2 recurrence per stage per channel.
 */
class AmpHeadPowerTone {
public:
  AmpHeadPowerTone() = default;

  /** Message thread (under chainMutex). */
  void prepare(double sampleRate);
  /** Pick the circuit's presence/density archetype by tone-stack id. */
  void setCircuit(const char* id);
  /** presence / density in [0,10]. Message thread. */
  void setPresence(float v0to10);
  void setDensity(float v0to10);
  float getPresence() const { return presence; }
  float getDensity() const { return density; }

  bool isActive() const { return anyActive; }

  /** Audio thread (under chainMutex). Only call when isActive(). */
  void process(juce::AudioBuffer<float>& buffer);

  juce::ValueTree toValueTree() const;
  void restoreFromValueTree(const juce::ValueTree& tree);

private:
  void update();

  float presence{0.0f};   // 0..10
  float density{0.0f};    // 0..10
  double sampleRate{48000.0};
  bool anyActive{false};

  // Per-circuit curve (the archetype's parameters).
  float presCornerHi{4500.0f}, presCornerLo{1800.0f}, presMaxGainDb{8.0f};
  float densCenter{92.0f}, densQ{1.0f}, densMaxGainDb{7.0f};
  float densShoulderLo{110.0f}, densShoulderHi{220.0f};
  static constexpr float kDensShelfScale = 0.5f;  // shelf gain = bell gain * this
  static constexpr float kLowRollOffHz = 45.0f;   // Density-only sub-bass roll-off

  amphead::Biquad presShelf;      // Presence high-shelf
  amphead::Biquad densBell;       // Density resonant bell
  amphead::Biquad densShelf;      // Density wide low-shelf
  amphead::Biquad lowRoll;        // Density-only gentle low roll-off (identity when density == 0)
};
