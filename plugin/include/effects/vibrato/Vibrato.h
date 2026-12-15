#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <cstdint>
#include <vector>

/**
 * Vibrato: a ChainBlockType::EFFECT block (EffectKind::Vibrato).
 *
 * A dedicated pitch-vibrato block: one circular delay line per side (L/R),
 * read at a modulated position driven by a mode-selected LFO. The LFO phase
 * is SHARED between the sides; the per-side phase offset is the Spread knob
 * (0..1 -> 0..180 degrees), so Spread is a pure phase-offset control -- there
 * is no M/S width stage and no crossfeed (the dry path is untouched; the
 * block's surrounding Mix machinery blends the wet against the dry copy).
 *
 * Like the other model-less effects, process() replaces the buffer with the
 * WET vibrato sum (no dry+wet internal mix): the block's surrounding
 * input-gain / Mix / Out-gain machinery blends wet against dry. Power/bypass
 * is the block's enabled flag + wet fade, not a param.
 *
 * Lane law (mirrors JuneChorus): a 2-channel buffer is the mono-chain mode --
 * the input is NEVER routed or split: the channels' AVERAGE drives BOTH side
 * delay lines (each already carries its own LFO phase offset), and the two
 * wet renders come out on L/R directly. A 1-channel buffer is a stereo-chain
 * lane: setLane(lane) picks the side (0 / 1), so the two lanes of a stereo
 * chain get the two ends of the spread.
 *
 * The depth law is ADDITIVE around the base: readDelay = baseSamples +
 * depthEff * lfo * excursionSamples with excursion = +-1.2 ms at depth 1
 * (kVibMaxExcursionMs, sample-rate derived in prepare) -- the excursion
 * magnitude is independent of the base time, the classic vibrato law. The
 * read is June-quality linear interpolation with the DC-restore trick
 * (raw = line[prev] + line[read]*(1-frac); out = raw - (1-frac)*z1;
 * v.z1 = out) and a negative-offset-safe modular read; a one-pole DC block
 * (June DCBlock pattern, kDcCutoff) sits on each side's wet sum.
 *
 * Feedback (user ruling 2026-12-15): the Feedback knob recirculates the
 * side's last line read into the delay-line input with the loop gain capped
 * below 1 (kMaxFeedback 0.9 -- the house law). There is NO saturation/clip
 * anywhere inside the feedback loop (the unit-gain-clip law stays vacuous
 * and the loop is unconditionally bounded-and-finite at every setting in
 * every mode -- pinned by AllModesAreBoundedAndFinite at fb max). Per the
 * perceptual-placement law the feedback coloration rides the delay-line
 * INPUT, so it shapes the whole wet signal including the first output --
 * there are no recirculation-only stages in this engine.
 *
 * Tone law (user ruling, OPPOSITE of June's pole-side tone): HIGH = BRIGHTER
 * -- the Tone knob is a wet one-pole low-pass whose cutoff runs 2 kHz..20 kHz
 * on a log law (0.5 = 6.3 kHz); up = brighter. June's tone knob is
 * pole-side (higher = darker); do not mirror its direction here.
 *
 * Threading, like JuneChorus: prepare() from prepareToPlay sizes the delay
 * lines; setParams() on the message thread under chainMutex precomputes the
 * control targets; process() on the audio thread with zero allocation.
 *
 * All Params are stored normalised 0..1 (the rate/time/tone/feedback faces
 * map to real units in setParams; see the PARAMS block below).
 */
class Vibrato {
 public:
  // Mode axis (the save contract, the JuneChorus/UniMod pattern). The mode is
  // persisted as the int vibratoMode in 0..kNumModes-1 and the numbers are
  // NEVER renumbered -- appending a new mode at the end is save-safe.
  // ZERO entry seeds (the 2026-12 zero-seed law): no knob is ever re-seeded
  // on a mode change -- all character comes from mode-internal always-on
  // FLOORS/CEILS (the floor-select block of computeTargets: spread = max
  // select, depth = additive with clamp, tone = multiplicative ceiling) plus
  // the mode's LFO shape, so the knobs stay where the user put them and
  // remain overlays. Every mode carries an immediately-
  // perceptible STATIC body (the burst-domain law): Classic = the always-on
  // gentle HF damping coloration, Tape = the wow/flutter dark rolloff,
  // Modern = the quadrature L/R spread (beating from the first sample),
  // Random = the sample-and-hold warble.
  enum Mode {
    kClassic = 0,  // smooth sine LFO + always-on gentle HF damping (default)
    kTape = 1,     // triangle walker + wow/flutter 3-sine sum + drift walk + dark ceiling
    kModern = 2,   // clean sine, no damping, quadrature spread floor
    kRandom = 3,   // sample-and-hold warble (fixed-seed xorshift32, smoothed)
  };
  static constexpr int kNumModes = 4;
  static const char* modeName(int index) {
    // Display names only -- the mode INTS are the save-compat contract and
    // never move (the mode menu, the strip's mode line and the display-name
    // pins all read this table).
    static const char* names[kNumModes] = {"Classic", "Tape", "Modern", "Random"};
    return names[juce::jlimit(0, kNumModes - 1, index)];
  }

  struct Params {
    double rate = 0.5;      // 0..1 -> LFO Hz, two-segment log 0.1..1.6..10 (noon = 1.6 Hz)
    double depth = 0.5;     // 0..1 -> 0..+-1.2 ms excursion @48k (additive around the base)
    double time = 0.4;      // 0..1 -> 2..14 ms base delay (0.4 = 6.8 ms, the ~7 ms anchor)
    double spread = 0.0;    // 0..1 -> L/R LFO phase offset 0..180 degrees (0 = dual-mono)
    double tone = 0.5;      // 0..1 -> wet LP 2..20 kHz log; HIGH = BRIGHTER (user ruling)
    double feedback = 0.0;  // 0..1 -> loop gain 0..0.9 (kMaxFeedback cap; off by default)
    // --- Mode axis (appended LAST -- the positional packer order in
    // ChainBlock.h must match). The mode is the save contract (0..kNumModes-1,
    // append-only ints); the ZERO-seed law means no live mode transition ever
    // moves any other field.
    int mode = 0;
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Non-latching restore (the JuneChorus/BbdDelay precedent): pre-sync the
      mode latch edge so a restored Tape/Modern/... state does NOT fire the
      mode edge dynamics (resetModeDynamics) on restore -- the saved numbers
      win and the mode-gated state stays clean from the first sample. */
  void setParamsFromState(const Params& params);
  /** Lane hint (0 = left, 1 = right). In stereo-chain mode each lane is mono
      and this picks the side (the two ends of the spread); in mono-chain mode
      the buffer carries both channels and it is inert. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }

  const Params& params() const { return params_; }

 private:
  // One side of the vibrato pair: its own circular delay line + interp/DC/
  // tone memories + the mode-gated LFO dynamics. The LFO PHASE is per-side
  // (side 1 is offset by the spread); every other dynamic (the mode shape
  // states) is per-side too, so the two lanes of a stereo chain decorrelate.
  struct Side {
    std::vector<float> line;  // the circular delay line (zeroed in prepare)
    int length = 0;           // samples (kMaxDelayMs * sr * 0.001 * 2)
    int writePos = 0;         // next write slot (starts at length-1, the June priming)
    float z1 = 0.0f;          // the interpolation DC-block memory
    float lastOut = 0.0f;     // the last raw line read (the feedback loop tap)
    float dcIn = 0.0f, dcOut = 0.0f;  // the wet-sum DC blocker (June dcTick state)
    float toneZ = 0.0f;       // the wet tone one-pole state
    float vibSmooth = 0.0f;   // the smoothed modulation offset (samples) -- absorbs
                              // the mode-shape step at a live edge (click-free law)
    // --- Mode-gated LFO dynamics (resetModeDynamics + reset hard-restart):
    float phaseBase = 0.0f;   // the shared carrier phase (cycles, [0,1))
    float wowPhase = 0.0f;    // Tape: the 0.05 Hz wow sine phase (cycles)
    float flutterPhase = 0.0f;  // Tape: the 0.7 Hz mid sine phase (cycles)
    float wowPhase2 = 0.0f;   // Tape: the 4.3 Hz flutter sine phase (cycles)
    float driftPhase = 0.0f;  // Tape: the drift-table walk position (cycles)
    float shPhase = 0.0f;     // Random: the S&H redraw phase (cycles, rate/4)
    int shTick = 0;           // Random: the last redraw tick (floor(shPhase))
    std::uint32_t shPrng = 0;  // Random: the xorshift32 state (fixed seed at reset)
    float shHold = 0.0f;      // Random: the held S&H target (-1..1)
    float shSmooth = 0.0f;    // Random: the one-pole-smoothed S&H value
    float dampZ = 0.0f;       // Classic: the damping one-pole state
  };

  // --- The parameter laws (named constants; every face is 0..1 normalized) --
  // Rate: a TWO-SEGMENT log law so BOTH anchors hold (a single log law from
  // 0.1..10 Hz has its geometric center at 1.0 Hz, not the approved 1.6):
  // 0..0.5 maps 0.1 -> 1.6 Hz, 0.5..1 maps 1.6 -> 10 Hz.
  static constexpr double kVibRateMinHz = 0.1;
  static constexpr double kVibRateNoonHz = 1.6;
  static constexpr double kVibRateMaxHz = 10.0;
  // Time: linear 2..14 ms (the 0.4 default = 6.8 ms, the ~7 ms anchor).
  static constexpr double kVibMinDelayMs = 2.0;
  static constexpr double kVibMaxDelayMs = 14.0;
  // The line is allocated for kMaxDelayMs (covers the 14 ms max base time +
  // the excursion + the interp guard at 192 kHz); allocate for MAX, never realloc.
  static constexpr double kLineMaxDelayMs = 16.0;
  // The depth law's excursion: +-1.2 ms at depth 1 (sample-rate derived in
  // prepare; @48k = 57.6 samples, @192k = 230.4 samples).
  static constexpr double kVibMaxExcursionMs = 1.2;
  // Spread: 0..1 -> 0..180 degrees of LFO phase offset (0.5 cycles).
  static constexpr float kSpreadMaxCycles = 0.5f;
  // Tone: wet LP 2..20 kHz log (HIGH = brighter); the cutoff is a target,
  // smoothed per sample in process (tau 5 ms) toward it.
  static constexpr double kToneMinHz = 2000.0;
  static constexpr double kToneMaxHz = 20000.0;
  // Feedback: loop gain 0..kMaxFeedback (the house law: capped < 1, no clip
  // anywhere inside the loop -> unconditionally bounded).
  static constexpr float kMaxFeedback = 0.9f;
  static constexpr float kWetGain = 1.0f;  // the fixed wet gain
  static constexpr float kDcCutoff = 0.01f;  // the wet-sum DC-block cutoff

  // --- Mode-wave constants (the floors are STARTING PROPOSALS tuned for
  // burst-domain distinctness; every one is a named tunable with its measured
  // rationale; whole-term selects, never multiply-by-0) ---
  // Classic: the always-on gentle HF damping coloration (the mode's static
  // body -- a second one-pole blended onto the wet by the dampMix_ ramp;
  // hard-skipped at exactly 0.0 outside the mode so the other modes and the
  // settle path are bit-clean).
  static constexpr double kClassicDampHz = 10000.0;
  // The damp blend AMOUNT (design: "gentle" HF damping): the 10 kHz one-pole
  // enters the wet at HALF weight, never as a full replacement. Measured
  // 2026-12-15: a full blend dragged the Classic noise centroid from ~6.7 kHz
  // to ~5.2 kHz -- a hard LP, not gentle damping, and it compressed the
  // Tape-darkness guard gap (the ceiling law is the Tape character, not the
  // damp stage).
  static constexpr float kClassicDampAmount = 0.5f;
  // Classic: the depth floor + the always-on gentle HF damping (the mode's
  // immediate static body -- the damping coloration is present from sample 0).
  static constexpr float kClassicDepthFloor = 0.30f;
  // Tape: the depth floor + the darkening CEILING (the tone law is
  // high=brighter, so the dark overlay forces the tone DOWN -- min(user,
  // ceil); a floor would BRIGHTEN) + the wow/flutter anchors (the TapeEcho
  // 3-sine law: rates 0.05/0.7/4.3 Hz, weights 0.5714/0.2857/0.1429) + the
  // drift walk (~0.2 Hz, a QUARTER of the modulation weight -- TapeEcho's
  // quarter-depth law).
  static constexpr float kTapeDepthFloor = 0.40f;
  static constexpr float kTapeToneCeil = 0.35f;  // ~3.4 kHz wet LP ceiling
  static constexpr double kTapeWowHz = 0.05;
  static constexpr double kTapeFlutterHz = 4.3;
  static constexpr double kTapeMidHz = 0.7;
  static constexpr float kTapeWowWeight = 0.5714f;
  static constexpr float kTapeFlutterWeight = 0.1429f;
  static constexpr float kTapeMidWeight = 0.2857f;
  static constexpr double kTapeDriftHz = 0.2;
  static constexpr float kTapeDriftWeight = 0.25f;
  // The Tape LFO mixture: triangle (the user-rate carrier) + wow/flutter sum
  // + drift walk, weights summing to 1.0 so the mixture stays in [-1, 1].
  static constexpr float kTapeTriWeight = 0.55f;
  static constexpr float kTapeWowSumWeight = 0.30f;
  static constexpr float kTapeDriftFinalWeight = 0.15f;
  // Modern: the quadrature spread floor (0.5 = 90 degrees of L/R LFO phase
  // offset -- the static L/R body from the first sample; the brief's
  // "0.25 (90deg)" note is internally inconsistent with the approved
  // 0..180-degree spread law, so the floor lands the STATED 90 degrees:
  // deviation recorded) + the depth floor. No damping (hard-skipped).
  static constexpr float kModernSpreadFloor = 0.5f;
  static constexpr float kModernDepthFloor = 0.35f;
  // Random: the depth floor + the S&H law (fixed-seed xorshift32 redrawn at
  // rate/4 Hz, one-pole smoothed at ~25 ms -- the warble's body).
  static constexpr float kRandomDepthFloor = 0.45f;
  static constexpr double kRandomRedrawDiv = 4.0;  // redraw at rate/4 Hz
  static constexpr double kRandomTauSec = 0.025;   // the S&H smoothing tau
  // The modulation-offset glide: the per-side one-pole that absorbs the
  // mode-shape step at a live edge (the click-free law). Deliberately FAST
  // (1 ms) so the settled vibrato depth/rate is untouched at the 10 Hz top of
  // the rate law (first-order lag at 10 Hz / 1 ms: <0.4% depth loss).
  static constexpr double kOffsetTauSec = 0.001;
  // The fixed PRNG seeds (NEVER juce::Random -- time-seeding is recorded
  // digest debt): the drift table's fill seed (a distinct constant from
  // TapeEcho's 0x7A11DE0u -- this table is Vibrato's own) and the two S&H
  // side seeds. Deterministic reset: reset()/prepare() restore these.
  static constexpr std::uint32_t kDriftSeed = 0x4B0B17AEu;
  static constexpr std::uint32_t kRandomSeed0 = 0x1234ABCDu;
  static constexpr std::uint32_t kRandomSeed1 = 0x9E3779B9u;

  // Drift table (the TapeEcho Drifter law, built ONCE in prepare: fixed-seed
  // xorshift fill -> circular 64-wide moving average -> peak renormalise).
  static constexpr int kDriftTableSize = 1024;
  std::array<float, kDriftTableSize> driftTable_{};

  std::array<Side, 2> sides_{};

  // --- Control values (mapped from Params in setParams()) ---
  int lane_ = 0;
  int mode_ = kClassic;
  int lastMode_ = kClassic;
  // The mode-edge transition ramp: the Classic damping stage steps in/out
  // discontinuously if hard-gated, so it rides a 5 ms one-pole that SNAPS to
  // its endpoint (exactly 0.0f / 1.0f -- at the endpoints the gated block
  // hard-skips, so a settled render is bit-clean and Classic is exact). The
  // Tape/Modern/Random floors and the spread/tone floors ride the EXISTING
  // 5 ms control smoothing (they are control targets, not stages). This is a
  // transition smoother, NOT a mode dynamic: resetModeDynamics leaves it to
  // the glide; reset() (cold start) snaps it to its endpoint.
  float dampMix_ = 0.0f;
  float dampCoef_ = 0.0f;   // the Classic damping one-pole coefficient (prepare)
  // Sample-accurate first-order smoothing: the per-sample lerp rate and the
  // smoothed control values that converge to their setParams() targets (tau
  // 5 ms; every smoothed value SNAPS in reset() -- the cold-start law, so a
  // restored/cold block never glides from a stale value).
  float smoothRate_ = 0.005f;  // 1 - exp(-1/(tau*sr)), tau = 5 ms
  float smoothHz_ = 1.0f;      // smoothed LFO rate (Hz)
  float smoothDepth_ = 0.5f;   // smoothed depthEff
  float smoothSpread_ = 0.0f;  // smoothed spreadEff (cycles)
  float smoothToneCoef_ = 0.5f;  // smoothed tone one-pole coefficient
  float smoothFb_ = 0.0f;      // smoothed feedback loop gain
  float hzTarget_ = 1.6f;      // the rate target (set in setParams)
  float depthTarget_ = 0.5f;
  float spreadTarget_ = 0.0f;
  float toneCoefTarget_ = 0.5f;
  float fbTarget_ = 0.0f;
  // The Time knob (the BbdDelay P8 law): LIVE edits GLIDE (per-sample one-
  // pole toward timeTarget_), prepare/reset SNAP (time_ = target -- the
  // cold-start law; a restored block never glides its base delay).
  float time_ = 6.8f;          // the smoothed base delay (samples)
  float timeTarget_ = 6.8f;
  float excursion_ = 57.6f;    // kVibMaxExcursionMs in samples (prepare)
  float randomCoef_ = 0.0f;    // the Random S&H smoothing coefficient (prepare)
  float offsetCoef_ = 0.0f;    // the modulation-offset glide coefficient (prepare)

  Params params_;
  double sampleRate_ = 48000.0;
  bool prepared_ = false;

  // The control targets, mapped from the normalized faces of params_ (the
  // mode-gated floor/ceiling selects). Shared by setParams (live) and reset()
  // (the cold-SNAP law): a cold/restored block lands on its own targets.
  void computeTargets();
  // The two-segment log rate law (see the constants above).
  static double rateHzFrom01(double v);
  // The tone one-pole coefficient from a cutoff (prepare/process smoothing).
  static float toneCoefFromHz(double hz, double sr);
  // The mode-gated dynamics state (the LFO phases, the wow/flutter/drift
  // phases, the S&H state + the PRNG seeds): reset on the live mode edge
  // (setParams) and on reset(); a mode change must never inherit another
  // mode's phase. Static: touches only the Side state.
  static void resetSideDynamics(Side& side, std::uint32_t seed);
  // The mode edge clears the mode-gated state (see resetSideDynamics); the
  // smoothed controls, the interp/DC memories and the damp ramp are NOT
  // touched (transition smoothers, not mode dynamics).
  void resetModeDynamics() {
    resetSideDynamics(sides_[0], kRandomSeed0);
    resetSideDynamics(sides_[1], kRandomSeed1);
  }
};