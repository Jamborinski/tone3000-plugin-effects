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
 *   -> an allpass dispersion chain (up to kMaxStages stages) -> a one-pole
 *   low-pass (damping) -> a tanh soft-clip. The lines are cross-coupled
 *   (each is driven partly by the previous line's output), which is what
 *   gives a spring its smeared, metallic stereo character.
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
  static constexpr int kNumModes = 2;      // 0 = Standard, 1 = Tape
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
    double modRate = 0.05;    // 0..1 -> 0..100 Hz (quadratic)
    double modDepth = 0.4;    // 0..1 -> fraction of the base delay (0..0.5)
    double width = 0.5;       // 0..1 -> M/S width (0=mono, 0.5=unity, 1=extended)
    int mode = 0;             // 0..kNumModes-1: 0 = Standard, 1 = Tape
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Lane hint (0 = left, 1 = right). In stereo-chain mode each lane is mono
      and this selects the coil L/R assignment so the two lanes stay wide;
      in mono-chain mode the buffer carries both channels and it is inert. */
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
  // -> one-pole damping -> tanh soft-clip.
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
    // offset in [0,1) cycles and a small rate detune (+-4%), both drawn from
    // the same juce::Random stream as the allpass coeffs, so coils do not
    // modulate in lockstep and reseedSprings() stays deterministic.
    float lfoPhaseOffset = 0.0f;
    float rateDetune = 1.0f;
    float dampingMem = 0.0f;
    float hpMem = 0.0f;
    float lastOut = 0.0f;

    // Precomputed per-coil targets (from setParams).
    float targetDelay = 500.0f;
    float targetDepth = 0.0f;
    // Per-sample one-pole glide state toward the targets (audit fix 2);
    // snapped to the targets on the first setParams after prepare().
    float glideDelay = 500.0f;
    float glideDepth = 0.0f;
    float dampingCoeff = 0.6f;  // 1 - effectiveDamping
    float maxSafeDelay = 1.0f;
    int numStages = 32;

    // prepare() bookkeeping (audit fixes 4/11): a re-prepare with unchanged
    // sizes skips the re-alloc so the line contents survive it.
    bool prepared = false;
    double preparedSampleRate = 0.0;
    int preparedMaxDelay = 0;
    int preparedMaxDensity = 0;

    void prepare(double sampleRate, int maxDelay, int maxDensity);
    void reset();
    /** Zero the signal state (delay contents, mems, lastOut) but keep the
        cached coeffs and the seeded LFO phase offset/detune. */
    void clearSignalState();
    inline float process(float in, float feedback, float lfoIncrement,
                         float glideCoef);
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

  void randomizeSprings();
  void snapGlideTargets();
};
