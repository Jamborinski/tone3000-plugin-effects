#pragma once
// Relative include (not -I-resolved): guarantees resolution for tools that
// parse this header without the full per-effect include path set.
#include "../spring/SpringTankMath.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <cstdint>
#include <cstdlib>
#include <vector>

/**
 * SpringReverb: a ChainBlockType::EFFECT block (EffectKind::SpringReverb).
 *
 * A mechanical spring-tank reverb, modelled (crudely, as the original is)
 * from a bank of interacting spring lines. Each spring line is:
 *   a modulated delay line -> a short density comb (pre-diffusion smear)
 *   -> an allpass dispersion chain (up to kMaxStages stages) -> a multi-band
 *   loop damping split -> a tanh soft-clip. The lines are cross-coupled
 *   (each is driven partly by the previous line's output), which is what
 *   gives a spring its smeared, metallic stereo character. A shared LF boom
 *   resonator on the mid drive and a per-coil ting (splash) bandpass add the
 *   tank's low bloom and its metallic top, and a level envelope modulates the
 *   damping and the output saturation (the character pass, measured against
 *   the BX15 beds -- test/src/spring_reverb_bx15_probe.cpp).
 *
 * Four mode laws (the Mode enum): kStandard (the modern character pass
 * above), kTape (the tape derived-constant reshape on the modern law),
 * kClassic (the pre-character-pass law of 964db018 -- fixed 223/307 density
 * combs, single one-pole damping, symmetric tanh; bit-identity gated against
 * that commit) and kLush (the modern law + a compact stereo tank mixed
 * underneath at a gliding level).
 *
 * Like the other model-less effects, process() replaces the dry in the
 * buffer with the WET spring sum; the block's surrounding input-gain / EQ /
 * Mix / Out-Gain machinery blends wet against the dry copy it already made.
 * "Wet Only" is the block's Mix at 100%.
 *
 * Zero latency: every stage is causal (the density comb and the modulated
 * delay read previously written samples; the allpass chain is a feedforward
 * direct-form). No look-ahead, no oversampling.
 *
 * Threading, like Chorus/Delay: prepare() sizes the delay lines; setParams()
 * on the message thread under chainMutex precomputes the per-coil state;
 * process() on the audio thread with zero allocation.
 *
 * All Params are stored 0..1 (the UI scale is fraction01); the human-facing
 * units (delay samples, Hz, semitones, coil/stage counts) are derived inside
 * setParams() so the stored value never escapes the 0..1 clamp (the
 * round-trip gate in test/src/effect_ui_scale_tests.cpp).
 */
class SpringReverb {
 public:
  // --- Engine limits ---
  // Shared with RackReverb's SpringStage via t3k::spring (SpringTankMath.h);
  // aliased here so existing references keep working.
  static constexpr int kMaxCoils = t3k::spring::kMaxCoils;  // up to 7 spring coils
  // Mode values -- the SAVE CONTRACT: 0/1 are the historical persisted values
  // (springReverbMode) and their behaviours; never renumber or repurpose them.
  enum Mode {
    kStandard = 0,  // the modern character-pass law (boom/splash/envelope)
    kTape = 1,      // the tape derived-constant reshape on the modern law
    kClassic = 2,   // the pre-character-pass law of 964db018 (bit-identity gated)
    kLush = 3,      // the modern law + a tank colour layer mixed underneath
  };
  static constexpr int kNumModes = 4;
  static constexpr int kMaxStages = t3k::spring::kMaxStages;  // AP stages per coil
  // Size maps 0..1 -> [kMinDelaySamples .. kMaxDelaySamples] (the base spring
  // length). The tail length then comes from the feedback, like a real tank.
  // All sample-count constants are SPECIFIED AT 48 kHz and scaled by
  // sampleRate_/48000 in prepare()/setParams() so oversampling (the chain
  // prepares at 48000 x factor) does not retime the spring -- the same
  // conversion RackReverb's SpringStage does (reverbbuffer.cpp).
  static constexpr int kMinDelaySamples = t3k::spring::kMinDelaySamples;
  static constexpr int kMaxDelaySamples = t3k::spring::kMaxDelaySamples;
  static constexpr int kDensityMaxSamples = t3k::spring::kDensityMaxSamples;  // the density-comb delay cap
  // The Tape (mode 1) real-tank delay window, in base-rate (48 kHz) samples:
  // 31.25-83.33 ms at 48 kHz (rate-scaled by sampleRate_/48000 in
  // setParams). Single source for BOTH the engine's mode-1 default (kTape
  // with the engine-internal window fields unset -- the public block path)
  // and TapeEcho's explicit tapeDelayWindow request (it sets these same
  // values): a real spring tank loops at 30-100 ms, where the legacy
  // [400, 800] tape clamp (8.3-16.7 ms, T60 0.1-0.6 s) was a plink.
  static constexpr double kTapeTankWindowMinSmp = 1500.0;
  static constexpr double kTapeTankWindowMaxSmp = 4000.0;
  // The modulated main delay line is allocated a little larger than the max
  // base length so the LFO depth can push the tap past baseDelay_ safely; the
  // pitch scale is clamped to this capacity in setParams().
  static constexpr int kDelayCapacity = t3k::spring::kDelayCapacity;  // 6000
  // Max stored param (0..1) so a value never escapes the clamp.
  static constexpr double kMinParam = 0.0;
  static constexpr double kMaxParam = 1.0;

  struct Params {
    double size = 0.5;        // 0..1 -> base delay length (samples)
    double resonance = 0.65;  // 0..1 -> feedback (self-oscillation headroom)
    double damping = 0.4;     // 0..1 -> high-frequency loss in the spring
    double coupling = 0.2;    // 0..1 -> coil cross-coupling (stereo smear)
    double spread = 0.2;      // 0..1 -> per-coil length spread
    double pitch = 0.5;       // 0..1 -> -32..+32 semitones (0.5 = 0)
    double coils = 0.167;     // 0..1 -> 1..7 coils (0.167 = 2)
    double stages = 0.12;     // 0..1 -> 1..256 dispersion stages (0.12 ~= 32)
    // 0..1 -> LFO rate. Standard/Lush: 0..8 Hz (quadratic -- the musical
    // spring-drift band; the modulation retune of the user-reported
    // "wonky/random" wobble). Classic: the legacy 0..100 Hz quadratic,
    // kept verbatim because the 964db018 bit-identity goldens include
    // modRate > 0 sets (the vintage top end is audio-rate tremolo -- a
    // documented quirk of the gated recipe, not fixed here). Tape: forced
    // off. Default 0 = LFO off: this NSDMI IS the fresh-insert sound
    // (prepare() ends in setParams(params_), and an inserted block renders
    // before its first knob push), so it MUST equal the UI default
    // (ChainBlock springModRate = 0.0). TapeEcho sets its own 0.05
    // explicitly (TapeEcho.cpp spring tank).
    double modRate = 0.0;
    // 0..1 -> fraction of the base delay (0..0.5) under the legacy law;
    // Standard/Lush cap the resulting tap travel at kSpringLfoDepthCapMs
    // milliseconds (the retune), Classic keeps the legacy fraction.
    double modDepth = 0.4;
    double width = 0.5;       // 0..1 -> M/S width (0=mono, 0.5=unity, 1=extended)
    int mode = 0;             // 0..kNumModes-1: Mode enum (kStandard..kLush)
    // Engine-internal voicing request (NOT persisted, NOT on the ChainBlock
    // face, never set by the public block): apply the Tape derived-constant
    // clamps (tape feedback, 2-3 coils, 0-24 stages, LFO off) on top of the
    // CURRENT mode's law. Only TapeEcho sets it -- its spring=1 "Tape"
    // sub-variant. springReverbMode stays the single user-facing mode axis.
    // NOTE: with the window fields below UNSET (0/0), kClassic+tapeClamps
    // keeps the 964db018 shared [400, 800] tape recipe byte-identical (the
    // ClassicTapeClamps gate); kTape mode never rides that path -- its
    // unset-window default is the real-tank window (kTapeTankWindow*).
    bool tapeClamps = false;
    // Engine-internal tape-delay window request (NOT persisted, NOT on the
    // ChainBlock face, never set by the public block; same status as
    // tapeClamps). When BOTH are > 0 and the tape clamps are active, the
    // tape base delay clamps the rate-scaled sizeToSamples length to
    // [min, max] (base-rate samples) INSTEAD of the shared 0.40x /
    // [400, 800] tape recipe. Only TapeEcho sets it -- its spring is a REAL
    // reverb tank (the shared recipe capped the loop at 16.7 ms: T60
    // 0.1-0.6 s, "barely any actual reverb", and saturated the Size knob
    // above ~49%); it sets kTapeTankWindowMin/MaxSmp. Default 0/0: kTape
    // (mode 1) maps its size linearly across the kTapeTankWindow* window
    // (the block's own real-tank default), while kClassic+tapeClamps keeps
    // the shared 964db018 recipe byte-identical (the ClassicTapeClamps
    // gate).
    double tapeDelayWindowMinSmp = 0.0;
    double tapeDelayWindowMaxSmp = 0.0;
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Lane hint (0 = left, 1 = right). In a 1-channel (stereo-chain lane)
      buffer this selects the coil group the lane renders -- lane 0 the even
      coils, lane 1 the odd coils -- so the two lanes stay wide (every coil
      still runs, keeping the cross-coupling ring intact; only the sum is
      split). In a 2-channel buffer it is inert: the split is the usual
      even -> L / odd -> R. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const;

  const Params& params() const { return params_; }
  static const char* modeName(int mode);

  // Public for tests: the derived per-block constants.
  int derivedCoils() const { return activeCoils_; }
  int derivedStages() const { return stages_; }
  double derivedDelaySamples() const { return baseDelay_; }
  double derivedPitchScale() const { return pitchScale_; }
  double derivedFeedback() const { return feedback_; }
  /** Public for tests: re-seed and re-draw the per-coil allpass coefficients
      AND the per-coil LFO phase offset / rate detune, refresh the cached
      per-coil coeffs, so independent engines are bit-identical
      (deterministic comparison runs). */
  void reseedSprings(uint32_t seed);
  /** Public for tests: the seeded per-coil LFO phase offset and rate detune
      (audit fix 5) -- proves the coils are not LFO-phase-locked. */
  float derivedLfoPhaseOffset(int coil) const {
    return springs_[static_cast<size_t>(juce::jlimit(0, kMaxCoils - 1, coil))]
        .lfoPhaseOffset;
  }
  float derivedLfoRateDetune(int coil) const {
    return springs_[static_cast<size_t>(juce::jlimit(0, kMaxCoils - 1, coil))]
        .rateDetune;
  }
  /** Public for tests: the effective LFO rate (Hz) setParams derived from
      modRate -- a default-prepared engine (no setParams) must read 0. */
  float derivedLfoRateHz() const { return lfoRate_; }
  /** Public for tests: the effective LFO depth fraction setParams derived
      from modDepth -- the Standard/Lush retune caps it to a few ms of tap
      travel; Classic keeps the legacy 0..0.5 fraction. */
  float derivedLfoDepthFraction() const { return lfoDepth_; }

 private:
  // One allpass (transposed direct form II, the "optimized" form).
  struct Allpass {
    float mem = 0.0f;
    inline float process(float in, float a) {
      const float out = mem - a * in;
      mem = in + a * out;
      return out;
    }
  };

  // Spring delay-line type: the JUCE DSP linear-interpolation line. Aliased
  // so the member declarations stay plain (no template args in-class).
  using SpringDelayLine =
      juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear>;

  // One spring line: modulated delay -> density comb -> allpass dispersion
  // -> multi-band loop damping -> tanh soft-clip (+ the ting splash path).
  struct SpringLine {
    SpringDelayLine delay;
    SpringDelayLine densityDelay;

    std::array<Allpass, kMaxStages> allpasses;
    std::array<float, kMaxStages> coeffs;  // per-stage allpass coeff (cached)

    // Per-sample state.
    // Accumulated in DOUBLE (audit fix 6): at lfoRate/sr <= ~1e-7 a float
    // accumulator stalls on ULPs; convert to float only for sinPhase.
    double lfoPhase = 0.0;
    // Seeded per-coil LFO decorrelation (audit fix 5): a uniform phase
    // offset in [0,1) cycles and a rate-detune deviation (raw draw +-4%),
    // both drawn from the same juce::Random stream as the allpass coeffs, so
    // coils do not modulate in lockstep and reseedSprings() stays
    // deterministic. setParams scales the deviation per the mode law:
    // +-4% on Classic (964db018 bit-identity gated), +-1% on Standard/Lush
    // (the modulation retune -- at musical rates the wider scatter read as
    // random chorusing).
    float lfoPhaseOffset = 0.0f;
    float lfoDetuneDev = 0.0f;
    float rateDetune = 1.0f;
    float hpMem = 0.0f;
    float lastOut = 0.0f;

    // Multi-band loop damping (character pass): two one-pole crossovers
    // (kCrossLowHz / kCrossMidHz, coefficients from prepare()) split the
    // dispersed signal into low / mid / high bands; the per-sample gains
    // recombine them (low open, mid = 1 - damping*0.5, high = (1-damping)^2)
    // with the level envelope adding damping on hard attacks.
    float crossLowMem = 0.0f;
    float crossMidMem = 0.0f;
    float crossLowCoef = 0.0f;
    float crossMidCoef = 0.0f;

    // Ting / splash path (character pass): a normalized state-variable
    // bandpass at kSplashHz fed from the PRE-diffusion tap, with its own
    // short decay loop (kSplashFbScale * feedback) and its output summed
    // AFTER the tank saturation -- outside the feedback loop, where it is
    // unconditionally stable and survives any stage count.
    float splashLow = 0.0f;
    float splashBand = 0.0f;
    float splashRing = 0.0f;
    float splashG = 0.0f;
    float splashK = 0.0f;
    float splashInvQ = 0.0f;
    float splashFb = 0.0f;

    // Level-dependent asymmetry (character pass): the even-order saturation
    // term's slow DC estimate, so the asymmetry never leaves a DC offset.
    float asymDcCoef = 0.0f;
    float asymDcMem = 0.0f;

    // Classic-law (kClassic) damping state: the single one-pole low-pass of
    // the pre-character-pass engine (964db018). The modern law damps with the
    // multi-band crossover below instead and never reads these.
    float dampingMem = 0.0f;
    float dampingCoeff = 0.6f;  // 1 - effectiveDamping (setParams)

    // Precomputed per-coil targets (from setParams).
    float targetDelay = 500.0f;
    float targetDepth = 0.0f;
    // Size-scaled density comb delay (character pass): a fraction of the
    // coil's own delay length, glided like the main tap so a Size step cannot
    // jump the smear read point.
    float targetDensity = 100.0f;
    // Per-sample one-pole glide state toward the targets (audit fix 2);
    // snapped to the targets on the first setParams after prepare().
    float glideDelay = 500.0f;
    float glideDepth = 0.0f;
    float glideDensity = 100.0f;
    float baseDamping = 0.4f;  // effectiveDamping (the envelope adds to it)
    float maxSafeDelay = 1.0f;
    int numStages = 32;
    int densityCap = 1;  // the density line's allocated capacity (prepare())

    // prepare() bookkeeping (audit fixes 4/11): a re-prepare with unchanged
    // sizes skips the re-alloc so the line contents survive it.
    bool prepared = false;
    double preparedSampleRate = 0.0;
    int preparedMaxDelay = 0;
    int preparedMaxDensity = 0;

    void prepare(double sampleRate, int maxDelay, int maxDensity);
    void reset();
    /** Zero the signal state (delay contents, mems, lastOut, the splash and
        crossover states) but keep the cached coeffs and the seeded LFO phase
        offset/detune. */
    void clearSignalState();
    inline float process(float in, float feedback, float lfoIncrement,
                         float glideCoef, float env, bool classicLaw);
  };

  // Lush tank (kLush): a compact stereo FDN mixed UNDER the spring sum -- the
  // colour-layer recipe of RackReverb's HallTank, built in place rather than
  // extracted: HallTank is RackReverb-internal (reverbbuffer.h) and its
  // bit-identity gates must not be disturbed by a shared-header refactor.
  //
  // Topology: kLines delay lines, an orthogonal Hadamard feedback matrix
  // (H = I - 2*v*v^T/kLines with v = all-ones: its rows are mutually
  // orthogonal and unit-norm), a one-pole low-pass per line inside the loop
  // and a loop gain < 1. An orthogonal matrix preserves energy, so the loop
  // gain alone bounds the decay -- the tank is unconditionally stable.
  struct LushTank {
    static constexpr int kLines = 4;
    std::array<SpringDelayLine, kLines> lines;
    std::array<float, kLines> dampMem = {0.0f, 0.0f, 0.0f, 0.0f};
    float dampCoef = 0.0f;  // the one-pole coefficient (prepare())
    // Audit-fix-4 pattern: a same-rate re-prepare keeps the contents.
    bool prepared = false;
    double preparedSampleRate = 0.0;

    void prepare(double sampleRate);
    void clearSignalState();
    /** One stereo sample pair: (inL, inR) in, the tank sum in (outL, outR).
        A non-finite input clears the state and outputs silence (the
        audit-fix-7 rule at the tank gate). */
    inline void process(float inL, float inR, float& outL, float& outR);
  };

  std::array<SpringLine, kMaxCoils> springs_;
  // Randomized allpass coefficients [coil][stage]; gives each spring its
  // character (the "Random Allpass" control of the original).
  std::vector<std::vector<float>> allCoilCoeffs_;

  // Precomputed per-block constants (from setParams).
  int activeCoils_ = 2;
  int stages_ = 32;
  double baseDelay_ = 500.0;
  double pitchScale_ = 1.0;
  float feedback_ = 0.0f;
  float xCouple_ = 0.0f;
  float lfoRate_ = 0.0f;      // Hz
  float lfoDepth_ = 0.0f;     // fraction of baseDelay_ (samples derived in process)
  float normFactor_ = 1.0f;   // per-coil-count level normalization
  int lane_ = 0;

  double sampleRate_ = 0.0;
  juce::Random random_;
  Params params_;

  // Rate-scaled delay capacities (audit fix 1), set in prepare().
  int delayCapacity_ = kDelayCapacity;
  int densityCapacity_ = kDensityMaxSamples;
  // The random spring character is drawn ONCE (audit fix 4) so re-preparing
  // (oversample / SR changes) preserves the spring's identity.
  bool coeffsSeeded_ = false;
  // Parameter-smoothing state (audit fix 2): fbGlide_ is the per-sample
  // one-pole glide of feedback_; glidePrimed_ marks that the glide state has
  // been snapped to the setParams targets at least once.
  float fbGlide_ = 0.0f;
  bool glidePrimed_ = false;
  // Coil count as of the last setParams (audit fix 10): coils retired since
  // then get their signal state cleared.
  int prevActiveCoils_ = 2;

  // LF boom resonator (character pass): ONE shared state-variable bandpass at
  // kBoomHz (fixed -- the BX15 beds' hump sits at 125 Hz in every bed; the
  // tank's boom is a transducer property, not a delay-length property) on the
  // mid drive, added into every coil's input pre-loop. Coefficients from
  // prepare(); state zeroed by prepare()/reset().
  float boomLow = 0.0f;
  float boomBand = 0.0f;
  float boomG = 0.0f;
  float boomK = 0.0f;
  float boomScale = 0.0f;  // kBoomAmount / kBoomQ: the BP peak gain = kBoomAmount

  // Level envelope follower (character pass): peak-of-|driveIn| with separate
  // attack/release one-poles (~5 ms / ~75 ms), smoothed so the damping and
  // saturation modulation it drives cannot zipper. Coefficients per block.
  float envMem = 0.0f;

  // The mode law cached from setParams (the Mode enum values); process() reads
  // it once per block -- no per-sample param reads.
  int modeLaw_ = kStandard;

  // Lush tank (kLush) mix state: tankTarget_ from setParams, tankLevel_ the
  // per-sample glide toward it (RackReverb's morph-coef class -- a morph
  // crossfade, not a jump), tankRunning_ so the tank state is cleared once
  // when the glide-out has faded to silence (a later re-entry then starts
  // fresh instead of resurrecting a frozen tail).
  LushTank tank_;
  float tankLevel_ = 0.0f;
  float tankTarget_ = 0.0f;
  bool tankRunning_ = false;

  void randomizeSprings();
  void snapGlideTargets();
};
