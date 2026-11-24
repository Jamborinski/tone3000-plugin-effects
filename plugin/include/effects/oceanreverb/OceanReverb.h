#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>

/**
 * OceanReverb: a ChainBlockType::EFFECT block (EffectKind::OceanReverb).
 *
 * A wide Feedback Delay Network (FDN) reverb, cloned from the open-source
 * "Aquaton" FDN reverb (aquanode-plugins). The architecture:
 *
 *   1. Input diffusion  – a variable-tap allpass chain per channel (pre-smears
 *                         the input before it hits the FDN).
 *   2. FDN core         – up to kNumLines delay lines mixed through a signed,
 *                         normalised Hadamard diffusion matrix.
 *   3. Per-line DSP     – an LFO-modulated delay line, an allpass "tank"
 *                         diffusion chain, a two-pole LP + one-pole HP feedback
 *                         filter, and a tanh soft-clip that stabilises the loop
 *                         when the (compensated) feedback is driven above unity.
 *   4. Stereo output    – bloom-weighted panning across even/odd line pairs.
 *
 * Like the other model-less effects, process() replaces the dry in the buffer
 * with the WET reverb sum; the block's surrounding input-gain / EQ / Mix /
 * Out-Gain machinery blends wet against the dry copy it already made. "Wet
 * Only" is the block's Mix at 100%.
 *
 * Zero latency: every stage is causal (the modulated delay reads a previously
 * written sample; the allpass tank is a feedforward direct form; the one-poles
 * are first-order recursive). No look-ahead, no oversampling.
 *
 * Threading, like SpringReverb/Chorus: prepare() sizes the delay lines and the
 * Hadamard matrix; setParams() on the message thread (under chainMutex)
 * precomputes the per-block targets; process() on the audio thread advances
 * per-sample SmoothedValues toward those targets with zero allocation.
 *
 * All Params are stored 0..1 (the UI scale is fraction01); the human-facing
 * units (delay scale, Hz, sample depths) are derived inside setParams() so the
 * stored value never escapes the 0..1 clamp (the round-trip gate in
 * test/src/effect_ui_scale_tests.cpp).
 */
class OceanReverb {
 public:
  // --- Engine limits ---
  static constexpr int kNumLines = 32;      // FDN delay lines
  static constexpr int kMaxApTank = 64;     // allpass tank stages per line (cap)
  static constexpr int kMaxInputAp = 16;    // input-diffusion taps per channel (cap)
  // The modulated delay lines are sized a little past the largest base delay so
  // the LFO depth can push the read tap safely; base delays top out near 8000
  // samples and `size` scales them up to ~4x.
  static constexpr int kMaxDelaySamples = 40000;
  // Max stored param (0..1) so a value never escapes the clamp.
  static constexpr double kMinParam = 0.0;
  static constexpr double kMaxParam = 1.0;

  // --- Pinned internal engine constants (not user-facing; drive the FDN's
  //     density and character without exposing 12 more knobs). ---
  static constexpr int kFdnOrder = 16;      // active FDN lines (1..kNumLines)
  static constexpr int kTankStages = 8;     // per-line allpass tank stages
  static constexpr int kTapAmount = 8;      // input-diffusion taps per channel
  static constexpr double kMaxSizeScale = 4.0;  // `size` 0..1 -> base-delay scale 0.1..4

  struct Params {
    double size = 0.5;        // 0..1 -> FDN base-delay scale (0.1..4x)
    double feedback = 0.58;   // 0..1 -> feedback (tail length); 0.58 ~= the 0.7/1.2 reference
    double damping = 0.3;     // 0..1 -> high-freq loss (0 bright .. 1 dark)
    double loCut = 0.1;       // 0..1 -> low-freq cut (0 = no cut .. 1 = ~2 kHz)
    double preDiffuse = 0.65; // 0..1 -> input diffusion density
    double tankDiffuse = 0.53;// 0..1 -> per-line tank diffusion density
    double modRate = 0.48;    // 0..1 -> mod rate (log, ~0.01..8 Hz)
    double modDepth = 0.08;   // 0..1 -> mod depth (0..50 samples)
    double spread = 0.3;      // 0..1 -> stereo spread / width
    double bloom = 0.0;       // 0..1 -> bloom panning amount
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Lane hint (0 = left, 1 = right). In stereo-chain mode each lane is mono
      and this nudges the FDN's stereo image so the two lanes stay wide; in
      mono-chain mode the buffer carries both channels and it is inert. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }

  const Params& params() const { return params_; }

  // Public for tests: a few derived per-block constants.
  double derivedSizeScale() const { return mSize; }
  double derivedFeedback() const { return mCompFb; }

 private:
  // One allpass (transposed direct form II).
  struct Allpass {
    float mem = 0.0f;
    inline float process(float in, float a) noexcept {
      const float out = -a * in + mem;
      mem = in + a * out;
      return out;
    }
    void reset() noexcept { mem = 0.0f; }
  };

  // One one-pole low/high-pass (first-order recursive).
  struct OnePole {
    float z1 = 0.0f;
    inline float processLP(float in, float a) noexcept { z1 += a * (in - z1); return z1; }
    inline float processHP(float in, float a) noexcept { z1 += a * (in - z1); return in - z1; }
    void reset() noexcept { z1 = 0.0f; }
  };

  // One FDN line: LFO-modulated delay -> allpass tank -> two-pole LP + HP ->
  // tanh soft-clip (stabilises the loop above unity feedback).
  struct FDNLine {
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear> delay;
    std::array<Allpass, kMaxApTank> tankAP;
    OnePole lpFilter;
    OnePole lpFilter2;
    OnePole hpFilter;

    float lfoPhase = 0.0f;
    float lastOut = 0.0f;
    float baseDelay = 0.0f;
    float maxSafeDly = 0.0f;

    void prepare(double sampleRate, int maxDelaySamples) {
      juce::dsp::ProcessSpec spec;
      spec.sampleRate = sampleRate;
      spec.maximumBlockSize = 1024;
      spec.numChannels = 1;
      delay.setMaximumDelayInSamples(maxDelaySamples);
      delay.prepare(spec);
      maxSafeDly = static_cast<float>(maxDelaySamples - 64);
      reset();
    }

    void reset() {
      delay.reset();
      for (auto& ap : tankAP) ap.reset();
      lpFilter.reset(); lpFilter2.reset(); hpFilter.reset();
      lfoPhase = lastOut = baseDelay = 0.0f;
    }

    float process(float in,
                  float lpCoeff, float hpCoeff,
                  float lfoRate, float lfoDepth,
                  float tankDiffCoeff, int tankDiffStages,
                  double sr) noexcept {
      lfoPhase += static_cast<float>(lfoRate / sr);
      lfoPhase -= std::floor(lfoPhase);
      const float lfo =
          juce::dsp::FastMathApproximations::sin(lfoPhase * juce::MathConstants<float>::twoPi);

      const float modDly =
          juce::jlimit(1.0f, maxSafeDly, baseDelay + lfo * lfoDepth);
      delay.pushSample(0, in);
      float out = delay.popSample(0, modDly);

      const int stages = juce::jmin(tankDiffStages, kMaxApTank);
      for (int i = 0; i < stages; ++i)
        out = tankAP[static_cast<size_t>(i)].process(out, tankDiffCoeff);

      out = lpFilter.processLP(out, lpCoeff);
      out = lpFilter2.processLP(out, lpCoeff);
      out = hpFilter.processHP(out, hpCoeff);

      out = std::tanh(out * 0.9f) * 1.111f;
      lastOut = out;
      return out;
    }
  };

  // Per-line base delays (odd-ish, near-prime) so the FDN's comb modes do not
  // align; the first kNumLines of the reference table.
  static constexpr std::array<int, kNumLines> baseDelays() {
    return std::array<int, kNumLines>{
        1013, 1103, 1201, 1303, 1409, 1511, 1619, 1733,
        1861, 2003, 2153, 2311, 2477, 2657, 2851, 3061,
        3271, 3499, 3739, 4001, 4273, 4567, 4877, 5209,
        5563, 5939, 6343, 6779, 7237, 7481, 7727, 7963};
  }
  // Per-line LFO rate offsets (slightly detuned sines -> non-repeating motion).
  static constexpr std::array<float, kNumLines> lfoOffsets() {
    return std::array<float, kNumLines>{
        1.00f, 1.03f, 0.97f, 1.07f, 0.93f, 1.11f, 0.89f, 1.15f,
        1.04f, 0.96f, 1.08f, 0.92f, 1.12f, 0.88f, 1.06f, 0.94f,
        1.02f, 0.98f, 1.10f, 0.90f, 1.14f, 0.86f, 1.05f, 0.95f,
        1.01f, 0.99f, 1.09f, 0.91f, 1.13f, 0.87f, 1.07f, 0.93f};
  }

  std::array<FDNLine, kNumLines> fdnLines;
  std::array<Allpass, kMaxInputAp> inputDiffL;
  std::array<Allpass, kMaxInputAp> inputDiffR;
  // Normalised signed Hadamard diffusion matrix (built in prepare).
  std::array<float, kNumLines * kNumLines> mixMatrix;

  // Per-parameter targets, computed in setParams() (message thread) and read
  // by process() (audio thread); a benign torn read on a target is harmless
  // because the smoothers converge on the next sample.
  float mSize = 0.0f;        // base-delay scale (0.1..4)
  float mCompFb = 0.0f;      // compensated feedback (may exceed 1; tanh bounds it)
  float mWetNorm = 0.0f;     // output level normalisation
  float mLpCoeff = 0.0f;     // one-pole LP coeff (1 - exp(-2pi f/sr))
  float mHpCoeff = 0.0f;     // one-pole HP coeff
  float mPreDiff = 0.0f;     // input-diffusion allpass coeff
  float mTankDiff = 0.0f;    // per-line tank allpass coeff
  float mModRate = 0.0f;     // Hz
  float mModDepth = 0.0f;    // samples
  float mSpread = 0.0f;      // 0..1
  float mBloom = 0.0f;       // 0..1

  // Per-sample smoothers (advanced on the audio thread in process only).
  static constexpr float kSmoothTimeSec = 0.020f;
  juce::SmoothedValue<float> smSize;
  juce::SmoothedValue<float> smCompFb;
  juce::SmoothedValue<float> smWetNorm;
  juce::SmoothedValue<float> smLpCoeff;
  juce::SmoothedValue<float> smHpCoeff;
  juce::SmoothedValue<float> smPreDiff;
  juce::SmoothedValue<float> smTankDiff;
  juce::SmoothedValue<float> smModRate;
  juce::SmoothedValue<float> smModDepth;
  juce::SmoothedValue<float> smSpread;
  juce::SmoothedValue<float> mBloomSm;  // named member (juce::SmoothedValue) — kept distinct from the mBloom target

  double sampleRate_ = 0.0;
  int lane_ = 0;
  Params params_;

  void buildMatrix();
};
