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
 *  Amp circuits (indices 1..35): the actual amp-head transfer-function
 *  topologies (the classic amp-head families). Each is an LTI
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
  // Weak-knob stability-gate cache capacity: must be >= the kWeakKnobBoosts
  // row count (static_assert in the .cpp). Public so that assert can see it.
  static constexpr int kWeakKnobGateCacheRows = 24;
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
  // Voicing mode for the circuit styles: Fitted (the default — the exact
  // noon-relative ratio pipeline above) or Static (the three reduced RBJ
  // bands from AmpHeadStaticCircuits.h, an intentional approximation of the
  // Fitted character; see openwiki/systems/amphead-tonestack.md). Generic
  // (index 0) has no static voicing — the flag is stored but the generic
  // path ignores it (the UI toggle is hidden there). Mode switches run a
  // ~20 ms crossfade so they are pop-free. Absent state = Fitted, so every
  // existing preset keeps its behaviour.
  void setStaticVoicing(bool shouldBeStatic);
  bool isStaticVoicing() const { return staticVoicing; }

  bool isActive() const { return enabled && (isGeneric(styleIndex) ? anyBandActive : true); }

  /** Audio thread (under chainMutex). Only call when isActive(). */
  void process(juce::AudioBuffer<float>& buffer);

  juce::ValueTree toValueTree() const;
  void restoreFromValueTree(const juce::ValueTree& tree);

  // Audit W2-5 (test seam): snapshot of the generic path's live + target
  // biquad coefficients, flattened band-major ([b0,b1,b2,a1,a2] per band),
  // the live block first then the target block. The pin test asserts the
  // settled live coefficients are BIT-IDENTICAL to the targets -- the
  // exact-snap law (amphead::lerpCoefs + kCoefSnapEps) the static path has
  // always followed. Coefficients only; the TDF2 state is irrelevant to the
  // snap and deliberately not copied.
  std::vector<float> copyGenericCoefsForTesting() const;

private:
  void update();
  void updateGeneric();
  void updateCircuit();
  // Retarget the static voicing bands for the current circuit style + knob
  // positions (asymmetric pot law: 0 -> downGainDb below noon, 0 ->
  // upGainDb above noon, both through 0 at noon). No-op for Generic.
  void updateStatic();
  void resetState();
  // Capture the currently-running circuit filter (coeffs + live delay-line
  // state) as the crossfade's "old" side, recompute the coefficients for the
  // new parameter position, and start a ~20 ms old->new blend. A coefficient
  // swap under a loaded DF-II delay line pumps the slow pole into an audible
  // pop; running both filters and blending keeps the output continuous.
  // Used by setStyle (circuit->circuit) and setBandGain (knob move).
  void startCircuitCrossfade();
  // Populate the weak-knob deviation filters (devB/devA/devGain/devOrder/
  // numDev) for the current circuit + knob positions. Called after
  // updateCircuit().
  void setupWeakKnobDeviations();

  int styleIndex{0};  // 0 = Generic, 1..35 = circuits
  float gains[kNumBands]{5.0f, 5.0f, 5.0f};
  bool pre{false};
  bool enabled{true};
  double sampleRate{48000.0};

  // Static voicing engine (per-circuit simplified approximation; the table is
  // generated offline by tools/gen_static_circuits.cpp from each circuit's
  // closed-form model). Realized like the generic path: per-sample
  // coefficient lerp toward the targets (anti-pop, amphead::lerpCoefs) +
  // series TDF2 biquads; unconditionally stable by construction.
  bool staticVoicing{false};  // absent state = Fitted (preset migration)
  amphead::Biquad staticLive[kNumBands];
  amphead::Biquad staticTarget[kNumBands];
  bool staticBandActive[kNumBands]{false, false, false};

  // Fitted<->Static mode crossfade: the entering engine runs from zeroed
  // state while the exiting engine keeps its live state; the outputs blend
  // over ~20 ms with the same smoothstep shape as the circuit crossfade.
  // Its own progress variables — a knob-move circuit crossfade (`fading` /
  // fadePos) may be in flight at the same time and the two blends compose.
  bool modeFading{false};
  bool modeFadeToStatic{false};  // true = blending circuit -> static
  double modeFadePos{1.0};
  double modeFadeRate{0.0};

  // Generic 3-band biquad path.
  bool bandActive[kNumBands]{false, false, false};
  bool anyBandActive{false};
  amphead::Biquad bands[kNumBands];
  // Anti-pop for the generic path: the live biquad coefficients (bands) are
  // smoothed toward their targets (bandTarget) per-sample in process(). A
  // hard coefficient swap under a loaded TDF2 state pumps a transient
  // (measured ~3.2x on the 1 kHz bell when maxing mid); a per-sample lerp
  // keeps the coefficients continuous. 2nd-order lerp is stability-safe.
  amphead::Biquad bandTarget[kNumBands];
  float coefLerp{0.0f};  // per-sample lerp factor (from a ~5 ms time constant)

  // Circuit IIR path (direct-form-II delay line). a[0] is always 1. Sized for
  // the relative-to-noon ratio (up to 15th order) with headroom.
  double bCoeffs[kMaxOrder]{};
  double aCoeffs[kMaxOrder]{};
  double wd[2][kMaxOrder]{};  // one delay line per channel
  int iirOrder{0};

  // Weak-knob boost: some pots move the response by only ~0.06-0.33 dB
  // across the full sweep (near-dead to the ear). For each such pot we run its
  // individual deviation-from-noon as a separate (stable, low-gain) IIR and add
  // it back scaled by (K-1), amplifying ONLY that knob's contribution from 1x
  // to Kx while leaving the healthy knobs' contributions (in the main ratio)
  // unchanged. The deviation filter's poles are the ratio's poles, so it is
  // stable wherever the ratio is; the scalar gain (K-1) cannot move a pole.
  static constexpr int kMaxWeakKnobs = 2;
  double devB[kMaxWeakKnobs][kMaxOrder]{};
  double devA[kMaxWeakKnobs][kMaxOrder]{};
  double devWd[2][kMaxWeakKnobs][kMaxOrder]{};  // per-channel delay lines
  int devOrder[kMaxWeakKnobs]{};
  double devGain[kMaxWeakKnobs]{};  // (K-1)
  int numDev{0};

  // Weak-knob stability-gate cache (tick-cost guard): setBandGain fires on
  // EVERY knob tick and the deviation path's stability gates (longImpulseStable
  // is a 20000-sample impulse; schurCohnStableZ an O(n^2) deflation) dominate
  // that tick. The verdict varies smoothly with pot position, so it is cached
  // per kWeakKnobBoosts row and the gates re-run only when the band's
  // QUANTIZED position (1/64 of travel) changes. The deviation coefficients
  // themselves are ALWAYS computed at the exact position, so knob-release
  // behavior equals the exact position (no audible stepping); only the
  // safety-net verdict can be one bin stale. Verdicts are sample-rate
  // dependent and are cleared in prepare().
  static constexpr int kWeakKnobGateQuant = 64;
  struct WeakKnobGateVerdict {
    int quantPos{-1};  // quantized band position the verdict was made at
    bool stable{false};
  };
  WeakKnobGateVerdict weakKnobGateVerdicts[kWeakKnobGateCacheRows];

  // Crossfade (old side) for the weak-knob deviation filters, mirroring the
  // main filter's oldB/oldA/oldWd so a knob move blends the whole system.
  double oldDevB[kMaxWeakKnobs][kMaxOrder]{};
  double oldDevA[kMaxWeakKnobs][kMaxOrder]{};
  double oldDevWd[2][kMaxWeakKnobs][kMaxOrder]{};
  int oldDevOrder[kMaxWeakKnobs]{};
  double oldDevGain[kMaxWeakKnobs]{};
  int oldNumDev{0};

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
