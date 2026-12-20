#pragma once
#include <array>
#include <atomic>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "AmpSpringRanges.h"

/**
 * AmpSpringDSP: a ChainBlockType::EFFECT block (EffectKind::AmpSpring) — a
 * stereo spring-reverb: a driven preamp stage feeds a spring-tank model
 * (a recirculating delay line through a per-model resonant biquad cascade
 * with a tangential-drive saturation), with attack excitation, pre-delay,
 * envelope ducking, a smoothed post filter bank and stereo-width control.
 *
 * Architecture (every comment describes FUNCTION, never provenance):
 *
 *   input -> [preamp] (drive gain -> tone cascade -> soft clipper -> HP/LP
 *           knobs -> small-signal normalization; two tube/germanium flavor
 *           laws; a fast/slow one-pole pair sags the drive gain when driven
 *           and recovers with the slow release)
 *         -> [excitation] (the strike into the tank: models 0-5 take the
 *            decoded strike-strength law -- a 5-point dB curve over the knob
 *            face plus the per-model offset, rendered linear, so the knob IS
 *            the strike level (-60 dB at the bottom face); models 6/7 keep
 *            the house fast-vs-slow envelope transient boost)
 *         -> spring tank (PER CHANNEL, twin cores):
 *              injection = springRead + driven*boost + oneSampleTap
 *              (boost = the excitation strike gain; models 6/7 ride the
 *              house transient envelope on top of unity)
 *              springRead = fractional read of the tank delay line at the
 *              flutter-modulated tension-mapped loop length (glided,
 *              click-free): a deterministic sinusoidal modulation at the
 *              decoded transport rate (SR * 96/44100 — sample-locked, so
 *              96 Hz @44.1k, 104.49 Hz @48k, 208.98 Hz @96k) wobbles the
 *              read point -- the spring's "living" flutter texture. The
 *              decoded source's wrapped-crossfade transport is documented
 *              in the .cpp; its bounded-slot instantiations measure at
 *              <= half the decoded rate, so the sinusoidal-equivalent
 *              modulation (the sanctioned substitution) carries the rate.
 *              tank = N-section resonant biquad cascade (per-model table,
 *              peak-normalized in setParams) + a low-frequency resonance
 *              pair (the tail beat set, exempt from the normalization; a
 *              stability guard keeps the loop below unity) -> per-section
 *              soft clamps inside every section (the attack-throb gate)
 *              -> tangential soft saturation (per-model threshold)
 *              -> multi-band loop damping (350/2500 Hz crossovers; the low
 *              band takes the fixed LF loop damping -- the multi-pitch fix;
 *              the mid and high bands the per-model damping amount) with a
 *              small inter-channel spill slice of the other channel's damped
 *              output riding in each write, then the per-pass cluster
 *              absorbers (the multi-pitch fix, wave 2: up to two
 *              multiplicative peaking cuts that pull the per-pass loop gain
 *              down at the model's inharmonic loop-cluster bands, so the
 *              comb modes stop standing out as a pitch-salient stack)
 *              write-back = loopGain(Decay) * absorbedDampOut + spill
 *         -> [wash bed] (house design: four prime-ish recirculating lines
 *           with orthogonal Hadamard feedback, mixed UNDER the spring bed
 *           -- the density/wash layer; fed from the preamp output through
 *           the bed-feed high-pass that keeps the bed above the rumble
 *           band, its decode rides into the pre-delay line)
 *         -> [pre-delay line] (0..40 ms, glided read offset)
 *         -> [ducking] (Duck mode only: a ~512-sample sidechain line
 *           carries the dry input as the feedforward reference; its
 *           envelope gates a duck that is SUBTRACTED from the wet --
 *           out = wet - duck)
 *         -> [post filter] five biquads with per-sample coefficient gliding
 *           (DC thump HP, Mid bell 800 Hz, Presence peak, per-model air
 *           peak, top LP)
 *         -> [width] (per-core loop detune scaled by the Width knob + an
 *           M/S side-gain re-encode; 0 = mono wet, 10 = widest)
 *         -> [volume] (+/-12 dB) -> per-model level-match trim -> out
 *
 *   WET ONLY: process() replaces the buffer's contents with the wet sum;
 *   the block's surrounding Mix blends wet against dry (the spring-reverb /
 *   ocean-reverb precedent). Mix stays the standard block-level params.mix
 *   -- NOT an engine field.
 *
 *   The mix-mode axis reshapes the wet path:
 *     0 Pre       -- the reverb core, pre-delay and ducking are bypassed
 *                    (their state stays untouched); the wet output is the
 *                    preamp distortion path only.
 *     1 Verb      -- the spring-tank reverb; the Ducking knob is inert.
 *     2 Duck      -- as Verb with the envelope ducking stage engaged.
 *
 *   Eight tank models (Snap .. Yowl) share the same engine; each selects
 *   its own cascade table (section count/frequencies/Q from the model's
 *   documented resonance signature), loop damping corner, saturation
 *   threshold, air peak and level-match trim. The tuning flag scales every
 *   section frequency by the model's tuning factor (every round-9 row ships
 *   1.0; the four variant rows each derive from a kept model's cascade).
 *
 * Control mapping (wrapper 0..1 faces -> real units; the single spelling of
 * every law lives in AmpSpringRanges.h so the engine, the processor state
 * and the UI readouts can never drift):
 *   drive      -> preamp drive, 0..+24 dB (linear; the audio path is divided
 *                 by the drive's small-signal gain, so the quiet-signal
 *                 output is drive-independent and the defaults render unity;
 *                 higher drive pushes more signal into the clipper = more
 *                 saturation character)
 *   hpf        -> preamp high-pass: 0 = Off, (0..1] -> 20..800 Hz (log)
 *   lpf        -> preamp low-pass: 1 = Off, [0..1) -> 300..18000 Hz (log)
 *   preampType -> int index into the 5 preamp characters (stored order:
 *                 Tube/Germ/Clean/FET/HiFi; the selector displays them as
 *                 Clean/Tube/FET/Germ/HiFi via the display-order table)
 *   predelay   -> pre-delay, 0..40 ms (linear)
 *   tension    -> spring tension, 0..10 (linear; 0 = relaxed/longer loop +
 *                 lower resonance, 10 = taut/shorter loop + higher
 *                 resonance; the tension scales every tank section
 *                 frequency)
 *   decay      -> tank decay, 0..10 (linear; the loop-damping control --
 *                 higher = higher loop gain = longer tail)
 *   excitation -> strike strength into the tank, 0..10 (linear; models 0-5:
 *                 -60..+5 dB curve + per-model offset; models 6/7: the
 *                 house attack-excitation boost)
 *   width      -> stereo width, 0..10 (linear; 0 = mono wet, 5 = unity,
 *                 10 = widest)
 *   ducking    -> duck depth, 0..100 % (Percent; engaged in Duck mode)
 *   mid        -> midrange bell gain, -12..+12 dB (linear, 800 Hz peak,
 *                 Q 1.0; the centre face IS 0 dB -- the factory-neutral
 *                 position, the RBJ peaking's exact passthrough)
 *   presence   -> presence peak gain, 0..+6 dB (linear, 2.8 kHz peak)
 *   volume     -> output volume, -12..+12 dB (linear, 0 dB at the centre)
 *   model      -> int index into the tank models (the factory default is
 *                 Surf, slot 7 -- ampspring::kASModelDefault)
 *   mixMode    -> int index into the 3 mix modes (Pre / Verb / Duck)
 *
 * Threading (the Stress8DSP contract): prepare() from prepareToPlay arms the
 * engine and does ALL allocation (the delay lines, the filter state);
 * setParams() runs on the message thread under the chain mutex; process()
 * runs on the audio thread and allocates nothing and takes no locks. The
 * engine keeps its own meters as per-block relaxed atomics: the input/
 * output levels are peak dBFS at the engine in/out with a -60 floor, and
 * the excitation level is a 0..1 smoothed saturation-activity follower (the
 * "bulb"). Reading them from the UI thread IS their design -- no locking.
 *
 * Latency: every stage is a causal streaming read (the pre-delay is a user-
 * facing artistic delay read out of the pre-delay line, not engine latency),
 * so latencySamples() reports 0 -- the spring-reverb / ocean-reverb
 * precedent. The chain still reads the engine (the house latency lane), so
 * a future non-causal stage surfaces automatically.
 */
class AmpSpringDSP {
 public:
  // ---- Choice axes (the ints are the SAVE contract; append-only). ---------
  static constexpr int kNumModels = ampspring::kASNumModels;
  static constexpr int kNumPreampTypes = ampspring::kASNumPreampTypes;
  static constexpr int kNumMixModes = ampspring::kASNumMixModes;
  static const char* modelName(int index) { return ampspring::asModelName(index); }
  static const char* preampTypeName(int index) {
    return ampspring::asPreampTypeName(index);
  }
  static const char* mixModeName(int index) { return ampspring::asMixModeName(index); }

  // ---- Params: a POSITIONAL aggregate. The field order below is the save
  // contract — ChainBlock::ampSpringParams(), the ProcessorChain state places
  // and ProcessorState restore all mirror it EXACTLY. Reorder = corrupt. ----
  struct Params {
    double drive = ampspring::kASDriveDefaultFace;       // 0..1 face -> -24..+24 dB Dwell (0.5 = 0 dB clean; house bipolar In)
    double hpf = ampspring::kASHpfDefaultFace;           // 0..1 face -> 0 = Off, (0..1] -> 20..800 Hz log
    double lpf = ampspring::kASLpfDefaultFace;           // 0..1 face -> 1 = Off, [0..1) -> 300..18000 Hz log
    int preampType = ampspring::kASPreampTypeDefault;    // 0..kNumPreampTypes-1 (Clean is the factory voice)
    double predelay = ampspring::kASPredelayDefaultFace; // 0..1 face -> 0..40 ms
    double tension = ampspring::kASTensionDefaultFace;   // 0..1 face -> 0..10
    double decay = ampspring::kASDecayDefaultFace;       // 0..1 face -> 0..10 (the loop-damping control)
    double excitation = ampspring::kASExcitationDefaultFace;  // 0..1 face -> 0..10
    double width = ampspring::kASWidthDefaultFace;       // 0..1 face -> 0..10
    double ducking = ampspring::kASDuckingDefaultFace;   // 0..1 face -> 0..100 % depth
    double mid = ampspring::kASMidDefaultFace;           // 0..1 face -> -12..+12 dB midrange bell (0.5 = 0 dB)
    double presence = ampspring::kASPresenceDefaultFace; // 0..1 face -> 0..+6 dB
    double volume = ampspring::kASVolumeDefaultFace;     // 0..1 face -> -12..+12 dB (0.5 = 0 dB)
    int model = ampspring::kASModelDefault;              // 0..kNumModels-1 (factory: Surf, slot 7)
    int mixMode = 1;                                     // 0..kNumMixModes-1 (Pre / Verb / Duck)
    // The user MODULATOR (the mod wave; APPEND-ONLY tail -- the positional
    // save contract). Both default OFF (0 = frozen LFO / no travel), so the
    // factory sound is the pre-modulator sound (ModOffIsByteIdentical pins it).
    double modRate = ampspring::kASModRateDefaultFace;   // 0..1 face -> 0..8 Hz drift rate (face^2 skew)
    double modDepth = ampspring::kASModDepthDefaultFace; // 0..1 face -> 0..2 ms drift travel (linear)
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& p);
  // State-restore entry (the Stress8DSP/C1Chorus pattern): identical
  // behaviour — there is no latch to re-seed, so a restore is just a set.
  // Kept as its own name so the call sites read the same as every other
  // engine's restore path.
  void setParamsFromState(const Params& p) { setParams(p); }
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }
  const Params& params() const { return params_; }
  bool ready() const { return prepared_; }

  // Meters (relaxed atomic loads; UI-thread safe). Domains documented above.
  float inputLevelDb() const noexcept { return inMeterDb_.load(std::memory_order_relaxed); }
  float outputLevelDb() const noexcept { return outMeterDb_.load(std::memory_order_relaxed); }
  float excitationLevel() const noexcept { return bulbMeter_.load(std::memory_order_relaxed); }

  // Test seams (derived law readouts -- the SpringReverb derivedX() pattern;
  // not state, no locks, audio-thread safe to read).
  double derivedLoopDelaySamples() const { return loopDelaySamp_; }
  double derivedLoopGain() const { return loopGain_; }
  double derivedPredelaySamples() const { return predelaySamp_; }
  // The Mid knob's designed bell gain (dB, the 800 Hz wet-output peaking):
  // the factory default face 0.5 designs exactly 0 dB (the passthrough).
  double derivedMidDb() const { return midDb_; }
  // The modulator's designed laws (the mod wave): the drift rate in Hz and
  // the glided read travel in samples. At the defaults (off) both are 0.
  double derivedModRateHz() const { return ampspring::asModRateHz(params_.modRate); }
  double derivedModDepthSamp() const { return modDepthSamp_; }
  // The full tank-cascade peak gain (character cascade + the LF resonance
  // pair) the stability guard works from: the pinned contract is
  // derivedLoopGain() * derivedFullCascadePeak() <= the stability ceiling.
  double derivedFullCascadePeak() const { return fullCascadePeak_; }
  // The inter-channel spill scale (part of the stability contract: the
  // guard keeps (loopGain + spill) * fullCascadePeak <= the ceiling).
  double derivedSpillScale() const { return kSpillScale; }

  // ---- Diagnostic isolation seams (the Reverb chamberBassFracTest_
  // precedent): process-time toggles that let a probe render isolate ONE
  // mechanism at a time (the low-end rumble diagnosis). Defaults are the
  // shipped laws; they are not save state and the audio path never reads
  // anything but these when they sit at their defaults. ----
  double washBedTestScale_ = 1.0;  // multiplies the wash-bed decode (0 = bed silent)
  bool lfPairTestOn_ = true;       // false = the LF resonance pair sections are skipped in the tank loop
  bool flutterTestOn_ = true;      // false = the flutter read-modulation depth is 0
  bool spillTestOn_ = true;        // false = the inter-channel spill slice is 0
  bool clampTestOn_ = true;        // false = the per-section soft clamp is bypassed (identity)
  bool clusterAbsTestOn_ = true;   // false = the per-pass cluster absorber cuts are bypassed (identity)
  bool attackGateTestOn_ = true;   // false = the attack LF damping (kAttackLfDamp) is bypassed (the fixed LF damping only)
  bool flutterFrontGateTestOn_ = true; // false = the flutter front gate is bypassed (the unconditional depth -- the pre-round-4 law)
  // The ear-driven ablation pair (the same precedent): tankTestOn_ = false
  // skips the tank recirculation -- the read is forced to 0 and the loop
  // write is zeroed, so the line drains to silence and the wet path carries
  // the wash bed alone through the shared pre-delay/post path (the bed-only
  // arm; the seam is set before the first sample, so the lines start silent).
  bool tankTestOn_ = true;
  // peakNormTestOn_ = false keeps the character cascade at its RAW per-model
  // peak (the unity-peak normalization fold in designCoefs is skipped); the
  // stability guard below then sets the loop gain against the raw cascade
  // peak (the fixed sensible loop gain, the 0.20 floor) -- the
  // no-peak-normalization arm: the re-anchoring the audible output rides
  // stays pinned, so the per-model cascade shape is what reaches the ear.
  bool peakNormTestOn_ = true;
  // The round-8 width-law isolation seams (design-time: set before
  // setParams). The shipped width law is the decoded M/S side-gain law: the
  // two tank cores run IDENTICAL loop delays and the Width knob is the M/S
  // side gain on the wet pair. The per-core loop detune the legacy house law
  // rode is a time-varying inter-channel comb (the ring-mod/robotic read),
  // so the decoded law removes it.
  // stereoDetuneTestOn_ = false forces the detune term to 0; the term only
  // rides in the legacy house law (msWidthDecodedTestOn_ = false), so this
  // isolates the detune within that arm (the A/B "before" state).
  bool stereoDetuneTestOn_ = true;
  // msWidthDecodedTestOn_ = true (SHIPPED): the decoded M/S side-gain width
  // law -- identical cores, the Width knob is the M/S side gain on the wet
  // pair (the decoded tap stage's equivalent: the wet pair IS the tap-summed
  // pair here, so the M/S law rides the existing output stage -- no separate
  // tap lines). false rides the legacy house law (side gain 2w + the per-core
  // detune) -- the A/B "before" arm.
  bool msWidthDecodedTestOn_ = true;
  // The flutter modulation's channel-1 phase origin: false (SHIPPED) runs both
  // channels in phase -- the fixed 120-degree decorrelation offset is gone.
  // With identical cores that offset was the tank's dominant inter-channel
  // difference (an inter-channel beating source), and the decoded law has no
  // separate decorrelation device (the width is the M/S of the pair). true
  // restores the 120-degree offset (the legacy arm). The sanctioned MONO
  // flutter texture is identical either way (ch0's phase origin is 0; the
  // FlutterSidebands bar reads ch0).
  bool flutterPhaseOffsetTestOn_ = false;
  // The flutter transport's modulation rate (Hz): the decoded rate law --
  // SR * 96/44100 (96 Hz @44.1k, 104.49 Hz @48k, 208.98 Hz @96k).
  double derivedFlutterModRateHz() const { return sampleRate_ * (96.0 / 44100.0); }
  // The flutter modulation's depth (peak read deviation, samples).
  double derivedFlutterDepthSamp() const { return kFlutterDepthSamp; }

 private:
  // A direct-form-I biquad (the tank cascade + the preamp/post tone).
  // Coefficients are normalised (a0 == 1); written by the RBJ writers in
  // the .cpp. Each Band object is per-channel, so the state never crosses
  // channels; the L and R copies carry identical coefficients.
  struct Biquad {
    double b0 = 0.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
  };

  struct BiState {
    double z1 = 0.0, z2 = 0.0;
    void reset() { z1 = 0.0; z2 = 0.0; }
  };

  // One biquad = coefficients + DF-I state.
  struct Band {
    Biquad coef;
    BiState st;
    void reset() { st.reset(); }
    double process(double x) {
      const double y = coef.b0 * x + st.z1;
      st.z1 = coef.b1 * x - coef.a1 * y + st.z2;
      st.z2 = coef.b2 * x - coef.a2 * y;
      return y;
    }
  };

  // The post-filter's coefficient-glide slot: current coefficients glide
  // toward the setParams-designed targets with the documented one-pole rate
  // (k = 0.001 at 48 kHz, scaled linearly with the sample rate), so model
  // switches and Mid/Presence moves are click-free.
  struct PostSection {
    std::array<double, 5> cur{{0.0, 0.0, 0.0, 0.0, 0.0}};  // b0,b1,b2,a1,a2
    std::array<double, 5> target{{0.0, 0.0, 0.0, 0.0, 0.0}};
    BiState st;
    void reset() {
      st.reset();
      cur = target;
    }
    double process(double x) {
      const double y = cur[0] * x + st.z1;
      st.z1 = cur[1] * x - cur[3] * y + st.z2;
      st.z2 = cur[2] * x - cur[4] * y;
      return y;
    }
  };

  // RBJ writers (the Stress8DSP forms, private here).
  static void biquadLowPass(Biquad& b, double fs, double f0, double q);
  static void biquadHighPass(Biquad& b, double fs, double f0, double q);
  static void biquadPeaking(Biquad& b, double fs, double f0, double gainDb, double q);
  static void biquadLowShelf(Biquad& b, double fs, double f0, double gainDb, double q);

  // Design the whole coefficient set for the current params (message
  // thread): preamp tone, HP/LP, the normalized tank cascade, the post
  // filter targets and every derived law readout. Called by setParams()
  // and prepare().
  void designCoefs();
  // Arm the rate-scaled one-poles/glides for the current sample rate.
  void armRateDependent();
  // Snap every post-filter glide onto its target (prepare/reset: no ramp).
  void snapGlides();

  Params params_{};
  bool prepared_ = false;
  double sampleRate_ = 48000.0;
  double rateScale_ = 1.0;  // sr / 48000 (the documented 48 kHz constants)

  // ---- Delay lines (allocated once in prepare; power-of-two, masked). ----
  // The tank loop lines + the pre-delay lines, one per channel. The fixed
  // capacities cover the longest legal offset at every supported rate up to
  // 192 kHz (8192 > 26 ms loop + detune; 16384 > 40 ms pre-delay).
  static constexpr int kTankLineMask = 8191;
  static constexpr int kPreLineMask = 16383;
  // The ducking sidechain lines (the ~512-sample feedforward reference).
  static constexpr int kDuckLineMask = 511;
  // The inter-channel spill scale (house design: a small slice of the other
  // channel's damped tank output rides in each write -- the tail's stereo
  // spill). The stability guard keeps (loopGain + spill) * cascade peak
  // below unity at every frequency.
  static constexpr double kSpillScale = 0.10;
  // The flutter modulation's depth (house choice, samples of peak read
  // deviation around the glided loop offset): the decoded source's tap
  // table was not recoverable (only the transport RATE law was), so the
  // depth is voiced here; the rate law and its sample-locked scaling are
  // the decoded law verbatim.
  static constexpr double kFlutterDepthSamp = 5.0;  // round 6: the residual RM/robotic hint rides the PM depth
  std::vector<float> tankLine_[2];
  std::vector<float> preLine_[2];
  int tankWrite_[2] = {0, 0};
  int preWrite_[2] = {0, 0};
  double tankRead_[2] = {0.0, 0.0};   // glided read offsets (samples)
  double preRead_[2] = {0.0, 0.0};    // glided pre-delay offsets
  double tankTarget_[2] = {0.0, 0.0};
  double preTarget_[2] = {0.0, 0.0};

  // The flutter transport state (per channel): the modulation phase
  // (radians). The phase advances by a FIXED 2*pi*96/44100 per sample (not
  // SR-scaled -- the decoded transport's structure), so the modulation
  // rate SR * 96/44100 emerges sample-rate-scaled. Channel 1 starts a
  // fixed 120 degrees out of phase (the deterministic analog of the
  // source's independent per-channel transports).
  double flutterPhase_[2] = {0.0, 0.0};
  // The round-4 flutter front gate's tank-level envelope pair (100 ms /
  // 500 ms, run on the tank read): the gate closes while the ring is
  // freshly struck (fast >> slow) and relaxes once the ring settles -- the
  // front-of-wet window, not the input transient (the input dies when the
  // player stops striking; the ring lives on).
  double tankFast_[2] = {0.0, 0.0}, tankSlow_[2] = {0.0, 0.0};
  // Round-5 gate hold: instant close driven by the envelope pair above,
  // exponential release at flutterGateReleaseCoef_ -- the residual front
  // ring-mod rode the envelope-driven gate relaxing too early.
  double frontGate_[2] = {0.0, 0.0};
  double flutterStep_ = 0.0;  // the per-sample phase increment (2*pi*96/44100)

  // ---- The user MODULATOR (the mod wave): one shared slow sine on the tank
  // read (the spring drift/warble), IN PHASE across both cores (a spring
  // drifts as one body). modPhase_ advances once per sample (outside the
  // per-core loop); modStep_ is its per-sample increment (2*pi*rateHz/fs,
  // rate = face^2 * 8 Hz -- the house spring-drift skew). The depth glides
  // toward its target at the delay-glide rate (click-free on a live knob
  // drag); at the defaults (off) all four sit at 0 and the read offset is
  // untouched (ModOffIsByteIdentical pins the digest). ----
  double modPhase_ = 0.0;
  double modStep_ = 0.0;
  double modDepthSamp_ = 0.0;
  double modDepthTarget_ = 0.0;

  // ---- The wash bed (house design): four prime-ish recirculating lines
  // with orthogonal Hadamard feedback, mixed under the spring bed. The
  // capacity covers the longest line (151 ms) at every supported rate;
  // the read offsets are rate-scaled fixed lengths (no modulation). ----
  static constexpr int kNumWashLines = 4;
  int washLineMask_ = 0;
  std::vector<float> washLine_[kNumWashLines];
  int washWrite_[kNumWashLines] = {0, 0, 0, 0};
  double washDamp_[kNumWashLines] = {0.0, 0.0, 0.0, 0.0};  // per-line one-pole
  double washDelaySamp_[kNumWashLines] = {0.0, 0.0, 0.0, 0.0};

  // ---- Preamp / tank / post state (per channel: index [0] = L, [1] = R). --
  std::array<Band, 3> preEq_[2];  // tone cascade (shelf, hump, sag dip)
  Band preHp_[2], preLp_[2];
  // The wash-bed feed high-pass (two aligned second-order sections per
  // channel = a 4th-order Butterworth): the bed is the density/wash layer,
  // and its LF content only combs against the tank's low end (the
  // recirculating lines notch whatever rides through them), so the bed
  // feed rides ABOVE the rumble band.
  std::array<Band, 2> washHp_[2];
  // The tank cascade: up to 8 normalized character sections followed by up
  // to 2 low-frequency resonance sections (the beat pair; exempt from the
  // normalization sweep -- see designCoefs).
  std::array<Band, 10> cascade_[2];
  int cascadeCount_ = 0;  // the normalized character sections only
  // The per-pass cluster absorbers (the multi-pitch fix, wave 2): up to two
  // multiplicative peaking cuts per channel in the recirculation write.
  static constexpr int kMaxClusterAbs = 2;
  std::array<Band, kMaxClusterAbs> clusterAbs_[2];
  int clusterAbsCount_ = 0;

  // Sag envelopes (the drive-gain recovery): fast attack + slow release
  // one-poles per channel, plus the excitation detector's fast/slow pair.
  double sagFast_[2] = {0.0, 0.0}, sagSlow_[2] = {0.0, 0.0};
  double excFast_[2] = {0.0, 0.0}, excSlow_[2] = {0.0, 0.0};
  double sagFastCoef_ = 0.0, sagSlowCoef_ = 0.0;
  double excFastCoef_ = 0.0, excSlowCoef_ = 0.0;
  // The flutter front gate's detector pair (100 ms / 500 ms slow envelopes
  // on the tank read -- see the flutter site): slow enough that the ring's
  // beat ripple cannot flicker the depth (a flickering depth is itself a
  // modulation source), fast enough to hold through the strike rise.
  double flutterGateFastCoef_ = 0.0, flutterGateSlowCoef_ = 0.0;
  double flutterGateReleaseCoef_ = 0.0;  // the round-5 gate release constant

  // Loop damping: a two-one-pole crossover bank (350 Hz / 2500 Hz) per
  // channel -- the low band takes the fixed LF loop damping (kLoopLfDamp,
  // the multi-pitch fix: it used to ride open), the mid and high bands lose
  // energy by the per-model damping amount (the multi-band tank-damping
  // recipe). `lastDamp_` carries each channel's previous-sample damped
  // output for the inter-channel spill write-back slice.
  double crossLowCoef_ = 0.0, crossMidCoef_ = 0.0;
  double crossLowMem_[2] = {0.0, 0.0}, crossMidMem_[2] = {0.0, 0.0};
  double dampLowGain_ = 1.0, dampMidGain_ = 1.0, dampHighGain_ = 1.0;
  double lastDamp_[2] = {0.0, 0.0};

  // Ducking: the subtractive feedforward stage. The sidechain lines carry
  // the dry input (read-then-write at one head = a ~512-sample delay); the
  // envelope follower runs on the sidechain read (the feedforward control),
  // and the duck is subtracted from the wet (out = wet - duck).
  std::vector<float> duckLine_[2];
  int duckWrite_[2] = {0, 0};
  double duckAttCoef_ = 0.0, duckRelCoef_ = 0.0;
  double duckEnv_[2] = {0.0, 0.0};

  // Post-filter bank (5 sections; coefficient gliding).
  static constexpr int kPostSections = 5;
  std::array<PostSection, kPostSections> post_[2];
  // Round 7: the per-model LF output shelf (one biquad per core; identity when
  // the row's shelfDb == 0). OUTSIDE the recirculation loop -- it scales the
  // wet output's low band without touching the loop-stability guard.
  Band shelf_[2];
  double postGlideCoef_ = 0.0;
  double delayGlideCoef_ = 0.0;  // the delay-offset glides (loop + pre-delay)

  // One-sample tap state (the injection's deferred dry feed).
  double tap_[2] = {0.0, 0.0};

  // Derived law readouts (test seams + the audio path's single spelling).
  double loopGain_ = 0.76;         // the Decay knob -> loop gain (guard-clamped)
  double fullCascadePeak_ = 1.0;   // the full tank-cascade peak (guard input)
  // The wash bed's laws (design-time; the bed itself is house design).
  double washLoopGain_ = 0.5;      // the Decay knob -> wash-bed recirculation
  double washInGain_ = 0.5;        // the preamp feed into the bed
  double washOutTrim_ = 0.5;       // the bed decode trim
  double washLevel_ = 0.45;        // the bed level under the spring bed
  double washDampCoef_ = 0.0;      // the per-line HF damping one-pole
  double loopDelaySamp_ = 0.0;     // the tension -> loop length (samples)
  double predelaySamp_ = 0.0;      // the Predelay knob -> samples
  double resonanceScale_ = 1.0;    // the tension -> tank frequency scale
  double driveGain_ = 1.0;         // the Dwell knob -> raw input gain (house bipolar In: the output level follows)
  double exciteGain_ = 1.0;        // the Excitation knob -> strike gain (all models)
  double duckDepth_ = 0.0;         // the Ducking knob -> depth 0..1
  double sideGain_ = 1.0;          // the Width knob -> M/S side gain
  double stereoDetuneSamp_ = 0.0;  // the Width knob -> per-core detune (samples)
  double duckWidthTrim_ = 1.0;     // the decoded Duck width law's output trim
  double volGain_ = 1.0;           // the Volume knob -> linear
  double midDb_ = 0.0;             // the Mid knob -> dB (the 800 Hz wet-output bell)
  double presenceDb_ = 0.0;        // the Presence knob -> dB
  double clipThresh_ = 1.5;        // the preamp clipper threshold (per voice)
  double clipThreshNeg_ = 1.5;     // the FET voice's negative-swing threshold (== clipThresh_ elsewhere)
  bool clipAsym_ = false;          // the FET voice knees its two polarities apart
  double sagDepth_ = 0.3;          // the envelope-sag depth (the legacy voices' colouration; 0 = none)
  double outScale_ = 1.0;          // per-model trim x per-mode level trim
  int mixMode_ = 1;
  int model_ = 0;

  // Meters (relaxed atomics; -60 dB floor on the dB domains).
  std::atomic<float> inMeterDb_{-60.0f};
  std::atomic<float> outMeterDb_{-60.0f};
  std::atomic<float> bulbMeter_{0.0f};
};