// C1Chorus.h — the 'C-1 Chorus' effect block's engine (EffectKind::C1Chorus).
//
// A classic 512-stage bucket-brigade chorus ensemble, modeled functionally:
// an analog preamp stage whose LEVEL control drives soft-clipping saturation,
// a modulated fractional delay line (the two-phase-clock ensemble's heart)
// with pre-emphasis in and anti-imaging/reconstruction low-pass out, and a
// slightly asymmetrical analog-flavored LFO. De-branded by law: no
// vendor/product/chip names anywhere in shipped code (house rule 2026-12-13)
// — every comment describes FUNCTION, never provenance.
//
// Mode axis (the house SAVE CONTRACT pattern, the BbdChorus/JuneChorus
// precedent). The mode is persisted as the int c1ChorusMode in
// 0..kNumModes-1 and the numbers are NEVER renumbered — appending a new mode
// at the end is save-safe. M0 Chorus is the default face. ZERO entry seeds
// (the 2026-12 zero-seed ruling): no knob is ever re-seeded on a mode change
// — the mode selects WHICH dials drive the LFO (Chorus: INTENSITY scales rate
// 0.5-5 Hz AND depth together, the single-knob law; Vibrato: VIBRATE RATE
// 0.5-8 Hz, VIBRATE DEPTH) and gates the dry path (the vibrato dry-mute law:
// a hard gate smoothed over a few ms so mode switches never click). Both
// modes share ONE signal path, so there is no per-mode dynamics state to
// clear — the mode edge only re-aims smoothed targets, which glide.
//
// Signal flow (per the fixed ticket contract):
//   1. Input preamp: level drives an asymmetrical tanh-class soft clip
//      (even-order coloration) + a peak-hold state exposed through the house
//      meter pattern (the block's "peak" payload field).
//   2. Post-preamp split: A = dry passthrough (Chorus) / dry MUTED (Vibrato,
//      smoothed hard gate); B = wet path: pre-emphasis HP + 3rd-order ~10 kHz
//      anti-imaging LP -> modulated fractional delay line (total delay
//      3-10 ms, center ~5 ms, Lagrange-3 interpolation, very low-level
//      odd-order soft saturation on the wet path only) -> reconstruction LP
//      ~10 kHz.
//   3. LFO: slightly asymmetrical triangle/sine hybrid, PHASE-CONTINUOUS rate
//      changes (the phase is integrated; the RATE is smoothed, never the
//      phase — intensity moves never jump).
//   4. Stereo spread (0..1, default 1): 1 = hard-panned dry-LEFT/wet-RIGHT
//      render (the stereo output's separate dry/wet buses); 0 = summed
//      dry+wet on both channels.
//
// SAMPLE-RATE LAW: every ms/sample-count/cutoff constant is specified at
// 48 kHz and scaled by rateScale (48000/sampleRate) computed in prepare() —
// chain oversampling must never retime the engine. prepare() resets DSP
// state, never param identity, and re-syncs the mode latch. Knob moves are
// smoothed zipper-free with block-size-invariant time constants (the
// per-sample coefficients are derived from the sample rate in prepare()).
// process() allocates nothing, takes no locks, and makes no blocking calls.

#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <vector>

class C1Chorus {
 public:
  // Mode axis (append-only — the save contract; see the header comment).
  enum Mode { Chorus = 0, Vibrato = 1 };
  static constexpr int kNumModes = 2;
  static const char* modeName(int index) {
    // Display names only — the mode INTS are the save-compat contract and
    // never move (the mode menu, the strip's mode line and the display-name
    // pins all read this table).
    static const char* names[kNumModes] = {"Chorus", "Vibrato"};
    return names[juce::jlimit(0, kNumModes - 1, index)];
  }

  struct Params {
    // POSITIONAL ORDER IS THE CONTRACT: {level, mode, intensity, vibDepth,
    // vibRate, stereoSpread} — the ChainBlock.h funnel (c1ChorusParams),
    // the ProcessorChain pack sites and the ProcessorState save/load all
    // pack in this exact order. ALL fields are normalised 0..1 floats; the
    // engine maps them to real units (see C1Chorus.cpp applyParams).
    float level = 0.5f;         // 0..1 -> preamp drive into the soft clip
    float mode = 0.0f;          // 0..1 face over 0..kNumModes-1 (Chorus = 0, the default face)
    float intensity = 0.5f;     // 0..1 -> the Chorus single-knob law: LFO rate 0.5..5 Hz AND depth together
    float vibDepth = 0.5f;      // 0..1 -> the Vibrato-mode depth (delay-line swing)
    float vibRate = 0.5f;       // 0..1 -> the Vibrato-mode LFO rate face: 0.5..8 Hz
    float stereoSpread = 1.0f;  // 0..1 -> 1 = hard-panned dry-left/wet-right, 0 = summed dry+wet
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& p);
  /** Non-latching restore (the JuneChorus/BbdChorus precedent): pre-sync the
   * mode latch so a restored Vibrato state does NOT fire the live mode edge
   * over the saved values. */
  void setParamsFromState(const Params& p);
  // NOTE: no setLane — the fixed contract's class surface has none. C-1 is
  // channel-pair aware via buffer.getNumChannels() (a 2ch buffer renders the
  // dry-left/wet-right spread; a 1ch buffer renders the summed dry+wet).
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }
  const Params& params() const { return params_; }
  /** Preamp peak-hold in dB (drive into the soft clip, -60 floor) — the
   * block meter atomic's source (Processor.cpp stores this right after
   * process(); getMeterLevels surfaces it as the "peak" payload field). */
  float peakMeterDb() const { return peakMeterDb_; }

 private:
  void applyParams();
  void resetModeDynamics();
  static float lfoWave(float phase);

  Params params_;
  double sampleRate_ = 0.0;
  // The 48 kHz law's scaler (48000/sampleRate) — sample-count constants
  // specified at 48 kHz divide by this to become live-rate sample counts.
  float rateScale_ = 1.0f;
  bool prepared_ = false;

  // --- Mode latch (the mode-wave contract) --------------------------------
  int mode_ = Chorus;      // the latched mode (clamped in setParams)
  int lastMode_ = Chorus;  // the previous push's mode (the edge detector)

  // --- Per-channel state (index 0/1; a one-channel buffer uses 0) ---------
  // Delay lines: sized in prepare() for the FULL 3-10 ms envelope + the
  // Lagrange-3 tap reach, so the depth law never reallocates.
  std::vector<float> line_[2];
  int lineLen_ = 0;
  int writePos_ = 0;
  // filt_[c][0] = the pre-emphasis HP (one-pole, LP-complement form);
  // filt_[c][1..3] = the 3rd-order anti-imaging LP (three one-poles);
  // filt_[c][4..5] = the reconstruction LP (two one-poles).
  float filt_[2][6] = {{0.0f}};
  // Per-channel output DC blockers (the preamp asymmetry's DC term).
  float dc_[2] = {0.0f};
  // The stereo-spread ramp (a control smoother — shared by both channels).
  float spreadSmooth_ = 1.0f;

  // --- Shared LFO + control smoothers --------------------------------------
  float lfoPhase_ = 0.0f;      // cycles, integrated per sample (phase-continuous)
  float rateSmooth_ = 2.75f;   // Hz, one-pole-smoothed toward rateTarget_
  float depthSmooth_ = 0.5f;   // 0..1, one-pole-smoothed toward depthTarget_
  float levelSmooth_ = 0.5f;   // 0..1, one-pole-smoothed toward params_.level
  float gateSmooth_ = 1.0f;    // dry gate: 1 = dry passes (Chorus), 0 = muted (Vibrato)
  float rateTarget_ = 2.75f;
  float depthTarget_ = 0.5f;
  float gateTarget_ = 1.0f;

  // Per-sample smoothing coefficients (block-size invariant — derived from
  // the sample rate in prepare()).
  float rateCoef_ = 0.0f;
  float depthCoef_ = 0.0f;
  float levelCoef_ = 0.0f;
  float gateCoef_ = 0.0f;
  float spreadCoef_ = 0.0f;
  float dcCoef_ = 0.0f;
  // Filter coefficients (computed from the sample rate in prepare()).
  float preHpCoef_ = 0.0f;
  float antiLpCoef_ = 0.0f;
  float reconLpCoef_ = 0.0f;

  // Peak-hold meter state (dB, -60 floor). Attack is instant; release is a
  // one-pole (~300 ms) computed in prepare().
  float peakHold_ = 0.0f;       // linear peak-hold of the preamp drive
  float peakRelCoef_ = 1.0f;
  float peakMeterDb_ = -60.0f;

  // --- Constants (48 kHz law — every ms/Hz/sample figure below is the
  // 48 kHz spec; prepare() scales the sample counts by rateScale). ---------
  // The total-delay law: the LFO walk is mapped ONE-SIDED from the 3 ms
  // base, so the delay spans exactly 3-10 ms at full depth and ~4.75 ms
  // (center of [3, 6.5]) at the factory 0.5 dial — the contract's
  // "3-10 ms, center ~5 ms, depth swing grows with intensity".
  static constexpr float kDelayBaseMs = 3.0f;     // the envelope floor
  static constexpr float kDelaySpanMs = 7.0f;     // full-scale span (base + span = 10 ms)
  static constexpr float kDelayMaxMs = 10.0f;     // the line-sizing envelope ceiling
  static constexpr float kPreEmphHz = 150.0f;     // pre-emphasis HP corner
  static constexpr float kAntiImageHz = 10000.0f; // 3rd-order LP composite -3 dB corner
  static constexpr float kReconHz = 10000.0f;     // reconstruction LP composite -3 dB corner
  // Cascade scalings: for n identical one-poles at fc, the cascade's -3 dB
  // lands at f = fc * kPoleScale(n) — so the per-pole corner is the
  // composite corner / kPoleScale(n).
  static constexpr float kThreePoleScale = 0.50984f;  // sqrt(2^(1/3) - 1)
  static constexpr float kTwoPoleScale = 0.64359f;    // sqrt(sqrt(2) - 1)
  static constexpr float kChorusRateMinHz = 0.5f;
  static constexpr float kChorusRateMaxHz = 5.0f;   // intensity scales rate AND depth
  static constexpr float kVibRateMinHz = 0.5f;
  static constexpr float kVibRateMaxHz = 8.0f;      // the vibRate face
  static constexpr float kColorCubic = 0.07f;       // wet-path odd-order soft saturation (x - k*x^3)
  static constexpr float kPreAsym = 0.22f;          // preamp even-order coloration (t + k*t^2)
  static constexpr float kPreDriveMax = 6.0f;       // level=1 -> 7x drive into the clipper
  static constexpr float kTriRiseFrac = 0.46f;      // the LFO triangle's uneven rise split
  static constexpr float kTriSineMix = 0.55f;       // triangle/sine hybrid balance
  static constexpr float kDcHz = 10.0f;             // output DC-blocker corner
  static constexpr float kRateTauSec = 0.020f;      // LFO rate smoothing (phase stays continuous)
  static constexpr float kDepthTauSec = 0.030f;     // depth smoothing
  static constexpr float kLevelTauSec = 0.020f;     // preamp level smoothing
  static constexpr float kGateTauSec = 0.005f;      // vibrato dry-gate ramp ("a few ms")
  static constexpr float kSpreadTauSec = 0.030f;    // stereo spread ramp
  static constexpr float kPeakRelTauSec = 0.300f;   // peak-hold release
  static constexpr float kLineMarginSamples = 8.0f; // 48 kHz-law interpolation/tap margin
};