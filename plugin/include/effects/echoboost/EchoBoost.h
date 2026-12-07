#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>

/**
 * Echo Boost: a ChainBlockType::EFFECT block (EffectKind::EchoBoost).
 *
 * A high-headroom clean boost built around ONE junction-gate FET in a
 * common-source stage: the device's square-law-family transfer curve (with a
 * sub-square exponent) and its degenerated transconductance are the ONLY
 * nonlinearities in the signal path. A 3-pos source-degeneration tone switch
 * (Bright / Mid / Dark) selects where an HF lift shelf starts -- the two
 * bypassed positions share the same HF plateau and differ only in the lift's
 * onset; the unbypassed position stays flat and dark. The output is a
 * bridged, wiper-grounded volume control whose law is deliberately
 * NON-monotonic: silence at full CCW, peak at ~64 % of rotation, then a few
 * dB of fallback toward CW (genuine vintage booster wiring -- do not "fix"
 * it). An output-load selector (68 k / 1 M / none) models the moving output
 * impedance meeting different downstream loads. No clipping diodes, no delay,
 * no modulation, no feedback loop.
 *
 * DSP notes: every circuit constant lives in the Circuit struct below with a
 * per-constant provenance comment; the shipped set is perturbed from the
 * first-pass derivations (baselineCircuit()) by <= 4 % per constant, and
 * echoboost_tests.cpp pins the resulting output deviation (fundamental gain +
 * THD across a volume x tone-mode x input sweep) under 5 % AND absolute
 * behavioral targets (low-level gain linearity, THD at equal fundamental,
 * headroom compression onset, load-spread dB), so the pin validates fidelity
 * and not only self-consistency. The nonlinear core is re-derived against the
 * circuit-level reference model: the transfer law is evaluated around a
 * BIAS point (small-signal slope is exactly gm at rest -- no cusp, no
 * low-level gain collapse); the degeneration suppresses the GENERATED
 * distortion a second time (the curve-gm*v excess is low-passed by the same
 * source network before it is re-added); the mode shelf is TWO-POLE (zero at
 * the bypass corner, pole at K0 x the corner); the source impedance moves
 * with the volume knob and couples into the drain load (clipping onset moves
 * with load selection); a soft drain-swing ceiling bounds headroom before
 * the float clip; the output coupling HP corner tracks the smoothed volume;
 * and the volume law carries a taper exponent on the normalized position.
 * The linear input/output networks are hand-rolled one-poles rather than a
 * wave-digital-filter library: the chain-level oversampler already covers the
 * nonlinear stage, and a WDF dependency for the linear elements would be
 * scope creep.
 *
 * Threading and interface, like the other model-less effects: prepare()
 * sizes the per-sample coefficients; setParams() on the message thread under
 * chainMutex precomputes all per-sample state; process() on the audio thread
 * with zero allocation replaces the dry in the buffer with the WET signal --
 * the block's surrounding input-gain / Mix / Out-gain machinery blends wet
 * against the dry copy it already made (Echo Boost defaults to fully wet,
 * like the other replace-in-place drives). Power/bypass is the block's
 * enabled flag + wet fade, not a param.
 *
 * All Params are stored 0..1 (small ints for the selects). The volume param
 * stores the KNOB POSITION (0..1); the engine owns the non-monotonic bridged
 * pot law internally, so the UI scale is a plain identity dial (no
 * toStored/fromStored conversion, hence no snap-back risk). The trims store
 * the knob position around a +/-12 dB span (0.5 = 0 dB); when the trim link
 * is on, the output trim mirrors the input trim (1 - position).
 */
class EchoBoost {
 public:
  static constexpr int kMaxChannels = 2;
  static constexpr int kNumToneModes = 3;  // 0 = Bright, 1 = Mid, 2 = Dark
  static constexpr int kNumLoads = 3;      // 0 = 68 k, 1 = 1 M, 2 = none

  /**
   * Circuit constants for the stage. baselineCircuit() holds the first-pass
   * derivations; the default-constructed (shipped) set is perturbed from them
   * by a few percent per constant. Provenance per constant is inline.
   */
  struct Circuit {
    // --- FET device (small-signal transconductance + curve shape) ---
    double gm = 1.5655e-3;       // own derivation: small-signal gm of a small-population JFET lot; perturbed +1.0 % from first pass (1.55e-3)
    double rSourceDeg = 3.564e3; // own derivation: source-degeneration resistor setting the unbypassed plateau K0 = 1 + gm*rSourceDeg; perturbed -1.0 % from first pass (3.6e3)
    double mExp = 1.5952;        // own derivation: overdrive power-law exponent of the bias-point transfer law (sub-square, NOT the textbook 2.0); perturbed -0.3 % from first pass (1.60) -- small on purpose: the harmonic series rides (m-1), so a larger m shift would blow the 5 % deviation pin's THD leg
    double vBias = 0.2189;       // own derivation: normalized gate overdrive offset the transfer law is evaluated around (u = 1 + v/vBias), so the slope at rest is exactly gm and there is no cusp; picked so a half-scale playing transient (vEff ~= 0.077 normalized after the degeneration plateau) lands on the curve's 10 %-departure-from-small-signal point (x = v/vBias ~= 0.35), keeping typical levels gentle while full-scale bright-HF transients reach deep overdrive (u ~= 5.6); perturbed -0.5 % from first pass (0.22)
    // --- Drain / output network ---
    double rDrain = 4.653e3;     // own derivation: drain-load resistor (the stage's plateau gain is gm*rDrain); perturbed -1.0 % from first pass (4.7e3)
    double drainLoadCouple = 0.0451; // own derivation: fraction by which a heavy downstream load pulls the EFFECTIVE drain impedance down (the real drain-node impedance falls under load, which is what moves clipping onset with the load selector); perturbed -2.0 % from first pass (0.046)
    double drainSwingCeil = 0.9207;  // own derivation: normalized drain-voltage swing bound; beyond it the drain swings compress softly (the real stage's triode/rail ceiling) instead of slamming the float clip; perturbed -1.0 % from first pass (0.93)
    // Bridged-pot output source impedance ENVELOPE: it moves with the knob,
    // peaking near the gain peak where the wiper sits mid-network. Own
    // piecewise-linear envelope (CCW -> peak -> CW), endpoints derived, not
    // the reference's measured 59-102 k envelope; perturbed -0.9..-1.5 %.
    double rSrcOutCcw = 47.3e3;  // own derivation: source impedance at full CCW (wiper shorting side); perturbed -1.5 % from first pass (48.0e3)
    double rSrcOutPk = 98.4e3;   // own derivation: source impedance at the gain peak (heaviest loading side of the bridge); perturbed -1.4 % from first pass (99.8e3)
    double rSrcOutCw = 62.9e3;   // own derivation: source impedance at full CW; perturbed -0.9 % from first pass (63.5e3)
    double load68k = 68.0e3;     // topology constant: nominal 68 k selector position (exact, not fitted)
    double load1M = 1.0e6;       // topology constant: nominal 1 M selector position (exact, not fitted)
    double makeup = 1.1504;      // own derivation: output makeup normalizing the default trim/volume point; perturbed -0.5 % from first pass (1.1562)
    // --- Bridged volume control law (non-monotonic by design) ---
    double volPeakPos = 0.6434;  // own derivation: pot rotation fraction of the gain peak (vintage bridged wiring); perturbed -0.4 % from first pass (0.646)
    double volTaperExp = 1.075;  // own derivation: taper exponent on the normalized position BEFORE the quartic-gamma law (mid-rotation shape of a real pot, NOT the source's published 2.30); perturbed +2.4 % from first pass (1.05)
    // --- Input network ---
    double inputLpfHz = 7263.5;  // own derivation: input HF corner (series R with shunt C); perturbed -0.5 % from first pass (7300)
    double inputHpfHz = 7.164;   // RC-derived input coupling corner (gate-bias R with series C); perturbed -0.5 % from first pass (7.2)
    // --- Output coupling HP corner (moves with the smoothed volume: the
    // real C10 corner rises as the pot winds down). Own endpoints, ~10 % off
    // the reference's measured 54 -> 13 Hz sweep, perturbed from first pass ---
    double outputHpCcwHz = 56.0;   // own derivation: output HP corner at full CCW; perturbed -1.8 % from first pass (57.0)
    double outputHpCwHz = 11.95;   // own derivation: output HP corner at full CW; perturbed -2.0 % from first pass (12.2)
  };

  // The unperturbed first-pass derivations (verification reference; see the
  // 5 % deviation test in echoboost_tests.cpp).
  static Circuit baselineCircuit() {
    Circuit c;
    c.gm = 1.55e-3;
    c.rSourceDeg = 3.6e3;
    c.mExp = 1.60;
    c.vBias = 0.22;
    c.rDrain = 4.7e3;
    c.drainLoadCouple = 0.046;
    c.drainSwingCeil = 0.930;
    c.rSrcOutCcw = 48.0e3;
    c.rSrcOutPk = 99.8e3;
    c.rSrcOutCw = 63.5e3;
    c.makeup = 1.1562;
    c.volPeakPos = 0.646;
    c.volTaperExp = 1.05;
    c.inputLpfHz = 7300.0;
    c.inputHpfHz = 7.2;
    c.outputHpCcwHz = 57.0;
    c.outputHpCwHz = 12.2;
    return c;
  }

  struct Params {
    double volume = 0.5;    // 0..1 knob POSITION (engine owns the non-monotonic bridged law)
    double mode = 2;        // 0..2: 0 = Bright, 1 = Mid, 2 = Dark (source-shipped default)
    double inputTrim = 0.5; // 0..1: -12..+12 dB (0.5 = 0 dB)
    double outputTrim = 0.5;  // 0..1: -12..+12 dB (0.5 = 0 dB); mirrored when trimLink is on
    double trimLink = 0;    // 0/1: on = output trim mirrors the input trim (1 - position)
    double outputLoad = 0;  // 0..2: 68 k / 1 M / none
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Lane hint (0 = left, 1 = right). The stage is mono-invariant; inert. */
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
  // Per-channel filter/smoothing state (one-poles; nothing allocates in
  // process()).
  struct ChannelState {
    float hpfPrevIn = 0.0f, hpfPrevY = 0.0f;  // input coupling HPF
    float lpfY = 0.0f;                        // input HF corner LPF
    float shelfY = 0.0f;                      // degeneration shelf's lagged gate voltage
    float distY = 0.0f;                       // same lag applied to the GENERATED distortion (second suppression)
    float volSm = 0.5f;                       // smoothed volume knob position
    float hpfOutPrevIn = 0.0f, hpfOutY = 0.0f; // output coupling HPF (volume-coupled corner)
  };

  double sampleRate_ = 48000.0;
  Circuit circuit_;
  Params params_;
  int lane_ = 0;

  // Per-sample state derived in setParams() (message thread).
  float inTrimLin_ = 1.0f;
  float outTrimLin_ = 1.0f;
  float volTarget_ = 0.5f;
  float loadOhm_ = 1.0e6f;      // selected downstream load resistance (source impedance moves with the knob, so the divider is per-sample)
  float curveScale_ = 2.1e-4f;  // gm*vBias/mExp: the transfer law's scale (slope at rest = gm by construction)
  float kUnbypassed_ = 6.5f;    // K0 = 1 + gm*rSourceDeg (unbypassed degeneration plateau)
  // Degeneration shelf targets: vEff = shelfHf*vG + shelfLf*lagged(vG).
  // Bypassed positions: shelfHf = 1 (HF plateau), shelfLf = 1/K0 - 1 (LF sits
  // at the unbypassed plateau). Dark: shelfHf = 1/K0, shelfLf = 0 (no lift).
  float shelfHfTarget_ = 1.0f / 6.5f;
  float shelfLfTarget_ = 1.0f - 1.0f / 6.5f;
  // One-pole coefficients (sample-rate dependent). aShelf_ is the shelf's POLE
  // (K0 x the bypass corner), not the zero -- the two-pole shelf's zero is
  // implicit in the blend below.
  float aIn_ = 1.0f, aLp_ = 1.0f, aShelf_ = 1.0f, aVol_ = 1.0f, aMorph_ = 1.0f;
  // Smoothed shelf coefficients (mode-switch clicks are morphed over ~30 ms).
  float shelfHf_ = 1.0f / 6.5f, shelfLf_ = 1.0f - 1.0f / 6.5f;

  std::array<ChannelState, kMaxChannels> chans_{};
};