#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <vector>

/**
 * JuneChorus: a ChainBlockType::EFFECT block (EffectKind::JuneChorus).
 *
 * A dual-voice studio chorus: two independent chorus voices, each a
 * circular delay line
 * (7 ms base) read at a triangle-LFO-swept position with linear
 * interpolation + integrated DC block, then a 1-pole low-pass (cutoff^4
 * rolloff). The engine runs the voice pair per channel side: voice 1 at
 * 0.5 Hz (L phase +1.0 / R phase -1.0) and voice 2 at 0.83 Hz (L phase -1.0 /
 * R phase +1.0), each gated by its own enable + DC block, summed into the
 * wet at the 1.4 wet gain.
 *
 * Like the other model-less effects, process() replaces the buffer with the
 * WET chorus sum (no dry+wet internal mix): the
 * block's surrounding input-gain / Mix / Out-gain machinery blends wet
 * against the dry copy it already made. Power/bypass is the block's enabled
 * flag + wet fade, not a param.
 *
 * Lane law (mirrors TapeEcho): a 2-channel buffer is the mono-chain mode —
 * the input is NEVER routed or split: the engine feeds the channels'
 * AVERAGE to BOTH side voice pairs (each already carries its own LFO phase
 * law), then combines the two WET outputs with the house M/S law BbdChorus
 * owns (M = (w0+w1)/2, S = (w0-w1)/2, out = M +- g*S with g = 2*width:
 * 0 = mono, 0.5 = stock/unity, 1 = extended). The Width knob therefore
 * decorrelates the two anti-phase chorus voices on the WET of an averaged
 * input; the dry path is untouched. A 1-channel buffer is a stereo-chain
 * lane: setLane(lane) picks the L/R voice pair (side 0 / side 1), so the
 * two lanes of a stereo chain get the opposite LFO phases — that phase
 * offset is the stereo width there; the Width knob is never read on a
 * 1-channel buffer.
 *
 * Threading, like TapeEcho/BbdDelay: prepare() from prepareToPlay sizes the
 * delay lines; setParams() on the message thread under chainMutex
 * precomputes the LFO step sizes + enable flags; process() on the audio
 * thread with zero allocation.
 *
 * All Params are stored normalised 0..1; the LFO rates are a straight Hz
 * face (the stored value IS the Hz, floored at 0.05) so the defaults
 * 0.5 / 0.83 sit exactly on the 0.5 / 0.83 Hz voices.
 */
class JuneChorus {
 public:
  // Mode axis (the 2026-12 June Chorus mode wave; the TapeEcho/RackDelay/BbdDelay
  // SAVE CONTRACT pattern). The mode is persisted as the int juneChorusMode in
  // 0..kNumModes-1 and the numbers are NEVER renumbered -- appending a new
  // mode at the end is save-safe (JuneChorus never carried a mode axis before
  // this wave, so every index is free). M0 kStandard is the pre-wave law
  // bit-identically (the golden digest in junechorus_tests.cpp pins this):
  // every mode-specific block in process()/setParams() is a HARD-SKIPPED
  // whole-term branch swap (the original code stays in the else branch --
  // never multiply-by-0), and every mode dynamics state resets on a mode
  // change. ZERO entry seeds (the 2026-12 zero-seed ruling): no knob is ever
  // re-seeded on a mode change -- all character comes from mode-internal
  // always-on FLOORS (max(user, floor) whole-term selects) so the knobs stay
  // where the user put them and remain overlays. The UI categories
  // (Standard / Ensemble / Motion / Character) are DISPLAY-ONLY grouping --
  // the menu column headers carry the true mode int.
  enum Mode {
    kStandard = 0,  // the original chorus law, bit-identically (default)
    kEnsemble = 1,  // voice 2 forced on, decorrelated phase + rate detune, depth floor
    kWide = 2,      // boosted M/S side-gain law + small inter-voice time spread
    kWarped = 3,    // deterministic two-LFO pitch wander (no PRNG), L/R decorrelated
    kDoubler = 4,   // static double-tracked pair: voice 2 forced on + static spread + gain imbalance
    kThrob = 5,     // amplitude pump: downward-only envelope on the whole wet-bus output
    kGrit = 6,      // unit-gain saturation on the feedback write + fb floor + coarse wet stage
    kLoFi = 7,      // ZOH sample-hold + quantisation on the read path + dark tone floor
    kSub = 8,       // forced voice 2 + static spread (instant thickness) + half-speed swell overlay
  };
  static constexpr int kNumModes = 9;
  static const char* modeName(int index) {
    // Display names only -- the mode INTS are the save-compat contract and
    // never move (the mode menu, the strip's mode line and the display-name
    // pins all read this table).
    static const char* names[kNumModes] = {"Standard", "Ensemble", "Wide",
                                           "Warped",   "Doubler",  "Throb",
                                           "Grit",     "LoFi",     "Sub"};
    return names[juce::jlimit(0, kNumModes - 1, index)];
  }

  struct Params {
    double chorus1Enable = 1.0;  // 0/1: voice 1 on/off
    double chorus2Enable = 0.0;  // 0/1: voice 2 on/off (off by default)
    double chorus1Rate = 0.5;    // 0..1 -> LFO Hz (straight Hz face; 0.5 = 0.5 Hz)
    double chorus2Rate = 0.83;   // 0..1 -> LFO Hz (straight Hz face; 0.83 = 0.83 Hz)
    double depth = 0.5;     // 0..1 modulation depth; 0.5 reproduces the original 0.3 LFO amount
    double c1Time = 0.35;   // 0..1 M1 base delay; 0.35 gives 7.0 ms (the original)
    double c2Time = 0.35;   // 0..1 M2 base delay; 0.35 gives 7.0 ms (the original)
    double c1Tone = 0.87;   // 0..1 M1 low-pass cutoff; 0.87 gives 0.95 (the original)
    double c2Tone = 0.87;   // 0..1 M2 low-pass cutoff; 0.87 gives 0.95 (the original)
    double feedback = 0.0;  // 0..1; 0 = off (the original)
    double width = 0.5;     // 0..1; house M/S side gain on the 2ch WET
                            // (g = 2*width: 0 = mono, 0.5 = stock/unity,
                            // 1 = extended) — decorrelates the two
                            // anti-phase voices on the averaged input.
                            // Never read on a 1ch lane (its width is the
                            // two lanes' LFO phase offset).
    double c1Level = 0.5;   // 0..1; 0.5 = 0 dB, 0 = mute, 1 = +6 dB (gain = 2*level)
    double c2Level = 0.5;   // 0..1; 0.5 = 0 dB, 0 = mute, 1 = +6 dB (gain = 2*level)
    // --- Mode axis (appended LAST -- the positional packer order in
    // ChainBlock.h must match). The mode is the save contract (0..kNumModes-1,
    // append-only ints); the ZERO-seed law means no live mode transition ever
    // moves any other field.
    int mode = 0;
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Non-latching restore (the BbdDelay/TapeEcho precedent): pre-sync the mode
      latch edge so a restored Ensemble/Grit/... state does NOT fire the mode
      edge dynamics (resetModeDynamics) on restore -- the saved numbers win and
      the mode-gated state stays clean from the first sample. */
  void setParamsFromState(const Params& params);
  /** Lane hint (0 = left, 1 = right). In stereo-chain mode each lane is mono
      and this picks the L/R voice pair (the opposite LFO phases); in
      mono-chain mode the buffer carries both channels and it is inert. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }

  const Params& params() const { return params_; }

 private:
  // One chorus voice. The delay line is a
  // preallocated circular buffer (allocated in prepare); the triangle LFO
  // walks +-1 at 4*rate steps per second; the read is linearly interpolated
  // between the two integer positions around (nextLFO()*0.3+0.4)*delayMs with
  // the integrated DC term, then the 1-pole LP (cutoff^4 rolloff) on
  // preallocated memory.
  struct Voice {
    std::vector<float> line;  // the circular delay line (zeroed in prepare)
    int length = 0;           // samples (delayMs * sr * 0.001 * 2)
    int writePos = 0;         // next write slot (starts at length-1)
    float delaySamples = 0.0f;  // timeMs * sr * 0.001 (7 ms at the default), smoothed
                                // per sample toward delayTarget (tau = 5 ms)
    float delayTarget = 0.0f;   // per-voice base delay in samples (set in setParams)
    float lastOut = 0.0f;     // the last raw line read (the feedback loop tap)
    float lfoPhase = 0.0f;
    float lfoStep = 0.0f;     // 4 * rateHz / sampleRate
    float lfoSign = 1.0f;
    // Warped walk state (mode-gated; M0 never touches it):
    float warpPhase = 0.0f;    // walker-1 phase (triangle, walks +-1)
    float warpSign = 1.0f;     // walker-1 direction
    float warpStep = 0.0f;     // walker-1 step = 4 * rate * kWarpedBeatRatio / sr (irrational ratio)
    float warpPhase2 = 0.0f;   // walker-2 phase (the main-rate triangle half of the product)
    float warpSign2 = 1.0f;    // walker-2 direction
    float warpStep2 = 0.0f;    // walker-2 step = 4 * rate / sr
    float warpSignBase = 1.0f; // the side sign: +1 for side 0, -1 for side 1 (the L/R decorrelation law)
    float warpSmooth = 0.0f;   // the one-pole-smoothed walk excursion (samples)
    // LoFi read-path ZOH state (mode-gated; M0 never touches it).
    int zohCnt = 0;
    float zohHold = 0.0f;
    float z1 = 0.0f;          // the interpolation DC-block memory
    float lpOut = 0.0f;       // the 1-pole LP memory
    float smoothCutoff = 0.95f;  // smoothed LP cutoff (per-voice first-order lag)
    float cutoffTarget = 0.95f;  // per-voice LP cutoff target (set in setParams)
  };

  // One DC blocker on a voice-side's wet sum: the 0.01 cutoff is applied per
  // enabled voice, sequentially on the running sum.
  struct DCBlock {
    float inputs = 0.0f;
    float outputs = 0.0f;
  };

  // The base delay law: timeMs = 1.0 + time*(120/7) -> 7.0 ms at the 0.35
  // default; the delay lines are allocated for kMaxDelayMs (20 ms) in
  // prepare() so the Time knob never reallocates.
  static constexpr double kMaxDelayMs = 20.0;
  static constexpr float kWetGain = 1.4f;  // the fixed wet gain
  static constexpr float kDcCutoff = 0.01f;  // the wet-sum DC-block cutoff

  // --- Mode-wave constants (the 2026-12 wave; every mode stage is a
  // hard-skipped whole-term branch swap or a max(user, floor) whole-term
  // select -- M0 never touches any of them) ---
  // Ensemble: voice 2 is FORCED on in-mode (the enable branch overrides the
  // M2 toggle while in Ensemble -- user-approved), its LFO phase is offset
  // from the stock anti-phase law and its rate is detuned, and the depth rides
  // a floor so the ensemble swells even with Depth parked.
  static constexpr float kEnsemblePhaseOffset = 0.5f;  // voice-2 LFO phase offset (units of the +-1 phase)
  static constexpr double kEnsembleRateDetune = 1.031; // voice-2 rate detune (~3.1%)
  static constexpr float kEnsembleDepthFloor = 0.45f;  // mode-internal depth floor
  // Wide: the M/S side gain becomes 2*width + 1.0 (vs the stock 2*width) and
  // voice 2's base delay is offset a few samples for a small time spread.
  static constexpr float kWideSideGainAdd = 1.0f;
  static constexpr float kWideSpreadSamples = 4.0f;  // voice-2 base-delay spread (samples)
  // Warped: NO PRNG (the engine is deterministic) -- a two-LFO irrational-ratio
  // beat: the walk LFO runs at the golden ratio of the main rate and the
  // excursion is the PRODUCT of the two triangle waves (a non-harmonic beat
  // that never repeats in an audible window), bounded to +-kWarpMaxSamples and
  // one-pole smoothed (~90 ms, the BBD Warped law). The sides walk with
  // OPPOSITE signs (the L/R decorrelation law). The depth rides a floor.
  static constexpr float kWarpMaxSamples = 420.0f;  // walk excursion scale (warpAmp = modAmt * this)
  static constexpr float kWarpedDepthFloor = 0.6f;  // mode-internal depth floor
  static constexpr double kWarpedBeatRatio = 0.6180339887;  // golden-ratio LFO ratio (irrational)
  static constexpr double kWarpedWalkRateFloorHz = 4.0;  // mode-internal walker-rate floor (a parked Rate knob still wanders; the BBD session's own walk re-picked at 12-23 Hz -- a slow 1.5 Hz beat measured under the 5x guard)
  static constexpr float kWarpedTauSec = 0.015f;  // walk one-pole tau (pass the beat energy through; the BBD 90 ms pole is too dark for a 7 ms-delay chorus)
  // Doubler: a STATIC double-tracked pair (the 2026-12-14 tuning round: the
  // old >=4 Hz rate floor modulating a 7-20 ms delay WAS audio-rate pitch
  // vibrato -- the user heard "a weird detuned vibrato"; the floor is gone).
  // Character = two slightly-detuned performances: voice 2 forced on (the
  // Ensemble forced-voice precedent), a SMALL STATIC spread offset against
  // voice 1 (instant thickness at burst onset -- no motion needed), and a
  // slight gain imbalance. The rates stay on the user's knobs (0..1 Hz --
  // already shallow; no floor, no cap: a cap above 1.0 never binds).
  static constexpr float kDoublerSpreadSamples = 14.0f;  // voice-2 static spread (~0.29 ms)
  static constexpr float kDoublerVoiceGain = 0.7f;  // voice-2 wet gain imbalance
  // Throb: the Pump-lineage amplitude pump on the WHOLE wet-bus output
  // (post-M/S; the 2026-12-14 tuning round moved it off the per-voice gains
  // -- there the pump read as "same as Standard" at the user's regime).
  // Downward-only envelope (1 - depth*(0.5 - 0.5*cos)) at kThrobHz: the
  // ENTIRE signal visibly pulses 1 .. 1-depth, at a rate a short burst can
  // observe (2.75 Hz: a 150 ms pluck covers 41% of a cycle).
  static constexpr double kThrobHz = 2.75;
  static constexpr float kThrobDepth = 0.75f;  // envelope swing (1 .. 0.25)
  // Pump loudness makeup (Law 7: a quiet mode is fixed by retuning the ENGINE
  // law, never by a positive trim): the downward-only envelope's cycle mean
  // is 1 - depth/2 = 0.625 (-4.1 dB of mean energy), so the envelope is
  // normalized to mean 1.0 -- the pump swings 0.4 .. 1.6 around unity instead
  // of 0.25 .. 1.0 under it. The AM depth and the downward-only character are
  // unchanged; only the mean is compensated.
  static constexpr float kThrobMakeup = 1.0f / (1.0f - 0.5f * kThrobDepth);
  // Grit: (a) the feedback write saturates in the UNIT-GAIN form
  // tanh(x*g)/g (slope 1 at 0 -- the old-law trap of a gain-killing clip is
  // avoided; the loop bound is then fb_*tanh' <= 0.6 < 1, Law 5). There is no
  // dirt knob on this block, so the drive is a fixed named tunable (the BBD
  // drive-floor pattern has no knob to floor against here -- deviation
  // recorded). (b) The feedback rides a floor BEFORE the *0.6 cap (loop stays
  // <= 0.6). (c) The coarse OUTPUT-path stage on the wet read (the
  // BbdDelay gritWetStage analogue) so the FIRST signal is audibly coarse
  // (Law 4): memoryless wavefold + coarse quant grid + makeup.
  static constexpr float kGritWriteDrive = 2.0f;     // unit-gain write saturation g
  static constexpr float kGritFbFloor = 0.3f;        // mode-internal feedback floor (pre-0.6)
  static constexpr float kGritWetDrive = 0.8f;       // wet-stage drive (fold knee |x| > t/drive)
  static constexpr float kGritWetFoldT = 0.35f;      // wet-stage fold cap (pre-makeup; folds at |x| > 0.44 so the FACTORY-level wet is audibly folded)
  static constexpr float kGritWetMakeup = 1.1f;      // level restored after the fold/quant (linear-region gain fac*makeup)
  static constexpr float kGritWetQuantScale = 32.0f;  // 32-step coarse grid across the folded +-t range (audibly coarse; the 64/(2t) grid was near-invisible)
  // LoFi: a kLoFiZohDiv sample-and-hold (24 kHz at 48 kHz) on the read path +
  // a coarse quantiser on the wet read (the BBD LoFi lineage), and the tone
  // knob rides a dark ceiling (min(userTone, kLoFiToneCeil)) so the mode stays
  // dark even with Tone pushed up -- raising Tone deepens nothing but never
  // brightens out of character.
  static constexpr int kLoFiZohDiv = 2;
  static constexpr float kLoFiQuantScale = 128.0f;  // ~8-bit read quantiser
  static constexpr float kLoFiToneCeil = 0.4f;      // tone ceiling (0.87 default clamps to 0.4 = dark)
  // Sub: instant STATIC character first (the 2026-12-14 tuning round: the
  // half-rate LFO alone was invisible inside a short burst and "sounded the
  // same as Standard"), then the slow swell overlay. Voice 2 is forced on
  // (the Ensemble forced-voice precedent) with an Ensemble-style in-phase
  // phase law (it ADDS to the mono sum -- instant thickness) and a small
  // static spread against voice 1 (beating from the first sample). The LFO
  // rates then run at half speed with the depth floor: the slow cinematic
  // swell stays as an overlay on top of the static body.
  static constexpr double kSubRateScale = 0.5;
  static constexpr float kSubDepthFloor = 0.55f;  // mode-internal depth floor
  static constexpr float kSubSpreadSamples = 12.0f;  // voice-2 static spread (0.25 ms)

  // voices_[side][voice]: side 0 = the L phases (c1 +1.0 / c2 -1.0), side 1 =
  // the R phases (c1 -1.0 / c2 +1.0); voice 0/1 = chorus 1 / 2.
  std::array<std::array<Voice, 2>, 2> voices_{};
  // dcBlocks_[side][voice]: one per enabled voice, applied to the side sum.
  std::array<std::array<DCBlock, 2>, 2> dcBlocks_{};

  // --- Control values (mapped from Params in setParams()) ---
  int lane_ = 0;
  int enable_[2] = {1, 0};  // voice 1 / 2 on/off
  // Mode wave: the active mode + the live-edge latch (updated AFTER the edge
  // check; setParamsFromState pre-syncs it so a restore never fires the edge).
  int mode_ = kStandard;
  int lastMode_ = kStandard;
  // Mode-edge transition ramps (click-free law): the Ensemble forced voice and
  // the Grit coarse stage step in/out discontinuously if hard-gated, so each
  // rides a 5 ms one-pole that SNAPS to its endpoint (exactly 0.0f / 1.0f) --
  // at the endpoints the gated blocks hard-skip, so M0 is bit-identical and a
  // settled non-Standard mode is bit-clean too. These are transition smoothers
  // (like gain1_/gain2_), NOT mode dynamics: resetModeDynamics leaves them to
  // the glide; reset() (cold start) zeroes them.
  // Forced-voice-2 ramp (Ensemble / Doubler / Sub -- all three force voice 2
  // on in-mode with the Ensemble precedent; the M2 toggle returns when the
  // mode changes). 0 = hard skip.
  float forceV2Gain_ = 0.0f;
  float gritWetMix_ = 0.0f;   // Grit coarse wet-stage ramp (0 = hard skip)
  float throbMix_ = 1.0f;     // Throb pump envelope carrier (1 = hard skip)
  float wideAdd_ = 0.0f;      // Wide side-gain-boost ramp (0 = hard skip)
  float warpCoef_ = 0.0f;   // Warped one-pole (~90 ms), set in prepare()
  float warpAmp_ = 0.0f;    // Warped walk amplitude (samples) = max(depth, floor)*kWarpMaxSamples
  float throbPhase_ = 0.0f; // Throb envelope phase (cycles, wraps at 1)
  float modAmt_ = 0.30f;    // depth*0.6 (0.30 at the 0.5 default = the original)
  float pairCoef_ = 0.40f;  // 1.0 - 2.0*modAmt_ (0.40 at the default = the original)
  float fb_ = 0.0f;         // feedback*0.6 (0 at the default = the original)

  // Sample-accurate first-order smoothing: the per-sample lerp rate and the
  // smoothed control values that converge to their setParams() targets.
  // At steady state (no param change) the smoothed values == the targets,
  // so the tonal character is bit-identical to the unsmoothed path.
  float smoothRate_ = 0.005f;          // 1 - exp(-1/(tau*sr)), tau = 5 ms
  float smoothModAmt_ = 0.30f;         // smoothed depth modulation amount
  float smoothFb_ = 0.0f;              // smoothed feedback gain
  float widthTarget_ = 0.5f;           // target width (set in setParams)
  float smoothWidth_ = 0.5f;           // smoothed width for the M/S stage
  float gain1_ = 1.0f, gain2_ = 1.0f;       // smoothed per-voice gains
  float gain1Target_ = 1.0f, gain2Target_ = 1.0f;  // target per-voice gains (set in setParams)

  Params params_;
  double sampleRate_ = 48000.0;
  bool prepared_ = false;

  // Triangle LFO: +-1, 4*rate steps per second.
  static float nextLfo(Voice& v);
  // Triangle walker for the Warped walk LFOs (same law as nextLfo, standalone
  // so the main LFO path stays untouched).
  static float nextTri(float& phase, float& sign, float step);
  // Unit small-signal-gain saturation (Law 5): tanh(x*g)/g has slope 1 at 0,
  // so the Grit feedback write never kills the loop like a raw gain clip.
  static float softClipUnit(float x, float g) {
    return std::tanh(x * g) / g;
  }
  // Triangle wavefold (the BbdDelay law): folds |x| back into +-t with the
  // triangle's slope, so the folded signal stays continuous.
  static float waveFold(float x, float t) {
    const float a = std::fabs(x);
    if (a <= t)
      return x;
    const float m = std::fmod(a, 2.0f * t);
    const float r = t - std::fabs(t - m);
    return (x < 0.0f) ? -r : r;
  }
  // Coarse quantiser (the BbdDelay LoFi law): ~kLoFiQuantScale-step grid,
  // mean-neutral (symmetric, nearbyint) and a contraction (|q(x)| <= |x| +
  // step/2), so it cannot destabilise the loop; it aliases by design.
  static float lofiQuant(float x) {
    return std::nearbyint(x * kLoFiQuantScale) / kLoFiQuantScale;
  }
  // Grit coarse OUTPUT-path stage (Law 4: the FIRST signal must be audibly
  // coarse, not just the recirculation): memoryless wavefold + coarse quant
  // grid + makeup on the wet read. Output-side only -- it never touches the
  // feedback loop (the stability law stands on the write path alone).
  static float gritWetStage(float x) {
    const float folded = waveFold(x * kGritWetDrive, kGritWetFoldT);
    return std::nearbyint(folded * kGritWetQuantScale) / kGritWetQuantScale *
           kGritWetMakeup;
  }
  // The mode-gated dynamics state (warp walk, throb phase, LoFi holds):
  // reset on the live mode edge (setParams) and on reset(); a mode change
  // must never inherit another mode's walk/pump phase.
  void resetModeDynamics() {
    throbPhase_ = 0.0f;
    for (auto& side : voices_)
      for (auto& v : side) {
        v.warpPhase = 0.0f;
        v.warpSign = 1.0f;
        v.warpPhase2 = 0.0f;
        v.warpSign2 = 1.0f;
        v.warpSmooth = 0.0f;
        // Seed the ZOH counter so the FIRST LoFi sample holds immediately
        // (zohHold starts at 0; a delayed first hold would step the output
        // from a held 0 to the live signal -- the click-free law).
        v.zohCnt = kLoFiZohDiv - 1;
        v.zohHold = 0.0f;
      }
  }
  // Voice read: interp + DC + LP, then write. Non-static: it uses the
  // setParams()-mapped modAmt_/pairCoef_/fb_ control values + the voice's
  // own delaySamples (smoothed toward its per-voice delayTarget) and
  // smoothCutoff (smoothed toward its per-voice cutoffTarget).
  float processVoice(Voice& v, float in);
  static void dcTick(DCBlock& b, float* sample);
};
