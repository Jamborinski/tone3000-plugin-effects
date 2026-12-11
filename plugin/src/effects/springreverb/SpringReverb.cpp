#include "SpringReverb.h"

#include "FastWaveTables.h"

#include <cmath>

namespace fw = t3k::fastwave;
namespace spm = t3k::spring;

//==============================================================================
// SpringLine
//==============================================================================
void SpringReverb::SpringLine::prepare(double sampleRate, int maxDelay,
                                       int maxDensity) {
  // Audit fix 11: no hardcoded maximumBlockSize -- the JUCE fork's
  // DelayLine::prepare (juce_DelayLine.cpp) only reads numChannels and
  // sampleRate, so a stale 1024 would be a latent overrun if it ever started
  // mattering. Audit fix 4: a re-prepare with unchanged rate AND sizes skips
  // the re-alloc + reset so the line contents survive (oversample toggles
  // keep the tank running).
  if (prepared && preparedSampleRate == sampleRate &&
      preparedMaxDelay == maxDelay && preparedMaxDensity == maxDensity)
    return;

  juce::dsp::ProcessSpec spec;
  spec.sampleRate = sampleRate;
  spec.numChannels = 1;

  delay.setMaximumDelayInSamples(maxDelay);
  delay.prepare(spec);

  densityDelay.setMaximumDelayInSamples(maxDensity);
  densityDelay.prepare(spec);

  prepared = true;
  preparedSampleRate = sampleRate;
  preparedMaxDelay = maxDelay;
  preparedMaxDensity = maxDensity;
  reset();
}

void SpringReverb::SpringLine::clearSignalState() {
  delay.reset();
  densityDelay.reset();
  // The seeded phase offset survives: a reset returns the LFO to its
  // per-coil decorrelated start, not to a lockstep zero (audit fix 5).
  lfoPhase = static_cast<double>(lfoPhaseOffset);
  dampingMem = 0.0f;
  hpMem = 0.0f;
  lastOut = 0.0f;
  for (auto& a : allpasses)
    a.mem = 0.0f;
}

void SpringReverb::SpringLine::reset() {
  clearSignalState();
  std::memset(coeffs.data(), 0, sizeof(float) * coeffs.size());
}

float SpringReverb::SpringLine::process(float in, float feedback,
                                        float lfoIncrement, float glideCoef) {
  // Audit fix 7: a non-finite host sample must not poison the feedback loop
  // permanently -- treat it as 0 and clear this line's state so the tank
  // recovers instead of ringing NaN forever.
  if (!std::isfinite(in)) {
    clearSignalState();
    return 0.0f;
  }

  // --- Parameter smoothing (audit fix 2): one-pole glide toward the
  // setParams targets (the coefficient is computed once per block by the
  // caller; no allocation, coil count / mode still step behind the block
  // fade). ---
  glideDelay += glideCoef * (targetDelay - glideDelay);
  glideDepth += glideCoef * (targetDepth - glideDepth);

  // --- LFO (branch-free wrap) ---
  // lfoIncrement is cycles-per-sample (lfoRate Hz / sample rate), precomputed
  // per block by the caller. The per-coil seeded detune (audit fix 5) keeps
  // the coils from modulating in lockstep. The phase accumulates in double
  // (audit fix 6): a float accumulator stalls on ULPs when lfoRate/sr is tiny.
  // (Historical: the old `lfoRate * sr` jumped the phase 48000x too far each
  // sample; the random modDelay then indexed past the coil delay line -- a
  // latent heap OOB.)
  lfoPhase += static_cast<double>(lfoIncrement) *
              static_cast<double>(rateDetune);
  lfoPhase -= std::floor(lfoPhase);
  // sinPhase takes cycles in [0,1) -- the floor wrap above guarantees it.
  // (Wavetable sine, FastWaveTables.h: max abs error 1.2e-6 vs std::sin.)
  const float lfo = fw::sinPhase(static_cast<float>(lfoPhase));

  // --- Modulated delay tap (clamped to a safe range) ---
  const float modDelay =
      juce::jlimit(1.0f, maxSafeDelay, glideDelay + lfo * glideDepth);

  // --- Feedback + DC block (the spring's high-frequency "splash" control) ---
  const float feedbackSig = lastOut * feedback;
  hpMem += static_cast<float>(spm::kDcBlockCoef) * (feedbackSig - hpMem);
  const float inner = in + feedbackSig - hpMem;

  // --- Delay line ---
  delay.pushSample(0, inner);
  float out = delay.popSample(0, modDelay);

  // --- Density comb (pre-diffusion smear) ---
  // (The fixed smear coefficient is the shared tank constant
  // t3k::spring::kDensitySmearCoef, shared with RackReverb's SpringStage.)
  constexpr float densityB1 = static_cast<float>(spm::kDensitySmearCoef);
  const float delayOut = densityDelay.popSample(0);
  const float y = out + densityB1 * delayOut;
  densityDelay.pushSample(0, y);
  out = delayOut - densityB1 * y;

  // --- Allpass dispersion chain ---
  for (int i = 0; i < numStages; ++i)
    out = allpasses[static_cast<size_t>(i)].process(
        out, coeffs[static_cast<size_t>(i)]);

  // --- Damping (one-pole low-pass) ---
  dampingMem += dampingCoeff * (out - dampingMem);
  out = dampingMem;

  // --- Soft saturation (the spring's metallic drive) ---
  // (tanhSat: FastWaveTables.h table tanh, max abs error 1.5e-6 vs std::tanh
  // over [-8,8], clamped tails.)
  out = fw::tanhSat(out * static_cast<float>(spm::kTankDriveAmount));

  lastOut = out;
  return out;
}

//==============================================================================
// SpringReverb
//==============================================================================
const char* SpringReverb::modeName(int mode) {
  static const char* names[kNumModes] = {"Standard", "Tape"};
  return names[juce::jlimit(0, kNumModes - 1, mode)];
}

void SpringReverb::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;

  // Audit fix 1: the sample-count constants are specified at 48 kHz; the
  // chain prepares at 48000 x oversampleFactor (Processor.cpp), so scale the
  // capacities by rate/48000 or oversampling retimes the spring 2-8x faster
  // (the same conversion RackReverb's SpringStage does, reverbbuffer.cpp).
  const double rateScale = sampleRate_ / 48000.0;
  delayCapacity_ = static_cast<int>(
      std::lround(static_cast<double>(SpringReverb::kDelayCapacity) * rateScale));
  densityCapacity_ = static_cast<int>(
      std::lround(static_cast<double>(SpringReverb::kDensityMaxSamples) * rateScale));

  for (auto& s : springs_)
    s.prepare(sampleRate_, delayCapacity_, densityCapacity_);

  // Audit fix 4: the random character is drawn ONCE; toggling oversampling /
  // sample rate re-prepares (keeping contents where the sizes allow) without
  // changing the spring's identity. reseedSprings() forces a re-draw.
  if (!coeffsSeeded_) {
    randomizeSprings();
    coeffsSeeded_ = true;
  }

  glidePrimed_ = false;  // a re-prepare re-snaps the glide state below.
  setParams(params_);
}

void SpringReverb::reset() {
  for (auto& s : springs_)
    s.reset();
}

void SpringReverb::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void SpringReverb::setParams(const Params& p) {
  params_ = p;
  // Clamp every stored param to 0..1 (the round-trip gate's clamp range).
  params_.size = juce::jlimit(kMinParam, kMaxParam, p.size);
  params_.resonance = juce::jlimit(kMinParam, kMaxParam, p.resonance);
  params_.damping = juce::jlimit(kMinParam, kMaxParam, p.damping);
  params_.coupling = juce::jlimit(kMinParam, kMaxParam, p.coupling);
  params_.spread = juce::jlimit(kMinParam, kMaxParam, p.spread);
  params_.pitch = juce::jlimit(kMinParam, kMaxParam, p.pitch);
  params_.coils = juce::jlimit(kMinParam, kMaxParam, p.coils);
  params_.stages = juce::jlimit(kMinParam, kMaxParam, p.stages);
  params_.modRate = juce::jlimit(kMinParam, kMaxParam, p.modRate);
  params_.modDepth = juce::jlimit(kMinParam, kMaxParam, p.modDepth);
  params_.width = juce::jlimit(kMinParam, kMaxParam, p.width);

  if (sampleRate_ <= 0.0)
    return;  // not prepared yet; process() is a no-op until prepare().

  activeCoils_ = spm::coilsFromNorm(params_.coils);

  stages_ = spm::stagesFromNorm(params_.stages);
  // Audit fix 1: the base delay is specified at 48 kHz -- scale by rate so
  // the spring keeps its TIME at any prepared rate (RackReverb precedent).
  const double rateScale = sampleRate_ / 48000.0;
  baseDelay_ = spm::sizeToSamples(params_.size) * rateScale;
  // pitch: -32..+32 semitones -> delay-length scale (lower = longer/deeper).
  pitchScale_ = spm::pitchScaleFromSemitones(spm::pitchToSemitones(params_.pitch));
  const float pitchDampingOffset =
      static_cast<float>(spm::pitchDampingOffset(pitchScale_));

  // Feedback: resonance 0..1 -> 0..~1.05 (a little self-oscillation headroom),
  // minus a coupling-dependent bleed (more coupling = more inter-coil energy,
  // so pull the per-coil feedback down to stay stable).
  feedback_ = static_cast<float>(
      spm::feedbackFromResonance(params_.resonance, params_.coupling));
  xCouple_ = static_cast<float>(spm::crossCoupleFromCoupling(params_.coupling));

  // Tape mode: a small, dark, fast spring character. Reshape the derived
  // constants so the per-coil targets below pick them up.
  if (params_.mode >= 1) {
    baseDelay_ = spm::tapeBaseDelay(baseDelay_, rateScale);
    feedback_ = spm::tapeFeedbackClamp(feedback_);
    activeCoils_ = juce::jlimit(2, 3, activeCoils_);
    // Diffusion stays live in tape mode (the anti-metallic control); the null
    // sweep bounded the safe allpass depth to 24 stages, so map the 0..1 param
    // linearly onto 0..24 instead of the mode-0 1..256 scale.
    stages_ = juce::jlimit(0, 24,
                           static_cast<int>(std::lround(params_.stages * 24.0)));
  }

  // Audit fix 10 (reviewer P2-1): when the coil count drops, clear the
  // retired lines' signal state (delay contents + mems) so re-enabling Coils
  // cannot burst a stale tail. MUST run after the tape-mode clamp above:
  // entering Tape (coils=7 -> clamped 3) retires lines 3-6 immediately, so
  // returning to Standard finds them empty instead of bursting their frozen
  // tails. Safe here: setParams runs off the audio thread under chainMutex.
  for (int c = activeCoils_; c < prevActiveCoils_; ++c)
    springs_[static_cast<size_t>(c)].clearSignalState();
  prevActiveCoils_ = activeCoils_;

  // Modulation: rate 0..1 -> 0..100 Hz (quadratic: slow at the low end);
  // depth 0..1 -> a fraction (0..0.5) of the base delay. Tape mode forces the
  // per-coil delay modulation off: the wobble read as a "modulated" spring,
  // and the reference recipe uses zero modulation.
  if (params_.mode >= 1) {
    lfoRate_ = 0.0f;
    lfoDepth_ = 0.0f;
  } else {
    lfoRate_ = static_cast<float>(spm::modRateHz(params_.modRate));
    lfoDepth_ = static_cast<float>(spm::modDepthFraction(params_.modDepth));
  }

  // Per-coil level normalization (keep the sum in range as coils are added).
  normFactor_ = static_cast<float>(spm::coilNormFactor<double>(activeCoils_));

  // The density comb delay is fixed at the original's defaults (specified at
  // 48 kHz, scaled by rate per audit fix 1), scaled by pitch (deeper pitch =
  // longer smear), alternating A/B per coil.
  const int safeCoils = juce::jmin(activeCoils_, SpringReverb::kMaxCoils);
  const float effectiveDamping = static_cast<float>(
      spm::effectiveDamping(params_.damping,
                            static_cast<double>(pitchDampingOffset)));

  for (int c = 0; c < SpringReverb::kMaxCoils; ++c) {
    auto& s = springs_[static_cast<size_t>(c)];

    s.numStages = stages_;
    s.dampingCoeff = 1.0f - effectiveDamping;

    // Spread: the coil lengths fan out around the base length.
    const float spreadFactor =
        spm::spreadFanFactor(c, safeCoils, static_cast<float>(params_.spread));
    // Clamp the derived delays to the (rate-scaled) allocated capacity so the
    // pitch scale can never push a read tap past the delay-line size (JUCE
    // asserts on an out-of-range or non-positive delay).
    const int cap = delayCapacity_ - 1;
    s.targetDelay = static_cast<float>(
        spm::coilTargetDelay(baseDelay_, pitchScale_, spreadFactor, cap));
    s.targetDepth = static_cast<float>(
        spm::modDepthSamples(baseDelay_, static_cast<double>(lfoDepth_), pitchScale_));
    s.maxSafeDelay = static_cast<float>(juce::jlimit(
        static_cast<double>(s.targetDelay), static_cast<double>(cap),
        baseDelay_ * pitchScale_ * 1.5 + rateScale));

    // Density comb delay (A/B alternating per coil), pitch-scaled, at this
    // rate (audit fix 1).
    const double baseDens = (c % 2) ? spm::kDensityCoilB : spm::kDensityCoilA;
    s.densityDelay.setDelay(static_cast<float>(spm::densityDelaySamples(
        baseDens, rateScale, pitchScale_, densityCapacity_ - 1)));

    // Cache this coil's dispersion coefficients (its randomized allpass curve).
    for (int i = 0; i < SpringReverb::kMaxStages; ++i)
      s.coeffs[static_cast<size_t>(i)] = allCoilCoeffs_[static_cast<size_t>(c)][static_cast<size_t>(i)];
  }

  // Audit fix 2: the first setParams after prepare() snaps the smoothing
  // state to the targets (no glide at startup / re-prepare); afterwards the
  // targets glide per-sample in process().
  if (!glidePrimed_)
    snapGlideTargets();
}

void SpringReverb::snapGlideTargets() {
  for (auto& s : springs_) {
    s.glideDelay = s.targetDelay;
    s.glideDepth = s.targetDepth;
  }
  fbGlide_ = feedback_;
  glidePrimed_ = true;
}

int SpringReverb::latencySamples() const {
  // Like the other model-less effects, the spring sum is a WET blend against
  // the untouched dry: the internal delay lines don't shift the dry path, so
  // the block reports zero sample latency.
  return 0;
}

void SpringReverb::randomizeSprings() {
  // Each coil gets a gently curved allpass-coefficient profile with a little
  // per-stage variance -- the "Random Allpass" character of the original.
  // The curve math is shared with RackReverb's SpringStage (SpringTankMath.h);
  // the DRAW source is this effect's policy: juce::Random, in (coil, stage)
  // order so reseedSprings() determinism (the bit-identity tests) holds.
  const int numStages = SpringReverb::kMaxStages;

  allCoilCoeffs_.assign(SpringReverb::kMaxCoils,
                        std::vector<float>(numStages, 0.7f));
  for (int c = 0; c < SpringReverb::kMaxCoils; ++c) {
    spm::fillCoilCoefCurve(allCoilCoeffs_[static_cast<size_t>(c)].data(),
                           numStages, &spm::coilCurveSq,
                           [this] { return random_.nextFloat(); });
  }

  // Audit fix 5: seeded per-coil LFO phase offsets + a small rate detune so
  // the coils do not modulate in lockstep. Drawn from the SAME stream as the
  // coeffs, so reseedSprings() determinism (the bit-identity tests) holds.
  for (int c = 0; c < SpringReverb::kMaxCoils; ++c) {
    auto& s = springs_[static_cast<size_t>(c)];
    s.lfoPhaseOffset = random_.nextFloat();
    s.rateDetune = 1.0f + (random_.nextFloat() * 2.0f - 1.0f) * 0.04f;  // +-4%
    s.lfoPhase = static_cast<double>(s.lfoPhaseOffset);
  }
}

void SpringReverb::reseedSprings(uint32_t seed) {
  random_.setSeed(seed);
  randomizeSprings();
  // Audit fix 3: refresh the cached per-coil coeffs (normally re-copied by
  // setParams) so calling reseedSprings() alone is not a no-op.
  if (sampleRate_ > 0.0)
    setParams(params_);
}

void SpringReverb::process(juce::AudioBuffer<float>& buffer) {
  if (sampleRate_ <= 0.0 || activeCoils_ <= 0)
    return;

  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  const int safeCoils = juce::jmin(activeCoils_, SpringReverb::kMaxCoils);
  const bool isStereo = numChannels > 1;
  // In a mono buffer (stereo-chain lane) the two coil groups still split by
  // the lane hint so the two lanes stay wide; in a 2-channel buffer the split
  // is the usual L/R.
  const bool stereoOut = isStereo;

  auto* outL = buffer.getWritePointer(0);
  auto* outR = (numChannels > 1) ? buffer.getWritePointer(1) : nullptr;

  const float xc = xCouple_ * (lane_ > 0 ? -1.0f : 1.0f);  // lane phase flips the couple
  const float norm = normFactor_;
  // Audit fix 2: per-sample one-pole glide coefficients toward the setParams
  // targets (~35 ms time constant, within the audited 20-50 ms window),
  // computed once per block -- no allocation. fb glides here (block-level);
  // each line glides its delay/depth targets inside process().
  constexpr double kGlideTauSec = 0.035;
  const float glideCoef = static_cast<float>(
      1.0 - std::exp(-1.0 / (kGlideTauSec * sampleRate_)));
  float fb = fbGlide_;
  // The LFO increment (cycles/sample) is rate-invariant per block; the
  // per-coil detune rides on top inside the line (audit fix 5).
  const float lfoInc = lfoRate_ / static_cast<float>(sampleRate_);
  // Width: an M/S reshape of the wet stereo sum (same law as RetroReverb):
  // g = 2*width, so 0.5 = unity (g = 1, bit-identical), 0 = mono (g = 0),
  // 1 = extended (g = 2). Mono buffers have no side component: no-op there.
  const float wg = static_cast<float>(params_.width * 2.0);
  constexpr float kInputDrive = static_cast<float>(spm::kInputDrive);  // the tank drive (the original's 0.5*1.5)

  for (int i = 0; i < numSamples; ++i) {
    // Feedback glide (audit fix 2): one-pole toward the setParams target.
    fb += glideCoef * (feedback_ - fb);

    const float inL = outL[i];
    const float inR = outR ? outR[i] : inL;
    const float driveIn = fw::tanhSat((inL + inR) * kInputDrive);

    float sumL = 0.0f;
    float sumR = 0.0f;

    for (int c = 0; c < safeCoils; ++c) {
      auto& spring = springs_[static_cast<size_t>(c)];
      const int prevIdx = (c == 0) ? (safeCoils - 1) : (c - 1);
      const float coupled =
          driveIn + springs_[static_cast<size_t>(prevIdx)].lastOut * xc;
      const float out = spring.process(coupled, fb, lfoInc, glideCoef);

      if (stereoOut) {
        if (c % 2)
          sumR += out;
        else
          sumL += out;
      } else {
        // Mono buffer: sum all coils into the single channel.
        sumL += out;
      }
    }

    outL[i] = sumL * norm;
    if (outR) {
      float r = sumR * norm;
      float l = outL[i];
      if (wg != 1.0f) {
        const float mid = 0.5f * (l + r);
        const float side = 0.5f * (l - r);
        l = mid + wg * side;
        r = mid - wg * side;
        outL[i] = l;
      }
      outR[i] = r;
    }
  }
}
