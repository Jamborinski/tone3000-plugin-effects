// DSP derived from yonie/wetdelay (MIT).

#include "WetDelayBuffer.h"

#include <algorithm>

namespace rackdelay {

WetDelayBuffer::WetDelayBuffer()
    : WetDelayBuffer(std::random_device{}()) {}

WetDelayBuffer::WetDelayBuffer(std::mt19937::result_type seed)
    : rng_(seed), ditherDist_(-1.0f, 1.0f) {}

WetDelayBuffer::~WetDelayBuffer() = default;

void WetDelayBuffer::prepare(double sampleRate, int maxDelayMs) {
  hostSampleRate_ = sampleRate;

  // Main delay line is sized for the FAST (48 kHz) internal rate's worst case
  // so a 24k<->48k switch never reallocates; the resample ratios + ms->sample
  // math use the CURRENT internalRate_ (24 kHz by default).
  maxSamples_ = static_cast<int>(maxDelayMs * kMaxInternalRate / 1000.0);
  bufferL_.assign(maxSamples_, 0.0f);
  bufferR_.assign(maxSamples_, 0.0f);
  writePos_ = 0;

  // Resample scratch sized for a 4096-host-sample block at the FAST rate.
  const int maxInternalBlock =
      static_cast<int>(4096 * kMaxInternalRate / sampleRate) + 16;
  tempDownL_.assign(maxInternalBlock, 0.0f);
  tempDownR_.assign(maxInternalBlock, 0.0f);
  tempDelayedL_.assign(maxInternalBlock, 0.0f);
  tempDelayedR_.assign(maxInternalBlock, 0.0f);

  // Anti-alias scratch to a generous host-block cap so the audio path never
  // grows it (the resample math above already assumes <= 4096 host samples).
  filteredInL_.assign(8196, 0.0f);
  filteredInR_.assign(8196, 0.0f);

  // Anti-alias (before down) + reconstruction (after up) at host rate, for
  // the CURRENT internal rate (10 kHz at 24 kHz -- the bit-identical default).
  const double aaHz = antiAliasCutoff();
  antiAliasL_.setCoefficients(sampleRate, aaHz, OnePoleFilter::Type::LowPass);
  antiAliasR_.setCoefficients(sampleRate, aaHz, OnePoleFilter::Type::LowPass);
  reconstructL_.setCoefficients(sampleRate, aaHz, OnePoleFilter::Type::LowPass);
  reconstructR_.setCoefficients(sampleRate, aaHz, OnePoleFilter::Type::LowPass);

  // Character filters at the internal rate: 80 Hz HPF + 9 kHz LPF.
  highPassL_.setCoefficients(internalRate_, kHighPassFreq, OnePoleFilter::Type::HighPass);
  highPassR_.setCoefficients(internalRate_, kHighPassFreq, OnePoleFilter::Type::HighPass);
  lowPassL_.setCoefficients(internalRate_, kLowPassFreq, OnePoleFilter::Type::LowPass);
  lowPassR_.setCoefficients(internalRate_, kLowPassFreq, OnePoleFilter::Type::LowPass);

  reset();
}

void WetDelayBuffer::setInternalRate(double rate) {
  internalRate_ = (rate > 0.0) ? rate : kDefaultInternalRate;
  // Re-arm the anti-alias / reconstruction filters at the new rate's cutoff
  // (10 kHz @ 24k, ~19 kHz @ 48k). The character HP/LP filters are re-armed by
  // the setCharacter() call RackDelay::setParams makes immediately after.
  const double aaHz = antiAliasCutoff();
  antiAliasL_.setCoefficients(hostSampleRate_, aaHz, OnePoleFilter::Type::LowPass);
  antiAliasR_.setCoefficients(hostSampleRate_, aaHz, OnePoleFilter::Type::LowPass);
  reconstructL_.setCoefficients(hostSampleRate_, aaHz, OnePoleFilter::Type::LowPass);
  reconstructR_.setCoefficients(hostSampleRate_, aaHz, OnePoleFilter::Type::LowPass);
  // The stored samples are in the previous rate's time units: clear the line
  // (a clean reset on the mode switch, like a sample-rate change).
  reset();
}

double WetDelayBuffer::antiAliasCutoff() const {
  return (internalRate_ > 32000.0) ? kAntiAliasFreq48 : kAntiAliasFreq24;
}

void WetDelayBuffer::setModulation(double rateHz, double depth) {
  modRate_ = static_cast<float>(rateHz > 0.0 ? rateHz : 0.0);
  modDepthScaled_ = static_cast<float>(
      std::max(0.0, std::min(1.0, depth)) * 0.10);
}

void WetDelayBuffer::setCharacter(double hpHz, double lpHz, int bitIndex,
                                  double driveGain, double feedbackGain,
                                  double tap2Gain, double tap1Gain,
                                  double noise, double tap3Gain) {
  highPassL_.setCoefficients(internalRate_, hpHz, OnePoleFilter::Type::HighPass);
  highPassR_.setCoefficients(internalRate_, hpHz, OnePoleFilter::Type::HighPass);
  lowPassL_.setCoefficients(internalRate_, lpHz, OnePoleFilter::Type::LowPass);
  lowPassR_.setCoefficients(internalRate_, lpHz, OnePoleFilter::Type::LowPass);
  const int clamped = std::max(0, std::min(3, bitIndex));
  // 8/12/16/24-bit -> 256/4096/65536/16777216 levels. 1<<24 fits int32; the
  // dither amplitude (0.5/levels) scales down with the grid, so 24-bit is
  // transparent with no special-case branch.
  static const int kLevels[4] = {256, 4096, 65536, 16777216};
  quantLevels_ = kLevels[clamped];
  driveGain_ = static_cast<float>(driveGain);
  fbGain_ = static_cast<float>(feedbackGain);
  tap2Gain_ = static_cast<float>(tap2Gain);
  tap3Gain_ = static_cast<float>(tap3Gain);
  tap1Gain_ = static_cast<float>(tap1Gain);
  noise_ = static_cast<float>(
      std::max(0.0, std::min(1.0, noise)));
}

void WetDelayBuffer::processStereo(const float* leftIn, float* leftOut,
                                   const float* rightIn, float* rightOut,
                                   int numSamples, int delayMs, int delayMs2,
                                   int delayMs3) {
  if (bufferL_.empty() || bufferR_.empty() || numSamples <= 0)
    return;

  // Defensive grow for a block larger than the prepared cap (never on the
  // normal audio path): keeps the function safe without a per-call allocation.
  if (numSamples > static_cast<int>(filteredInL_.size())) {
    filteredInL_.assign(numSamples, 0.0f);
    filteredInR_.assign(numSamples, 0.0f);
  }

  // Delay in samples at the internal rate, clamped to the line's capacity.
  int delaySamples = msToSamples(delayMs);
  delaySamples = std::max(1, std::min(delaySamples, maxSamples_ - 1));
  int delaySamples2 = msToSamples(delayMs2);
  delaySamples2 = std::max(1, std::min(delaySamples2, maxSamples_ - 1));
  int delaySamples3 = msToSamples(delayMs3);
  delaySamples3 = std::max(1, std::min(delaySamples3, maxSamples_ - 1));

  // 1) Anti-alias the input at host rate (drive gain applied to the input first).
  for (int i = 0; i < numSamples; ++i) {
    filteredInL_[i] = antiAliasL_.process(leftIn[i] * driveGain_);
    filteredInR_[i] = antiAliasR_.process(rightIn[i] * driveGain_);
  }

  // 2) Downsample to the internal rate (24 kHz or 48 kHz, the current
  // internalRate_); the resampler computes the ratio from the two rates.
  int internalSamples =
      std::min(static_cast<int>(numSamples * internalRate_ / hostSampleRate_) + 1,
               static_cast<int>(tempDownL_.size()));
  const int downL = downsamplerL_.downsample(filteredInL_.data(), numSamples, tempDownL_.data(),
                                             internalSamples, hostSampleRate_, internalRate_);
  const int downR = downsamplerR_.downsample(filteredInR_.data(), numSamples, tempDownR_.data(),
                                             internalSamples, hostSampleRate_, internalRate_);
  const int internal = std::min(downL, downR);

  // 3) Run the internal-rate delay line.
  for (int i = 0; i < internal; ++i)
    processInternalSample(tempDownL_[i], tempDownR_[i], tempDelayedL_[i], tempDelayedR_[i],
                          delaySamples, delaySamples2, delaySamples3);

  // 4) Upsample back to host rate.
  upsamplerL_.upsample(tempDelayedL_.data(), internal, leftOut, numSamples,
                       internalRate_, hostSampleRate_);
  upsamplerR_.upsample(tempDelayedR_.data(), internal, rightOut, numSamples,
                       internalRate_, hostSampleRate_);

  // 5) Reconstruction filter (smooths the stepped output).
  for (int i = 0; i < numSamples; ++i) {
    leftOut[i] = reconstructL_.process(leftOut[i]);
    rightOut[i] = reconstructR_.process(rightOut[i]);
  }
}

void WetDelayBuffer::processInternalSample(float inputL, float inputR, float& outputL,
                                           float& outputR, int delaySamples,
                                           int delaySamples2, int delaySamples3) {
  // Triangle-LFO wobble on the read delay (the SDE-style modulation). At
  // depth 0 (modDepthScaled_ == 0) the base delay stays the plain int value,
  // so the read is BIT-IDENTICAL to the pre-modulation path (lround of an
  // integer-valued float is exact). All three taps share the same LFO phase.
  float base1 = static_cast<float>(delaySamples);
  float base2 = static_cast<float>(delaySamples2);
  float base3 = static_cast<float>(delaySamples3);
  if (modDepthScaled_ > 0.0f) {
    const float lfo = 1.0f - 4.0f * std::fabs(lfoPhase_ - 0.5f);
    base1 *= (1.0f + modDepthScaled_ * lfo);
    base2 *= (1.0f + modDepthScaled_ * lfo);
    base3 *= (1.0f + modDepthScaled_ * lfo);
  }
  int readPos = writePos_ - static_cast<int>(std::lround(base1));
  if (readPos < 0)
    readPos += maxSamples_;
  // Second tap read: same wrap logic as the first (base2 is clamped to
  // [1, maxSamples_-1] in processStereo, so a single +maxSamples_ wraps it).
  int readPos2 = writePos_ - static_cast<int>(std::lround(base2));
  if (readPos2 < 0)
    readPos2 += maxSamples_;
  // Third tap read: same wrap logic (base3 clamped to [1, maxSamples_-1]).
  int readPos3 = writePos_ - static_cast<int>(std::lround(base3));
  if (readPos3 < 0)
    readPos3 += maxSamples_;

  bufferL_[writePos_] = inputL + fbGain_ * lastOutL_;
  bufferR_[writePos_] = inputR + fbGain_ * lastOutR_;

  // Three taps share one filter chain: tap1 gain is tap1Gain_ (1.0 by
  // default), tap2 gain is tap2Gain_, tap3 gain is tap3Gain_. The sum
  //  tap1Gain_ * r1 + tap2Gain_ * r2 + tap3Gain_ * r3  collapses to
  //  r1 + 0.0f + 0.0f  at the defaults (1.0f * r1 == r1 and the +0.0 adds
  // are IEEE-754 identities; the -0/+0 sign case is ==-equal), so that path
  // is bit-identical to the single-tap original. The shared crosstalk/HP/LP/
  // quant chain runs once on the sum below (no per-tap state).
  float delayedL = tap1Gain_ * bufferL_[readPos] + tap2Gain_ * bufferL_[readPos2]
                   + tap3Gain_ * bufferL_[readPos3];
  float delayedR = tap1Gain_ * bufferR_[readPos] + tap2Gain_ * bufferR_[readPos2]
                   + tap3Gain_ * bufferR_[readPos3];

  // 1% analog L<->R bleed (each channel picks up a little of the other).
  // Simultaneous temporaries: both sides read the pre-bleed values, so the R
  // path does not pick up an extra c^2 term (matches the wetdelay reference).
  float crosstalkedL = delayedL + kCrosstalkAmount * delayedR;
  float crosstalkedR = delayedR + kCrosstalkAmount * delayedL;
  delayedL = crosstalkedL;
  delayedR = crosstalkedR;

  // Character: parameterised HPF then LPF (internal rate).
  delayedL = highPassL_.process(delayedL);
  delayedR = highPassR_.process(delayedR);
  delayedL = lowPassL_.process(delayedL);
  delayedR = lowPassR_.process(delayedR);

  // 2x companding boost around the A/D bit-depth quantize (lower noise floor,
  // the the classic rack delay trick), with TPDF dither. quantLevels_ selects 8/12/16/24-bit.
  // Noise controls how much of the dither floor is shaped out of band:
  // shaped = white - lp(white) with the per-channel one-pole
  // lp = a*lp + (1-a)*white, a = 0.1 (fc ≈ 8.8 kHz on the 24 kHz line:
  // tuned so the in-band 20 Hz-20 kHz floor drops ~18 dB when fully shaped --
  // the low/mid band where the 12-bit floor is audible loses most of its
  // dither energy while the high-band stepping character stays).
  // Blend: dither = (1-clarityAmount)*tpdf + clarityAmount*shaped with
  // clarityAmount = 1 - noise (the inverted control: noise = 0 is fully
  // shaped/clean, noise = 1 is pure TPDF). At noise = 1 the blend is
  // EXACTLY the TPDF term: (1.0f-0.0f)*w + 0.0f*shaped == w is exact in
  // IEEE-754 (x*1.0f == x, x + (±0) == x), bit-identical to the pre-noise
  // path.
  const float kQuantGain = 2.0f;
  const float levels = static_cast<float>(quantLevels_);
  const float ditherAmp = 0.5f / levels;
  const float wL = ditherDist_(rng_) + ditherDist_(rng_);
  const float wR = ditherDist_(rng_) + ditherDist_(rng_);
  constexpr float kShapeA = 0.1f;
  lpL_ = kShapeA * lpL_ + (1.0f - kShapeA) * wL;
  lpR_ = kShapeA * lpR_ + (1.0f - kShapeA) * wR;
  const float shapedL = wL - lpL_;
  const float shapedR = wR - lpR_;
  const float clarityAmount = 1.0f - noise_;
  const float ditherL =
      ((1.0f - clarityAmount) * wL + clarityAmount * shapedL) * ditherAmp;
  const float ditherR =
      ((1.0f - clarityAmount) * wR + clarityAmount * shapedR) * ditherAmp;
  delayedL = std::floor((delayedL * kQuantGain + ditherL) * levels + 0.5f) /
             (levels * kQuantGain);
  delayedR = std::floor((delayedR * kQuantGain + ditherR) * levels + 0.5f) /
             (levels * kQuantGain);

  outputL = delayedL;
  outputR = delayedR;

  // Feedback source for the next 24 kHz sample: the post-HP/LP/post-quant out.
  lastOutL_ = delayedL;
  lastOutR_ = delayedR;

  ++writePos_;
  if (writePos_ >= maxSamples_)
    writePos_ = 0;

  // Advance the shared triangle-LFO phase by one internal-sample step
  // (rateHz cycles/sec at the internal rate). The accumulator is independent
  // of the buffer/output, so it never disturbs the depth-0 bit-identity.
  if (modRate_ > 0.0f) {
    lfoPhase_ += modRate_ / static_cast<float>(internalRate_);
    if (lfoPhase_ >= 1.0f)
      lfoPhase_ -= 1.0f;
  }
}

void WetDelayBuffer::reset() {
  std::fill(bufferL_.begin(), bufferL_.end(), 0.0f);
  std::fill(bufferR_.begin(), bufferR_.end(), 0.0f);
  writePos_ = 0;
  lastOutL_ = 0.0f;
  lastOutR_ = 0.0f;
  lpL_ = 0.0f;
  lpR_ = 0.0f;
  lfoPhase_ = 0.0f;

  antiAliasL_.reset();
  antiAliasR_.reset();
  reconstructL_.reset();
  reconstructR_.reset();
  highPassL_.reset();
  highPassR_.reset();
  lowPassL_.reset();
  lowPassR_.reset();

  downsamplerL_.reset();
  downsamplerR_.reset();
  upsamplerL_.reset();
  upsamplerR_.reset();
}

int WetDelayBuffer::msToSamples(int ms) const {
  return static_cast<int>(ms * internalRate_ / 1000.0);
}

}  // namespace rackdelay
