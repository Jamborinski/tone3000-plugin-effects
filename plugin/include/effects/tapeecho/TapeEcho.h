#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <array>

#include "SpringReverb.h"

/**
 * TapeEcho: a ChainBlockType::EFFECT block (EffectKind::TapeEcho).
 *
 * A three-head tape-delay + spring-reverb model: one tape loop with three
 * read heads at 1x / 1.9x / 2.75x the base delay time, wow & flutter on the
 * read position, generation loss + saturation on the feedback path, an
 * aging-dependent noise bed (hum / rumble / hiss), random splice dropouts,
 * and a spring tank (SpringReverb, Classic law on a real-reverb delay
 * window; spring picks the Tape-clamp variant) in parallel.
 *
 * Like the other model-less effects, process() replaces the dry in the
 * buffer with the WET echo+spring sum; the block's surrounding input-gain /
 * Mix / Out-gain machinery blends wet against the dry copy it already made.
 * Power/bypass is the block's enabled flag + wet fade, not a param.
 *
 * Threading, like BbdDelay/SpringReverb: prepare() from prepareToPlay sizes
 * the delay lines; setParams() on the message thread under chainMutex
 * precomputes the per-sample state; process() on the audio thread with zero
 * allocation.
 *
 * All Params are stored on the scales named in their comments (0..1 for the
 * continuous knobs, small ints for the selects); the human-facing units (ms,
 * Hz, gains) are derived inside setParams() so the stored values never
 * escape their clamps.
 */
class TapeEcho {
 public:
  // Max tape loop length: Head3 = 2.75 x 500 ms = 1375 ms, plus the max
  // wobble depth (3% of the base delay) and sync margin. Reads clamp to
  // this capacity minus the interpolation window.
  static constexpr double kMaxCapacityMs = 1500.0;

  // Mode axis (the 2026-12 TapeEcho mode wave; the RackDelay/StudioChorus
  // SAVE CONTRACT pattern). The mode is persisted as the int tapeEchoMode in
  // 0..kNumModes-1 and the numbers are NEVER renumbered -- appending a new
  // mode at the end is save-safe; reusing/renumbering an index corrupts every
  // saved project. The mode NAMES below are part of the same contract (UI +
  // tests pin them). M0 kStandard is the pre-wave law bit-identically (the
  // golden digest in tape_echo_tests.cpp pins this): every mode-specific block
  // in process()/setParams() is HARD-SKIPPED when its mode is inactive. The UI
  // categories (Transport: Warped/Doubler/Dirty, Character: Chrome/Spliced/
  // Pump, Standard family: Standard/Clean/Warm) are DISPLAY-ONLY grouping --
  // the menu column headers carry the true
  // mode int; Standard stands alone.
  enum Mode {
    kStandard = 0,  // the original tape law, bit-identically (default)
    kWarped = 1,    // random-walk wow drift layered on the 3-LFO sum
    kDoubler = 2,   // per-head decorrelation (wow phase offsets + ratio detune)
    // Index 3 was kBurning in the pre-ship wave draft and is RENAMED here at
    // the SAME index: the append-only law protects SAVED projects, and nothing
    // has ever shipped or persisted a tapeEchoMode (the wave is uncommitted),
    // so the rename is save-safe. kDirty = the driven record-path law.
    kDirty = 3,     // driven record path: early-saturating record tanh
    kChrome = 4,    // chrome-knee record + feedback saturation, halved noise
    kSpliced = 5,   // 4x dropout rate + deeper notches + print-through ghost
    kPump = 6,      // compandor-style slow comp pump modulating the feedback gain
    // Appended at the END (the save contract): the Standard-family pair from
    // the 2026-12 tuning round 1.
    kClean = 7,     // cleaner, crisper, less-modulated tape (Standard family)
    kWarm = 8,      // warmed-up nostalgic grainy tape (Standard family)
  };
  static constexpr int kNumModes = 9;
  static const char* modeName(int index) {
    // Display names only -- the mode INTS are the save-compat contract and
    // never move (the mode menu, the strip's mode line and the display-name
    // pins all read this table).
    static const char* names[kNumModes] = {"Standard", "Warped",  "Doubler",
                                           "Dirty",    "Chrome",  "Spliced",
                                           "Pump",     "Clean",   "Warm"};
    return names[juce::jlimit(0, kNumModes - 1, index)];
  }
  // The per-mode ENTRY fidelity seed lives below struct Params (it mutates
  // one): applyEntrySeed.

  struct Params {
    double head1 = 1.0;      // 0/1: read head 1 (1x) into playback
    double head2 = 0.0;      // 0/1: read head 2 (1.9x) into playback
    double head3 = 0.0;      // 0/1: read head 3 (2.75x) into playback
    double rev = 0.0;        // 0/1: spring tank return on/off
    double rate = 0.5;       // 0..1 free-time tape speed; in sync mode = detent 0..10
    double intensity = 0.3;  // 0..1 regeneration (may self-oscillate at the top)
    double input = 0.8;      // 0..1 record/spring drive + saturation drive
    double record = 1.0;     // 0/1 tape record feed toggle
    double age = 0.0;        // 0..2: 0=New, 1=Used, 2=Old
    double noise = 0.0;      // 0..1 -> +0..60 dB over the quiet bed
    double hum = 0.0;        // 0/1: 0=60 Hz, 1=50 Hz
    double wow = 0.25;       // 0..1 wow & flutter depth
    double bass = 0.5;       // 0..1 echo return bass
    double treble = 0.5;     // 0..1 echo return treble
    double echoLevel = 0.7;  // 0..1 echo return level
    double reverbLevel = 0.5;  // 0..1 spring return level
    double spring = 1.0;     // 0/1 spring type -> Classic law + Tape-clamp variant on/off
    double sync = 0.0;       // 0/1 tempo sync
    double echoPan = 0.5;    // 0..1
    double reverbPan = 0.5;  // 0..1
    double dwell = 0.7;      // 0..1 spring/reverb drive
    double springSize = 0.8; // 0..1 -> spring tank delay, mapped onto the real-reverb window (31.25-83.33 ms loop at 48 kHz; default 0.8 -> ~73 ms)
    double springDecay = 0.8;// 0..1 -> SpringReverb resonance (decay/feedback)
    double springDark = 0.65;    // 0..1 -> SpringReverb damping (return brightness)
    double springDiffuse = 0.60; // 0..1 -> SpringReverb dispersion stages
    // 0..1 stereo WIDTH of the wet (echo + spring returns; M/S fold, scheme
    // (a)): 0 = mono mid (L == R), 0.5 = the native stereo image unchanged,
    // 1 = extended (2x side gain). Inert on a single (mono-lane) channel.
    double width = 0.5;
    // 0..1 tape speed DETUNE: 0.5 = 0 % (true speed, bit-identical to the
    // pre-detune path), 0 = -3 % (fast/sharp), 1 = +3 % (slow/flat).
    // A DC offset on the delay-line read rate; the wobble rides on top of
    // it, so with feedback the offset accumulates per generation.
    double detune = 0.5;
    // 0..kNumModes-1: the mode axis (see Mode; APPEND-ONLY save contract --
    // NEVER renumber). Persisted as tapeEchoMode, clamped jlimit(0,
    // kNumModes-1) on EVERY load path; a missing key defaults to 0
    // (kStandard -- the bit-identical original law). The one live-transition
    // side effect: entering a mode re-seeds that mode's entry set once
    // (applyEntrySeed) -- never on load/restore (setParamsFromState adopts
    // the saved state without firing it), never for M0.
    int mode = 0;
    // 0/1 ping-pong toggle (the RackDelay rackDelayPingPong precedent, adapted
    // to the tape wet sum): ON routes the ECHO component's side alternately
    // per repeat period -- stereo: the echo ignores echoPan and the bounce
    // crossfades between hard-left and hard-right; mono: alternate repeats
    // invert polarity on the feedback WRITE path. Independent of the mode axis
    // (no entry-seed interaction); PP-off renders are bit-identical to the
    // pre-PP engine. Persisted as tapeEchoPingPong, clamped to 0/1 on EVERY
    // load path; a missing key defaults to 0 (off).
    int pingPong = 0;
  };

  // The per-mode ENTRY fidelity seed: a LIVE transition into a mode re-seeds
  // the entry set to that mode's default (the RackDelay entry-preset pattern).
  // This function is the SINGLE SOURCE OF TRUTH: TapeEcho::setParams fires it
  // on its modeChanged edge and ProcessorChain's tapeEchoMode setter mirrors it
  // onto the block fields (Params -> block) so the knob positions match the
  // DSP. setParamsFromState pre-syncs the edge, so a restore NEVER fires it,
  // and a same-mode reselect never fires it (the modeChanged gate). kStandard
  // has NO entry seed -- M0 must stay bit-identical to the pre-wave law.
  static void applyEntrySeed(Params& p, int mode) {
    switch (juce::jlimit(0, kNumModes - 1, mode)) {
      case kWarped:
        p.wow = 1.0;    // full transport wobble + the drift on top
        p.age = 1.0;    // Used-tape coloration
        p.input = 0.7;  // record drive
        break;
      case kDoubler:
        // Tuning round 1 (T1): the head AUTO-SET is gone -- the user keeps
        // their own head routing; the decorrelation LAW (phase offsets +
        // ratio detune) is what makes the mode.
        p.rate = 0.65;  // the ensemble sits at the classic ~185 ms
        p.wow = 0.3;    // gentle transport under the per-head decorrelation
        break;
      case kDirty:
        // Tuning round 1 (T2): driven + worn tape on the RECORD path (the
        // feedback law is Standard's byte-for-byte -- the mode must not make
        // self-oscillation easier). No intensity bump.
        p.input = 0.9;  // hot record into the early-saturating drive
        p.age = 1.0;    // Used coloration
        break;
      case kChrome:
        p.age = 0.0;     // New-tape chrome floor
        p.noise = 0.0;   // the mode already halves the bed; keep it silent
        p.treble = 0.75; // chrome gloss
        p.wow = 0.1;     // tight transport
        break;
      case kSpliced:
        p.age = 1.2;    // heavy wear: the 4x dropout law wants material
        p.noise = 0.35; // the splice-and-splice-over bed
        p.wow = 0.4;    // a worn transport
        break;
      case kPump:
        p.intensity = 0.55;  // loop alive enough for the pump to breathe
        p.input = 0.75;      // record drive
        break;
      case kClean:
        // Tuning round 1 (T4): the crisp new-tape floor -- quiet transport,
        // silent bed, clean heads.
        p.wow = 0.1;    // tight, barely-modulated transport
        p.age = 0.0;    // New tape
        p.noise = 0.0;  // the mode also halves the bed constant; keep it silent
        p.hum = 0.0;    // 60 Hz side (the quieter bed)
        p.treble = 0.65; // crisp return
        break;
      case kWarm:
        // Tuning round 1 (T4): the nostalgic worn tape -- heavy wear under
        // the record-path warmth LPF + subtle grain.
        p.age = 1.5;    // between Used and Old
        p.wow = 0.45;   // a warm, lazy transport
        p.treble = 0.4; // dulled return (pairs with the warmth LPF)
        p.noise = 0.25; // a gentle bed
        p.input = 0.75; // record drive
        break;
      default:
        break;  // kStandard: no entry seed (the bit-identical law)
    }
  }

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  // NON-LATCHING restore (the RackDelay setParamsFromState precedent,
  // ProcessorState.cpp's applyBlockSettings funnel): adopts the saved state
  // and syncs the mode latch edge (lastMode_) WITHOUT re-firing the mode's
  // entry seed -- loading a saved Warped state must not re-seed the entry
  // knobs over the user's saved values.
  void setParamsFromState(const Params& params);
  /** Lane hint (0 = left, 1 = right). In stereo-chain mode each lane is mono
      and this picks the L/R share of the panned returns; in mono-chain mode
      the buffer carries both channels and it is inert. */
  void setLane(int lane);
  /** Host tempo for sync mode (the processor pushes it when it knows the
      playhead bpm; a 120 BPM fallback is used until/when it does not). */
  void setHostBpm(double bpm);
  /** Re-seed the internal spring tank's random coil character (forwards to
      SpringReverb::reseedSprings). The engine's coil character is randomly
      seeded at prepare(); this seam makes engine-level renders reproducible
      for the level/audibility tests. */
  void reseedSpring(uint32_t seed) { spring_.reseedSprings(seed); }
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }

  const Params& params() const { return params_; }

 private:
  // --- DSP state (all pre-allocated in prepare()) ---
  // The three read heads share one tape: the same write sample is pushed into
  // all three lines; each head pops it back at its own (modulated) delay.
  std::array<juce::dsp::DelayLine<float,
                                    juce::dsp::DelayLineInterpolationTypes::Linear>,
             3>
      lines_;
  SpringReverb spring_;
  // Spring I/O scratch: the 1-sample buffer is a stack object referencing
  // this preallocated array, so process() never touches the heap.
  std::array<float, 2> springBuf_ = {0.0f, 0.0f};

  // --- Control values (mapped from Params in setParams()) ---
  int lane_ = 0;
  int headMask_ = 1;        // bits 0/1/2 = heads 1/2/3
  int syncLead_ = 0;        // sync leading head: H1 if active, else H2, else H3
  float baseDelay_[3] = {0.0f, 0.0f, 0.0f};  // samples
  int capacity_ = 1;

  // Record path.
  float driveGain_ = 1.0f;      // tanh drive on the record path
  float springDrive_ = 0.98f;   // feed gain into the spring (dwell-driven)
  float recGate_ = 1.0f;        // smoothed record on/off gate
  float recGateTarget_ = 1.0f;
  float recGateCoef_ = 0.1f;    // 1-pole coeff (~5 ms)
  float revGate_ = 0.0f;        // smoothed spring-return on/off gate (click-free)
  float revGateTarget_ = 0.0f;
  float revGateCoef_ = 0.1f;    // 1-pole coeff (~5 ms)
  float tapeWrite_ = 0.0f;      // 1-sample-old write pushed into the delay lines

  // Regeneration.
  float fbGain_ = 0.0f;         // intensity^2 curve, ~1.2 at max
  float colorLpfCoef_ = 0.1f;   // generation loss 1-pole LPF (age-scaled)
  float colorMem_ = 0.0f;

  // Echo-return tone (NOT on the dry, NOT on the spring).
  float hpfCoef_ = 0.0f;        // bass 1-pole HPF
  float hpfMem_ = 0.0f;
  float lpfCoef_ = 0.1f;        // treble 1-pole LPF
  float lpfMem_ = 0.0f;

  // Levels + pans (constant-power balance law: L = sqrt(1-p), R = sqrt(p)).
  float echoLevelGain_ = 0.7f;
  float reverbLevelGain_ = 0.5f;
  float echoPanL_ = 0.7071f, echoPanR_ = 0.7071f;
  float revPanL_ = 0.7071f, revPanR_ = 0.7071f;

  // Wow & flutter: 3 LFOs (0.05 / 0.7 / 4.3 Hz) summing to a +-1 wave.
  float lfoPhase_[3] = {0.0f, 0.0f, 0.0f};
  float lfoInc_[3] = {0.0f, 0.0f, 0.0f};
  float wobbleDepth_ = 0.0f;    // fraction of the base delay

  // Detune: DC offset on the read rate (fraction of the base delay, i.e. the
  // rate multiplies by 1 + detuneOffset_; 0.0 at the 0.5 param default so
  // the default path stays bit-identical).
  double detuneOffset_ = 0.0;   // -0.03..+0.03

  // Noise bed (hum sine + lowpassed rumble + lowpassed hiss).
  float humPhase_ = 0.0f;
  float humInc_ = 0.0f;
  float rumbleCoef_ = 0.0f, rumbleMem_ = 0.0f;
  float hissCoef_ = 0.0f, hissMem_ = 0.0f;
  float noiseGain_ = 0.0f;      // bed x 10^(noise*3) x ageFactor
  uint32_t lcg_ = 0x2545F491u;

  // Splice dropout: short random gain notches on the playback path.
  int notchRemaining_ = 0;
  float notchTarget_ = 1.0f;
  float notchCurrent_ = 1.0f;
  double dropProbPerSec_ = 0.0;  // age-scaled
  uint32_t dropThresholdU_ = 0;  // per-sample LCG threshold (from sr)

  // Mode wave (2026-12) per-mode state: the latch edge + the mode-gated
  // dynamics. All three clear on mode change (the resetModeState pattern) and
  // on reset(); every consuming block in process() is HARD-SKIPPED outside
  // its mode, so the pre-wave path never reads them.
  int lastMode_ = kStandard;
  // Warped: the random-walk wow drift read position (cycles through the
  // band-limited walk table built in prepare(); StudioDelay's Drifter law).
  float driftPhase_ = 0.0f;
  float driftInc_ = 0.0f;
  std::array<float, 1024> driftTable_ = {};
  // Pump: the comp cell's slow sine phase + its per-sample increment.
  float pumpPhase_ = 0.0f;
  float pumpInc_ = 0.0f;
  // Spliced: the print-through ghost -- the previous sample's tape write
  // (the "previous generation") pre-echoing onto the record write.
  float printMem_ = 0.0f;
  // Warm (tuning round 1): the record-path warmth LPF memory + its pole,
  // and the subtle S&H grain (phase/increment, xorshift seed, held value,
  // click-free smoothing memory). All clear on mode change and on reset().
  float warmMem_ = 0.0f;
  float warmCoef_ = 0.0f;
  float grainPhase_ = 0.0f;
  float grainInc_ = 0.0f;
  uint32_t grainSeed_ = 0x9E3779B9u;
  float grainHold_ = 0.0f;
  float grainMem_ = 0.0f;
  float grainSmoothCoef_ = 0.0f;
  // Ping-pong (round 2): the flip period (the longest ACTIVE head base delay,
  // recomputed per block), the shared period counter, the stereo swap glide
  // (target/gain, endpoint-exact snap) and the mono write-path polarity sign
  // (target/sign). All clear on mode change and on reset(); untouched while
  // PP is off (the bit-identical hard skip).
  int ppPeriod_ = 0;
  int ppCnt_ = 0;
  // Phase-seed latch (the process() PP setup): false until the first PP
  // block seeds ppCnt_ to HALF the period, so the flips land BETWEEN echo
  // arrivals instead of on them. reset()/a mode change/PP-off re-arm it.
  bool ppArmed_ = false;
  float ppFlipTarget_ = 0.0f;
  float ppFlipGain_ = 0.0f;
  float ppMonoSignTarget_ = 1.0f;
  float ppMonoSign_ = 1.0f;
  float ppGlideCoef_ = 0.0f;

  // Tempo sync.
  bool syncMode_ = false;
  int syncDetent_ = 6;
  double hostBpmTarget_ = 120.0;
  double hostBpmSmooth_ = 120.0;

  double sampleRate_ = 48000.0;
  bool prepared_ = false;
  Params params_;

  // 11-detent sync table in beats (quarter = 1.0): 1/4, d1/8, 1/8, 1/16,
  // d1/16, t1/8, 1/32, d1/32, 1/8+ (x0.9), 1/8- (x1.1), 1/16+ (x1.1).
  static constexpr double kSyncDetents[11] = {
      1.0, 0.75, 0.5, 0.25, 0.375, 1.0 / 3.0, 0.125, 0.1875, 0.45, 0.55, 0.275};
  static constexpr double kHead1MaxMs = 500.0;  // the sync clamp (rate=0)
};
