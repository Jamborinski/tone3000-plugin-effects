#include "WetDelayBuffer.h"

#include <algorithm>

namespace rackdelay {

namespace {
// Linear interpolation in the FET GR LUT (built over n = 0..kFetLutMax in
// kFetLutSize steps): n <= 1 returns 1.0 EXACTLY (the knee anchor -- the
// cell is transparent below the threshold), beyond that linear in n.
float fetLutAt(const std::vector<float>& lut, float n) {
  if (n <= 1.0f)
    return 1.0f;
  const float pos = n / static_cast<float>(kFetLutMax) *
                  static_cast<float>(kFetLutSize - 1);
  if (pos >= static_cast<float>(kFetLutSize - 1))
    return lut[static_cast<size_t>(kFetLutSize - 1)];
  const int i = static_cast<int>(pos);
  const float f = pos - static_cast<float>(i);
  return lut[static_cast<size_t>(i)] * (1.0f - f) +
         lut[static_cast<size_t>(i + 1)] * f;
}
}  // namespace

WetDelayBuffer::WetDelayBuffer()
    : WetDelayBuffer(std::random_device{}()) {}

WetDelayBuffer::WetDelayBuffer(std::mt19937::result_type seed)
    : rng_(seed), ditherDist_(-1.0f, 1.0f) {
  buildModeTables();
}

WetDelayBuffer::~WetDelayBuffer() = default;

void WetDelayBuffer::prepare(double sampleRate, int maxDelayMs) {
  hostSampleRate_ = sampleRate;
  // Deterministic mode tables (idempotent: the same fill every time).
  buildModeTables();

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

  // The rate-dependent mode coefficients (the cascade, the bed one-poles,
  // the ballistics, the PP glide) at the CURRENT internal rate.
  armModeFilters();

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
  modDepthTarget_ = static_cast<float>(
      std::max(0.0, std::min(1.0, depth)) * 0.10);
  // The glide coefficient for the CURRENT internal rate (30 ms one-pole).
  // Recomputed here because setInternalRate() may have changed the rate
  // since the last call (RackDelay::setParams re-arms modulation after any
  // rate switch).
  modGlideCoef_ = static_cast<float>(
      1.0 - std::exp(-1.0 / (kModDepthGlideMs * 1e-3 * internalRate_)));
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
  // Store the corners: the Drift cascade re-arms at the SAME corners (two
  // poles deep), so a corner drag re-arms every character path at once.
  lastHpHz_ = hpHz;
  lastLpHz_ = lpHz;
  // The BBD chip-noise bed amp: sqrt(1-fb^2)-scaled (the bed fades as the
  // loop takes over) x the Noise knob (the mode's bed is knob-tied, spec).
  bbdNoiseAmpS_ = static_cast<float>(kBBDNoiseAmp *
                                     std::sqrt(std::fmax(0.0, 1.0 - fbGain_ * fbGain_)) *
                                     noise_);
  armModeFilters();
}

void WetDelayBuffer::setMode(int mode) {
  const int m = std::max(0, std::min(8, mode));
  const bool changed = (m != modeSet_);
  modeSet_ = m;
  // Hard-skip flags: every mode block in processStereo/processInternalSample
  // is gated on its flag, so M0 (all false) is the original code path.
  smoothOn_ = (m == 1);
  driftOn_ = (m == 2);
  tapeOn_ = (m == 3);
  bbdOn_ = (m == 4);
  doublerOn_ = (m == 5);
  fetOn_ = (m == 6);
  optoOn_ = (m == 7);
  crunchOn_ = (m == 8);
  if (changed)
    resetModeState();
  armModeFilters();
}

void WetDelayBuffer::processStereo(const float* leftIn, float* leftOut,
                                   const float* rightIn, float* rightOut,
                                   int numSamples, int delayMs, int delayMs2,
                                   int delayMs3, bool pingPong, bool monoLaw) {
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

  // PP: the flip period = the LONGEST active tap (the swap lands after a
  // full L->R traverse of the slowest voice); recomputed per block (the tap
  // times/gates are block parameters). Fallback: tap 1's time (>= 1 by the
  // clamp above). With PP off this block never runs (the counter is inert).
  if (pingPong) {
    int period = 0;
    if (tap1Gain_ > 0.0f && delaySamples > period)
      period = delaySamples;
    if (tap2Gain_ > 0.0f && delaySamples2 > period)
      period = delaySamples2;
    if (tap3Gain_ > 0.0f && delaySamples3 > period)
      period = delaySamples3;
    ppPeriod_ = (period > 0) ? period : delaySamples;
    // PHASE SEED (the round-2 attack-parity fix, the TapeEcho law): an
    // unseeded counter puts the first flip exactly one period out -- on the
    // first echo's arrival when PP is armed at signal start -- so every
    // attack rides the 5 ms glide, smeared across both ears ("chopped /
    // gated"). Seeding to HALF the period moves every flip to (k + 0.5)T:
    // arrivals land on settled ears and the handoff happens between
    // repeats. Once per arm (the ppArmed_ latch -- resetModeState()/PP-off
    // re-arm it); PP off skips the block (the bit-identical PP-off path).
    if (!ppArmed_) {
      ppArmed_ = true;
      ppCnt_ = ppPeriod_ / 2;
    }
  } else {
    ppArmed_ = false;
  }

  // The two PP laws are mutually exclusive per call: the stereo lane swaps
  // L/R on the LIVE output (ppActive), the mono lane inverts alternate
  // repeats on the WRITE path (monoFlip -- processInternalSample's monoFlip
  // block). PP off => both false => the counter/sign state is untouched and
  // the render is the bit-identical original path (the M0/PP-off golden
  // digest).
  const bool stereoFlip = pingPong && !monoLaw;
  const bool monoFlip = pingPong && monoLaw;

  // 1) Anti-alias the input at host rate (drive gain applied to the input first).
  for (int i = 0; i < numSamples; ++i) {
    filteredInL_[i] = antiAliasL_.process(leftIn[i] * driveGain_);
    filteredInR_[i] = antiAliasR_.process(rightIn[i] * driveGain_);
  }

  // 2) Downsample to the internal rate (24 kHz or 48 kHz, the current
  // internalRate_); the resampler computes the ratio from the two rates.
  // Mode resampler selection (HARD SKIP: Smooth/Grit inactive -> the
  // original LinearResampler calls, bit-identically; each pair keeps its own
  // phase state so a mode switch never corrupts the linear path's phase).
  int internalSamples =
      std::min(static_cast<int>(numSamples * internalRate_ / hostSampleRate_) + 1,
               static_cast<int>(tempDownL_.size()));
  int downL = 0;
  int downR = 0;
  if (smoothOn_) {
    downL = cubicDownL_.downsample(filteredInL_.data(), numSamples, tempDownL_.data(),
                                   internalSamples, hostSampleRate_, internalRate_);
    downR = cubicDownR_.downsample(filteredInR_.data(), numSamples, tempDownR_.data(),
                                   internalSamples, hostSampleRate_, internalRate_);
  } else if (crunchOn_) {
    downL = zohDownL_.downsample(filteredInL_.data(), numSamples, tempDownL_.data(),
                                 internalSamples, hostSampleRate_, internalRate_);
    downR = zohDownR_.downsample(filteredInR_.data(), numSamples, tempDownR_.data(),
                                 internalSamples, hostSampleRate_, internalRate_);
  } else {
    downL = downsamplerL_.downsample(filteredInL_.data(), numSamples, tempDownL_.data(),
                                     internalSamples, hostSampleRate_, internalRate_);
    downR = downsamplerR_.downsample(filteredInR_.data(), numSamples, tempDownR_.data(),
                                     internalSamples, hostSampleRate_, internalRate_);
  }
  const int internal = std::min(downL, downR);

  // 3) Run the internal-rate delay line.
  for (int i = 0; i < internal; ++i)
    processInternalSample(tempDownL_[i], tempDownR_[i], tempDelayedL_[i], tempDelayedR_[i],
                          delaySamples, delaySamples2, delaySamples3, stereoFlip, monoFlip);

  // 4) Upsample back to host rate (same hard-skip selection as the down).
  if (smoothOn_) {
    cubicUpL_.upsample(tempDelayedL_.data(), internal, leftOut, numSamples,
                       internalRate_, hostSampleRate_);
    cubicUpR_.upsample(tempDelayedR_.data(), internal, rightOut, numSamples,
                       internalRate_, hostSampleRate_);
  } else if (crunchOn_) {
    zohUpL_.upsample(tempDelayedL_.data(), internal, leftOut, numSamples,
                     internalRate_, hostSampleRate_);
    zohUpR_.upsample(tempDelayedR_.data(), internal, rightOut, numSamples,
                     internalRate_, hostSampleRate_);
  } else {
    upsamplerL_.upsample(tempDelayedL_.data(), internal, leftOut, numSamples,
                         internalRate_, hostSampleRate_);
    upsamplerR_.upsample(tempDelayedR_.data(), internal, rightOut, numSamples,
                         internalRate_, hostSampleRate_);
  }

  // 5) Reconstruction filter (smooths the stepped output).
  for (int i = 0; i < numSamples; ++i) {
    leftOut[i] = reconstructL_.process(leftOut[i]);
    rightOut[i] = reconstructR_.process(rightOut[i]);
  }
}

void WetDelayBuffer::processInternalSample(float inputL, float inputR, float& outputL,
                                           float& outputR, int delaySamples,
                                           int delaySamples2, int delaySamples3,
                                           bool ppActive, bool monoFlip) {
  // Triangle-LFO wobble on the read delay (the SDE-style modulation). At
  // depth 0 (modDepthScaled_ == 0) the base delay stays the plain int value,
  // so the read is BIT-IDENTICAL to the pre-modulation path (readTap's
  // frac == 0 branch returns the exact sample). All three taps share the
  // same LFO phase.
  float base1 = static_cast<float>(delaySamples);
  float base2 = static_cast<float>(delaySamples2);
  float base3 = static_cast<float>(delaySamples3);
  // Depth glide (see setModulation): a depth-drag step becomes a 30 ms ramp
  // instead of an instantaneous read-offset jump. Steady depth 0 (target 0,
  // current 0) skips the whole term exactly, keeping the default path
  // bit-identical.
  if (modDepthScaled_ != modDepthTarget_)
    modDepthScaled_ += modGlideCoef_ * (modDepthTarget_ - modDepthScaled_);
  const float hi = static_cast<float>(maxSamples_ - 1);
  if (driftOn_) {
    // Drift: the ORGANIC WALK replaces the triangle wobble (hard skip --
    // M0 keeps the triangle branch below untouched). Floor depth so the
    // motion is always alive; the knob adds on top. The three taps read the
    // same table at offsets 0 / 0.37 / 0.74 (wrapped -- the table lookup is
    // only valid on [0,1)).
    const float depth = kDriftWalkFloor + modDepthScaled_;
    float p2 = driftPhase_ + 0.37f;
    if (p2 >= 1.0f) p2 -= 1.0f;
    float p3 = driftPhase_ + 0.74f;
    if (p3 >= 1.0f) p3 -= 1.0f;
    base1 = std::min(base1 * (1.0f + depth * driftWalkAt(driftPhase_)), hi);
    base2 = std::min(base2 * (1.0f + depth * driftWalkAt(p2)), hi);
    base3 = std::min(base3 * (1.0f + depth * driftWalkAt(p3)), hi);
  } else if (modDepthScaled_ > 0.0f) {
    const float lfo = 1.0f - 4.0f * std::fabs(lfoPhase_ - 0.5f);
    // The wobbled offsets are clamped to the line AFTER the wobble: at the
    // max time (3000 ms at the 48 kHz line) the +10 % LFO peak pushed the
    // read offset past the line, and the single += maxSamples_ wrap in the
    // old int read left a NEGATIVE index -- an out-of-bounds read (garbage
    // noise). The clamp keeps every offset inside the line; the brief flat
    // spot at the LFO peak (only near max time) beats the old OOB garbage.
    base1 = std::min(base1 * (1.0f + modDepthScaled_ * lfo), hi);
    base2 = std::min(base2 * (1.0f + modDepthScaled_ * lfo), hi);
    base3 = std::min(base3 * (1.0f + modDepthScaled_ * lfo), hi);
  }
  if (tapeOn_) {
    // Tape: the 3-LFO transport (wow + 2 flutter) ALWAYS rides on top of the
    // triangle wobble above -- the transport never stops. Depth in internal
    // samples (kTapeWowMs), clamped to the line.
    float wow = 0.0f;
    for (int v = 0; v < 3; ++v)
      wow += kTapeWowWeight[v] *
             std::sin(6.2831853f * tapeWowPhase_[v]);
    const float off = tapeWowSamp_ * wow;
    base1 = std::min(std::max(base1 + off, 1.0f), hi);
    base2 = std::min(std::max(base2 + off, 1.0f), hi);
    base3 = std::min(std::max(base3 + off, 1.0f), hi);
  }

  // Feedback law per mode (HARD SKIP: the default branch is the original
  // `fbGain_ * lastOut_` expression, bit-identically). Everything the mode
  // does to the feedback stays INSIDE the loop; the makeup/grain/hiss stages
  // below the lastOut capture are deliberately OUT of it (stability law).
  //
  // The MONO PP law (the mono-lane ping-pong -- the user decision m00106):
  // ALTERNATE-REPEAT POLARITY INVERSION. Every ppPeriod_ internal samples
  // (the longest active tap -- the same period the stereo law uses) the
  // feedback-sign target flips +/-1 and the sign glides across ~kPpGlideMs
  // with the stereo law's exact glide/snap discipline (same ppGlideCoef_,
  // same kPpSnapEps endpoint snap, endpoint-exact at +/-1). The echoed
  // repeats then alternate polarity -- the classic mono ping-pong feel (a
  // true L/R alternation is impossible on one channel; inverting alternate
  // repeats folded through the feedback is the canonical mono emulation).
  // Click-free BY CONSTRUCTION: the sign rides the WRITE path only, so a
  // flip changes FUTURE feedback content -- its echoes arrive a full period
  // later and the live output never steps at the toggle (the stereo law
  // needs the output crossfade because its swap acts on the live output;
  // the sign glide additionally softens the echoed transition itself).
  // Bounded: |sign| <= 1 (the one-pole glide never overshoots +/-1), so the
  // loop gain stays fbGain_ <= kMaxFeedbackGain exactly as PP-off.
  if (monoFlip) {
    if (++ppCnt_ >= ppPeriod_ && ppPeriod_ > 0) {
      ppCnt_ = 0;
      ppMonoSignTarget_ = -ppMonoSignTarget_;
    }
    ppMonoSign_ += ppGlideCoef_ * (ppMonoSignTarget_ - ppMonoSign_);
    if (std::fabs(ppMonoSignTarget_ - ppMonoSign_) <= kPpSnapEps)
      ppMonoSign_ = ppMonoSignTarget_;
  }
  float fbL = 0.0f;
  float fbR = 0.0f;
  if (driftOn_) {
    // Warm feedback: the ~6 kHz LP tames the fizz, the unity-slope tanh
    // whispers the peaks (ceiling 1/k) -- the loop can never run away.
    fbL = std::tanh(kDriftFbTanhK * driftFbLpL_.process(lastOutL_)) / kDriftFbTanhK;
    fbR = std::tanh(kDriftFbTanhK * driftFbLpR_.process(lastOutR_)) / kDriftFbTanhK;
  } else if (tapeOn_) {
    // Chrome-knee saturation on the feedback (asymmetric knee, soft ceiling).
    fbL = chromeKnee(lastOutL_);
    fbR = chromeKnee(lastOutR_);
  } else if (bbdOn_) {
    // NE570-style pump: downward-only gain from the fast/slow |y| envelopes
    // (g <= 1 always -> the loop stays stable), plus the chip-noise bed at
    // the WRITE (fixed-seed xorshift -> one-pole 3 kHz -> amp x Noise knob).
    fbL = bbdPump(lastOutL_, 0);
    fbR = bbdPump(lastOutR_, 1);
    if (bbdNoiseAmpS_ > 0.0f) {
      const float wL =
          (static_cast<float>(xorshift32(bbdNoiseSt_)) * (1.0f / 4294967296.0f)) * 2.0f - 1.0f;
      const float wR =
          (static_cast<float>(xorshift32(bbdNoiseSt_)) * (1.0f / 4294967296.0f)) * 2.0f - 1.0f;
      fbL += bbdNoiseAmpS_ * bbdNoiseLpL_.process(wL);
      fbR += bbdNoiseAmpS_ * bbdNoiseLpR_.process(wR);
    }
  } else if (fetOn_) {
    // FET cell inside the loop (the compressor IS the feedback colour);
    // the wet-side makeup rides fetMk_ and is applied out of the loop below.
    fbL = fetCell(lastOutL_, 0);
    fbR = fetCell(lastOutR_, 1);
  } else if (optoOn_) {
    fbL = optoCell(lastOutL_, 0);
    fbR = optoCell(lastOutR_, 1);
  } else if (crunchOn_) {
    // DEEP feedback crush: the FIXED 7-bit grid (kCrunchFbLevels), coarser
    // than the main quantizer at any detent -- every recirculating repeat is
    // re-crushed, so the grit accumulates through the loop. Then the GLUE
    // compressor: hot recirculating repeats get tamed while quiet ones pass
    // untouched, so the repeat train stays present and glued. Both stages are
    // non-amplifying (grid: |q(x)| <= |x| + 1/(4*levels); compressor: g <= 1),
    // so the loop gain stays <= fbGain (stability).
    fbL = crunchComp(quantFbCrunch(lastOutL_), 0);
    fbR = crunchComp(quantFbCrunch(lastOutR_), 1);
  } else {
    fbL = lastOutL_;
    fbR = lastOutR_;
  }
  if (monoFlip) {
    // The mono law's sign rides EVERY mode's feedback (it transforms the
    // folded repeat, whatever shaped it).
    fbL *= ppMonoSign_;
    fbR *= ppMonoSign_;
  }

  if (crunchOn_) {
    // The GRIT chain ON THE WRITE -- all memoryless, all bounded: the
    // asymmetric pre-emphasis (even-order intermod), stage A (the asymmetric
    // hard knee -- the negative side folds first), the WAVEFOLD (the metallic
    // reflection, slope EXACTLY +-1, bounded to +-0.55), and stage B (the
    // soft glue ceiling on the fold band's top). The LAST stage is
    // ceiling-limited, so EVERY write is bounded whatever the feedback (each
    // recirculating repeat re-enters through the chain -- the loop cannot
    // diverge at any fb).
    bufferL_[writePos_] =
        crunchClipSoft(crunchFold(crunchClip(crunchPre(inputL + fbGain_ * fbL))));
    bufferR_[writePos_] =
        crunchClipSoft(crunchFold(crunchClip(crunchPre(inputR + fbGain_ * fbR))));
  } else {
    bufferL_[writePos_] = inputL + fbGain_ * fbL;
    bufferR_[writePos_] = inputR + fbGain_ * fbR;
  }

  // Three taps share one filter chain: tap1 gain is tap1Gain_ (1.0 by
  // default), tap2 gain is tap2Gain_, tap3 gain is tap3Gain_. The sum
  //  tap1Gain_ * r1 + tap2Gain_ * r2 + tap3Gain_ * r3  collapses to
  //  r1 + 0.0f + 0.0f  at the defaults (1.0f * r1 == r1 and the +0.0 adds
  // are IEEE-754 identities; the -0/+0 sign case is ==-equal), so that path
  // is bit-identical to the single-tap original. The shared crosstalk/HP/LP/
  // quant chain runs once on the sum below (no per-tap state).
  // FRACTIONAL tap reads (the StudioDelay::readAt law):
  // frac == 0 keeps the depth-0 path bit-identical. Smooth swaps the kernel
  // for the 4-point Catmull-Rom stencil (same anchor law at frac == 0).
  float delayedL = tap1Gain_ * (smoothOn_ ? readTapCubic(bufferL_, writePos_, base1)
                                          : readTap(bufferL_, writePos_, base1))
                 + tap2Gain_ * (smoothOn_ ? readTapCubic(bufferL_, writePos_, base2)
                                          : readTap(bufferL_, writePos_, base2))
                 + tap3Gain_ * (smoothOn_ ? readTapCubic(bufferL_, writePos_, base3)
                                          : readTap(bufferL_, writePos_, base3));
  float delayedR = tap1Gain_ * (smoothOn_ ? readTapCubic(bufferR_, writePos_, base1)
                                          : readTap(bufferR_, writePos_, base1))
                 + tap2Gain_ * (smoothOn_ ? readTapCubic(bufferR_, writePos_, base2)
                                          : readTap(bufferR_, writePos_, base2))
                 + tap3Gain_ * (smoothOn_ ? readTapCubic(bufferR_, writePos_, base3)
                                          : readTap(bufferR_, writePos_, base3));

  if (doublerOn_ && tap1Gain_ > 0.0f) {
    // Doubler: the always-on two-voice ensemble LOCKED TO TAP 1 (+/-0.7 %
    // detune + a slow LFO read depth on an internal clock that does NOT
    // scale with modDepth -- the ensemble moves at knob 0). Gated on tap 1
    // so the T1-off silence spine law holds. Added BEFORE the PP swap (the
    // ensemble follows the flip).
    const float lfo1 = std::sin(6.2831853f * (ensPhase_ + 1.0f / 3.0f));
    const float lfo2 = std::sin(6.2831853f * (ensPhase_ + 2.0f / 3.0f));
    float e1 = base1 * (1.0f + kDoublerDetune) + lfo1 * kDoublerLfoDepth * base1;
    float e2 = base1 * (1.0f - kDoublerDetune) + lfo2 * kDoublerLfoDepth * base1;
    e1 = std::min(std::max(e1, 1.0f), hi);
    e2 = std::min(std::max(e2, 1.0f), hi);
    const float add1L = smoothOn_ ? readTapCubic(bufferL_, writePos_, e1)
                                  : readTap(bufferL_, writePos_, e1);
    const float add2L = smoothOn_ ? readTapCubic(bufferL_, writePos_, e2)
                                  : readTap(bufferL_, writePos_, e2);
    const float add1R = smoothOn_ ? readTapCubic(bufferR_, writePos_, e1)
                                  : readTap(bufferR_, writePos_, e1);
    const float add2R = smoothOn_ ? readTapCubic(bufferR_, writePos_, e2)
                                  : readTap(bufferR_, writePos_, e2);
    delayedL += kDoublerVoiceGain * add1L + kDoublerVoiceGain * add2L;
    delayedR += kDoublerVoiceGain * add1R + kDoublerVoiceGain * add2R;
  }

  if (!ppActive) {
    // 1% analog L<->R bleed (each channel picks up a little of the other).
    // PP REPLACES this law entirely (spec): with PP on there is no static
    // crosstalk term at all. Drift widens the bleed to 10 % when PP is off.
    // Simultaneous temporaries: both sides read the pre-bleed values, so the
    // R path does not pick up an extra c^2 term (matches the wetdelay
    // reference).
    const float xt = driftOn_ ? kDriftCrosstalkAmount : kCrosstalkAmount;
    float crosstalkedL = delayedL + xt * delayedR;
    float crosstalkedR = delayedR + xt * delayedL;
    delayedL = crosstalkedL;
    delayedR = crosstalkedR;
  }

  // Character: parameterised HPF then LPF (internal rate). Drift swaps in
  // the TWO-POLE cascade at the same corners (steeper, the organic tilt);
  // every other mode keeps the original one-pole calls, bit-identically.
  if (driftOn_) {
    delayedL = driftHp1L_.process(delayedL);
    delayedL = driftHp2L_.process(delayedL);
    delayedL = driftLp1L_.process(delayedL);
    delayedL = driftLp2L_.process(delayedL);
    delayedR = driftHp1R_.process(delayedR);
    delayedR = driftHp2R_.process(delayedR);
    delayedR = driftLp1R_.process(delayedR);
    delayedR = driftLp2R_.process(delayedR);
  } else {
    delayedL = highPassL_.process(delayedL);
    delayedR = highPassR_.process(delayedR);
    delayedL = lowPassL_.process(delayedL);
    delayedR = lowPassR_.process(delayedR);
  }

  // 2x companding boost around the A/D bit-depth quantize (lower noise floor,
  // the classic rack trick), with TPDF dither. quantLevels_ selects 8/12/16/24-bit.
  // (The long dither-law comment below is unchanged -- see the gate note.)
  // Drift caps the grid at 16-bit (kDriftLevelCap): the 2x companding IS the
  // always-on "compand shaping" of the mode; 24-bit never renders fully clean.
  const float kQuantGain = 2.0f;
  float levelsF = static_cast<float>(quantLevels_);
  if (driftOn_ && levelsF > kDriftLevelCap)
    levelsF = kDriftLevelCap;
  // Grit caps the grid at 10-bit (kCrunchLevelCap): the 24k/48k detents
  // still render with grit (the coarse fb grid + clipper + glue
  // compressor carry the nastiness), never fully clean.
  if (crunchOn_ && levelsF > kCrunchLevelCap)
    levelsF = kCrunchLevelCap;
  const float levels = levelsF;
  const float ditherAmp = 0.5f / levels;
  const float wL = ditherDist_(rng_) + ditherDist_(rng_);
  const float wR = ditherDist_(rng_) + ditherDist_(rng_);
  constexpr float kShapeA = 0.1f;
  lpL_ = kShapeA * lpL_ + (1.0f - kShapeA) * wL;
  lpR_ = kShapeA * lpR_ + (1.0f - kShapeA) * wR;
  const float shapedL = wL - lpL_;
  const float shapedR = wR - lpR_;
  const float clarityAmount = 1.0f - noise_;
  float ditherL =
      ((1.0f - clarityAmount) * wL + clarityAmount * shapedL) * ditherAmp;
  float ditherR =
      ((1.0f - clarityAmount) * wR + clarityAmount * shapedR) * ditherAmp;
  // tone3000 (user spec: "I want the noise when off to not generate noise"):
  // the Noise knob at 0 (OFF) must GENERATE no noise from its path: gate the
  // whole dither term to exact zero at noise_ = 0. At noise_ > 0 the branch
  // is skipped, keeping the blend bit-identical to the pre-gate path.
  if (noise_ <= 0.0f) {
    ditherL = 0.0f;
    ditherR = 0.0f;
  }
  delayedL = std::floor((delayedL * kQuantGain + ditherL) * levels + 0.5f) /
             (levels * kQuantGain);
  delayedR = std::floor((delayedR * kQuantGain + ditherR) * levels + 0.5f) /
             (levels * kQuantGain);

  if (ppActive) {
    // Ping-pong (the 2026-12 topology fix, the TapeEcho PP precedent): the
    // SUMMED taps -- their mid -- route HARD L / HARD R once per ppPeriod_
    // internal samples, equal-power crossfaded (cos/sin on the unit circle:
    // cos^2 + sin^2 == 1 for every g, so the bounce carries no per-flip
    // energy dip; the linear split dipped -3 dB at every glide midpoint).
    // The routing sits at the OUTPUT only -- the feedback (lastOut*) keeps
    // reading the pre-routing post-quant taps, so every recirculation carries
    // the full mid and the bounce decay matches PP-off generation for
    // generation (routing inside the loop halved the single-ear content --
    // -6 dB per recirculation, caught by PingPongFlipIsConstantPower). The
    // old law swapped the two summed channels -- a NO-OP on the dual-mono
    // material the default chain topology folds every input into (the
    // stereo-on-mono-chain fold in Processor.cpp), which is why the shipped
    // build's PP "didn't seem to work": routing the mid bounces in EVERY
    // 2-channel topology, content-independent. The counter only runs while
    // PP is on, so a PP-off render never touches this state.
    if (++ppCnt_ >= ppPeriod_ && ppPeriod_ > 0) {
      ppCnt_ = 0;
      ppFlipTarget_ = (ppFlipTarget_ >= 0.5f) ? 0.0f : 1.0f;
    }
    ppFlipGain_ += ppGlideCoef_ * (ppFlipTarget_ - ppFlipGain_);
    if (std::fabs(ppFlipTarget_ - ppFlipGain_) <= kPpSnapEps)
      ppFlipGain_ = ppFlipTarget_;
    const float theta = ppFlipGain_ * kPpQuarterPi;
    const float mid = 0.5f * (delayedL + delayedR);
    outputL = std::cos(theta) * mid;
    outputR = std::sin(theta) * mid;
  } else {
    outputL = delayedL;
    outputR = delayedR;
  }

  // Feedback source for the next 24 kHz sample: the post-HP/LP/post-quant out
  // -- PRE-routing, so the PP bounce never enters the feedback loop.
  lastOutL_ = delayedL;
  lastOutR_ = delayedR;

  // --- Wet-side mode stages: AFTER the lastOut capture, so nothing here is
  // in the feedback loop (the stability law -- no mode stage can feed back
  // into the line). ---
  if (tapeOn_ && noise_ > 0.0f) {
    // Hiss bed: fixed-seed xorshift white -> one-pole 2.4 kHz -> amp x Noise
    // knob (knob-tied, spec; noise_ = 0 generates NOTHING, same gate law as
    // the dither).
    const float hL =
        (static_cast<float>(xorshift32(tapeHissSt_)) * (1.0f / 4294967296.0f)) * 2.0f - 1.0f;
    const float hR =
        (static_cast<float>(xorshift32(tapeHissSt_)) * (1.0f / 4294967296.0f)) * 2.0f - 1.0f;
    outputL += kTapeHissAmp * noise_ * tapeHissLpL_.process(hL);
    outputR += kTapeHissAmp * noise_ * tapeHissLpR_.process(hR);
  }
  if (fetOn_) {
    // Wet-side makeup (out of the loop): the cell's gain reduction is
    // recovered as level on the output only.
    outputL *= 1.0f + kFetMakeupK * fetMk_[0];
    outputR *= 1.0f + kFetMakeupK * fetMk_[1];
  }
  if (optoOn_) {
    outputL *= 1.0f + kOptoMakeupK * optoMk_[0];
    outputR *= 1.0f + kOptoMakeupK * optoMk_[1];
  }
  if (bbdOn_) {
    // S&H grain: on the virtual clock tick (12 kHz at the 24 kHz line) the
    // output is held; between ticks the held grain and the fresh signal mix
    // (kBbdGrainBlend). The clock feedthrough tick rides the Noise knob.
    if (++bbdCnt_ >= kBbdClockDiv) {
      bbdCnt_ = 0;
      bbdHoldL_ = outputL;
      bbdHoldR_ = outputR;
      if (noise_ > 0.0f) {
        const float tick =
            kBBDClockFeedthrough * noise_ *
            ((static_cast<float>(xorshift32(bbdNoiseSt_)) * (1.0f / 4294967296.0f)) * 2.0f -
             1.0f);
        outputL += tick;
        outputR += tick;
      }
    }
    outputL = kBbdGrainBlend * bbdHoldL_ + (1.0f - kBbdGrainBlend) * outputL;
    outputR = kBbdGrainBlend * bbdHoldR_ + (1.0f - kBbdGrainBlend) * outputR;
  }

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
    if (driftOn_) {
      driftPhase_ += modRate_ / static_cast<float>(internalRate_);
      if (driftPhase_ >= 1.0f)
        driftPhase_ -= 1.0f;
    }
    if (doublerOn_ && tap1Gain_ > 0.0f) {
      ensPhase_ += modRate_ / static_cast<float>(internalRate_);
      if (ensPhase_ >= 1.0f)
        ensPhase_ -= 1.0f;
    }
  }
  if (tapeOn_) {
    // The transport phases advance once per internal sample (independent of
    // the wobble knobs -- the tape never stops).
    for (int v = 0; v < 3; ++v) {
      tapeWowPhase_[v] += tapeWowInc_[v];
      if (tapeWowPhase_[v] >= 1.0f)
        tapeWowPhase_[v] -= 1.0f;
    }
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

  // The mode state (resampler pairs, envelopes, phases, noise seeds) rides
  // the same reset: a rate change / engine reset is a full clean slate.
  resetModeState();
}

void WetDelayBuffer::armModeFilters() {
  // Drift cascade: the SAME corners as the one-pole character filters, two
  // poles deep (steeper, the organic tilt), at the CURRENT internal rate.
  driftHp1L_.setCoefficients(internalRate_, lastHpHz_, OnePoleFilter::Type::HighPass);
  driftHp2L_.setCoefficients(internalRate_, lastHpHz_, OnePoleFilter::Type::HighPass);
  driftHp1R_.setCoefficients(internalRate_, lastHpHz_, OnePoleFilter::Type::HighPass);
  driftHp2R_.setCoefficients(internalRate_, lastHpHz_, OnePoleFilter::Type::HighPass);
  driftLp1L_.setCoefficients(internalRate_, lastLpHz_, OnePoleFilter::Type::LowPass);
  driftLp2L_.setCoefficients(internalRate_, lastLpHz_, OnePoleFilter::Type::LowPass);
  driftLp1R_.setCoefficients(internalRate_, lastLpHz_, OnePoleFilter::Type::LowPass);
  driftLp2R_.setCoefficients(internalRate_, lastLpHz_, OnePoleFilter::Type::LowPass);
  driftFbLpL_.setCoefficients(internalRate_, kDriftFbLpHz, OnePoleFilter::Type::LowPass);
  driftFbLpR_.setCoefficients(internalRate_, kDriftFbLpHz, OnePoleFilter::Type::LowPass);
  // Tape hiss bed + BBD chip-noise one-poles (internal rate).
  tapeHissLpL_.setCoefficients(internalRate_, kTapeHissHz, OnePoleFilter::Type::LowPass);
  tapeHissLpR_.setCoefficients(internalRate_, kTapeHissHz, OnePoleFilter::Type::LowPass);
  bbdNoiseLpL_.setCoefficients(internalRate_, kBBDNoiseLpHz, OnePoleFilter::Type::LowPass);
  bbdNoiseLpR_.setCoefficients(internalRate_, kBBDNoiseLpHz, OnePoleFilter::Type::LowPass);
  // Tape transport: wow increments (cycles per internal sample) + the depth
  // in internal-rate samples.
  for (int v = 0; v < 3; ++v)
    tapeWowInc_[v] = static_cast<float>(kTapeWowHz[v] / internalRate_);
  tapeWowSamp_ = static_cast<float>(kTapeWowMs * 0.001 * internalRate_);
  // BBD pump ballistics (NE570-style fast/slow envelopes) + the loop-makeup
  // tracker (kBBDMakeupTauMs).
  bbdFastA_ = static_cast<float>(1.0 - std::exp(-1.0 / (kBBDDuckFastMs * 1e-3 * internalRate_)));
  bbdSlowA_ = static_cast<float>(1.0 - std::exp(-1.0 / (kBBDDuckSlowMs * 1e-3 * internalRate_)));
  bbdMkA_ = static_cast<float>(1.0 - std::exp(-1.0 / (kBBDMakeupTauMs * 1e-3 * internalRate_)));
  // FET ballistics (the StudioDelay fetBallistics law: fast attack 0.5 ms,
  // fast release = 10 % of the dialed release (12 ms), slow pair 10/120 ms,
  // makeup release 2000 ms).
  const double sr = internalRate_;
  fetFastAtkA_ = static_cast<float>(1.0 - std::exp(-1.0 / (kFetFastAtkMs * 1e-3 * sr)));
  fetFastRelA_ = static_cast<float>(1.0 - std::exp(-1.0 / (kFetReleaseMs * 0.1 * 1e-3 * sr)));
  fetSlowAtkA_ = static_cast<float>(1.0 - std::exp(-1.0 / (kFetSlowAtkMs * 1e-3 * sr)));
  fetSlowRelA_ = static_cast<float>(1.0 - std::exp(-1.0 / (kFetReleaseMs * 1e-3 * sr)));
  fetMkRelA_ = static_cast<float>(1.0 - std::exp(-1.0 / (kFetMakeupRelMs * 1e-3 * sr)));
  fetInvThr_ = static_cast<float>(1.0 / kFetThreshold);
  // Opto ballistics (1 ms LED, 10/800 ms cell, 2000 ms makeup).
  optoLedA_ = static_cast<float>(1.0 - std::exp(-1.0 / (kOptoLedMs * 1e-3 * sr)));
  optoAtkA_ = static_cast<float>(1.0 - std::exp(-1.0 / (kOptoAttackMs * 1e-3 * sr)));
  optoRelA_ = static_cast<float>(1.0 - std::exp(-1.0 / (kOptoReleaseMs * 1e-3 * sr)));
  optoMkRelA_ = static_cast<float>(1.0 - std::exp(-1.0 / (kOptoMakeupRelMs * 1e-3 * sr)));
  optoInvThr_ = static_cast<float>(1.0 / kOptoThreshold);
  // Grit glue-compressor ballistics (fast attack / musical release).
  crunchAtkA_ = static_cast<float>(1.0 - std::exp(-1.0 / (kCrunchCompAtkMs * 1e-3 * sr)));
  crunchRelA_ = static_cast<float>(1.0 - std::exp(-1.0 / (kCrunchCompRelMs * 1e-3 * sr)));
  // PP crossfade glide (~5 ms one-pole at the internal rate).
  ppGlideCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (kPpGlideMs * 1e-3 * internalRate_)));
}

void WetDelayBuffer::resetModeState() {
  driftPhase_ = 0.0f;
  for (int v = 0; v < 3; ++v)
    tapeWowPhase_[v] = 0.0f;
  tapeHissSt_ = kTapeHissSeed;
  tapeHissLpL_.reset();
  tapeHissLpR_.reset();
  bbdCnt_ = 0;
  bbdHoldL_ = 0.0f;
  bbdHoldR_ = 0.0f;
  bbdNoiseSt_ = kBbdNoiseSeed;
  bbdNoiseLpL_.reset();
  bbdNoiseLpR_.reset();
  std::fill(bbdPumpFast_, bbdPumpFast_ + 2, 0.0f);
  std::fill(bbdPumpSlow_, bbdPumpSlow_ + 2, 0.0f);
  std::fill(bbdMkEnv_, bbdMkEnv_ + 2, 1.0f);
  ensPhase_ = 0.0f;
  std::fill(fetFast_, fetFast_ + 2, 0.0f);
  std::fill(fetSlow_, fetSlow_ + 2, 0.0f);
  std::fill(fetMk_, fetMk_ + 2, 0.0f);
  std::fill(fetGrPrev_, fetGrPrev_ + 2, 0.0f);
  std::fill(optoLed_, optoLed_ + 2, 0.0f);
  std::fill(optoCell_, optoCell_ + 2, 0.0f);
  std::fill(optoMk_, optoMk_ + 2, 0.0f);
  std::fill(crunchEnv_, crunchEnv_ + 2, 0.0f);
  ppCnt_ = 0;
  ppFlipTarget_ = 0.0f;
  ppFlipGain_ = 0.0f;
  ppArmed_ = false;
  // The mono law's alternating sign resets with the rest of the PP state.
  ppMonoSign_ = 1.0f;
  ppMonoSignTarget_ = 1.0f;
  cubicDownL_.reset();
  cubicDownR_.reset();
  cubicUpL_.reset();
  cubicUpR_.reset();
  zohDownL_.reset();
  zohDownR_.reset();
  zohUpL_.reset();
  zohUpR_.reset();
}

void WetDelayBuffer::buildModeTables() {
  // The Drift organic-walk table: the StudioDelay buildOrganicTable law --
  // xorshift32 white (seed 0x5EED) -> 64-wide circular moving average ->
  // peak renormalisation. Deterministic: the same table every run.
  organicTable_.assign(kOrganicTableSize, 0.0f);
  std::vector<float> white(kOrganicTableSize, 0.0f);
  uint32_t s = 0x5EEDu;
  for (int i = 0; i < kOrganicTableSize; ++i) {
    white[static_cast<size_t>(i)] =
        (static_cast<float>(xorshift32(s)) * (1.0f / 4294967296.0f)) * 2.0f - 1.0f;
  }
  float sum = 0.0f;
  for (int i = 0; i < 64; ++i)
    sum += white[static_cast<size_t>(i)];
  for (int i = 0; i < kOrganicTableSize; ++i) {
    organicTable_[static_cast<size_t>(i)] = sum / 64.0f;
    sum += white[static_cast<size_t>((i + 64) % kOrganicTableSize)] -
           white[static_cast<size_t>(i)];
  }
  float peak = 0.0f;
  for (float v : organicTable_)
    peak = std::fmax(peak, std::fabs(v));
  if (peak > 1e-9f) {
    for (float& v : organicTable_)
      v /= peak;
  }
  // The FET GR LUTs (the StudioDelay fetGrAt law): n from 0..kFetLutMax in
  // kFetLutSize steps; unity at/below n = 1; beyond, a re-anchored parabolic
  // knee over kFetKneeDb squeezing to 18*(1-1/12) = 16.5 dB, with the slow
  // pair adding up to 3 dB more squeeze at full overdrive.
  fetGrFastLut_.assign(kFetLutSize, 1.0f);
  fetGrSlowLut_.assign(kFetLutSize, 1.0f);
  const float maxDb =
      static_cast<float>(kFetKneeDb * (1.0 - 1.0 / kFetRatio));  // 16.5 dB
  for (int i = 0; i < kFetLutSize; ++i) {
    const float n = static_cast<float>(i) / (kFetLutSize - 1) * kFetLutMax;
    if (n <= 1.0f)
      continue;  // unity (the default fill)
    const float overDb = 20.0f * std::log10(n);
    const double tD = overDb / kFetKneeDb;
    const float t = static_cast<float>(std::min(1.0, std::max(0.0, tD)));
    const float shape = 1.0f - (1.0f - t) * (1.0f - t);
    const float fast = std::pow(10.0f, -maxDb * shape * 0.05f);
    const float slowLog = std::min(1.0f, std::max(0.0f, std::log10(n)));
    fetGrFastLut_[static_cast<size_t>(i)] = fast;
    fetGrSlowLut_[static_cast<size_t>(i)] =
        fast * std::pow(10.0f, -(3.0f * slowLog) * 0.05f);
  }
}

float WetDelayBuffer::driftWalkAt(float phase) const {
  // Linear interpolation in the 1024-entry table (phase must be in [0,1);
  // the caller wraps the per-tap offsets before the call).
  const float op = phase * static_cast<float>(kOrganicTableSize);
  const int oi = static_cast<int>(op) & (kOrganicTableSize - 1);
  const float ofr = op - static_cast<float>(static_cast<int>(op));
  return organicTable_[static_cast<size_t>(oi)] * (1.0f - ofr) +
         organicTable_[static_cast<size_t>((oi + 1) & (kOrganicTableSize - 1))] * ofr;
}

float WetDelayBuffer::chromeKnee(float x) {
  // Asymmetric soft knee (the StudioDelay mode-12 chrome law): unity below
  // the knee, a tanh soft ceiling beyond it, continuous in value AND slope
  // at the knee (tanh'(0) = 1), asymptoting to kTapeClipCeiling.
  const float knee = (x >= 0.0f) ? kTapeKneePos : kTapeKneeNeg;
  const float ax = std::fabs(x);
  if (ax <= knee)
    return x;  // the hot-signal gate: exact unity below the knee
  const float over = (ax - knee) / (kTapeClipCeiling - knee);
  const float y = knee + (kTapeClipCeiling - knee) * std::tanh(over);
  return (x >= 0.0f) ? y : -y;
}

float WetDelayBuffer::quantFbCrunch(float x) const {
  // The Grit feedback grid: a FIXED 7-bit mid-rise (kCrunchFbLevels = 128)
  // regardless of the Bits knob -- the feedback-path crush is the mode's
  // signature, deeper than the main quantizer at any detent.
  // Deterministic (no dither) and |q(x)| <= |x| + 1/(4*128), so the feedback
  // loop cannot gain.
  constexpr float kTwoL = 2.0f * static_cast<float>(kCrunchFbLevels);
  return std::floor(x * kTwoL + 0.5f) / kTwoL;
}

float WetDelayBuffer::crunchClip(float x) {
  // The Grit pre-line clipper STAGE A (asymmetric, the nastier-wave law):
  // unity below the knee, a tanh soft ceiling beyond it, continuous in value
  // AND slope at the knee (tanh'(0) = 1). The knees are asymmetric -- positive
  // 0.35, negative 0.22 -- so the negative side folds first: even-order
  // harmonics stack on the ZOH aliasing, and typical dials sit IN the clip
  // region. Slope <= 1 everywhere => the loop gain it feeds stays <= fbGain.
  const float knee = (x >= 0.0f) ? kCrunchClipPosKnee : kCrunchClipNegKnee;
  const float ax = std::fabs(x);
  if (ax <= knee)
    return x;  // the unity gate: exact below the knee
  const float over = (ax - knee) / (kCrunchClipCeiling - knee);
  const float y = knee + (kCrunchClipCeiling - knee) * std::tanh(over);
  return (x >= 0.0f) ? y : -y;
}

float WetDelayBuffer::crunchClipSoft(float x) {
  // The Grit clipper STAGE B (the last write stage): the same tanh-ceiling
  // law with the softer, rounder SYMMETRIC knee -- in the grit chain it sits
  // AFTER the fold and glues the fold band's top. Slope <= 1 everywhere =>
  // the bounded-write law holds (the fold band bound 0.55 is the effective
  // line bound; this ceiling is the final asymptotic limit).
  const float ax = std::fabs(x);
  if (ax <= kCrunchClipSoftKnee)
    return x;  // the unity gate: exact below the knee
  const float over =
      (ax - kCrunchClipSoftKnee) / (kCrunchClipSoftCeiling - kCrunchClipSoftKnee);
  const float y = kCrunchClipSoftKnee +
                  (kCrunchClipSoftCeiling - kCrunchClipSoftKnee) * std::tanh(over);
  return (x >= 0.0f) ? y : -y;
}

float WetDelayBuffer::crunchPre(float x) {
  // The Grit grit stage 0: the asymmetric pre-emphasis. The positive
  // half-cycle rides a small boost, the negative half-cycle a matching cut,
  // both tapering to unity as |x| approaches 1 (hot signals are never grown).
  // Into the asymmetric clipper it stacks even-order INTERMODULATION on the
  // fold's texture -- the dirt is UNEVEN, not symmetric. |gain| <= 1 +
  // kCrunchPreAsym everywhere.
  const float ax = std::fabs(x);
  const float taper = 1.0f - std::fmin(1.0f, ax);
  const float k = 1.0f + kCrunchPreAsym * taper * ((x >= 0.0f) ? 1.0f : -1.0f);
  return x * k;
}

float WetDelayBuffer::crunchFold(float x) {
  // The Grit grit stage 2: the WAVEFOLD -- the metallic edge. Past
  // kCrunchFoldThresh the signal is REFLECTED back into the kCrunchFoldDepth-
  // wide band (out = T - D*tri, a triangle of slope EXACTLY +-1: it folds,
  // never amplifies), so the output is bounded to +-(T) = 0.55 by
  // construction whatever the input. The slope flips at the reflection point
  // and at every band edge -- C0 but never C1 -- which is exactly where the
  // harmonics come from. Deterministic (fmod, no RNG).
  const float ax = std::fabs(x);
  if (ax <= kCrunchFoldThresh)
    return x;  // the unity gate: quiet signal passes untouched
  const float s = (x < 0.0f) ? -1.0f : 1.0f;
  float u = (ax - kCrunchFoldThresh) / kCrunchFoldDepth;
  u = std::fmod(u, 2.0f);
  const float tri = (u <= 1.0f) ? u : 2.0f - u;
  return s * (kCrunchFoldThresh - tri * kCrunchFoldDepth);
}

float WetDelayBuffer::crunchComp(float y, int ch) {
  // The Grit glue compressor ON the feedback sample: a fast-attack envelope
  // follower on |y| (musical release), soft-knee gain above the threshold:
  //   g = 1 / (1 + K * (env/thresh - 1))   for env > thresh, else 1.
  // g <= 1 ALWAYS (no makeup boost), so the loop bound (fbGain <= 0.95)
  // holds; hot recirculating repeats get tamed ("glued") while quiet ones
  // pass untouched, so the repeat train stays present.
  const float ay = std::fabs(y);
  crunchEnv_[ch] += (ay > crunchEnv_[ch] ? crunchAtkA_ : crunchRelA_) *
                    (ay - crunchEnv_[ch]);
  float g = 1.0f;
  if (crunchEnv_[ch] > kCrunchCompThresh) {
    const float over = crunchEnv_[ch] / kCrunchCompThresh - 1.0f;
    g = 1.0f / (1.0f + kCrunchCompK * over);
  }
  return y * g;
}

float WetDelayBuffer::fetCell(float y, int ch) {
  // The FET compressor cell ON the feedback sample (per channel). The
  // detector level is the previous gain applied (the cell sees what the loop
  // actually fed back); fast envelope on |y|, slow envelope on y^2; the
  // gain is the average of the two LUT reads. The makeup envelope (target
  // 1-g, fast attack / 2 s release) rides out to the wet-side stage.
  const float mag = std::fabs(y) * std::fmin(1.0f, fetGrPrev_[ch]);
  fetFast_[ch] += (mag > fetFast_[ch] ? fetFastAtkA_ : fetFastRelA_) *
                  (mag - fetFast_[ch]);
  const float mag2 = mag * mag;
  fetSlow_[ch] += (mag2 > fetSlow_[ch] ? fetSlowAtkA_ : fetSlowRelA_) *
                  (mag2 - fetSlow_[ch]);
  const float nF = (fetFast_[ch] + 1e-6f) * fetInvThr_;
  const float nL =
      (std::sqrt(std::fmax(fetSlow_[ch], 1e-12f)) + 1e-6f) * fetInvThr_;
  const float g = 0.5f * (fetLutAt(fetGrFastLut_, nF) + fetLutAt(fetGrSlowLut_, nL));
  fetGrPrev_[ch] = g;
  const float mTgt = 1.0f - g;
  if (mTgt > fetMk_[ch])
    fetMk_[ch] = mTgt;  // fast attack
  else
    fetMk_[ch] += fetMkRelA_ * (mTgt - fetMk_[ch]);  // slow release
  return y * g;
}

float WetDelayBuffer::optoCell(float y, int ch) {
  // The opto cell ON the feedback sample: 1 ms LED follower -> asymmetric
  // cell charge/release -> a soft knee curve beyond the threshold; the
  // makeup rides optoMk_ to the wet-side stage.
  const float pw = y * y;
  optoLed_[ch] += optoLedA_ * (pw - optoLed_[ch]);
  if (optoLed_[ch] > optoCell_[ch])
    optoCell_[ch] += optoAtkA_ * (optoLed_[ch] - optoCell_[ch]);
  else
    optoCell_[ch] += optoRelA_ * (optoLed_[ch] - optoCell_[ch]);
  const float nn =
      (std::sqrt(std::fmax(optoCell_[ch], 1e-12f)) + 1e-6f) * optoInvThr_;
  float g = 1.0f;
  if (nn > 1.0f) {
    g = 1.0f / (1.0f + (nn - 1.0f) * kOptoDepth);
    y *= g;
  }
  const float mTgt = 1.0f - g;
  if (mTgt > optoMk_[ch])
    optoMk_[ch] = mTgt;
  else
    optoMk_[ch] += optoMkRelA_ * (mTgt - optoMk_[ch]);
  return y;
}

float WetDelayBuffer::bbdPump(float y, int ch) {
  // The NE570-style pump: g = min(1, slow/fast) from the two |y| envelopes,
  // FLOORED at kBBDPumpFloor (still DOWNWARD-only, so the loop stays stable).
  // The old unfloored law ducked each circulating echo's mid-section by ~-10
  // dB (measured echo2/echo1 0.061 vs Standard 0.568 at fb 0.6) -- the "weak
  // BBD" the user reported. The floor caps the duck at -3.1 dB (the pump
  // still moves; the downward-only safety is kept), and a 1.5 s makeup
  // envelope tracks the floored gain so the loop's MEAN loss returns to 0 dB
  // over the program's timescale: repeats 2+ ride at ~fbGain instead of
  // dying. The min(1, g*makeup) clamp keeps the instantaneous product <= 1,
  // so total loop gain stays <= fbGain <= 0.95 < 1 (the stability bound).
  const float ax = std::fabs(y);
  bbdPumpFast_[ch] += bbdFastA_ * (ax - bbdPumpFast_[ch]);
  bbdPumpSlow_[ch] += bbdSlowA_ * (ax - bbdPumpSlow_[ch]);
  float g = bbdPumpSlow_[ch] / std::fmax(bbdPumpFast_[ch], 1e-3f);
  g = std::fmin(1.0f, std::fmax(kBBDPumpFloor, g));
  bbdMkEnv_[ch] += bbdMkA_ * (g - bbdMkEnv_[ch]);
  const float makeup = 1.0f / std::fmax(bbdMkEnv_[ch], kBBDPumpFloor);
  return y * std::fmin(1.0f, g * makeup);
}

uint32_t WetDelayBuffer::xorshift32(uint32_t& s) {
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  return s;
}

float WetDelayBuffer::readTapCubic(const std::vector<float>& buf, int writePos,
                                   float delaySamples) const {
  const float floorDelay = std::floor(delaySamples);
  const int d = static_cast<int>(floorDelay);
  const float frac = delaySamples - floorDelay;
  int a = writePos - d;
  a %= maxSamples_;
  if (a < 0)
    a += maxSamples_;
  if (frac == 0.0f)
    return buf[static_cast<size_t>(a)];  // the linear anchor law, exact
  // The linear law's bracket is (buf[a] -> buf[a-1]) read BACKWARDS in time;
  // the cubic extends the stencil one sample on each side:
  // (x0,x1,x2,x3) = (buf[a+1], buf[a], buf[a-1], buf[a-2]), all wrap-modulo.
  int a1 = a + 1;
  if (a1 >= maxSamples_)
    a1 = 0;
  int b = a - 1;
  if (b < 0)
    b = maxSamples_ - 1;
  int c = a - 2;
  c %= maxSamples_;
  if (c < 0)
    c += maxSamples_;
  return catmullRom(buf[static_cast<size_t>(a1)], buf[static_cast<size_t>(a)],
                    buf[static_cast<size_t>(b)], buf[static_cast<size_t>(c)], frac);
}

int WetDelayBuffer::msToSamples(int ms) const {
  return static_cast<int>(ms * internalRate_ / 1000.0);
}

float WetDelayBuffer::readTap(const std::vector<float>& buf, int writePos,
                              float delaySamples) const {
  const float floorDelay = std::floor(delaySamples);
  const int d = static_cast<int>(floorDelay);
  const float frac = delaySamples - floorDelay;
  // True modulo wrap: the caller clamps delaySamples to the line capacity,
  // so writePos - d lands in (-maxSamples_, maxSamples_) and one wrap
  // suffices (the old int read's single += was equivalent for integer
  // offsets; the modulo also survives any future caller that forgets).
  int a = writePos - d;
  a %= maxSamples_;
  if (a < 0)
    a += maxSamples_;
  if (frac == 0.0f)
    return buf[static_cast<size_t>(a)];
  int b = a - 1;
  if (b < 0)
    b = maxSamples_ - 1;
  return buf[static_cast<size_t>(a)] +
         frac * (buf[static_cast<size_t>(b)] - buf[static_cast<size_t>(a)]);
}

}  // namespace rackdelay
