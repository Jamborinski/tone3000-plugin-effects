#include "SpringReverb.h"

#include "FastWaveTables.h"

#include <cmath>

namespace fw = t3k::fastwave;
namespace spm = t3k::spring;

namespace {

//------------------------------------------------------------------------
// Character-pass constants (SpringReverb-local). Deliberately NOT in
// SpringTankMath.h: its constants are bit-identity-gated for RackReverb's
// SpringStage, which must not change. Ground truth: the measured BX15 beds
// (research/ir-refs/Springs/NEVO - AKG BX15/, 23 wavs; probe:
// test/src/spring_reverb_bx15_probe.cpp) -- 125 Hz / 500 Hz humps, 250 Hz
// notch, -34 dB @ 4 kHz roll-off, sustained 17-27 dB crest.
//------------------------------------------------------------------------

// Size-scaled density comb (item 1): the smear delay is a fraction of the
// coil's own (rate- and pitch-scaled) delay length instead of the fixed
// 223/307-sample recipe defaults, so the spectral smear scales with Size.
// A/B alternation per coil keeps the two coil groups decorrelated.
constexpr double kDensityFracCoilA = 0.10;  // even coils
constexpr double kDensityFracCoilB = 0.14;  // odd coils

// Multi-band loop damping (item 2): one-pole crossover frequencies and the
// per-band damping law. Low band stays open (the tank's bloom); mid loses
// damping*0.5; high loses (1-damping)^2 per pass (damping=0.99 -> ~-80 dB
// at the top by 4 kHz; damping=0 -> full range, passthrough).
constexpr double kCrossLowHz = 350.0;
constexpr double kCrossMidHz = 2500.0;

// Level envelope follower (item 5): ~5 ms attack / ~75 ms release one-poles;
// the envelope adds up to kEnvDampScale of damping at full level and scales
// the even-order (asymmetric) saturation term.
constexpr double kEnvAttackSec = 0.005;
constexpr double kEnvReleaseSec = 0.075;
constexpr double kEnvDampScale = 0.35;
constexpr double kAsymAmount = 0.08;      // max even-order term at env=1
constexpr double kAsymDcTauSec = 0.5;     // the even term's DC-estimate time constant

// LF boom resonator (item 3): shared state-variable bandpass. FIXED at
// 125 Hz (not size-scaled): the beds' hump sits at 125 Hz in every one of
// the 23 recordings -- the boom is a transducer/tank property, not a
// delay-length property -- and a fixed f0 keeps the resonator's coefficients
// constant across Size glides. kBoomAmount is the normalized peak gain
// (the SVF bandpass peak is Q, so the output is scaled by kBoomAmount/Q).
constexpr double kBoomHz = 125.0;
constexpr double kBoomQ = 30.0;
constexpr double kBoomAmount = 1.0;

// Ting / splash path (item 4): per-coil normalized SVF bandpass fed from the
// PRE-diffusion tap (post-comb, pre-cascade), so the ting survives any stage
// count. Its own decay loop runs at kSplashFbScale * feedback (0.3-0.5x the
// main feedback, as specced); the BP peak is normalized by invQ so the loop
// gain stays <= kSplashFbScale * kResonanceScale < 1 (unconditionally stable).
// kSplashAmount scales the ting summed into the coil output AFTER the tank
// saturation (outside the feedback loop -- a Q-peak bandpass inside the loop
// would run away at feedback ~1).
constexpr double kSplashHz = 3000.0;
constexpr double kSplashQ = 8.0;
constexpr double kSplashFbScale = 0.4;
constexpr double kSplashAmount = 0.2;

}  // namespace

//==============================================================================
// SpringLine
//==============================================================================
void SpringReverb::SpringLine::prepare(double sampleRate, int maxDelay,
                                       int maxDensity) {
  // Rate-dependent character-pass coefficients (computed once; a same-rate
  // re-prepare reproduces them identically). The one-pole crossover
  // coefficients use alpha = 1 - exp(-2*pi*f/sr); the SVF uses g =
  // tan(pi*f/sr), which is the bilinear-consistent warping of the analog
  // prototype (rate-invariant corner).
  crossLowCoef = static_cast<float>(1.0 - std::exp(-2.0 * M_PI * kCrossLowHz / sampleRate));
  crossMidCoef = static_cast<float>(1.0 - std::exp(-2.0 * M_PI * kCrossMidHz / sampleRate));
  splashG = static_cast<float>(std::tan(M_PI * kSplashHz / sampleRate));  splashK = static_cast<float>(1.0 / kSplashQ);
  splashInvQ = static_cast<float>(1.0 / kSplashQ);
  asymDcCoef = static_cast<float>(1.0 - std::exp(-1.0 / (kAsymDcTauSec * sampleRate)));
  densityCap = maxDensity;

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
  hpMem = 0.0f;
  lastOut = 0.0f;
  crossLowMem = 0.0f;
  crossMidMem = 0.0f;
  splashLow = 0.0f;
  splashBand = 0.0f;
  splashRing = 0.0f;
  asymDcMem = 0.0f;
  for (auto& a : allpasses)
    a.mem = 0.0f;
}

void SpringReverb::SpringLine::reset() {
  clearSignalState();
  std::memset(coeffs.data(), 0, sizeof(float) * coeffs.size());
}

float SpringReverb::SpringLine::process(float in, float feedback,
                                        float lfoIncrement, float glideCoef,
                                        float env) {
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
  glideDensity += glideCoef * (targetDensity - glideDensity);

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
  // Character pass (item 1): the comb delay is a fraction of this coil's own
  // delay length (set in setParams), glided here so a Size step moves the
  // smear read point smoothly instead of jumping it.
  constexpr float densityB1 = static_cast<float>(spm::kDensitySmearCoef);
  const float densDelay =
      juce::jlimit(1.0f, static_cast<float>(densityCap - 1), glideDensity);
  const float delayOut = densityDelay.popSample(0, densDelay);
  const float y = out + densityB1 * delayOut;
  densityDelay.pushSample(0, y);
  out = delayOut - densityB1 * y;

  // --- Ting / splash tap (character pass, item 4) ---
  // Pre-diffusion band (post-comb, PRE-cascade): a normalized SVF bandpass
  // with its own short decay loop (splashFb = kSplashFbScale * feedback), so
  // the metallic ting survives at any stage count. Added to the output AFTER
  // the saturation below -- outside the feedback loop, where the loop gain is
  // bounded by splashFb < 1 and cannot run away.
  {
    const float svDrive = out + splashFb * splashRing;
    const float sv3 = svDrive - splashLow - splashK * splashBand;
    const float sv1 = splashBand + splashG * sv3;
    const float sv2 = splashLow + splashG * sv1;
    splashBand = sv1;
    splashLow = sv2;
    splashRing = sv1 * splashInvQ;  // normalized: the BP peak gain is ~1
  }

  // --- Allpass dispersion chain ---
  for (int i = 0; i < numStages; ++i)
    out = allpasses[static_cast<size_t>(i)].process(
        out, coeffs[static_cast<size_t>(i)]);

  // --- Multi-band loop damping (character pass, item 2) ---
  // Two one-pole crossovers (kCrossLowHz / kCrossMidHz) split the dispersed
  // signal; the bands recombine with the damping law: low open (the tank's
  // bloom), mid = 1 - damping*0.5, high = (1-damping)^2. The level envelope
  // (item 5a) adds up to kEnvDampScale of damping on hard attacks; the sum
  // low + mid + high == out exactly, and at damping = 0 all gains are 1.
  const float damp = juce::jmin(static_cast<float>(spm::kDampingCeiling),
                                baseDamping + static_cast<float>(kEnvDampScale) * env);
  const float dc = 1.0f - damp;
  crossLowMem += crossLowCoef * (out - crossLowMem);
  crossMidMem += crossMidCoef * (out - crossMidMem);
  const float lowBand = crossLowMem;
  const float midBand = crossMidMem - crossLowMem;
  const float highBand = out - crossMidMem;
  out = lowBand + (0.5f + 0.5f * dc) * midBand + (dc * dc) * highBand;

  // --- Soft saturation + level-dependent asymmetry (character pass, item 5b) ---
  // (tanhSat: FastWaveTables.h table tanh, max abs error 1.5e-6 vs std::tanh
  // over [-8,8], clamped tails.) At high envelope an even-order term (sat^2)
  // bends the curve asymmetric -- the metallic "bite" of a hard-struck tank;
  // its slow DC estimate is subtracted so the asymmetry never leaves an offset.
  // Symmetric (the stock tanh) at env = 0.
  const float sat = fw::tanhSat(out * static_cast<float>(spm::kTankDriveAmount));
  const float even = (static_cast<float>(kAsymAmount) * env) * sat * sat;
  asymDcMem += asymDcCoef * (even - asymDcMem);
  out = sat + even - asymDcMem;

  lastOut = out;  // the feedback loop sees the tank proper (no ting)
  return out + static_cast<float>(kSplashAmount) * splashRing;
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

  // Character pass (items 3/5): the boom resonator's rate-dependent SVF
  // coefficients (g = tan(pi*f/sr), rate-invariant corner) and a zeroed
  // resonator/envelope state -- a re-prepare restarts the tank, so its
  // shared drive-side state must restart with it.
  boomG = static_cast<float>(std::tan(M_PI * kBoomHz / sampleRate_));
  boomK = static_cast<float>(1.0 / kBoomQ);
  boomScale = static_cast<float>(kBoomAmount / kBoomQ);
  boomLow = 0.0f;
  boomBand = 0.0f;
  envMem = 0.0f;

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
  boomLow = 0.0f;
  boomBand = 0.0f;
  envMem = 0.0f;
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

  // The density comb delay is NOT the original's fixed default: it is a
  // fraction of each coil's own target delay -- 0.10 on even coils, 0.14 on
  // odd (kDensityFracCoilA/B below) -- clamped to the density capacity.
  // Since targetDelay is rate- and pitch-scaled and spread-fanned, the smear
  // follows the tank length (deeper pitch = longer smear).
  const int safeCoils = juce::jmin(activeCoils_, SpringReverb::kMaxCoils);
  const float effectiveDamping = static_cast<float>(
      spm::effectiveDamping(params_.damping,
                            static_cast<double>(pitchDampingOffset)));

  for (int c = 0; c < SpringReverb::kMaxCoils; ++c) {
    auto& s = springs_[static_cast<size_t>(c)];

    s.numStages = stages_;
    s.baseDamping = effectiveDamping;
    s.splashFb = static_cast<float>(kSplashFbScale) * feedback_;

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

    // Density comb delay (character pass, item 1): a fraction of this coil's
    // own (rate- and pitch-scaled, spread-fanned, capacity-clamped) delay
    // length, A/B alternating per coil, clamped to the allocated density
    // capacity. Glided per-sample in process() (Size steps cannot jump it).
    const double densFrac = (c % 2) ? kDensityFracCoilB : kDensityFracCoilA;
    s.targetDensity = static_cast<float>(juce::jlimit(
        1.0, static_cast<double>(densityCapacity_ - 1),
        densFrac * static_cast<double>(s.targetDelay)));
    // No densityDelay.setDelay() here: the comb is read with an explicit
    // per-sample delay in SpringLine::process() (the glided densDelay), so
    // the line's stored delay is never consulted -- and writing it here would
    // be a message-thread poke into the DelayLine internals for no effect.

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
    s.glideDensity = s.targetDensity;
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
  // In a mono buffer (stereo-chain lane) this lane renders ONLY its own coil
  // group (lane 0 -> even coils, lane 1 -> odd -- the documented setLane
  // contract), so the two lanes stay wide; every coil still runs to keep the
  // cross-coupling ring intact, only the sum is split. In a 2-channel buffer
  // the split is the usual L/R (even -> L, odd -> R) and the lane hint is
  // inert.
  const bool stereoOut = isStereo;
  // Reviewer P2-iii: with a single coil, lane 1's group {(c%2)==1} is empty
  // and the lane would render pure silence in a mono buffer. When the lane's
  // group is empty (only possible at safeCoils < 2), fall back to summing
  // ALL active coils for that lane instead.
  const bool laneGroupEmpty = (lane_ > 0) && (safeCoils < 2);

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
  // Character pass (item 5): the level envelope's attack/release one-pole
  // coefficients, computed once per block.
  const float envAttack =
      static_cast<float>(1.0 - std::exp(-1.0 / (kEnvAttackSec * sampleRate_)));
  const float envRelease =
      static_cast<float>(1.0 - std::exp(-1.0 / (kEnvReleaseSec * sampleRate_)));
  // Width: an M/S reshape of the wet stereo sum. Character-pass law (item
  // 9a): g = 2*width up to unity at width=0.5 (bit-identical passthrough),
  // then g = 1 + (width - 0.5) beyond -- so width=1 extends to g=1.5 instead
  // of the old g=2 (the old top end over-extended the side and pulled the
  // tank out of the mono-compatible range). 0 = mono, 0.5 = unity, 1 = 1.5x.
  // Mono buffers have no side component: no-op there.
  const float wg = static_cast<float>(
      params_.width <= 0.5 ? params_.width * 2.0
                           : 1.0 + (params_.width - 0.5));
  constexpr float kInputDrive = static_cast<float>(spm::kInputDrive);  // the tank drive (the original's 0.5*1.5)

  for (int i = 0; i < numSamples; ++i) {
    // Feedback glide (audit fix 2): one-pole toward the setParams target.
    fb += glideCoef * (feedback_ - fb);

    const float inL = outL[i];
    const float inR = outR ? outR[i] : inL;
    // Audit fix 7 at the engine gate: a non-finite host sample is treated as
    // silence HERE, so the poison can never reach the boom resonator or the
    // envelope follower (their state would latch NaN and never recover). The
    // per-line guard inside SpringLine::process stays for direct calls.
    float midSum = inL + inR;
    if (!std::isfinite(midSum))
      midSum = 0.0f;
    const float driveIn = fw::tanhSat(midSum * kInputDrive);

    // LF boom resonator (character pass, item 3): ONE shared SVF bandpass on
    // the mid drive (fixed 125 Hz -- the beds' hump), added into every coil's
    // input PRE-loop: the hard-attack low bloom that feeds the tank instead
    // of sitting on top of it.
    const float bv3 = driveIn - boomLow - boomK * boomBand;
    const float bv1 = boomBand + boomG * bv3;
    const float bv2 = boomLow + boomG * bv1;
    boomBand = bv1;
    boomLow = bv2;
    const float boom = bv1 * boomScale;

    // Level envelope (character pass, item 5): peak follower of |driveIn|,
    // ~5 ms attack / ~75 ms release. Smoothed by construction, so the
    // per-sample damping / saturation modulation it drives cannot zipper.
    const float level = std::fabs(driveIn);
    envMem += (level > envMem ? envAttack : envRelease) * (level - envMem);

    float sumL = 0.0f;
    float sumR = 0.0f;

    for (int c = 0; c < safeCoils; ++c) {
      auto& spring = springs_[static_cast<size_t>(c)];
      const int prevIdx = (c == 0) ? (safeCoils - 1) : (c - 1);
      const float coupled =
          driveIn + boom + springs_[static_cast<size_t>(prevIdx)].lastOut * xc;
      const float out =
          spring.process(coupled, fb, lfoInc, glideCoef, envMem);

      if (stereoOut) {
        if (c % 2)
          sumR += out;
        else
          sumL += out;
      } else if (laneGroupEmpty || (c % 2) == lane_) {
        // Mono buffer (stereo-chain lane): this lane sums only its own coil
        // group (item 9b), matching the stereo path's per-channel level.
        // P2-iii fallback: when the lane's group is empty (single coil, lane
        // 1), every coil feeds the lane so it still renders.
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
