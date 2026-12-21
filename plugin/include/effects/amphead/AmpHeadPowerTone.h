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
 * Presence (0-10): a 1st-order high-shelf (6 dB/octave), BIPOLAR around knob
 * 5: 5 = flat (0 dB, exact passthrough), below 5 = less presence (negative
 * shelf gain), above 5 = more presence (positive gain up to the archetype's
 * +7..+8.5 dB at 10) while the shelf corner sweeps DOWN from the archetype's
 * high corner (~3.6-5 kHz at 0) to its low corner (~1.6-2.5 kHz at 10) with
 * the control (the classic NFB presence behaviour: more presence = the boost
 * reaches further into the mids).
 *
 * Density / Resonance (0-10): the low-frequency MIRROR of Presence — a wide
 * low-shelf + resonant bell combo (a reduced damping factor into a reactive
 * speaker load), bipolar around 5: 5 = flat, below 5 = less low end, above 5
 * = a bell around ~75-105 Hz (Q ~0.75-1.25) boosting up to +6..+8.5 dB while
 * the shelf's upper shoulder sweeps from ~93-123 Hz (at 0) to ~160-220 Hz
 * (at 10). Density above noon also
 * engages a gentle fixed 45 Hz Q0.707 sub-bass roll-off — the roll-off
 * belongs to Density ALONE and ONLY on its boost side; Presence never puts a
 * high-pass in the low path, and density cuts get no roll-off.
 *
 * The exact corner / gain / Q numbers are per-circuit: real heads differ in
 * how their NFB presence behaves, so each tone-stack circuit maps to an
 * ARCHETYPE (NFB-aggressive, NFB-clean, Tweed/no-NFB, chime, modern, baseline)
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
  /** presence / density in [0,10]; 5 = flat (noon). Message thread. */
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

  float presence{5.0f};   // 0..10, 5 = flat (noon)
  float density{5.0f};    // 0..10, 5 = flat (noon)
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
  amphead::Biquad lowRoll;        // Density boost-side-only gentle low roll-off (identity at/below noon)
  // Anti-pop coefficient smoothing (same ~5 ms pattern as the tone-stack
  // generic path and the graphic EQ): update() computes the TARGET
  // coefficients, process() lerps the live ones toward them per-sample. A
  // hard coefficient swap under a loaded TDF2 state pumps a transient.
  amphead::Biquad presShelfTgt, densBellTgt, densShelfTgt, lowRollTgt;
  float coefLerp{0.0f};  // per-sample lerp factor (set in prepare)
};
