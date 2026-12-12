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
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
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
