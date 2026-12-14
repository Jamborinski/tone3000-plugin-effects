#pragma once

#include <vector>
#include <cmath>
#include <random>
#include <cstdint>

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

// 4-point Catmull-Rom spline evaluated between x1 and x2 at t (the cubic
// kernel of the Smooth mode; t == 0 evaluates to x1 exactly -- the same
// anchor law as the linear reads).
inline float catmullRom(float x0, float x1, float x2, float x3, float t) {
  const float c0 = x1;
  const float c1 = 0.5f * (x2 - x0);
  const float c2 = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3;
  const float c3 = 0.5f * (x3 - x0) + 1.5f * (x1 - x2);
  return ((c3 * t + c2) * t + c1) * t + c0;
}

// Cubic (4-point Catmull-Rom) resampler -- the Smooth mode's drop-in for
// LinearResampler. Same phase-continuous structure (the phase accumulator
// and the bracket carry-over are mirrored exactly, including the upsample
// starve/hold and phase wrap-back laws), but the linear kernel becomes the
// spline through (x[i-2], x[i-1], x[i], x[i+1]). The leading neighbour at a
// block edge is HELD (a documented per-block edge approximation; every
// carried state crosses blocks, so the read stays phase-continuous).
class CubicResampler {
 public:
  CubicResampler() = default;

  void reset() {
    phase_ = 0.0;
    h2_ = 0.0f;   // x[i-2]
    h1_ = 0.0f;   // x[i-1] (the bracket's older sample)
  }

  // Downsample from a higher rate to a lower rate; returns the samples written.
  int downsample(const float* input, int inputSamples, float* output,
                 int maxOutputSamples, double inputRate, double outputRate) {
    const double ratio = inputRate / outputRate;
    int outCount = 0;
    for (int i = 0; i < inputSamples && outCount < maxOutputSamples; ++i) {
      const float current = input[i];
      const float next = (i + 1 < inputSamples) ? input[i + 1] : current;
      while (phase_ < 1.0 && outCount < maxOutputSamples) {
        const float t = static_cast<float>(phase_);
        output[static_cast<size_t>(outCount++)] =
            catmullRom(h2_, h1_, current, next, t);
        phase_ += ratio;
      }
      phase_ -= 1.0;
      h2_ = h1_;
      h1_ = current;
    }
    return outCount;
  }

  // Upsample from a lower rate to a higher rate; returns the samples written
  // (== outputSamples). Mirrors LinearResampler::upsample's bracket advance
  // (current = input[inIndex] WITHOUT the early increment; the while loop
  // moves h2_/h1_ forward together) plus the two-deep carry at the block end.
  int upsample(const float* input, int inputSamples, float* output,
               int outputSamples, double inputRate, double outputRate) {
    const double ratio = inputRate / outputRate;
    int inIndex = 0;
    for (int i = 0; i < outputSamples; ++i) {
      double p = phase_;
      if (p < 0.0) p = 0.0;
      else if (p > 1.0) p = 1.0;
      const float t = static_cast<float>(p);
      const float current =
          (inIndex < inputSamples) ? input[static_cast<size_t>(inIndex)]
                                   : h1_;
      const float next =
          (inIndex + 1 < inputSamples)
              ? input[static_cast<size_t>(inIndex + 1)]
              : current;
      output[static_cast<size_t>(i)] = catmullRom(h2_, h1_, current, next, t);
      phase_ += ratio;
      while (phase_ >= 1.0 && inIndex < inputSamples) {
        h2_ = h1_;
        h1_ = input[static_cast<size_t>(inIndex++)];
        phase_ -= 1.0;
      }
    }
    if (inIndex > 0 && inIndex <= inputSamples) {
      h1_ = input[static_cast<size_t>(inIndex - 1)];
      if (inIndex >= 2)
        h2_ = input[static_cast<size_t>(inIndex - 2)];
    }
    // Wrap the leftover phase back into [0,1) (the LinearResampler law).
    if (phase_ >= 1.0 || phase_ < 0.0)
      phase_ -= std::floor(phase_);
    return outputSamples;
  }

 private:
  double phase_ = 0.0;
  float h2_ = 0.0f;
  float h1_ = 0.0f;
};

// Zero-order-hold (sample & hold, NO interpolation) resampler -- the Grit
// mode's drop-in for LinearResampler. Identical phase accumulator and bracket
// carry-over (so the timing law matches the linear path sample for sample),
// but every output holds the older bracket sample instead of interpolating:
// the deliberate aliasing that IS the Grit character. The host-rate
// reconstruction LP downstream keeps the output bounded.
class ZohResampler {
 public:
  ZohResampler() = default;

  void reset() {
    phase_ = 0.0;
    lastSample_ = 0.0f;
  }

  int downsample(const float* input, int inputSamples, float* output,
                 int maxOutputSamples, double inputRate, double outputRate) {
    const double ratio = inputRate / outputRate;
    int outCount = 0;
    for (int i = 0; i < inputSamples && outCount < maxOutputSamples; ++i) {
      const float current = input[i];
      while (phase_ < 1.0 && outCount < maxOutputSamples) {
        output[static_cast<size_t>(outCount++)] = lastSample_;  // hold
        phase_ += ratio;
      }
      phase_ -= 1.0;
      lastSample_ = current;
    }
    return outCount;
  }

  int upsample(const float* input, int inputSamples, float* output,
               int outputSamples, double inputRate, double outputRate) {
    const double ratio = inputRate / outputRate;
    int inIndex = 0;
    for (int i = 0; i < outputSamples; ++i) {
      output[static_cast<size_t>(i)] = lastSample_;  // hold
      phase_ += ratio;
      while (phase_ >= 1.0 && inIndex < inputSamples) {
        lastSample_ = input[static_cast<size_t>(inIndex++)];
        phase_ -= 1.0;
      }
    }
    if (inIndex > 0 && inIndex <= inputSamples)
      lastSample_ = input[static_cast<size_t>(inIndex - 1)];
    if (phase_ >= 1.0 || phase_ < 0.0)
      phase_ -= std::floor(phase_);
    return outputSamples;
  }

 private:
  double phase_ = 0.0;
  float lastSample_ = 0.0f;
};

// --- Mode-wave constants (the 2026-12 rack-delay mode wave). ALL
// deterministic: no RNG streams -- the per-mode noise beds use fixed-seed
// xorshift (the StudioDelay bbdNoiseSt_ law) and the Drift walk reads the
// StudioDelay buildOrganicTable deterministic fill (xorshift 0x5EED + 64-wide
// moving average + peak renormalisation). Values borrowed from StudioDelay's
// pinned signature laws are named after their StudioDelay counterparts.
// ---
// Drift (kDrift*): organic-walk floor + 10% crosstalk + the warm-feedback
// pair + the 16-bit quantizer cap.
static constexpr float kDriftWalkFloor = 0.01f;        // baseline breathing depth (independent of modDepth; the knob adds on top)
static constexpr float kDriftCrosstalkAmount = 0.10f;  // the PP-off crosstalk (vs the 1% analog law)
static constexpr double kDriftFbLpHz = 6000.0;         // the ~6 kHz feedback LP ceiling
static constexpr float kDriftFbTanhK = 1.0f;           // unity-slope tanh whisper: tanh(k*x)/k (slope 1 at 0, ceiling 1/k)
static constexpr float kDriftLevelCap = 65536.0f;      // 16-bit cap on the quantizer levels (24-bit never renders fully clean)
// Tape (kTape*): the StudioDelay cases 5/10/18 transport + the mode-12 chrome knee + hiss bed.
static constexpr double kTapeWowHz[3] = {0.05, 0.7, 4.3};          // kSigTapeWowHz: wow + 2 flutter
static constexpr float kTapeWowWeight[3] = {0.57f, 0.29f, 0.14f};  // kSigTapeWowWeight
static constexpr double kTapeWowMs = 0.40;                         // transport depth (the presence pass: deepened from the borrowed kSigTapeWowMs 0.25 -- the wow/flutter motion IS the mode's presence)
static constexpr float kTapeKneePos = 0.85f;                       // chrome knee pos (the presence pass: engaged a touch earlier than the borrowed kSigChromeKneePos 1.0 -- more saturation harmonics)
static constexpr float kTapeKneeNeg = 0.65f;                       // chrome knee neg magnitude (asymmetry kept: the negative side folds first)
static constexpr float kTapeClipCeiling = 1.6f;                    // kSigChromeClipCeiling (shared asymptote)
static constexpr double kTapeHissHz = 2400.0;                      // kSigHissHz (the one-pole bed colour)
static constexpr float kTapeHissAmp = 1.5e-3f;                     // bed amp at Noise=1 (the StudioDelay 1.5e-4 fixed floor, knob-scaled)
static constexpr uint32_t kTapeHissSeed = 0x7A3Du;                 // fixed-seed xorshift (deterministic)
// BBD (kBbd*): the StudioDelay modes 2/3/6 grain + clock + NE570 pump laws.
static constexpr int kBbdClockDiv = 2;                  // 24 kHz internal / 2 = the 12 kHz virtual clock (StudioDelay div-4 at 48k)
static constexpr float kBbdGrainBlend = 0.45f;          // StudioDelay kBBDGrainBlend (the S&H hold mix)
static constexpr float kBBDClockFeedthrough = 1.0e-4f;  // kSigClockFeedthrough (x the Noise knob)
static constexpr double kBBDNoiseAmp = 1.2e-3;          // kSigBBDNoiseAmp (x sqrt(1-fb^2) x the Noise knob)
static constexpr double kBBDNoiseLpHz = 3000.0;         // kSigBBDNoiseLpHz
static constexpr double kBBDDuckFastMs = 10.0;          // kSigBBDDuckFastMs (NE570 pump fast leg)
static constexpr double kBBDDuckSlowMs = 400.0;         // kSigBBDDuckSlowMs (NE570 pump slow leg)
static constexpr uint32_t kBbdNoiseSeed = 0x1B3Du;      // fixed-seed xorshift (deterministic)
static constexpr float kBBDPumpFloor = 0.7f;            // pump duck floor: max -3.1 dB duck (the unfloored law starved the loop: echo2/echo1 0.061 vs Standard 0.568)
static constexpr double kBBDMakeupTauMs = 1500.0;       // loop-makeup tracker tau (mean loop loss -> 0 dB over the program's timescale)
// FET / Opto (kFet*/kOpto*): the StudioDelay mode-4 / shared opto cell laws
// (detector knee, ratio, ballistics, GR LUT shape, makeup).
static constexpr double kFetThreshold = 0.06;      // kSigFetThreshold (the detector knee, linear)
static constexpr double kFetRatio = 12.0;          // kSigFetRatio (the squeeze ceiling 18*(1-1/12) = 16.5 dB)
static constexpr double kFetKneeDb = 18.0;         // kSigFetKneeDb (re-anchored parabolic knee)
static constexpr double kFetFastAtkMs = 0.5;       // kSigFetFastAtkMs
static constexpr double kFetReleaseMs = 120.0;     // kSigFetReleaseMs (the "dialed" release)
static constexpr double kFetSlowAtkMs = 10.0;      // kSigFetSlowAtkMs (slow-pair charge)
static constexpr double kFetLutMax = 32.0;         // kSigFetLutMax
static constexpr int kFetLutSize = 512;            // kSigFetLutSize
static constexpr float kFetMakeupK = 0.6f;         // kSigFetMakeupK (wet-side makeup, out of the loop)
static constexpr double kFetMakeupRelMs = 2000.0;  // kSigFetMakeupRelMs
static constexpr double kOptoLedMs = 1.0;          // kSigOptoLedMs (the 1 ms LED)
static constexpr double kOptoAttackMs = 10.0;      // kSigOptoAttackMs (cell charge)
static constexpr double kOptoReleaseMs = 800.0;    // kSigOptoReleaseMs (cell recovery)
static constexpr double kOptoThreshold = 0.12;     // kSigOptoThreshold (linear cell-level knee)
static constexpr double kOptoDepth = 0.5;          // kSigOptoDepth (the GR curve coefficient)
static constexpr float kOptoMakeupK = 0.6f;        // kSigOptoMakeupK
static constexpr double kOptoMakeupRelMs = 2000.0;  // kSigOptoMakeupRelMs
// Doubler (kDoubler*): the always-on ensemble.
static constexpr float kDoublerDetune = 0.007f;     // the +/-0.7% time offsets (locked to tap 1)
static constexpr float kDoublerVoiceGain = 0.5f;    // the fixed ~-6 dB blend per voice
static constexpr float kDoublerLfoDepth = 0.002f;   // the slow-LFO read depth (fraction of the tap time)
// Grit (kCrunch*): the nastier wave -- the GRIT chain on the write (the
// asymmetric pre-emphasis + the two-stage asymmetric clipper + the wavefold),
// a glue compressor on the feedback, the fixed 7-bit feedback grid and the
// 10-bit quantizer cap. The ZOH aliasing (down AND up) is the mode's existing
// law and stays as-is. Every write stage is memoryless and bounded, and the
// LAST stage is ceiling-limited, so the bounded-at-any-fb property holds by
// construction whatever the fold does to the level.
static constexpr float kCrunchClipPosKnee = 0.35f;     // stage-A positive knee (unity below; lowered from 0.6 so typical dials sit IN the clip region)
static constexpr float kCrunchClipNegKnee = 0.22f;     // stage-A negative knee: folds FIRST -> even-order grit
static constexpr float kCrunchClipCeiling = 1.6f;      // stage-A tanh asymptote
static constexpr float kCrunchClipSoftKnee = 0.35f;    // stage-B symmetric knee (the grit pass deepened it from 0.5 so it GLUES the fold band's top)
static constexpr float kCrunchClipSoftCeiling = 1.15f; // stage-B asymptote -- the final write limit
static constexpr float kCrunchPreAsym = 0.12f;         // grit: asymmetric pre-emphasis (the positive half rides +12% fading with |x|, the negative -12% -> even-order intermod into the clip chain)
static constexpr float kCrunchFoldThresh = 0.55f;      // grit: foldback threshold (unity below -- quiet signal passes untouched)
static constexpr float kCrunchFoldDepth = 0.45f;       // grit: fold band width (slope EXACTLY +-1 -> the fold output is bounded to +-(T) = 0.55 by construction)
static constexpr float kCrunchCompThresh = 0.3f;       // glue-compressor threshold (the feedback envelope knee)
static constexpr float kCrunchCompK = 1.5f;            // soft-knee depth: g = 1/(1 + K*(env/thresh - 1))
static constexpr double kCrunchCompAtkMs = 2.0;        // fast attack (the glue catches transients)
static constexpr double kCrunchCompRelMs = 250.0;      // musical release
static constexpr int kCrunchFbLevels = 128;            // the fixed 7-bit feedback grid (deeper crush per recirculation)
static constexpr float kCrunchLevelCap = 1024.0f;      // 10-bit cap on the main quantizer (even the 24k/48k detents crunch)
// PP (kPp*): the ping-pong bounce crossfade.
static constexpr double kPpGlideMs = 5.0;           // the ~5 ms bounce crossfade
static constexpr float kPpSnapEps = 1e-4f;          // snap home at the endpoints (the OceanReverb law)
static constexpr float kPpQuarterPi = 1.5707963267948966f;  // the equal-power (cos/sin) quadrant
// The Drift organic-walk table (the StudioDelay buildOrganicTable law).
static constexpr int kOrganicTableSize = 1024;

// Stereo circular delay with an 80s rack character: 24 kHz internal line with a
// 10 kHz anti-alias/reconstruction resample, an 80 Hz HPF + 9 kHz LPF, a 1%
// L<->R crosstalk bleed, and 12-bit quantization with TPDF dither (classic rack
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
                     int delayMs2 = 513, int delayMs3 = 743,
                     bool pingPong = false, bool monoLaw = false);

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

  // Select the mode wave (RackDelay::Mode, 0..8). Mode 0 (Standard) is the
  // original path: every mode block below is HARD-SKIPPED when its flag is
  // false, so M0 renders bit-identically (the golden digest pins this).
  // Switching modes resets the per-mode state (the resampler pair, the
  // envelopes, the LFO phases); switching back to the same mode is a no-op.
  void setMode(int mode);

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

  // --- Mode wave state. The flags below gate every mode block with a hard
  // skip: with all flags false (M0) the code path is the original one.
  int modeSet_ = 0;  // the last setMode() value (0..8)
  bool smoothOn_ = false;   // cubic (4-point Catmull-Rom) resamplers
  bool driftOn_ = false;    // organic walk + cascade + warm fb + 10% XT + level cap
  bool tapeOn_ = false;     // chrome-knee fb + 3-LFO wow + hiss bed
  bool bbdOn_ = false;      // grain hold + clock tick + chip noise + NE570 pump
  bool doublerOn_ = false;  // the tap-1-locked ensemble
  bool fetOn_ = false;      // FET cell on the feedback + wet-side makeup
  bool optoOn_ = false;     // opto cell on the feedback + wet-side makeup
  bool crunchOn_ = false;   // ZOH resamplers + quantized feedback write

  // Smooth: cubic resampler pair (phase-continuous like the linear pair).
  CubicResampler cubicDownL_, cubicDownR_, cubicUpL_, cubicUpR_;
  // Grit: zero-order-hold resampler pair (same accumulator, no interp).
  ZohResampler zohDownL_, zohDownR_, zohUpL_, zohUpR_;
  // Grit glue compressor (feedback path): the |y| envelope + ballistics.
  float crunchEnv_[2] = {0.0f, 0.0f};
  float crunchAtkA_ = 0.0f, crunchRelA_ = 0.0f;  // (armModeFilters)

  // Drift: the organic-walk table (built once in prepare(); the StudioDelay
  // buildOrganicTable law) + the walk phase + the two-pole cascade character
  // filters (same corners as the one-poles, steeper) + the feedback LP.
  std::vector<float> organicTable_;
  float driftPhase_ = 0.0f;
  OnePoleFilter driftHp1L_, driftHp2L_, driftHp1R_, driftHp2R_;
  OnePoleFilter driftLp1L_, driftLp2L_, driftLp1R_, driftLp2R_;
  OnePoleFilter driftFbLpL_, driftFbLpR_;

  // Tape: 3-LFO transport phases/increments/depth + the hiss bed (fixed-seed
  // xorshift + one-pole, out of the feedback loop).
  float tapeWowPhase_[3] = {0.0f, 0.0f, 0.0f};
  float tapeWowInc_[3] = {0.0f, 0.0f, 0.0f};
  float tapeWowSamp_ = 0.0f;
  uint32_t tapeHissSt_ = kTapeHissSeed;
  OnePoleFilter tapeHissLpL_, tapeHissLpR_;

  // BBD: grain hold + clock counter, chip-noise bed, NE570 pump envelopes.
  int bbdCnt_ = 0;
  float bbdHoldL_ = 0.0f, bbdHoldR_ = 0.0f;
  uint32_t bbdNoiseSt_ = kBbdNoiseSeed;
  OnePoleFilter bbdNoiseLpL_, bbdNoiseLpR_;
  float bbdPumpFast_[2] = {0.0f, 0.0f};
  float bbdPumpSlow_[2] = {0.0f, 0.0f};
  float bbdFastA_ = 0.0f, bbdSlowA_ = 0.0f;  // pump ballistics (armModeFilters)
  float bbdNoiseAmpS_ = 0.0f;  // amp x sqrt(1-fb^2) x noise_ (setCharacter)
  float bbdMkEnv_[2] = {1.0f, 1.0f};  // slow tracker of the floored pump gain (the loop makeup)
  float bbdMkA_ = 0.0f;               // makeup ballistics (armModeFilters)

  // Doubler: the ensemble LFO phase (an internal clock: advances at modRate_,
  // NOT scaled by modDepth -- the ensemble moves at knob 0).
  float ensPhase_ = 0.0f;

  // FET / Opto: detector + makeup envelopes ([0]=L, [1]=R), the GR LUTs and
  // the rate-dependent ballistics (armModeFilters / prepare).
  float fetFast_[2] = {0.0f, 0.0f};
  float fetSlow_[2] = {0.0f, 0.0f};
  float fetMk_[2] = {0.0f, 0.0f};
  float fetGrPrev_[2] = {0.0f, 0.0f};
  float fetFastAtkA_ = 0.0f, fetFastRelA_ = 0.0f, fetSlowAtkA_ = 0.0f;
  float fetSlowRelA_ = 0.0f, fetMkRelA_ = 0.0f, fetInvThr_ = 0.0f;
  std::vector<float> fetGrFastLut_, fetGrSlowLut_;
  float optoLed_[2] = {0.0f, 0.0f};
  float optoCell_[2] = {0.0f, 0.0f};
  float optoMk_[2] = {0.0f, 0.0f};
  float optoLedA_ = 0.0f, optoAtkA_ = 0.0f, optoRelA_ = 0.0f;
  float optoMkRelA_ = 0.0f, optoInvThr_ = 0.0f;

  // PP: the flip period (longest active tap, recomputed per block), the
  // per-sample counter, the crossfade gain + its glide coefficient.
  int ppPeriod_ = 1;
  int ppCnt_ = 0;
  // Phase-seed latch (processStereo): the first PP block seeds ppCnt_ to
  // HALF the period so the flips land BETWEEN echo arrivals instead of on
  // them (the TapeEcho attack-parity law). resetModeState()/PP-off re-arm.
  bool ppArmed_ = false;
  float ppFlipTarget_ = 0.0f;
  float ppFlipGain_ = 0.0f;
  float ppGlideCoef_ = 0.0f;
  // The MONO PP law's alternating feedback sign (+/-1, glided across
  // ~kPpGlideMs on every period flip -- processInternalSample's monoFlip
  // block; the user decision m00106). It shares the counter/period with the
  // stereo law but never runs alongside it (the two law flags are mutually
  // exclusive per call), so the states cannot interfere.
  float ppMonoSign_ = 1.0f;
  float ppMonoSignTarget_ = 1.0f;

  // The character corners stored by setCharacter (the Drift cascade re-arms
  // at the SAME corners, two poles deep).
  double lastHpHz_ = kHighPassFreq;
  double lastLpHz_ = kLowPassFreq;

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
  // The Smooth mode's cubic tap read: the same linear law's (x1=buf[a],
  // x2=buf[a-1]) bracket extended to the 4-point stencil
  // (buf[a+1], buf[a], buf[a-1], buf[a-2]), all wrap-modulo; frac == 0 still
  // returns buf[a] exactly (the anchor law).
  float readTapCubic(const std::vector<float>& buf, int writePos,
                     float delaySamples) const;
  // Re-arm every rate-dependent mode coefficient (called from setCharacter
  // and setMode; the internal rate may have changed under either).
  void armModeFilters();
  // Zero all per-mode state + reset the cubic/ZOH resampler pairs + reseed
  // the fixed-seed noise generators (called on a mode CHANGE and from reset).
  void resetModeState();
  // Build the deterministic Drift walk table + the FET GR LUTs (idempotent;
  // called from the constructor and prepare()).
  void buildModeTables();
  // The organic walk at phase [0,1) (linear interp in the 1024-entry table).
  float driftWalkAt(float phase) const;
  // The asymmetric tape chrome knee: unity below the knee, a soft tanh
  // ceiling beyond it (kTapeKneePos / kTapeKneeNeg / kTapeClipCeiling).
  static float chromeKnee(float x);
  // The Grit feedback quantizer: a FIXED 7-bit mid-rise grid (no dither) --
  // the mode's signature crush, deeper than the main quantizer at any detent.
  float quantFbCrunch(float x) const;
  // The Grit pre-line clipper STAGE A: asymmetric hard knees (pos 0.35 /
  // neg 0.22) with a tanh ceiling -- unity below the knee, slope <= 1
  // everywhere.
  static float crunchClip(float x);
  // The Grit clipper STAGE B (the last write stage): the softer, rounder
  // symmetric knee -- in the grit chain it sits AFTER the fold and glues the
  // fold band's top. Same slope <= 1 law.
  static float crunchClipSoft(float x);
  // The Grit grit stages 0 and 2 (both memoryless, both bounded): the
  // asymmetric pre-emphasis feeding the clip chain, and the wavefold that
  // reflects the clipped signal back into its band.
  static float crunchPre(float x);
  static float crunchFold(float x);
  // The Grit glue-compressor cell on the feedback sample (ch: 0=L, 1=R):
  // fast-attack envelope, soft-knee gain <= 1 (no makeup boost -- the loop
  // bound holds).
  float crunchComp(float y, int ch);
  // The FET / Opto / BBD-pump per-sample cells (ch: 0=L, 1=R). Each returns
  // the (possibly compressed) feedback sample; the wet-side makeup for
  // FET/Opto rides fetMk_ / optoMk_ and is applied AFTER the lastOut capture.
  float fetCell(float y, int ch);
  float optoCell(float y, int ch);
  float bbdPump(float y, int ch);
  // Fixed-seed xorshift32 (the StudioDelay law; 0 input never happens --
  // the seeds are nonzero and the state space excludes 0 for these laws).
  static uint32_t xorshift32(uint32_t& s);
  void processInternalSample(float inputL, float inputR, float& outputL,
                             float& outputR, int delaySamples,
                             int delaySamples2, int delaySamples3,
                             bool ppActive, bool monoFlip);
};

}  // namespace rackdelay
