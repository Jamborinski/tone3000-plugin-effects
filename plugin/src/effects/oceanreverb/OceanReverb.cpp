#include "OceanReverb.h"

namespace {
constexpr double kTwoPi = 6.283185307179586;

// 0..1 -> base-delay scale 0.1..kMaxSizeScale (linear).
double sizeScaleFromNorm(double n) {
  return 0.1 + n * (OceanReverb::kMaxSizeScale - 0.1);
}
// 0..1 -> feedback 0..1.2 (linear); the 0.7 reference sits at ~0.58.
double feedbackFromNorm(double n) { return n * 1.2; }
// 0..1 -> LP cutoff 20000..200 Hz (log); 0 = bright, 1 = dark.
double lpHzFromNorm(double n) {
  return 20000.0 * std::pow(200.0 / 20000.0, juce::jlimit(0.0, 1.0, n));
}
// 0..1 -> HP cutoff 20..2000 Hz (log).
double hpHzFromNorm(double n) {
  return 20.0 * std::pow(2000.0 / 20.0, juce::jlimit(0.0, 1.0, n));
}
// 0..1 -> mod rate 0.01..8 Hz (log).
double modRateFromNorm(double n) { return 0.01 * std::pow(800.0, juce::jlimit(0.0, 1.0, n)); }
// 0..1 -> mod depth 0..50 samples (linear).
double modDepthFromNorm(double n) { return n * 50.0; }
}  // namespace

//==============================================================================
// OceanReverb
//==============================================================================
void OceanReverb::buildMatrix() {
  // Normalised signed Hadamard diffusion matrix: h(r,c) = (-1)^popcount(r&c),
  // scaled by 1/sqrt(N) so each row is unit-norm (an orthonormal FDN mix).
  const float norm = 1.0f / std::sqrt(static_cast<float>(kNumLines));
  for (int r = 0; r < kNumLines; ++r)
    for (int c = 0; c < kNumLines; ++c) {
      unsigned int bits = static_cast<unsigned int>(r & c);
      int pc = 0;
      while (bits) { ++pc; bits &= bits - 1u; }
      const float h = (pc & 1) ? -1.0f : 1.0f;
      mixMatrix[static_cast<size_t>(r) * kNumLines + c] = h * norm;
    }
}

void OceanReverb::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;

  buildMatrix();

  for (auto& line : fdnLines) line.prepare(sampleRate_, kMaxDelaySamples);
  for (auto& ap : inputDiffL) ap.reset();
  for (auto& ap : inputDiffR) ap.reset();

  // Seed the smoothers from the current parameter state so the first block is
  // not a step from silence.
  auto initSm = [&](juce::SmoothedValue<float>& sm, float v) {
    sm.reset(sampleRate_, kSmoothTimeSec);
    sm.setCurrentAndTargetValue(v);
  };

  const float twoPiOverSr = static_cast<float>(kTwoPi / sampleRate_);
  const float initSize = static_cast<float>(sizeScaleFromNorm(params_.size));
  const float initFb = static_cast<float>(
      juce::jmin(feedbackFromNorm(params_.feedback), 0.9995));
  const float initMatrixScale =
      std::sqrt(static_cast<float>(kNumLines) / static_cast<float>(kFdnOrder));

  initSm(smSize, initSize);
  initSm(smCompFb, initFb * initMatrixScale);
  initSm(smWetNorm, 1.0f / std::sqrt(static_cast<float>(kFdnOrder) * 0.5f));
  initSm(smLpCoeff, 1.0f - std::exp(-twoPiOverSr * static_cast<float>(lpHzFromNorm(params_.damping))));
  initSm(smHpCoeff, 1.0f - std::exp(-twoPiOverSr * static_cast<float>(hpHzFromNorm(params_.loCut))));
  initSm(smPreDiff, static_cast<float>(params_.preDiffuse * 0.95));
  initSm(smTankDiff, static_cast<float>(params_.tankDiffuse * 0.95));
  initSm(smModRate, static_cast<float>(modRateFromNorm(params_.modRate)));
  initSm(smModDepth, static_cast<float>(modDepthFromNorm(params_.modDepth)));
  initSm(smSpread, static_cast<float>(params_.spread));
  initSm(mBloomSm, static_cast<float>(params_.bloom));

  setParams(params_);
}

void OceanReverb::reset() {
  for (auto& line : fdnLines) line.reset();
  for (auto& ap : inputDiffL) ap.reset();
  for (auto& ap : inputDiffR) ap.reset();
}

void OceanReverb::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void OceanReverb::setParams(const Params& p) {
  params_ = p;
  // Clamp every stored param to 0..1 (the round-trip gate's clamp range).
  params_.size = juce::jlimit(kMinParam, kMaxParam, p.size);
  params_.feedback = juce::jlimit(kMinParam, kMaxParam, p.feedback);
  params_.damping = juce::jlimit(kMinParam, kMaxParam, p.damping);
  params_.loCut = juce::jlimit(kMinParam, kMaxParam, p.loCut);
  params_.preDiffuse = juce::jlimit(kMinParam, kMaxParam, p.preDiffuse);
  params_.tankDiffuse = juce::jlimit(kMinParam, kMaxParam, p.tankDiffuse);
  params_.modRate = juce::jlimit(kMinParam, kMaxParam, p.modRate);
  params_.modDepth = juce::jlimit(kMinParam, kMaxParam, p.modDepth);
  params_.spread = juce::jlimit(kMinParam, kMaxParam, p.spread);
  params_.bloom = juce::jlimit(kMinParam, kMaxParam, p.bloom);

  mSize = static_cast<float>(sizeScaleFromNorm(params_.size));
  mPreDiff = static_cast<float>(params_.preDiffuse * 0.95);
  mTankDiff = static_cast<float>(params_.tankDiffuse * 0.95);
  mModRate = static_cast<float>(modRateFromNorm(params_.modRate));
  mModDepth = static_cast<float>(modDepthFromNorm(params_.modDepth));
  mSpread = static_cast<float>(params_.spread);
  mBloom = static_cast<float>(params_.bloom);

  if (sampleRate_ <= 0.0)
    return;  // not prepared yet; process() is a no-op until prepare().

  const float twoPiOverSr = static_cast<float>(kTwoPi / sampleRate_);
  const float matrixScale =
      std::sqrt(static_cast<float>(kNumLines) / static_cast<float>(kFdnOrder));
  // tail is pinned to 0, so clampedFeedback == min(feedback, 0.9995).
  mCompFb =
      static_cast<float>(juce::jmin(feedbackFromNorm(params_.feedback), 0.9995)) *
      static_cast<float>(matrixScale);
  mWetNorm = 1.0f / std::sqrt(static_cast<float>(kFdnOrder) * 0.5f);
  mLpCoeff = 1.0f - std::exp(-twoPiOverSr * static_cast<float>(lpHzFromNorm(params_.damping)));
  mHpCoeff = 1.0f - std::exp(-twoPiOverSr * static_cast<float>(hpHzFromNorm(params_.loCut)));
}

void OceanReverb::process(juce::AudioBuffer<float>& buffer) {
  if (sampleRate_ <= 0.0)
    return;

  const int numSamples = buffer.getNumSamples();
  const int numChannels = buffer.getNumChannels();
  auto* chL = buffer.getWritePointer(0);
  auto* chR = (numChannels > 1) ? buffer.getWritePointer(1) : nullptr;

  const double sr = sampleRate_;
  const int fdnOrder = juce::jmin(kFdnOrder, kNumLines);
  const int tapAmount = juce::jmin(kTapAmount, kMaxInputAp);
  const int tankStages = juce::jmin(kTankStages, kMaxApTank);

  // Point the smoothers at this block's targets (set on the message thread).
  smSize.setTargetValue(mSize);
  smCompFb.setTargetValue(mCompFb);
  smWetNorm.setTargetValue(mWetNorm);
  smLpCoeff.setTargetValue(mLpCoeff);
  smHpCoeff.setTargetValue(mHpCoeff);
  smPreDiff.setTargetValue(mPreDiff);
  smTankDiff.setTargetValue(mTankDiff);
  smModRate.setTargetValue(mModRate);
  smModDepth.setTargetValue(mModDepth);
  smSpread.setTargetValue(mSpread);
  mBloomSm.setTargetValue(mBloom);

  // Per-line base delays (scaled by the smoothed size) + LFO offsets.
  const auto base = baseDelays();
  const auto lfoOff = lfoOffsets();

  std::array<float, kNumLines> lineOuts;
  lineOuts.fill(0.0f);

  for (int n = 0; n < numSamples; ++n) {
    const float curSize = smSize.getNextValue();
    const float curCompFb = smCompFb.getNextValue();
    const float curWetNorm = smWetNorm.getNextValue();
    const float curLpCoeff = smLpCoeff.getNextValue();
    const float curHpCoeff = smHpCoeff.getNextValue();
    const float curPreDiff = smPreDiff.getNextValue();
    const float curTankDiff = smTankDiff.getNextValue();
    const float curModRate = smModRate.getNextValue();
    const float curModDepth = smModDepth.getNextValue();
    const float curSpread = smSpread.getNextValue();
    const float curBloom = mBloomSm.getNextValue();

    // Drive each line's base delay from the smoothed size (this is what makes
    // the `size` knob change the wash length); the LFO then modulates on top.
    for (int i = 0; i < fdnOrder; ++i)
      fdnLines[static_cast<size_t>(i)].baseDelay =
          static_cast<float>(base[static_cast<size_t>(i)]) * curSize;

    // Read input + input diffusion (per-channel allpass pre-smear).
    const float inL = chL[n];
    const float inR = chR ? chR[n] : inL;
    float diffL = inL, diffR = inR;
    for (int i = 0; i < tapAmount; ++i) {
      diffL = inputDiffL[static_cast<size_t>(i)].process(diffL, curPreDiff);
      diffR = inputDiffR[static_cast<size_t>(i)].process(diffR, curPreDiff);
    }
    const float diffMono = (diffL + diffR) * 0.5f;

    // FDN feedback mix through the Hadamard matrix.
    std::array<float, kNumLines> mixed;
    mixed.fill(0.0f);
    for (int r = 0; r < fdnOrder; ++r) {
      float sum = 0.0f;
      for (int c = 0; c < fdnOrder; ++c)
        sum += mixMatrix[static_cast<size_t>(r) * kNumLines + c] *
               fdnLines[static_cast<size_t>(c)].lastOut;
      mixed[static_cast<size_t>(r)] = diffMono + sum * curCompFb;
    }

    // Per-line processing.
    for (int i = 0; i < fdnOrder; ++i)
      lineOuts[static_cast<size_t>(i)] =
          fdnLines[static_cast<size_t>(i)].process(mixed[static_cast<size_t>(i)],
                                                   curLpCoeff, curHpCoeff,
                                                   curModRate * lfoOff[static_cast<size_t>(i)],
                                                   curModDepth,
                                                   curTankDiff, tankStages, sr);

    // Stereo output summing with bloom panning (only paired lines spread). The
    // lane hint flips the image so the two lanes of a stereo chain mirror each
    // other and stay wide; inert in mono-chain mode (the buffer carries both).
    const float panDir = (lane_ > 0) ? -1.0f : 1.0f;
    float outL = 0.0f, outR = 0.0f;
    for (int i = 0; i < fdnOrder; ++i) {
      const float panWidth = ((i ^ 1) < fdnOrder) ? curSpread * curBloom : 0.0f;
      const bool isLeft = !(i & 1);
      const float leftGain = 0.5f + (isLeft ? 1.0f : -1.0f) * panWidth * 0.5f * panDir;
      const float rightGain = 0.5f + (!isLeft ? 1.0f : -1.0f) * panWidth * 0.5f * panDir;
      outL += lineOuts[static_cast<size_t>(i)] * leftGain;
      outR += lineOuts[static_cast<size_t>(i)] * rightGain;
    }
    outL *= curWetNorm;
    outR *= curWetNorm;

    // The block's Mix machinery crossfades this WET sum against the dry copy it
    // already made; write the wet to the buffer (replacing the dry input).
    chL[n] = outL;
    if (chR)
      chR[n] = outR;
  }
}
