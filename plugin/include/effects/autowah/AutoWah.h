#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>

/**
 * AutoWah: a ChainBlockType::EFFECT block (EffectKind::AutoWah) — the
 * envelope filter (auto-wah).
 *
 * A dedicated auto-wah block: a Zavalishin TPT state-variable filter per
 * channel (the NoiseGate svf / SpringReverb boom-resonator family — the
 * Cytomic a1/a2/a3 form), whose cutoff is swept by a direction-selective
 * one-pole envelope follower on the DETECTOR chain (the user's first-
 * audition sidechain law): channel-AVERAGE mono (the house lane law — the
 * user's "sum" read as an average so the stereo level is preserved) → a
 * FIXED 150 Hz one-pole high-pass (so the low E/A strings cannot over-
 * trigger the sweep; hand-rolled, coefficient in prepare(), FEEDFORWARD —
 * it never taps the swept SVF's HP output: detector<-cutoff would close a
 * loop) → full-wave rectify → the SpringReverb envelope law (coef
 * 1 - exp(-1/(tau*sr)); attack/release are USER knobs here, control path
 * only, feedforward: the tau ban on feedback-loop feeds does not apply).
 * One cutoff modulates BOTH sides of the stereo pair; each channel keeps
 * its OWN filter state (the input is never routed or split). NO delay line
 * and NO host latency (latencySamples() == 0).
 *
 * Like the other model-less effects, process() replaces the buffer with the
 * WET wah sum (no dry+wet internal mix): the block's surrounding
 * input-gain / Mix / Out-gain machinery blends wet against dry. Power/
 * bypass is the block's enabled flag + wet fade, not a param. The block is
 * added FULLY-WET (ProcessorChain addEffectBlock ternary).
 *
 * Lane law (mirrors Phaser/Vibrato): a 2-channel buffer is the mono-chain
 * mode — the channel-AVERAGE mono (raw, pre-HP) drives ONE envelope and ONE
 * cutoff,
 * and each channel's own signal runs its own SVF with that shared cutoff;
 * the two wet renders come out on L/R directly. A 1-channel buffer is a
 * stereo-chain lane: setLane(lane) picks the side's filter state (0 / 1).
 *
 * MODES (append-only enum, the save contract): 0 Vowel (pure SVF bandpass,
 * Q floor ~2), 1 Throat (pure SVF lowpass, resonance ceiling ~6), 2 Quack
 * (BP-dominant 0.7/0.3 BP+LP parallel blend PLUS a resting-cutoff floor
 * max(userMin, 400 Hz) so the static vowel position is measurable from
 * sample 1 — the burst-domain static-character law), 3 Swell (lowpass with
 * an always-on release floor max(userRelease, 400 ms) — the auto-bloom). All floors/
 * ceilings are mode-internal WHOLE-TERM selects (max/min of the user value,
 * never a multiply-by-0): a mode change NEVER moves a user knob (the
 * zero-seed law) — all character comes from the mode table.
 *
 * DIRECTION: a separate discrete axis {Up=0, Down=1} — the polarity of the
 * env→cutoff mapping (Up: louder opens the filter; Down: louder closes it).
 *
 * STABILITY BOUND (the header-comment contract): the SVF-TPT (Cytomic
 * form) is unconditionally stable for g = tan(pi*fc/fs) > 0, k = 1/Q > 0
 * and fc <= 0.45*fs (the TPT topology is a lossless 2-port integrator pair
 * terminated by the positive feedback k — Zavalishin). MEASURED (numeric
 * frequency-response grid, fc 200..4000 Hz, Q 2..12, 48 kHz): the RAW
 * bandpass peak = Q exactly and the RAW lowpass peak = Q exactly at fc —
 * BOTH taps are therefore normalized by k = 1/Q (the SpringReverb
 * boomScale law: bpScale = amount/Q), so |BP_norm| <= |x| and
 * |LP_norm| <= |x| per channel at every Q. The envelope follower is
 * FEEDFORWARD (no loop anywhere): |env| <= max|level| <= max|x|, so
 * pos stays in [0,1], fc stays in [minHz, maxHz] clamped to
 * [kAwFcFloorHz, 0.45*fs]. OUTPUT STAGE (the user's first-audition law,
 * 2026-12-15 tuning wave): the tap blend goes through std::tanh with the
 * kAwTanhMakeup bandpass-loss compensation driven INTO the clipper
 * (tanh(1.6*tap)) — the user-note literal order (tanh then x1.6) was
 * measured to break the house -1 dBFS no-clip ceiling structurally (0.9839
 * vs 0.891 at the Throat/Swell Resonance=0 corners; small-signal gain is
 * identical either way), so per law precedence the makeup rides inside.
 * |tanh| <= 1 tightens the bound to
 *   |wet| <= kWetGain * maxModeMakeup * 1.0
 * (a makeup entry > 1.0 scales that asymptote — the grid ceiling must pass
 * at EVERY corner after any makeup-table change). Empirical proof = the
 * energy-growth-slope harness + the sustained-train ceiling + the
 * sample-rate/block/lane grid in autowah_tests.cpp.
 *
 * Control machinery: every control glides through the house 5 ms one-pole
 * (smoothRate_ = 1 - exp(-1/(0.005*sr))) with the kAwEpsilonSnap endpoint
 * snap (1e-3 -- covers the float lerp stall floor ULP/(2*rate) at every
 * rate 44.1-192 kHz; derivation at the constant); the mode-gated OUTPUT terms (tap mix + per-mode wet makeup) ride a
 * dedicated 6 ms engagement ramp (kAwModeTauSec) so a mode change is
 * click-free by an output-side crossfade — settled renders are bit-clean
 * (every smoother SNAPS to its exact endpoint). The SVF coefficients are
 * recomputed PER SAMPLE from the smoothed cutoff (the Cytomic per-sample
 * modulation law — unconditionally stable, no slew cap needed: the
 * envelope itself is the rate limiter).
 *
 * Threading, like Phaser: prepare() from prepareToPlay sizes everything
 * (worst case 192 kHz; no heap on the audio path), setParams() on the
 * message thread under chainMutex computes the control targets, process()
 * on the audio thread with zero allocation/locks/IO.
 *
 * All Params are stored normalised 0..1 (the faces map to real units in
 * computeTargets; see the PARAMS block below). The mode is the int appended
 * before the direction int (the positional packer order in ChainBlock.h
 * must match).
 */
class AutoWah {
 public:
  // Mode axis (the save contract, the Phaser/Vibrato pattern). The mode is
  // persisted as the int autowahMode in 0..kNumModes-1 and the numbers are
  // NEVER renumbered — appending a new mode at the end is save-safe.
  // ZERO entry seeds (the zero-seed law): no knob is ever re-seeded on a
  // mode change — all character comes from the mode table (output tap,
  // Q floor/ceiling, resting-cutoff floor, release floor, wet makeup) via
  // whole-term selects.
  enum Mode {
    kVowel = 0,  // pure SVF bandpass; Q floor ~2 (the classic vowel wah)
    kThroat = 1, // pure SVF lowpass; resonance ceiling ~6 (the dark-throat law)
    kQuack = 2,  // BP-dominant 0.7/0.3 BP+LP blend + resting-cutoff floor
                 // (the static funk cluck; the 2026-12-15 tuning wave moved
                 // this off the old ~50/50 blend, which measured dark)
    kSwell = 3,  // lowpass + always-on release floor (the auto-bloom)
  };
  static constexpr int kNumModes = 4;
  static const char* modeName(int index) {
    // Display names only — the mode INTS are the save-compat contract and
    // never move (the mode menu, the strip's mode line and the display-name
    // pins all read this table).
    static const char* names[kNumModes] = {"Vowel", "Throat", "Quack", "Swell"};
    return names[juce::jlimit(0, kNumModes - 1, index)];
  }

  // The direction axis: a SEPARATE discrete int (autowahDirection) — the
  // polarity of the env→cutoff mapping. Appended after the mode in Params.
  enum Direction {
    kDirectionUp = 0,   // louder OPENS the filter (the classic wah law)
    kDirectionDown = 1, // louder CLOSES the filter (the down-sweep law)
  };
  static constexpr int kNumDirections = 2;
  static const char* directionName(int index) {
    static const char* names[kNumDirections] = {"Up", "Down"};
    return names[juce::jlimit(0, kNumDirections - 1, index)];
  }

  struct Params {
    double sensitivity = 0.60;  // 0..1 -> envelope drive gain (linear face)
    // The four skewed (log) faces — each maps through the SAME single-
    // segment log law as its KnobScale face (makeLogScale identity
    // storage): attack 1..100 ms (0.5 = 10 ms default), release 20..800 ms
    // (default 110 ms), minFreq 120..1200 Hz (default 320 Hz), maxFreq
    // 800..5000 Hz (default 2600 Hz).
    // FIRST-AUDITION DEFAULTS (2026-12-15 tuning wave — the user's
    // audition notes: "dark and not really quacky or funky"): attack 10 ms
    // (the user's 10.0 ms pick-transient law; unchanged), release 110 ms
    // (the user's 110.0 ms funk 16th-note reset law; was 160), minFreq 320
    // Hz / maxFreq 2600 Hz (the user's 320/2600 guitar-midrange vowel
    // window; were 300/2400), Q 6.0 (the user's 6.0 quack center; was 4.5).
    // The KNOB RANGES stay wide (release 20..800 ms contains the user's
    // 80..150 window; Q 0.7..12 contains 4.5..7.5) — the user's ranges are
    // DEFAULTS, not clamp limits.
    double attack = 0.5;                    // 0..1 -> 1..100 ms log (= 10 ms)
    double release = 0.4621316888892222;    // 0..1 -> 20..800 ms log (= 110 ms)
    double minFreq = 0.4259687322722811;    // 0..1 -> 120..1200 Hz log (= 320 Hz)
    double maxFreq = 0.6431664947275296;    // 0..1 -> 800..5000 Hz log (= 2600 Hz)
    double resonance = 0.7560699358096267;  // 0..1 -> Q 0.7..12.0 log (= 6.0)
    // --- The discrete axes (appended LAST, mode then direction — the
    // positional packer order in ChainBlock.h must match). The zero-seed
    // law: no live mode/direction transition ever moves any other field.
    // DEFAULT MODE = Quack (the user's 2026-12-15 audition ruling, after
    // the autowah4 build): a fresh insert opens as Quack. The mode INTS are
    // the append-only save contract and NEVER move -- Vowel stays 0; only
    // this default VALUE changed. Every default carrier re-synced in the same
    // pass (ChainBlock.h / ProcessorChain.cpp BlockRow / ChainState.h /
    // ChainState.cpp parse fallback / ProcessorState.cpp load fallback /
    // NodeView.cpp Default row / scenarios.json / autowah_tests.cpp).
    int mode = kQuack;        // 0..kNumModes-1 (the save contract)
    int direction = kDirectionUp;  // 0..kNumDirections-1
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Non-latching restore (the Phaser/Vibrato precedent): pre-sync the mode
      latch edge so a restored Quack/Swell/... state does NOT fire the mode
      edge dynamics on restore — the saved numbers win and the smoothed
      controls + engagement ramps snap to their targets. */
  void setParamsFromState(const Params& params);
  /** Lane hint (0 = left, 1 = right). In stereo-chain mode each lane is mono
      and this picks the side's filter state; in mono-chain mode the buffer
      carries both channels and it is inert. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }

  const Params& params() const { return params_; }

  // Test hook (the PhaserCoefSlewProbe precedent): the control-glide probe
  // reads the smoothed controls/targets through this (CutoffGlideCoverage).
  friend struct AutoWahControlProbe;

 private:
  // One channel's filter chain: the SVF integrator memories + the wet DC
  // blocker. The envelope follower is ENGINE-level (one shared cutoff for
  // the stereo pair by design; in 1-ch lane mode the instance itself is
  // per-lane, so its envelope tracks that lane's signal).
  struct Side {
    float svfIc1 = 0.0f, svfIc2 = 0.0f;  // the TPT integrator memories
    float dcIn = 0.0f, dcOut = 0.0f;     // the wet DC blocker (June dcTick)
  };

  // --- The parameter laws (named constants; every face is 0..1 normalized) --
  // The single-segment log laws (MUST stay identical to the KnobScale
  // makeLogScale faces or the readouts snap): attack = 1*100^v ms,
  // release = 20*40^v ms, minFreq = 120*10^v Hz, maxFreq = 800*6.25^v Hz,
  // Q = 0.7*(12/0.7)^v.
  static constexpr double kAwAttackMinMs = 1.0;
  static constexpr double kAwAttackMaxMs = 100.0;
  static constexpr double kAwReleaseMinMs = 20.0;
  static constexpr double kAwReleaseMaxMs = 800.0;
  static constexpr double kAwMinFreqLoHz = 120.0;
  static constexpr double kAwMinFreqHiHz = 1200.0;
  static constexpr double kAwMaxFreqLoHz = 800.0;
  static constexpr double kAwMaxFreqHiHz = 5000.0;
  static constexpr double kAwQMin = 0.7;
  static constexpr double kAwQMax = 12.0;
  // The envelope drive law: pos = clamp01(kAwSensLogGain * log1p(env *
  // kAwSensDrive * sensFace)). The drive is a named tunable (sens 0 = fully
  // static). The user's first-audition notes specified a LINEAR gain of 3.0
  // (2.0..4.0 window) — that law MEASURED DEAD at real playing levels: the
  // 2026-12-15 diagnosis (/tmp/awdiag harness, pluck train f0=220, factory
  // dials) put the sweep at 0.10 oct @ amp 0.05, 0.20 @ 0.10, 0.39 @ 0.20,
  // 0.98 @ 0.50 — i.e. a fixed ~330-370 Hz bandpass at guitar level
  // (-26..-14 dBFS peaks), the user's "sounds like a fixed filter, Sens does
  // nothing". NO linear gain fixes both ends: the env ratio quiet:hot is 5x
  // (0.041 -> 0.205), so any linear drive giving >= 0.33 pos at amp 0.1
  // (drive >= 13.4) pins pos=1 by amp 0.3 (cutoff stuck at maxFreq = the
  // same fixed-filter complaint moved up in level). The LOG law decouples
  // the ends: quiet-end small-signal gain = kAwSensLogGain * kAwSensDrive
  // ~= 20.9 (vs 1.8 at sens 0.6 before), while pos only reaches 1 at
  // env*drive*sens ~= 11.2 (amp ~0.9 at sens 0.6) — measured: 1.00 oct @
  // amp 0.1, 1.54 @ 0.2, 1.92 @ 0.3, 2.43 @ 0.5 with ZERO clampHi at sens
  // 0.6 (the old 3.0 law measured 0.99 clampHi at amp 0.5 with drive 12).
  // DEVIATION RECORD (house law-precedence pattern, user ruling 2026-12-15
  // "just make it work"): the user note's 2.0-4.0 LINEAR window is
  // superseded — its intent ("accommodate single-coil and humbucker output
  // levels") is what the log law serves: single-coil-quiet gets a full
  // octave-plus sweep, humbucker-hot opens the wah without sticking.
  static constexpr float kAwSensDrive = 52.0f;
  // The log-law gain: pos = kAwSensLogGain * ln(1 + x), x = env*drive*sens.
  // 0.40 puts pos=1 at x = e^2.5 - 1 ~= 11.2 (full cutoff travel needs a hot
  // pick; the MaxFreq knob stays reachable) and the quiet small-signal gain
  // above. Paired with kAwSensDrive — the pair is the law, neither alone.
  static constexpr float kAwSensLogGain = 0.40f;
  // The detector high-pass (the user's first-audition sidechain law): a
  // FIXED 150 Hz one-pole HP on the raw mono average BEFORE rectification,
  // so low E/A strings do not over-trigger the sweep compared to unwound
  // strings. Hand-rolled (no juce::dsp), coefficient computed in prepare(),
  // FEEDFORWARD only — it must NEVER tap the swept SVF's HP output
  // (detector <- cutoff would close a feedback loop).
  static constexpr float kAwDetectorHpHz = 150.0f;
  // The output tanh makeup (the user's audition law): the bandpass output
  // loses level vs the dry signal, so the tanh soft clip is followed by a
  // fixed 1.6x makeup gain. Named tunable; part of the structural bound.
  static constexpr float kAwTanhMakeup = 1.6f;
  // The mode-internal floors/ceilings (WHOLE-TERM selects — the zero-seed
  // law; first-audition values pending the user's Windows ears):
  static constexpr double kAwQuackRestFloorHz = 400.0;   // Quack resting cutoff
  static constexpr double kAwSwellReleaseFloorMs = 400.0; // Swell release floor
  static constexpr double kAwVowelQFloor = 2.0;          // Vowel Q floor
  static constexpr double kAwThroatQCeil = 6.0;          // Throat Q ceiling
  // (the 2026-12-15 tuning wave set the factory Q default to 6.0 -- the
  // user's quacky center -- which now sits AT this ceiling. KEPT, measured:
  // Throat's guards (darker-than-Vowel centroid 353.8 vs 742.1 Hz) and the
  // pairwise distinctness (>= 0.40 both probes) pass with wide margin at the
  // ceiling, and the per-mode ceiling law already accepts an inert knob zone
  // symmetric with the Vowel floor's; raising the ceiling would contradict
  // the shipped "kept vocal, never squealing" character law + help text.)
  // The mode output-tap table (BP/LP weights; the engagement-ramp targets).
  // Quack rides a BP-DOMINANT 0.7/0.3 blend (the 2026-12-15 tuning wave —
  // the old 0.5/0.5 measured dark; the BP carries the quack formant and the
  // 0.3 LP keeps some body; see the level/pairwise re-measure in the tests).
  static constexpr float kModeTapBp[kNumModes] = {1.0f, 0.0f, 0.7f, 0.0f};
  static constexpr float kModeTapLp[kNumModes] = {0.0f, 1.0f, 0.3f, 1.0f};
  // The per-mode wet makeup (engine-side level normalization — the level
  // strategy: measure the 4-mode RMS spread at factory dials, normalize
  // ENGINE-side, never positive wrapper trim). History: the tuning wave's
  // tanh(1.6*tap) stage re-derived Quack to +4.0 dB (1.5848932); the LOG
  // DRIVE LAW (below) moved the operating point again and re-derived the
  // whole table here. AutoWahLevelTest.LevelLawAcrossAllFourModes
  // re-measures and pins this table (old tables + rationale in the test
  // comment). NOTE: makeup > 1 scales the tanh asymptote -- the knob-grid
  // -1 dBFS ceiling must pass at EVERY corner (re-verified below).
  // RE-DERIVED 2 (the 2026-12-15 LOG DRIVE LAW, same day): the law moved the
  // operating point up at EVERY input level (the quiet fix), and the pure
  // bandpass modes lost the most wet level on the house reference -- pre-
  // makeup measured Vowel -37.70, Throat -25.73, Quack -35.06, Swell
  // -25.81 dBFS (spread 11.97 dB, over the +/-3 dB law). New table: Vowel
  // +7.60 dB (2.4x -- the BP skirt loss), Quack +5.58 dB (1.9x), Throat/Swell
  // 1.0 (their Resonance=0 knob-grid corner already sits at 0.8435 of the
  // 0.891 ceiling -- NO headroom for makeup there, measured). Post-trim:
  // Vowel -30.10, Throat -25.73, Quack -29.49, Swell -25.81 around mean
  // -27.78, max deviation 2.32 dB. The tanh asymptote scales with the max
  // entry: |wet| <= 1 * 2.4 * 1.0 (the grid re-verified at EVERY corner).
  static constexpr float kModeWetMakeup[kNumModes] = {
      2.4f, 1.0f, 1.9f, 1.0f};
  // The fc clamp: <= 0.45*fs keeps g = tan(pi*fc/fs) finite and the TPT
  // bound in its documented regime; the 20 Hz floor keeps g > 0 even if a
  // future law undershoots (the knob ranges never reach it).
  static constexpr float kAwFcFloorHz = 20.0f;
  static constexpr float kAwFcCeilFrac = 0.45f;
  static constexpr float kWetGain = 1.0f;           // the fixed wet gain (named tunable)
  static constexpr float kAwDcCutoff = 0.01f;       // the wet DC-block cutoff (June law)
  // The mode-edge engagement ramp tau (tap mix + wet makeup crossfade — the
  // Phaser kPhaserSectionTauSec pattern on the OUTPUT side only).
  static constexpr double kAwModeTauSec = 0.006;
  // The endpoint epsilon snap. DERIVATION: the one-pole lerp S += (T-S)*rate
  // stalls in float when |T-S|*rate < ULP(S)/2 (the increment rounds away),
  // leaving a residual floor of ULP/(2*rate). The largest smoothed magnitudes
  // are the log2-Hz controls and Q (targets up to log2(5000) ~ 12.29 and 12,
  // both in the float bracket [8,16) -> ULP = 2^-23 * 2^3 = 9.5367e-7), and
  // the SLOWEST rate is smoothRate_ at the HIGHEST supported sample rate:
  // 192 kHz -> rate = 1 - exp(-1/(0.005*192000)) = 1.0411e-3, so the worst
  // stall floor = 9.5367e-7 / (2 * 1.0411e-3) = 4.58e-4. A 1e-3 snap covers
  // every rate from 44.1 kHz to (and past) 192 kHz with >2x margin, and makes
  // the hard-skip tap branches (smoothLpMix_ <= 0 / smoothBpMix_ <= 0) and
  // the "settled renders bit-identical" law ACTUALLY hold: every smoother
  // lands on its exact endpoint instead of stalling ~1.1e-4 short at 48 kHz
  // (measured) -- where a 1e-6 snap never fired. 1e-3 of a normalized face /
  // 1e-3 of a log2 ratio is inaudible at the tail of an exponential approach.
  static constexpr float kAwEpsilonSnap = 1e-3f;

  std::array<Side, 2> sides_{};

  // --- Control values (mapped from Params in setParams/computeTargets) ---
  int lane_ = 0;
  // The COLD member state stays kVowel on purpose: the fresh-insert DEFAULT
  // FACE is the Params NSDMI (kQuack, the 2026-12-15 audition ruling), but a
  // cold engine seeded kQuack would turn the first setParams(mode=0) into a
  // mode TRANSITION (the live-edge latch at AutoWah.cpp:146), breaking the
  // mode-0 bit-identical contract. setParams() always precedes process() on
  // every real path, so the cold seed is never audible.
  int mode_ = kVowel;
  int lastMode_ = kVowel;
  // Sample-accurate first-order smoothing: the per-sample lerp rates and the
  // smoothed control values that converge to their setParams() targets
  // (tau 5 ms for the continuous controls; every smoothed value SNAPS in
  // reset() — the cold-start law).
  float smoothRate_ = 0.005f;   // 1 - exp(-1/(0.005*sr))
  float engageCoef_ = 0.0f;     // 1 - exp(-1/(kAwModeTauSec*sr))
  float smoothSens_ = 0.6f, sensT_ = 0.6f;
  float smoothAtkC_ = 0.0f, atkCT_ = 0.0f;    // the envelope attack coef
  float smoothRelC_ = 0.0f, relCT_ = 0.0f;    // the envelope release coef
  float smoothLogMin_ = 0.0f, logMinT_ = 0.0f;  // log2 of the effective min cutoff
  float smoothLogMax_ = 0.0f, logMaxT_ = 0.0f;  // log2 of the effective max cutoff
  float smoothQ_ = 6.0f, qT_ = 6.0f;          // the effective Q (post floor/ceiling)
  float smoothDirMix_ = 0.0f, dirMixT_ = 0.0f; // the direction polarity glide (0 = Up)
  float smoothBpMix_ = 1.0f, bpMixT_ = 1.0f;   // the output tap weights (engage rate)
  float smoothLpMix_ = 0.0f, lpMixT_ = 0.0f;
  float smoothMakeup_ = 1.0f, makeupT_ = 1.0f; // the per-mode wet makeup (engage rate)
  // The envelope follower state (engine-level: ONE cutoff for the stereo
  // pair; per-lane in stereo-chain mode because each lane is its own
  // block instance).
  float env_ = 0.0f;
  // The detector high-pass state (the fixed 150 Hz one-pole HP, engine-level
  // like the envelope: y = a*(yPrev + x - xPrev), a = exp(-2*pi*f/sr)).
  float detHpIn_ = 0.0f, detHpOut_ = 0.0f;
  float detHpCoef_ = 0.0f;  // computed in prepare() (sample-rate exact)

  Params params_;
  double sampleRate_ = 48000.0;
  bool prepared_ = false;

  // The control targets, mapped from the normalized faces of params_ (the
  // mode-gated floors/ceilings are WHOLE-TERM selects). Shared by setParams
  // (live) and reset() (the cold-SNAP law): a cold/restored block lands on
  // its own targets.
  void computeTargets();
  // The face laws (static; mirror the KnobScale makeLogScale faces exactly).
  static double attackMsFrom01(double v);
  static double releaseMsFrom01(double v);
  static double minHzFrom01(double v);
  static double maxHzFrom01(double v);
  static double qFrom01(double v);
  // The mode edge (the Phaser resetModeDynamics precedent). AutoWah has NO
  // PRNG and no section cascade: the live edge has no mode-gated dynamics
  // to re-seed — the click-free mechanism is entirely the 6 ms engagement
  // crossfade (tap mix + makeup) + the 5 ms control glide + the coefficient
  // recomputation from the smoothed cutoff. The envelope, the SVF memories
  // and the DC blockers are NOT touched (signal-state continuity). The latch
  // + edge exist for contract symmetry and a home for future mode dynamics;
  // AutoWahModeTest.RestoreNeverFiresModeEdge pins the restore-vs-live
  // observable difference (snap vs glide).
  void resetModeDynamics();
  // One channel's sample: the SVF recursion + the 1/Q-normalized taps + the
  // mode tap blend (hard-skip when settled — bit-identical) + the wet
  // makeup + the June DC block + the output guard. g/k are computed ONCE
  // per sample in process() (the shared cutoff). Writes the clamped wet.
  void renderSide(Side& side, float in, float g, float k, float dcCoef,
                  float& wet);
};