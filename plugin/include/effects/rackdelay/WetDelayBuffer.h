#pragma once

#include <vector>
#include <cmath>
#include <random>

namespace rackdelay {

// One-pole (6 dB/oct) filter -- the 1st-order LPF/HPF used for anti-alias,
// reconstruction and the 80 Hz / 9 kHz character shaping.
class OnePoleFilter {
 public:
  enum class Type { LowPass, HighPass };

  OnePoleFilter() = default;

  // Arms the filter for a cutoff at the given rate: coefficient = exp(-2*pi*fc/fs).
  void setCoefficients(double sampleRate, double cutoffHz, Type filterType) {
    type_ = filterType;
    const double omega = 2.0 * 3.14159265358979323846 * cutoffHz / sampleRate;
    coefficient_ = static_cast<float>(std::exp(-omega));
  }

  // Process a single sample.
  float process(float input) {
    float output;
    if (type_ == Type::LowPass)
      output = (1.0f - coefficient_) * input + coefficient_ * mem_;  // y = (1-a)x + a*y[n-1]
    else
      output = coefficient_ * (mem_ + input - x1_);                 // y = a*(y[n-1] + x - x[n-1])
    mem_ = output;
    x1_ = input;
    return output;
  }

  void reset() {
    mem_ = 0.0f;
    x1_ = 0.0f;
  }

 private:
  float mem_ = 0.0f;       // previous output y[n-1]
  float x1_ = 0.0f;        // previous input x[n-1] (high-pass path)
  float coefficient_ = 0.0f;
  Type type_ = Type::LowPass;
};

// Simple linear-interpolation resampler (phase-continuous across blocks).
class LinearResampler {
 public:
  LinearResampler() = default;

  void reset() {
    phase_ = 0.0;
    lastSample_ = 0.0f;
  }

  // Downsample from a higher rate to a lower rate; returns the samples written.
  int downsample(const float* input, int inputSamples, float* output,
                 int maxOutputSamples, double inputRate, double outputRate) {
    const double ratio = inputRate / outputRate;
    int outCount = 0;
    for (int i = 0; i < inputSamples && outCount < maxOutputSamples; ++i) {
      const float current = input[i];
      while (phase_ < 1.0 && outCount < maxOutputSamples) {
        const float t = static_cast<float>(phase_);
        output[outCount++] = lastSample_ + t * (current - lastSample_);
        phase_ += ratio;
      }
      phase_ -= 1.0;
      lastSample_ = current;
    }
    return outCount;
  }

  // Upsample from a lower rate to a higher rate; returns the samples written.
  int upsample(const float* input, int inputSamples, float* output,
               int outputSamples, double inputRate, double outputRate) {
    const double ratio = inputRate / outputRate;
    int inIndex = 0;
    for (int i = 0; i < outputSamples; ++i) {
      // Clamp the interpolation coefficient to [0,1]: when a block starves the
      // loop below leaves phase_ >= 1 and an unclamped t would extrapolate past
      // the input; clamped it degrades to sample-and-hold (below the 12-bit floor).
      double p = phase_;
      if (p < 0.0) p = 0.0;
      else if (p > 1.0) p = 1.0;
      const float t = static_cast<float>(p);
      const float current = (inIndex < inputSamples) ? input[inIndex] : lastSample_;
      output[i] = lastSample_ + t * (current - lastSample_);
      phase_ += ratio;
      while (phase_ >= 1.0 && inIndex < inputSamples) {
        lastSample_ = input[inIndex++];
        phase_ -= 1.0;
      }
    }
    if (inIndex > 0 && inIndex <= inputSamples)
      lastSample_ = input[inIndex - 1];
    // Wrap the leftover phase back into [0,1): without this the per-block
    // shortfall accumulates and the overshoot grows the longer the plugin runs.
    if (phase_ >= 1.0 || phase_ < 0.0)
      phase_ -= std::floor(phase_);
    return outputSamples;
  }

 private:
  double phase_ = 0.0;
  float lastSample_ = 0.0f;
};

// Stereo circular delay with an 80s rack character: 24 kHz internal line with a
// 10 kHz anti-alias/reconstruction resample, an 80 Hz HPF + 9 kHz LPF, a 1%
// L<->R crosstalk bleed, and 12-bit quantization with TPDF dither (the classic rack delay-
// style 2x companding). Optional feedback loop: fbGain 0..0.95 folds the
// post-filter/post-quant repeats back into the line (0 = single repeat).
class WetDelayBuffer {
 public:
  // Default: dither seeded from the hardware (the production path).
  WetDelayBuffer();
  // Seeded: deterministic dither (tests pin the level2 = 0 bit-identity by
  // running two identically-seeded instances and asserting == output).
  explicit WetDelayBuffer(std::mt19937::result_type seed);
  ~WetDelayBuffer();

  // Prepare (re-runnable on every sample-rate change): sizes the line to the
  // WORST-CASE internal rate (48 kHz, the rate48 mode) so a 24k<->48k switch
  // never re-allocates, and re-arms the host-rate resampling ratios +
  // anti-alias filters for the CURRENT internalRate_ (24 kHz by default).
  void prepare(double sampleRate, int maxDelayMs = 3000);

  // Switch the internal line rate between 24 kHz and 48 kHz (the rate48
  // button). Re-arms the anti-alias / reconstruction filters at the new rate's
  // cutoff (24k keeps the 10 kHz, 48k uses ~19 kHz) and CLEARS the line: the
  // stored samples are in different time units, so a clean reset on the switch
  // is the contract (like a sample-rate change).
  void setInternalRate(double rate);

  // Re-arm the tunable character from RackDelay::setParams: the HP/LP cutoffs
  // (internal 24 kHz rate), the quantizer bit depth (bitIndex 0/1/2/3 ->
  // 8/12/16/24), the input drive gain (applied before the anti-alias stage),
  // the feedback gain (repeats folded back through the filtered/quant line),
  // and the noise blend (0..1, 0 = OFF, generates nothing -- the gate in
  // processInternalSample; 1 = pure TPDF dither).
  // All per-sample DSP just reads the members this sets; no allocation here.
  // tap2Gain is the second tap's level (0..1, 0 = the tap is silent and the
  // read collapses to the single-tap original bit-identically). tap1Gain is
  // the first tap's level (0..1, the level1 param; 1.0 = the default single-
  // tap read, 0.0 = the whole output is silenced); 1.0f * r1 == r1 is exact in
  // IEEE-754, so the default path stays bit-identical to the pre-gate read.
  void setCharacter(double hpHz, double lpHz, int bitIndex, double driveGain,
                    double feedbackGain, double tap2Gain = 0.0,
                    double tap1Gain = 1.0, double noise = 0.0,
                    double tap3Gain = 0.0);

  // Process a block of stereo samples at the given delay time (ms). The
  // anti-alias scratch is preallocated in prepare(); the defensive grow below
  // only fires for a block larger than the prepared cap, so the steady state is
  // allocation-free.
  // delayMs2 is the second tap's time; the second tap's LEVEL rides the
  // tap2Gain_ member set by setCharacter. delayMs2 is inert (the read
  // collapses) when tap2Gain_ == 0.
  void processStereo(const float* leftIn, float* leftOut, const float* rightIn,
                     float* rightOut, int numSamples, int delayMs,
                     int delayMs2 = 513, int delayMs3 = 743);

  // Triangle-LFO modulation of the taps' read delay (the SDE-style wobble).
  // rateHz is the LFO frequency; depth is 0..1 (0 = OFF). depth is scaled to
  // +/-10% of the tap time (depthScaled = depth * 0.10). The scaled depth
  // GLIDES to its target on a 30 ms one-pole at the internal rate: a depth
  // drag moves the target in parameter-stream steps, and an unglided step
  // shifts the wobbled read offset by (delay x step) samples at once -- a
  // read-point jump, i.e. a click. At depth = 0 (steady) the LFO term
  // contributes EXACTLY nothing (the plain int delay read), so the default
  // path stays bit-identical.
  void setModulation(double rateHz, double depth);

  void reset();

 private:
  // Internal line rate: 24 kHz (the authentic 80s rack rate) by default, 48
  // kHz when the rate48 button is on (a runtime member set by setInternalRate).
  static constexpr double kDefaultInternalRate = 24000.0;
  static constexpr double kFastInternalRate = 48000.0;
  // The line is ALWAYS sized for the fast (48 kHz) rate's worst case so a
  // 24k<->48k switch never reallocates the buffers.
  static constexpr double kMaxInternalRate = 48000.0;
  // Character filters (internal rate): 80 Hz low-cut, 9 kHz warm rolloff.
  static constexpr double kHighPassFreq = 80.0;
  static constexpr double kLowPassFreq = 9000.0;
  // Anti-alias / reconstruction cutoff per internal rate: 24k keeps the 10 kHz
  // before its 12 kHz nyquist; 48k uses ~19 kHz before its 24 kHz nyquist (a
  // wider band so the 48k mode preserves more high end).
  static constexpr double kAntiAliasFreq24 = 10000.0;
  static constexpr double kAntiAliasFreq48 = 19000.0;
  // 1% (-40 dB) analog L<->R bleed.
  static constexpr float kCrosstalkAmount = 0.01f;

  // Tunable character (set via setCharacter; read in the per-sample path).
  float driveGain_ = 1.0f;   // input gain applied before the anti-alias stage
  float fbGain_ = 0.0f;      // feedback gain (0 = single repeat, no feedback)
  float tap2Gain_ = 0.0f;    // second tap level (0 = tap silent / single-tap)
  float tap3Gain_ = 0.0f;    // third tap level (0 = tap silent; T3 OFF by default)
  float tap1Gain_ = 1.0f;    // first tap enable gate (0 = output silenced)
  int quantLevels_ = 4096;   // 256 / 4096 / 65536 / 16777216 (8/12/16/24-bit)
  // Noise: the TPDF-vs-shaped-dither blend (0 = OFF, generates NOTHING --
  // the gate in processInternalSample zeroes the term; 1 = pure TPDF dither,
  // bit-identical to the pre-noise path). The shaped partner is
  // white - lp(white) with the per-channel one-pole states lpL_ / lpR_ below
  // (reset() clears them).
  float noise_ = 0.0f;
  float lpL_ = 0.0f;         // shaped-dither one-pole state, left channel
  float lpR_ = 0.0f;         // shaped-dither one-pole state, right channel
  // Post-HP/LP/post-quant output of the PREVIOUS 24 kHz sample, per channel:
  // the feedback source. Cleared by reset().
  float lastOutL_ = 0.0f;
  float lastOutR_ = 0.0f;

  // Main circular delay line at the internal rate.
  std::vector<float> bufferL_;
  std::vector<float> bufferR_;
  int writePos_ = 0;
  int maxSamples_ = 0;
  double hostSampleRate_ = 44100.0;
  // The CURRENT internal line rate (kDefaultInternalRate / kFastInternalRate);
  // a runtime member set by setInternalRate (the rate48 button). All the
  // resample ratios, ms->sample math and character-filter coefficients read
  // this, so the 24k path is bit-identical to the old 24000.0 constant.
  double internalRate_ = kDefaultInternalRate;

  // Triangle-LFO modulation state (see setModulation). lfoPhase_ advances
  // rateHz/internalRate_ per internal sample; modDepthTarget_ is depth*0.10
  // and modDepthScaled_ glides toward it (30 ms one-pole, kModDepthGlideMs)
  // so a depth drag never steps the read offset (0 = the modulation term is
  // skipped and the plain int delay read is used, keeping the default
  // bit-identical).
  static constexpr float kModDepthGlideMs = 30.0f;
  float lfoPhase_ = 0.0f;
  float modRate_ = 0.0f;
  float modDepthScaled_ = 0.0f;
  float modDepthTarget_ = 0.0f;
  float modGlideCoef_ = 0.0f;

  // Down/upsample resamplers (phase-continuous across blocks).
  LinearResampler downsamplerL_;
  LinearResampler downsamplerR_;
  LinearResampler upsamplerL_;
  LinearResampler upsamplerR_;

  // Resample scratch (internal rate) + host-rate anti-alias scratch. All
  // preallocated in prepare() so processStereo never touches the heap.
  std::vector<float> tempDownL_;
  std::vector<float> tempDownR_;
  std::vector<float> tempDelayedL_;
  std::vector<float> tempDelayedR_;
  std::vector<float> filteredInL_;
  std::vector<float> filteredInR_;

  // 10 kHz anti-alias (before down) + reconstruction (after up) at host rate.
  OnePoleFilter antiAliasL_;
  OnePoleFilter antiAliasR_;
  OnePoleFilter reconstructL_;
  OnePoleFilter reconstructR_;
  // 80 Hz HPF + 9 kHz LPF at the internal rate (the rack's tonal character).
  OnePoleFilter highPassL_;
  OnePoleFilter highPassR_;
  OnePoleFilter lowPassL_;
  OnePoleFilter lowPassR_;

  // Dither source: TPDF = two summed uniforms per channel per sample.
  std::mt19937 rng_;
  std::uniform_real_distribution<float> ditherDist_;

  int msToSamples(int ms) const;
  double antiAliasCutoff() const;
  // Fractional ring read for one tap: linear interpolation between the two
  // bracketing samples (the StudioDelay::readAt law). frac == 0 returns
  // buf[a] exactly, so the depth-0 (unmodulated) path is bit-identical to
  // the old integer lround read. delaySamples is in internal-rate samples
  // and must be clamped to [1, maxSamples_-1] by the caller (processStereo
  // clamps the base; the wobble clamp in processInternalSample covers the
  // modulated offsets).
  float readTap(const std::vector<float>& buf, int writePos, float delaySamples) const;
  void processInternalSample(float inputL, float inputR, float& outputL,
                             float& outputR, int delaySamples,
                             int delaySamples2, int delaySamples3);
};

}  // namespace rackdelay
