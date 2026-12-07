#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>

/**
 * Timotheos: a ChainBlockType::EFFECT block (EffectKind::Timotheos).
 *
 * A transparent overdrive in the classic non-inverting-gain / diode-clipped-
 * feedback family: ONE coupled gain network where the Drive and Bass controls
 * share the same feedback divider (turning Bass changes how Drive behaves --
 * it is never two independent EQs), a three-position diode clipper with
 * per-polarity knee mismatch, a passive interactive treble cut whose corner
 * follows the real rheostat pot law, a drive-keyed HF pole that dulls the top
 * as the drive is cranked, a fixed-gain second stage with an HF CUT shelf and
 * asymmetric (positive-clips-first) dead-linear output rails, and an
 * audio-taper output level.
 *
 * DSP notes: everything is modelled in the normalized domain as causal
 * one-pole sections plus smooth (tanh-knee) clip laws -- no wave-digital-
 * filter library, no per-effect oversampler; the chain-level polyphase
 * oversampler already covers the nonlinear stages. The clipper follows the
 * real feedback topology's pragmatic middle ground: the stage output is the
 * linear input feedthrough plus a clamped gain portion (so the clip envelope
 * rides on the input and the input-referred clip threshold scales with the
 * gain setting), and the per-polarity mismatch shifts the KNEE (Vt-like),
 * not the clamp levels. Every circuit constant lives in the Circuit struct
 * below with a per-constant provenance comment; the shipped set is perturbed
 * from the first-pass derivations (baselineCircuit()) by <= 5 % per constant,
 * and timotheos_tests.cpp pins the resulting output deviation (fundamental
 * gain + THD across a drive x clip-mode x input sweep) under 5 %, plus
 * absolute behavioral targets (FR corners, per-mode H2, THD bands, bass
 * no-inversion, gain monotonicity).
 *
 * Threading and interface, like the other model-less effects: prepare()
 * sizes the per-sample coefficients; setParams() on the message thread
 * under chainMutex precomputes all per-sample state; process() on the audio
 * thread with zero allocation replaces the dry in the buffer with the WET
 * signal -- the block's surrounding input-gain / Mix / Out-gain machinery
 * blends wet against the dry copy it already made (Timotheos defaults to
 * fully wet, like the other replace-in-place drives). Power/bypass is the
 * block's enabled flag + wet fade, not a param.
 *
 * All Params are stored 0..1 (the clip and supply selects as small ints). Bass
 * and Tone
 * are CUT controls (up = more cut), which is the topology's character; the
 * Level param stores the knob POSITION and the engine applies the audio-taper
 * law internally (unity around 1 o'clock), so storage stays identity.
 */
class Timotheos {
 public:
  static constexpr int kMaxChannels = 2;
  static constexpr int kNumClipModes = 3;  // 0 = Hard (mismatched), 1 = Open, 2 = Soft
  static constexpr int kNumSupplies = 3;   // 0 = 9 V, 1 = 12 V, 2 = 18 V

  /**
   * Circuit constants. baselineCircuit() holds the first-pass derivations;
   * the default-constructed (shipped) set is perturbed from them by a few
   * percent per constant. Provenance per constant is inline.
   */
  struct Circuit {
    // --- Coupled Drive/Bass gain network (one feedback divider) ---
    double driveSpan = 8.8;      // own derivation: drive-leg gain span at drive = 1; perturbed -1.1 % from first pass (8.9)
    double driveExp = 1.285;     // own derivation: drive-taper curvature; perturbed -1.2 % from first pass (1.30)
    double bassLoad = 0.69;      // own derivation: fraction of the bass leg that loads the divider (the coupling); perturbed -1.4 % from first pass (0.70)
    double bassExp = 2.345;      // own derivation: bass-taper curvature; perturbed -1.5 % from first pass (2.38)
    double bassCornerLo = 54.0;  // own derivation: LF corner (Hz) at bass = 0; perturbed -1.8 % from first pass (55)
    double bassCornerHi = 422.0; // own derivation: LF corner (Hz) at bass = 1; perturbed +1.7 % from first pass (415)
    // Re-derived: LF shunt depth at bass = 1, re-derived bounded BELOW 1 so the
    // LF gain factor (1 - depth) stays in (0, 1] -- the real passive network
    // asymptotes toward unity and never phase-inverts; the old depth > 1
    // inverted the sub-corner content. Gives ~11 dB total 60 Hz cut bass 0->1
    // (target 10-15 dB). Perturbed -2.0 % from first pass (0.87).
    double bassCutDepth = 0.853;
    // --- Three-position diode clipper (clamp reference, knee sharpness,
    //     per-polarity knee mismatch). Re-derived: the clip law is
    //     UNIT-SLOPE (y ~= v below the knee -- the real feedback stage is
    //     exactly linear until the diode conducts), saturating at the clamp
    //     vc/knee. The thresholds follow the real switch's ORDERING via the
    //     clamps -- Soft LOWEST (its diode pair conducts earliest), Open
    //     HIGHEST with the HARDEST knee (cleanest at low level, most
    //     distorted as level rises), Hard near Soft. The *Asym fields are
    //     per-polarity KNEE (Vt) mismatch amounts -- a bounded even offset in
    //     the clipper argument that shifts one polarity's knee and the other's
    //     the opposite way (Hard is really a one-sided single-diode circuit)
    //     -- not a clamp-level split, which would add a level/DC shift the
    //     real feedback clipper does not have. Targets H2 ~ -34 dB (Hard),
    //     ~ -50 dB (Soft/Open).
    double softVc = 0.377;   // Soft clamp reference: LOWEST clamp (0.377/1.18 = 0.32); perturbed -1.8 % from first pass (0.384)
    double softKnee = 1.18;  // Soft knee sharpness: gentlest; perturbed -1.7 % from first pass (1.20)
    double softAsym = 0.49;  // Soft knee mismatch (near-symmetric pair); perturbed -2.0 % from first pass (0.50)
    double openVc = 0.982;   // Open clamp reference: HIGHEST clamp (0.982/1.965 = 0.50); perturbed -1.8 % from first pass (1.00)
    double openKnee = 1.965; // Open knee sharpness: HARDEST; perturbed -1.8 % from first pass (2.00)
    double openAsym = 1.86;  // Open knee mismatch; perturbed -2.1 % from first pass (1.90)
    double hardVc = 0.452;   // Hard clamp reference: near Soft (0.452/1.29 = 0.35); perturbed -0.7 % from first pass (0.455)
    double hardKnee = 1.29;  // Hard knee sharpness; perturbed -0.8 % from first pass (1.30)
    double hardAsym = 2.45;  // Hard knee mismatch: large (one-sided); perturbed -2.0 % from first pass (2.50)
    // --- Output-stage rails (9 V-class at supply = 0; the window scales
    // ratiometrically with the Supply select -- see supplyRailSlope).
    // Re-derived: the POSITIVE rail is the LOWER one (the real bias sits above
    // mid-supply, so the positive side clips first -- the old asymmetry had
    // this sign inverted). railKneeW is the dead-linear margin / knee
    // half-width of the dead-linear + parabolic-knee + hard-clamp law (replaces
    // the old tanh-from-origin soft saturation, which compressed signals far
    // below the level where the real op-amp stays linear).
    double railSat = 2.84;     // normalized swing headroom (mean of the two rails); perturbed -2.1 % from first pass (2.90)
    double railAsym = 0.114;   // swing asymmetry: railP = sat*(1-asym) < railN = sat*(1+asym); perturbed -1.7 % from first pass (0.116)
    double railKneeW = 0.29;   // rail-knee half-width (dead-linear margin); perturbed -3.3 % from first pass (0.30)
    // own derivation: fractional rail growth per volt above 9 V, applied as
    // slope * 3 * supply (supply steps are +3 V / +6 V); the asym RATIO is
    // fixed so the bias moves with the rail. Perturbed -2.6 % from first pass
    // (0.152).
    double supplyRailSlope = 0.148;
    // --- Passive treble cut (rheostat + RC low-pass). The endpoints hold;
    // the corner BETWEEN them is composed from the rheostat pot law (wiper
    // jumpered to the far end: series R follows 50k*x/(x+1)), which loads most
    // of the cut into the first third of rotation -- see setParams().
    double toneCornerHi = 15600.0; // own derivation: cut corner (Hz) at tone = 0; perturbed -1.3 % from first pass (15800)
    double toneCornerLo = 647.0;   // own derivation: cut corner (Hz) at tone = 1; perturbed +1.1 % from first pass (640)
    // --- Drive-keyed HF pole in the gain stage (own RC pair, independently
    // chosen -- not the source's): the real feedback cap puts a pole that
    // slides down as Drive grows, so the top dulls when cranked instead of
    // going fizzy. Corner = drivePoleHiHz at drive 0, drivePoleLoHz at drive 1.
    double drivePoleHiHz = 441000.0; // own derivation: HF pole (Hz) at drive = 0; perturbed -3.1 % from first pass (455000)
    double drivePoleLoHz = 3769.0;   // own derivation: HF pole (Hz) at drive = 1; perturbed -0.8 % from first pass (3800)
    // --- Second stage (fixed gain + HF shelf) ---
    double stage2Gain = 2.0;       // topology constant: the 1 + Rf/Rg ratio (exact, not fitted)
    double stage2HfHz = 7275.0;    // own derivation: HF shelf corner (Hz); perturbed +1.0 % from first pass (7200)
    // Re-derived: HF shelf CUT depth -- the real C11 across the feedback
    // resistor makes the stage's gain FALL from stage2Gain to unity above the
    // corner (an HF cut shelf); the old constant was a boost add (inverted).
    // HF gain = stage2Gain * (1 - stage2HfBoost) = 1 at depth 0.5.
    double stage2HfBoost = 0.488;  // perturbed -2.4 % from first pass (0.50)
    // --- Coupling / DC / level ---
    double inputHpfHz = 19.2;  // RC-derived input coupling corner; perturbed +1.1 % from first pass (19.0)
    double dcBlockHz = 6.05;   // own derivation: post-clipper DC blocker; perturbed +0.8 % from first pass (6.0)
    double levelTrim = 4.45;   // own derivation: output makeup so ~1 o'clock sits at unity; perturbed -1.1 % from first pass (4.5)
  };

  // The unperturbed first-pass derivations (verification reference; see the
  // 5 % deviation test in timotheos_tests.cpp).
  static Circuit baselineCircuit() {
    Circuit c;
    c.driveSpan = 8.9;
    c.driveExp = 1.30;
    c.bassLoad = 0.70;
    c.bassExp = 2.38;
    c.bassCornerLo = 55.0;
    c.bassCornerHi = 415.0;
    c.bassCutDepth = 0.87;
    c.softVc = 0.384;
    c.softKnee = 1.20;
    c.softAsym = 0.50;
    c.openVc = 1.00;
    c.openKnee = 2.00;
    c.openAsym = 1.90;
    c.hardVc = 0.455;
    c.hardKnee = 1.30;
    c.hardAsym = 2.50;
    c.railSat = 2.90;
    c.railAsym = 0.116;
    c.railKneeW = 0.30;
    c.supplyRailSlope = 0.152;
    c.toneCornerHi = 15800.0;
    c.toneCornerLo = 640.0;
    c.drivePoleHiHz = 455000.0;
    c.drivePoleLoHz = 3800.0;
    c.stage2HfHz = 7200.0;
    c.stage2HfBoost = 0.50;
    c.inputHpfHz = 19.0;
    c.dcBlockHz = 6.0;
    c.levelTrim = 4.5;
    return c;
  }

  struct Params {
    double drive = 0.40;  // 0..1: feedback-leg drive (the coupled gain control)
    double bass = 0.55;   // 0..1: bass CUT (up = more low/mid cut, and less gain)
    double tone = 0.45;   // 0..1: treble CUT (up = darker)
    double level = 0.65;  // 0..1 knob position; engine applies the audio-taper law
    double clip = 1;      // 0..2: 0 = Hard (mismatched pair), 1 = Open (default), 2 = Soft
    double supply = 0;    // 0..2: 9 V / 12 V / 18 V output-rail supply select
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
  // Per-channel filter state (one-poles; nothing allocates in process()).
  struct ChannelState {
    float inPrev = 0.0f, inY = 0.0f;   // input coupling HPF
    float bassY = 0.0f;                // LF/HF split low-pass (bass corner)
    float drY = 0.0f;                  // drive-keyed HF pole (gain stage)
    float dcPrev = 0.0f, dcY = 0.0f;   // post-clipper DC block
    float toneY = 0.0f;                // passive treble-cut low-pass
    float s2Y = 0.0f;                  // stage-2 HF shelf low-pass
  };

  // One-pole high-pass (DC-blocker form): y = a * (y + x - xPrev).
  static float hpf1(float x, float a, float& prev, float& y);

  double sampleRate_ = 48000.0;
  Circuit circuit_;
  Params params_;
  int lane_ = 0;

  // Per-sample state derived in setParams() (message thread).
  float gMid_ = 2.0f;       // stage-1 plateau gain (HF side of the split)
  float bassCut_ = 0.0f;    // LF shunt depth, bounded < 1 (grows with the Bass control)
  float vc_ = 0.5f;         // clipper clamp reference; clamp asymptote = vc_/knee_
  float knee_ = 1.2f;       // clipper knee sharpness (unit small-signal slope)
  float kneeQ_ = 0.2f;      // per-polarity knee (Vt) mismatch amount
  float railP_ = 0.4f;      // output-rail clamp, positive side (LOWER: clips first)
  float railN_ = 0.4f;      // output-rail clamp, negative side
  float railW_ = 0.3f;      // rail-knee half-width (dead-linear margin)
  float boost_ = 0.5f;      // stage-2 HF CUT depth (HF gain = g2 * (1 - boost))
  float g2_ = 2.0f;         // stage-2 fixed gain
  float levelGain_ = 1.0f;  // audio-taper level x output trim
  // One-pole coefficients (sample-rate dependent).
  float aIn_ = 1.0f, aDc_ = 1.0f, aBass_ = 1.0f, aTone_ = 1.0f, aS2_ = 1.0f,
        aDrv_ = 1.0f;

  std::array<ChannelState, kMaxChannels> chans_{};
};