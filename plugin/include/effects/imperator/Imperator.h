#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>

/**
 * Imperator: a ChainBlockType::EFFECT block (EffectKind::Imperator).
 *
 * A single-channel dual-stage overdrive: a non-inverting gain stage with
 * feedback-drive control and asymmetric soft-rail saturation, feeding an
 * inverting high-gain stage whose feedback network is clipped by a
 * mode-selected diode-style clipper (clipper off / soft / hard), followed by
 * a passive-style tone / presence / volume network. ONE channel per block --
 * chain two Imperator blocks for a dual-channel stack.
 *
 * DSP notes: the clip stages use self-derived soft-clip models in the
 * normalized domain instead of a wave-digital-filter library. The chain-level
 * oversampler already covers the nonlinear stages, and a WDF library would
 * drag in a SIMD dependency without a measurable benefit at this topology's
 * complexity. Stage 1's gain is frequency-dependent: the excess gain above
 * unity rides a feedback-ladder high-pass (DC gain 1) and a drive-keyed HF
 * pole, mirroring the real feedback network. The op-amp rails are a
 * two-piece map (identity below the knee, tanh to the ceiling) applied at
 * BOTH op-amp outputs in EVERY clip mode, with the swing asymmetry gated off
 * in hard-clip mode (the shunt clipper loads the output stage). The soft
 * clipper keeps a residual growth slope above its knee instead of flattening
 * to a pure asymptote. Presence is a hi-cut RELEASE (default CCW = darkest,
 * the knob removes treble cut), and the tone corner/depth move with the knob
 * position, loaded by the volume pot's body. The volume stage carries a 5 ms
 * de-zipper ramp and the output a ~0.16 Hz bleed HPF.
 *
 * Every circuit constant lives in the Circuit struct below with a
 * per-constant provenance comment; the shipped set is perturbed from the
 * first-pass derivations (baselineCircuit()) by a few percent per constant,
 * and imperator_tests.cpp pins the resulting output deviation (fundamental
 * gain + THD across a drive / clip-mode / input sweep) under 5 %, plus
 * absolute behavioral targets (gain-vs-knob curve, THD sweep, per-mode H2,
 * presence darkness, drive-keyed HF rolloff).
 *
 * Threading and interface, like the other model-less effects: prepare()
 * sizes the per-sample coefficients; setParams() on the message thread
 * under chainMutex precomputes all per-sample state; process() on the audio
 * thread with zero allocation replaces the dry in the buffer with the WET
 * signal -- the block's surrounding input-gain / Mix / Out-gain machinery
 * blends wet against the dry copy it already made (Imperator defaults to
 * fully wet, like the other replace-in-place drives). Power/bypass is the
 * block's enabled flag + wet fade, not a param.
 *
 * All Params are stored 0..1 (small ints for the selects); the volume param
 * stores the AUDIO-TAPER gain (pow(10, 1.8 * (pos - 1)), noon ~= -18 dB),
 * not the knob position -- the UI scale's toStored/fromStored pair owns the
 * taper conversion.
 */
class Imperator {
 public:
  static constexpr int kMaxChannels = 2;
  static constexpr int kNumClipModes = 3;  // 0 = clipper off, 1 = soft, 2 = hard
  static constexpr int kNumSupplies = 3;   // 0 = 9 V, 1 = 12 V, 2 = 18 V

  /**
   * Circuit constants for one channel. baselineCircuit() holds the
   * first-pass derivations; the default-constructed (shipped) set is
   * perturbed from them by a few percent per constant. Provenance per
   * constant is inline; all values are re-derived from an independent
   * topology audit of the reference circuit and perturbed off its published
   * numbers per house policy (behavior targets the real circuit, constants
   * differ).
   */
  struct Circuit {
    // --- Stage 1: frequency-dependent non-inverting gain stage ---
    double stage1GainK = 7.6;          // re-derived: HF excess-gain span (source audit ~7.8); perturbed -3.2 % from first pass (7.85)
    double stage1LadderHz = 560.0;     // re-derived: feedback-ladder corner, excess gain appears above it (source ~589 Hz); perturbed -3.4 % from first pass (580)
    double stage1HfPoleMaxHz = 74000.0; // re-derived: Z_upper HF-pole corner at drive 0 (source audit 75.8 kHz at d=0.2); perturbed -2.6 % from first pass (76000)
    double stage1HfPoleMinHz = 15200.0; // re-derived: same pole at drive 1 (source audit 15.8 kHz); perturbed -2.6 % from first pass (15600)
    double makeupOnset = 0.48;         // own derivation: drive-keyed makeup-gain onset; perturbed -4 % from first pass (0.50)
    double makeupMax = 1.90;           // own derivation: makeup-gain ceiling (~+5.6 dB); perturbed -2.6 % from first pass (1.95)
    double makeupExp = 1.30;           // own derivation: makeup-gain curve; perturbed -1.5 % from first pass (1.32)
    // --- Op-amp output swing (two-piece rail saturation, both stages) ---
    double railSat = 0.39;             // own derivation: normalized swing ceiling at 9 V; perturbed -2.5 % from first pass (0.40)
    double railAsym = 0.115;           // own derivation: positive/negative ceiling offset; gated OFF in hard-clip mode; perturbed -4.2 % from first pass (0.12)
    double supplyRailSlope = 0.14;     // own derivation: fractional rail growth per volt above 9 V; perturbed -3.4 % from first pass (0.145)
    double railKneeMargin = 0.06;      // re-derived: identity region below each ceiling as a fraction of the base rail (source ~8 % of ceiling); perturbed -3.2 % from first pass (0.062)
    // --- Stage 2: inverting high-gain feedback-clipped stage ---
    double stage2HpfHz = 155.0;        // RC-derived input coupling corner (10 k / 100 n); perturbed -2.5 % from first pass (159)
    double stage2Gain = 22.0;          // topology constant: the 220 k / 10 k feedback ratio (exact, not fitted)
    double softClipVc = 0.54;          // own derivation: soft-clipper clamp level (mode 1); perturbed -1.8 % from first pass (0.55)
    double softClipKneeW = 0.085;      // own derivation: soft-clipper knee transition width (C-inf softplus edge); perturbed -3.4 % from first pass (0.088)
    double softClipResid = 0.60;       // re-derived: residual growth slope above the soft knee (source feedback ratio 0.68); perturbed -3.2 % from first pass (0.62)
    double hardClipVc = 0.238;         // own derivation: hard-shunt-clipper clamp (mode 2); perturbed -0.8 % from first pass (0.24)
    double hardClipKnee = 7.4;         // own derivation: hard-clipper knee slope; perturbed -1.3 % from first pass (7.5)
    // --- Passive tone / presence / volume network ---
    double toneLpfHz = 2650.0;         // re-derived: treble corner at tone = 0 (dark end; bright end walks up by toneCornerSpan); perturbed -3.6 % from first pass (2750)
    double toneCornerSpan = 2.9;       // re-derived: corner ratio dark-vs-bright (pot-position dependent corner); perturbed -3.3 % from first pass (3.0)
    double toneCutMax = 0.88;          // own derivation: max treble cut at tone = 0; perturbed -2.2 % from first pass (0.90)
    double toneVolLoadDepth = 0.25;    // re-derived: extra cut depth at low volume positions (the 100 k pot body loading the tone node); perturbed -3.8 % from first pass (0.26)
    double presenceLpfHz = 3100.0;     // own derivation: hi-cut corner; perturbed -3.1 % from first pass (3200)
    double presenceCutMax = 0.60;      // re-derived: hi-cut depth at CCW (default = darkest); perturbed -3.2 % from first pass (0.62)
    double presenceCutMin = 0.14;      // re-derived: residual hi-cut at full presence (series trim isolates the cut cap); perturbed -3.4 % from first pass (0.145)
    double outputTrim = 3.07;          // own derivation: passive-network insertion-loss + pot-loading compensation; perturbed -1 % from first pass (3.1)
    // --- Coupling / DC ---
    double inputHpfHz = 7.0;           // RC-derived input coupling corner (1 M / 22 n); perturbed -2.8 % from first pass (7.2)
    double dcBlockHz = 4.0;            // own derivation: inter-stage DC blocker; perturbed -4.8 % from first pass (4.2)
    double outputHpfHz = 0.164;        // re-derived: output bleed HPF (source 0.16 Hz, 1 M x 1 u role); perturbed -3.5 % from first pass (0.17)
  };

  // The unperturbed first-pass derivations (verification reference; see the
  // 5 % deviation test in imperator_tests.cpp).
  static Circuit baselineCircuit() {
    Circuit c;
    c.stage1GainK = 7.85;
    c.stage1LadderHz = 580.0;
    c.stage1HfPoleMaxHz = 76000.0;
    c.stage1HfPoleMinHz = 15600.0;
    c.makeupOnset = 0.50;
    c.makeupMax = 1.95;
    c.makeupExp = 1.32;
    c.railSat = 0.40;
    c.railAsym = 0.12;
    c.supplyRailSlope = 0.145;
    c.railKneeMargin = 0.062;
    c.stage2HpfHz = 159.0;
    c.softClipVc = 0.55;
    c.softClipKneeW = 0.088;
    c.softClipResid = 0.62;
    c.hardClipVc = 0.24;
    c.hardClipKnee = 7.5;
    c.toneLpfHz = 2750.0;
    c.toneCornerSpan = 3.0;
    c.toneCutMax = 0.90;
    c.toneVolLoadDepth = 0.26;
    c.presenceLpfHz = 3200.0;
    c.presenceCutMax = 0.62;
    c.presenceCutMin = 0.145;
    c.outputTrim = 3.1;
    c.inputHpfHz = 7.2;
    c.dcBlockHz = 4.2;
    c.outputHpfHz = 0.17;
    return c;
  }

  struct Params {
    double drive = 0.5;     // 0..1: stage-1 feedback-drive control
    double tone = 0.5;      // 0..1: passive tone-stack tap (1 = full treble)
    double presence = 0.0;  // 0..1: hi-cut release (0 = CCW = darkest; up = less treble cut)
    // Audio-taper stored GAIN, not knob position: pow(10, 1.8 * (pos - 1)),
    // noon (pos 0.5) ~= 0.126 ~= -18 dB. The UI scale converts position <->
    // stored gain; the engine multiplies by this value directly.
    double volume = 0.126;
    double clipMode = 1;    // 0..2: 0 = clipper off (rails only), 1 = soft, 2 = hard
    double supply = 0;      // 0..2: 9 V / 12 V / 18 V (scales the rail saturation)
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Lane hint (0 = left, 1 = right). The channel is mono-invariant; inert. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }

  const Params& params() const { return params_; }
  const Circuit& circuit() const { return circuit_; }
  /** Swap the circuit-constant set and re-derive. Verification seam: the
      5 % deviation test runs the engine against baselineCircuit() and the
      shipped perturbed set; production code never calls this. */
  void setCircuit(const Circuit& c);

 private:
  // Per-channel filter/DC state (one-poles; nothing allocates in process()).
  struct ChannelState {
    float inPrev = 0.0f, inY = 0.0f;      // input coupling HPF
    float s1HpPrev = 0.0f, s1HpY = 0.0f;  // stage-1 feedback-ladder HPF (excess-gain path)
    float s1HfY = 0.0f;                   // stage-1 drive-keyed HF pole (excess-gain path)
    float dcPrev = 0.0f, dcY = 0.0f;      // stage-1 DC block
    float hp2Prev = 0.0f, hp2Y = 0.0f;    // stage-2 input HPF
    float dc2Prev = 0.0f, dc2Y = 0.0f;    // post-rail DC block
    float toneY = 0.0f;                   // tone treble-cut LPF
    float presY = 0.0f;                   // presence hi-cut LPF
    float volSm = 0.4f;                   // per-channel de-zipper-smoothed volume gain
    float outHpPrev = 0.0f, outHpY = 0.0f;  // output bleed HPF
  };

  // One-pole high-pass (DC-blocker form): y = a * (y + x - xPrev).
  static float hpf1(float x, float a, float& prev, float& y);

  // Two-piece rail saturation: identity below the knee, tanh approach to the
  // ceiling above it. The positive and negative ceilings differ by the
  // (mode-gated) swing asymmetry.
  static float railSaturate(float v, float railP, float kneeP, float railN, float kneeN);

  double sampleRate_ = 48000.0;
  Circuit circuit_;
  Params params_;
  int lane_ = 0;

  // Per-sample state derived in setParams() (message thread).
  float s1Excess_ = 0.0f;    // stage-1 HF excess gain (Av - 1) on the shaped path
  float makeupGain_ = 1.0f;  // drive-keyed makeup gain, applied after the stage-1 rails
  float railP_ = 0.4f;       // positive/negative ceiling + identity-region knees
  float railN_ = 0.4f;
  float railKneeP_ = 0.37f;
  float railKneeN_ = 0.37f;
  int clipMode_ = 1;
  float softVc_ = 0.54f;      // soft-clipper clamp level (mode 1)
  float softKneeW_ = 0.085f;  // soft-clipper knee transition width
  float softResid_ = 0.60f;   // soft-clipper residual growth slope
  float hardVc_ = 0.238f;     // hard-shunt-clipper clamp (mode 2)
  float hardKnee_ = 7.4f;
  float cutAmt_ = 0.0f;       // tone treble-cut amount
  float presCutAmt_ = 0.0f;   // presence hi-cut amount
  float volTarget_ = 0.4f;    // stored (audio-taper) volume x output trim
  // One-pole coefficients (sample-rate dependent).
  float aIn_ = 1.0f, aDc_ = 1.0f, aHp2_ = 1.0f, aDc2_ = 1.0f;
  float aS1Lad_ = 1.0f;   // stage-1 ladder HPF (high-pass form)
  float aS1Hf_ = 1.0f;    // stage-1 HF pole (low-pass increment)
  float aTone_ = 1.0f, aPres_ = 1.0f;  // low-pass increments
  float aOutHp_ = 1.0f;   // output bleed HPF
  float aVol_ = 1.0f;     // volume de-zipper ramp increment

  std::array<ChannelState, kMaxChannels> chans_{};
};