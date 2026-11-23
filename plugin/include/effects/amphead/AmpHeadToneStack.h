#pragma once
#include <array>
#include <vector>
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include "AmpHeadBiquad.h"

/**
 * Tone stack for the "NAM Amp" block (Bass / Mid / Treble), selectable from a
 * dropdown of real amp-head tone stacks plus a "Generic" 3-band EQ, with a
 * pre/post placement flag ("EQ Pos").
 *
 * Two processing paths, chosen by the selected tone stack:
 *
 *  Generic (index 0, the default): the plain 3-band EQ the regular NAM block
 *  loads — low shelf / bell / high shelf (RBJ cookbook via amphead::Biquad)
 *  with neutral fixed frequencies. A knob at 5 is flat; 10 is full boost.
 *
 *  Amp circuits (indices 1..29): the actual amp-head transfer-function
 *  topologies (Fender, Marshall, Vox, Hiwatt, Dumble, ...). Each is an LTI
 *  filter H(s) whose coefficients depend on the three pot positions; the
 *  block bilinear-transforms the s-domain coefficients into a direct-form-II
 *  transposed IIR for real-time processing (zero latency, zero allocation).
 *  The response is relative to the circuit's noon voice (E = H_cur/H_noon)
 *  and pinned to unity gain at 1 kHz, so the knobs move tone balance at
 *  constant overall level — the pot positions of the models carry a large
 *  absolute level swing, and without the anchor it leaks through as the
 *  whole signal getting louder/quieter with the knobs. The three band
 *  knobs map 1:1 to the circuit's (bass, mid, treb) pots.
 *
 * Pre/post: like BlockEq, the module just processes; the audio path calls it
 * before the model (pre) or after (post).
 */
class AmpHeadToneStack {
public:
  static constexpr int kNumBands = 3;  // 0 bass, 1 mid, 2 treble
  static constexpr int kNumCircuits = 35;
  static constexpr int kGenericIndex = 0;
  static constexpr int kNumStyles = kNumCircuits + 1;  // Generic + 35 circuits
  // The relative-to-noon ratio E(s)=H_cur/H_noon is 2(n-1)-order, so up to
  // 2*8-1 = 15 coefficients (dmbj). 16 leaves headroom.
  static constexpr int kMaxOrder = 16;

  // The full tone-stack library the block can select from. Index 0 is the
  // "Generic" 3-band EQ; the rest are the real amp-head circuits. The strip's
  // dropdown lists all entries in this order; the audio path resolves an
  // index to its processor.
  struct ToneStack {
    const char* id;
    const char* name;
  };
  static const std::vector<ToneStack>& allToneStacks();
  static int numToneStacks() { return (int)allToneStacks().size(); }
  static const ToneStack& toneStack(int index);
  static bool isGeneric(int index) { return index == kGenericIndex; }
  // 3-bit mask of which tone bands the selected circuit actually uses (bit 0 =
  // bass, 1 = mid, 2 = treble). Some circuits are 2-pot (no mid control); the
  // unused knob is greyed out and pinned to noon so it can't affect the sound.
  static int activeBands(int index);

  AmpHeadToneStack() = default;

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

  bool isActive() const { return enabled && (isGeneric(styleIndex) ? anyBandActive : true); }

  /** Audio thread (under chainMutex). Only call when isActive(). */
  void process(juce::AudioBuffer<float>& buffer);

  juce::ValueTree toValueTree() const;
  void restoreFromValueTree(const juce::ValueTree& tree);

private:
  void update();
  void updateGeneric();
  void updateCircuit();
  void resetState();

  int styleIndex{0};  // 0 = Generic, 1..29 = circuits
  float gains[kNumBands]{5.0f, 5.0f, 5.0f};
  bool pre{false};
  bool enabled{true};
  double sampleRate{48000.0};

  // Generic 3-band biquad path.
  bool bandActive[kNumBands]{false, false, false};
  bool anyBandActive{false};
  amphead::Biquad bands[kNumBands];

  // Circuit IIR path (direct-form-II delay line). a[0] is always 1. Sized for
  // the relative-to-noon ratio (up to 15th order) with headroom.
  double bCoeffs[kMaxOrder]{};
  double aCoeffs[kMaxOrder]{};
  double wd[2][kMaxOrder]{};  // one delay line per channel
  int iirOrder{0};

  // Crossfade for smooth tone-stack switching: when the style changes
  // circuit->circuit, the old IIR (with its accumulated delay-line state) and
  // the new IIR run in parallel and the output is faded old->new over a few ms.
  // An instant coefficient swap makes the new coefficients process the old
  // state = a burst of energy (the click + volume leap). The old filter keeps
  // its live state so the output stays continuous; the new filter ramps up.
  double oldB[kMaxOrder]{};
  double oldA[kMaxOrder]{};
  double oldWd[2][kMaxOrder]{};
  int oldOrder{0};
  double fadePos{1.0};   // 1.0 = no fade in progress (only the new filter)
  double fadeRate{0.0};  // per-sample fade increment
  bool fading{false};
};
