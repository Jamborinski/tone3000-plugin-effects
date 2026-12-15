#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <cstdint>

/**
 * Phaser: a ChainBlockType::EFFECT block (EffectKind::Phaser).
 *
 * A dedicated phaser block: a serial cascade of first-order allpass sections
 * per side, swept by a mode-selected LFO. The sections are the SRFilters
 * first-order-allpass family (pole at -a, |a| < 1 by construction), recirculated
 * with a BIPOLAR feedback (face 0..1, noon 0.5 = 0 -> +-0.9 loop gain) so noon
 * gives the purest notches, up resonates and down peaks/inverts. The wet is the
 * parallel blend kWetGain * 0.5 * (x + v): full nulls where the cascade phase
 * reaches pi at fb = 0, resonant peaks at fb != 0. NO delay line and NO host
 * latency (latencySamples() == 0).
 *
 * Like the other model-less effects, process() replaces the buffer with the
 * WET phaser sum (no dry+wet internal mix): the block's surrounding
 * input-gain / Mix / Out-gain machinery blends wet against dry. Power/bypass
 * is the block's enabled flag + wet fade, not a param.
 *
 * Lane law (mirrors Vibrato/JuneChorus): a 2-channel buffer is the mono-chain
 * mode -- the input is NEVER routed or split: the channels' AVERAGE drives BOTH
 * side cascades (side B carries the fixed LFO phase offset
 * kPhaserSideOffsetCycles = 0.25 = 90 degrees) and the two wet renders come out
 * on L/R directly. A 1-channel buffer is a stereo-chain lane: setLane(lane)
 * picks the side (0 / 1), so the two lanes of a stereo chain get the two ends
 * of the phase offset.
 *
 * STABILITY BOUND (the header-comment contract): every section is a first-order
 * allpass with |H| = 1 at EVERY frequency (pole at -a with |a| <= 0.99 < 1 by
 * construction -- t = tan(pi*fc/fs) > 0 for fc in (0, fs/2), and the coefficient
 * clamp |a| <= kPhaserCoefAbsCap is belt-and-suspenders: with the 160 Hz fc
 * floor it never binds at <= 96 kHz; at 192 kHz the low end compresses toward
 * the cap, documented at kPhaserCoefAbsCap). The feedback loop traverses the
 * cascade once per sample-delay: loop gain = fb * A * z^-1 with |A| = 1 (the
 * engagement blend (1-e)*x + e*AP(x) can only LOWER the magnitude, never raise
 * it) and |fb| <= 0.9 < 1, so the loop is BIBO stable at EVERY mode/param
 * extreme. Worst-case output bound: the loop recursion sums as a geometric
 * series -- |s[n]| <= |x[n]| + |fb|*|s[n-1]| (the allpass is magnitude-
 * preserving, the engagement blend can only lower it) -- so
 * |wet| <= |x|max/(1-|fb|): 5.0 at |fb| = 0.9 with |x|max = 0.5. The
 * sustained-train gate (< 8.0, hard clamp +-10) in phaser_tests.cpp pins it
 * empirically: the measured 2.881 peak sits at ~4.4 sigma of the AR(1)
 * pole-0.9 noise statistic, consistent with the negative energy slope. The
 * allpass is unity at DC, so the DC loop gain is fb < 1 -- no ratchet.
 * Empirical proof = the energy-growth-slope harness + knob-grid ceiling +
 * sustained-train ceiling in phaser_tests.cpp.
 *
 * Coefficient machinery: the section coefficients are rebuilt at CONTROL rate
 * (every kPhaserCoefRebuildDiv = 64 samples per side -- one wavetable lookup +
 * S * (exp2/tan/div), the UniMod precedent) and glided per sample through a
 * PURE SLEW LIMITER (aCur += jlimit(-+kPhaserMaxCoefStep, aTarget - aCur),
 * endpoint snap < 1e-6). There is NO one-pole tau anywhere in the loop feed --
 * the standing rule: a slew limiter is a rate cap, not a smoothing pole. The
 * per-section ENGAGEMENT ramps (mode-count changes) ride one-poles on the
 * OUTPUT-side engagement gain only (the blend multiplies the section's
 * contribution), never inside the allpass recursion.
 *
 * Threading, like Vibrato: prepare() from prepareToPlay sizes everything
 * (worst case 192 kHz; no heap on the audio path), setParams() on the message
 * thread under chainMutex computes the control targets, process() on the audio
 * thread with zero allocation.
 *
 * All Params are stored normalised 0..1 (the faces map to real units in
 * setParams; see the PARAMS block below). The mode is the int appended LAST.
 */
class Phaser {
 public:
  // Mode axis (the save contract, the Vibrato/JuneChorus/UniMod pattern). The
  // mode is persisted as the int phaserMode in 0..kNumModes-1 and the numbers
  // are NEVER renumbered -- appending a new mode at the end is save-safe.
  // ZERO entry seeds (the 2026-12 zero-seed law): no knob is ever re-seeded on
  // a mode change -- all character comes from the mode table (section count,
  // LFO shape, rate scale, fc range, stagger, depth octaves, depth floor) via
  // whole-term selects, so the knobs stay where the user put them.
  enum Mode {
    kClassic = 0,  // 4-section sine sweep, the reference phaser law (default)
    kDeep = 1,     // 6-section slow sine, deep narrow sweeps
    kModern = 2,   // 4-section triangle, fast + wide (the jet law)
    kDrift = 3,    // 6-section sample-and-hold wander (fixed-seed xorshift32)
  };
  static constexpr int kNumModes = 4;
  static const char* modeName(int index) {
    // Display names only -- the mode INTS are the save-compat contract and
    // never move (the mode menu, the strip's mode line and the display-name
    // pins all read this table).
    static const char* names[kNumModes] = {"Classic", "Deep", "Modern", "Drift"};
    return names[juce::jlimit(0, kNumModes - 1, index)];
  }

  struct Params {
    double rate = 0.5;      // 0..1 -> LFO Hz, two-segment log 0.05..0.5..5.0 (x mode rate scale)
    double depth = 0.55;    // 0..1 -> octave sweep width (whole-term per-mode floor)
    double feedback = 0.5;  // 0..1 -> BIPOLAR loop gain: noon 0.5 = 0 (purest notches), ends = +-0.9
    double tone = 0.6;      // 0..1 -> sweep CEILING (high = brighter); the geometric law from kPhaserToneFloorHz
    // --- Mode axis (appended LAST -- the positional packer order in
    // ChainBlock.h must match). The mode is the save contract (0..kNumModes-1,
    // append-only ints); the ZERO-seed law means no live mode transition ever
    // moves any other field.
    int mode = 0;
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Non-latching restore (the Vibrato/JuneChorus precedent): pre-sync the
      mode latch edge so a restored Deep/Modern/... state does NOT fire the
      mode edge dynamics (resetModeDynamics) on restore -- the saved numbers
      win and the engagement ramps + smoothed controls snap to their targets. */
  void setParamsFromState(const Params& params);
  /** Lane hint (0 = left, 1 = right). In stereo-chain mode each lane is mono
      and this picks the side (the two ends of the phase offset); in mono-chain
      mode the buffer carries both channels and it is inert. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }

  const Params& params() const { return params_; }

  // Test hook (the Reverb smTestAmt friend-probe precedent): the per-side
  // coefficient slew probe reads aCur/aTarget deltas through this.
  friend struct PhaserCoefSlewProbe;

 private:
  // The widest cascade any mode uses (Deep/Drift = 6).
  static constexpr int kMaxSections = 6;

  // One side of the phaser pair: its own allpass bank + LFO dynamics. The LFO
  // PHASE accumulator is per-side (side B evaluates at phase + the fixed
  // offset), CONTINUOUS across mode edges (never restarted -- that continuity
  // IS the click-free mechanism; reset() hard-restarts it).
  struct Side {
    // --- LFO dynamics ---
    float lfoPhase = 0.0f;   // the carrier phase (cycles, wrapped [0,1))
    float shPhase = 0.0f;    // Drift: the S&H redraw phase (cycles, rate/4)
    int shTick = 0;          // Drift: the last redraw tick (floor(shPhase))
    std::uint32_t shPrng = 0;  // Drift: the xorshift32 state (fixed seed at reset)
    float shHold = 0.0f;     // Drift: the held S&H target (-1..1)
    float shSmooth = 0.0f;   // Drift: the one-pole-smoothed S&H value
    // --- Coefficient machinery ---
    int coefCount = 0;       // the control-rate rebuild counter (0..kPhaserCoefRebuildDiv-1)
    std::array<float, kMaxSections> aTarget{};  // the rebuilt coefficient targets
    std::array<float, kMaxSections> aCur{};     // the slew-limited coefficients in use
    // --- Per-section allpass state (direct form y = a*x + x1 - a*y1) ---
    std::array<float, kMaxSections> apX1{};
    std::array<float, kMaxSections> apY1{};
    // --- Per-section engagement ramps (the mode-count-change smoother) ---
    std::array<float, kMaxSections> engage{};
    // --- Output path ---
    float fbMem = 0.0f;      // the RAW pre-DC cascade output, 1-sample delayed (the recirculation tap)
    float dcIn = 0.0f, dcOut = 0.0f;  // the wet DC blocker (June dcTick state)
  };

  // --- The parameter laws (named constants; every face is 0..1 normalized) --
  // Rate: a TWO-SEGMENT log law so BOTH anchors hold (the kVibRate* law):
  // 0..0.5 maps 0.05 -> 0.5 Hz, 0.5..1 maps 0.5 -> 5.0 Hz. The EFFECTIVE rate
  // is law(rate) * the mode's rate scale.
  static constexpr double kPhaserRateMinHz = 0.05;
  static constexpr double kPhaserRateNoonHz = 0.5;
  static constexpr double kPhaserRateMaxHz = 5.0;
  // The fc floor every section clamps to (the allpass coefficient stays finite
  // and the sweep keeps moving even when center * 2^(-depth) undershoots).
  static constexpr double kPhaserFcFloorHz = 160.0;
  // Tone law: fcCeilEff = kPhaserToneFloorHz * (modeFcMax / kPhaserToneFloorHz)^toneEff
  // -- HIGH tone = BRIGHTER (the ceiling rises toward the mode's top). The
  // floor anchor (800 Hz at tone 0) is a named tunable: it must sit below every
  // mode's fcMax and above the 160 Hz section floor so the ceiling is always
  // live. VERIFY the direction by measurement (the June tone-law lesson: the
  // knob's direction is a ship decision -- measure first).
  static constexpr double kPhaserToneFloorHz = 800.0;
  // The hard coefficient clamp |a| <= 0.99 (belt-and-suspenders): with t > 0
  // for fc in (0, fs/2) the law already yields |a| < 1, and with the 160 Hz
  // floor the clamp never binds at <= 96 kHz. At 192 kHz the lowest sweeps
  // compress toward the cap (t -> 0 makes a -> -1); documented, not reachable
  // in the supported rates.
  static constexpr float kPhaserCoefAbsCap = 0.99f;
  // Feedback: BIPOLAR. fb = jlimit(-1, 1, 2*face - 1) * 0.9 -- face 0.5 (noon)
  // = 0 (the purest notches), face 0 = -0.9 (peak/inverted), face 1 = +0.9
  // (resonant). The 0.9 cap is the house loop-gain law (< 1, no clip inside
  // the loop -> unconditionally bounded).
  static constexpr float kPhaserFbMax = 0.9f;
  static constexpr float kWetGain = 1.0f;      // the fixed wet gain (measure; named tunable)
  static constexpr float kPhaserDcCutoff = 0.01f;  // the wet DC-block cutoff (June law)
  // Per-side LFO phase offset (2-ch mono-chain mode): side B = side A + 0.25
  // cycles (90 degrees) -- the fixed quadrature that decorrelates the sides.
  static constexpr float kPhaserSideOffsetCycles = 0.25f;
  // Drift: the S&H redraw divisor (rate/4, the Vibrato kRandomRedrawDiv law),
  // the smoothing tau (the Vibrato kRandomTauSec precedent -- the "slew-limited
  // approach" to each hold) and the two FIXED per-side seeds (NEVER
  // juce::Random; deliberately distinct from every other engine's seeds:
  // 0x7A11DE0 / 0x4B0B17AE / 0x1234ABCD / 0x9E3779B9 are all taken).
  static constexpr double kPhaserRedrawDiv = 4.0;
  static constexpr double kPhaserDriftTauSec = 0.025;
  static constexpr std::uint32_t kPhaserDriftSeed0 = 0xA5A3F00Du;
  static constexpr std::uint32_t kPhaserDriftSeed1 = 0x3C17E9B5u;
  // The control-rate rebuild period (samples per side; the UniMod precedent:
  // one wavetable lookup + S * (exp2/tan/div) amortized over 64 samples).
  static constexpr int kPhaserCoefRebuildDiv = 64;
  // The per-sample coefficient slew cap. MEASURED worst-case |delta a / sample|
  // across all modes is ~1.2e-3 (Modern at its 12.5 Hz top x +-2.25 oct at
  // 48 kHz; pinned by PhaserStabilityTest.CoefSlewStepCoversWorstCaseSweep via
  // the PhaserCoefSlewProbe hook) -- this cap is ~3x that, so the fastest sweep
  // is NEVER rate-limited (the Modern rate-band guard proves it sonically) while
  // a param jump can still only walk the coefficients at a bounded rate.
  static constexpr float kPhaserMaxCoefStep = 4.0e-3f;
  // The per-section engagement ramp tau (the UniMod kLayerTauMs pattern):
  // sections entering the cascade for a new mode ramp 0 -> 1 over 6 ms on the
  // OUTPUT-side engagement gain (the blend multiplies the section's
  // contribution); sections leaving ramp to 0 then hard-skip at the endpoint.
  // The allpass recursion itself stays tau-free (the standing rule).
  static constexpr double kPhaserSectionTauSec = 0.006;
  // The endpoint epsilon snap (1e-6): settled renders are bit-clean because
  // every ramp/coefficient SNAPS to its exact endpoint.
  static constexpr float kPhaserEpsilonSnap = 1e-6f;

  // --- The mode table (named tunables; ALL values are first-audition
  // proposals -- the user will tune. S = section count; the LFO shape is the
  // mode branch; rateScale multiplies the two-segment log rate; fcRange is the
  // section-center geometric span; staggerOct spreads the section centers
  // log-spaced around the geometric center; depthOct is the octave sweep width
  // at depth 1; depthFloor is the whole-term depth select floor (the
  // zero-seed always-on body).
  static constexpr int kModeSections[kNumModes] = {4, 6, 4, 6};
  static constexpr double kModeRateScale[kNumModes] = {1.0, 0.6, 2.5, 1.0};
  static constexpr double kModeFcMinHz[kNumModes] = {200.0, 160.0, 160.0, 180.0};
  static constexpr double kModeFcMaxHz[kNumModes] = {2400.0, 1600.0, 6000.0, 3600.0};
  static constexpr double kModeStaggerOct[kNumModes] = {1.2, 0.9, 1.6, 1.2};
  static constexpr double kModeDepthOct[kNumModes] = {1.25, 1.00, 2.25, 1.75};
  static constexpr float kModeDepthFloor[kNumModes] = {0.35f, 0.50f, 0.45f, 0.45f};

  std::array<Side, 2> sides_{};

  // --- Control values (mapped from Params in setParams/computeTargets) ---
  int lane_ = 0;
  int mode_ = kClassic;
  int lastMode_ = kClassic;
  // The mode scalars cached from the mode table (applyModeScalars).
  int sections_ = kModeSections[kClassic];
  double fcGeoCenter_ = 1.0;   // sqrt(fcMin * fcMax) of the mode range
  double fcMaxMode_ = 1.0;     // the mode's top (the tone-ceiling anchor)
  double staggerOct_ = 1.0;
  double depthOct_ = 1.0;
  float depthFloor_ = 0.0f;
  // Sample-accurate first-order smoothing: the per-sample lerp rate and the
  // smoothed control values that converge to their setParams() targets
  // (tau 5 ms; every smoothed value SNAPS in reset() -- the cold-start law).
  float smoothRate_ = 0.005f;    // 1 - exp(-1/(tau*sr)), tau = 5 ms
  float smoothHz_ = 0.5f;        // smoothed EFFECTIVE LFO rate (Hz, x mode scale)
  float smoothDepth_ = 0.5f;     // smoothed depthEff (>= the mode floor)
  float smoothFb_ = 0.0f;        // smoothed BIPOLAR loop gain
  float smoothTone_ = 0.6f;      // smoothed tone face (0..1)
  float hzTarget_ = 0.5f;
  float depthTarget_ = 0.5f;
  float fbTarget_ = 0.0f;
  float toneTarget_ = 0.6f;
  // The one-pole coefficients (prepare).
  float engageCoef_ = 0.0f;   // the section engagement ramp (kPhaserSectionTauSec)
  float driftCoef_ = 0.0f;    // the Drift S&H smoothing (kPhaserDriftTauSec)

  Params params_;
  double sampleRate_ = 48000.0;
  bool prepared_ = false;

  // The control targets, mapped from the normalized faces of params_ (the
  // mode-gated whole-term floor select). Shared by setParams (live) and reset()
  // (the cold-SNAP law): a cold/restored block lands on its own targets.
  void computeTargets();
  // Cache the mode-table scalars for mode_ (sections_, fcGeoCenter_, ...).
  void applyModeScalars();
  // The two-segment log rate law (see the constants above).
  static double rateHzFrom01(double v);
  // The section count of a mode index (clamped).
  static int sectionCount(int mode);
  // The control-rate coefficient rebuild for one side: evaluate the mode LFO
  // at the side's current phase, map to the per-section fc centers, and write
  // the slew targets (t = tan(pi*fc/fs); a = (t-1)/(t+1); clamp |a|). Rebuilds
  // ALL kMaxSections (bypassed ones keep tracking too -- cheap, and an entering
  // section's coefficient is already in place at the mode edge).
  void rebuildSideCoefficients(Side& side, bool isRight);
  // One sample of one side: advance the LFO, redraw/glid the Drift S&H, run
  // the control-rate rebuild + per-sample coefficient slew, the engagement
  // ramps, the allpass cascade with the engagement blend, the bipolar
  // recirculation (RAW pre-DC tap), the parallel wet blend and the DC block.
  // Writes the clamped wet into `wet`.
  void renderSide(Side& side, bool isRight, float in, float sr, float dcCoef,
                  float& wet);
  // The mode-gated dynamics state (the Drift PRNG + hold): reset on the live
  // mode edge (setParams) and on reset(). Static: touches only the Side state.
  static void resetSideDynamics(Side& side, std::uint32_t seed);
  // The mode edge clears the mode-gated state and snaps the coefficients of
  // sections ENTERING the cascade (k in [prevSections, sections_) -- they were
  // bypassed, so the snap is invisible); the LFO phases, the engagement ramps,
  // the smoothed controls, the allpass memories and the output memories are
  // NOT touched (phase continuity + transition smoothers are the click-free
  // mechanism).
  void resetModeDynamics(int prevSections);
};