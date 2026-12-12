#pragma once
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>
#include "AmpHeadBiquad.h"

/**
 * Five-band graphic EQ for the "NAM Amp" block, always on the post-amp wet
 * path. The block's post-amp "5 band slider EQ" control. Five fixed-center peaking biquads (±10 dB each) plus an optional
 * low cut and high cut, mirroring a 7-band ladder with 10-800 Hz low /
 * 2-20 kHz high cuts; here the ladder is reduced to 5 centers for the
 * requested 5-slider UI.
 *
 * Centers: 100 / 300 / 1k / 3k / 10k Hz, Q ≈ 0.707 — NOT one-octave spaced:
 * the centers sit ~1.6 octaves apart, and at Q 0.707 the wide bells
 * deliberately overlap so adjacent bands blend with a classic graphic-EQ feel
 * instead of carving discrete octaves. A band at 0 dB is inert (flat-skip).
 * The module is skipped entirely when every band is 0 dB and both cuts are off.
 */
class AmpHeadGraphicEq {
public:
  static constexpr int kNumBands = 5;
  static constexpr float kMaxGainDb = 10.0f;
  static constexpr float kBandFreqs[kNumBands] = {100.0f, 300.0f, 1000.0f, 3000.0f, 10000.0f};
  static constexpr float kBandQ = 0.707f;

  AmpHeadGraphicEq() = default;

  /** Message thread (under chainMutex). */
  void prepare(double sampleRate);
  /** band in [0,4]; gainDb in [-10, +10]. Message thread. */
  bool setBandGain(int band, float gainDb);
  float getBandGain(int band) const;
  void setLowCutoffHz(float hz);   // 0 disables
  void setHighCutoffHz(float hz);  // 0 disables
  float getLowCutoffHz() const { return lowCutHz; }
  float getHighCutoffHz() const { return highCutHz; }

  /** Message thread. Bypasses the whole ladder when off. */
  void setEnabled(bool shouldBeEnabled) { enabled = shouldBeEnabled; }
  bool isEnabled() const { return enabled; }

  bool isActive() const { return enabled && anyActive; }

  /** Audio thread (under chainMutex). Only call when isActive(). */
  void process(juce::AudioBuffer<float>& buffer);

  juce::ValueTree toValueTree() const;
  void restoreFromValueTree(const juce::ValueTree& tree);

  // Audit W2-5 (test seam): the cut filters' coefficients -- lowCut, highCut,
  // lowCutTgt, highCutTgt, five coefficients each ([b0,b1,b2,a1,a2]), in that
  // order. The pin test asserts the settled cuts are BIT-IDENTICAL to their
  // targets (the RBJ cuts carry DC/Nyquist double zeros a stalled lerp would
  // leak -- AmpHeadBiquad.h contract).
  std::vector<float> copyCutCoefsForTesting() const;

private:
  void update();

  float gains[kNumBands]{0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  float lowCutHz{0.0f};
  float highCutHz{0.0f};
  double sampleRate{48000.0};
  bool bandActive[kNumBands]{false, false, false, false, false};
  bool anyActive{false};
  bool enabled{true};
  amphead::Biquad bands[kNumBands];
  // Anti-pop for the band biquads: same pattern as the tone-stack generic
  // path — update() computes the TARGET coefficients (bandTarget), process()
  // lerps the live coefficients toward them per-sample (~5 ms). A hard
  // coefficient swap under a loaded TDF2 state pumps a transient; the lerp
  // keeps the coefficients continuous.
  amphead::Biquad bandTarget[kNumBands];
  amphead::Biquad lowCut, highCut;
  // Cut-filter coefficient smoothing (click-free engage/bypass, user m01989).
  // Each cut's TARGET coefficients (real filter when on, passthrough when off)
  // are computed in update(); process() lerps the live biquad's coefficients
  // toward them every sample so a knob move or an on/off engage never clicks.
  // Audit W2-5: the targets are amphead::Biquad -- the same five normalized
  // coefficient fields the old CutTarget aggregate carried (the TDF2 state
  // members ride along unused) -- so process() can run them through
  // amphead::lerpCoefs, the exact-snap law the band biquads already follow
  // (the RBJ cuts carry DC/Nyquist double zeros a stalled lerp would leak).
  amphead::Biquad lowCutTgt, highCutTgt;
  float cutLerp{0.0f};   // per-sample lerp factor (set in prepare); shared by
                         // the cut filters and the band biquads (~5 ms)
};
