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

//------------------------------------------------------------------------
// Modulation retune constants (user-reported "wonky/random" wobble).
// Deliberately SpringReverb-local: spm::modRateHz (norm^2 * 100 Hz) and
// spm::modDepthFraction (norm * 0.5 of the base delay) are shared with
// RackReverb's SpringStage AND pinned bit-for-bit by the 964db018 Classic
// goldens (which include modRate > 0 param sets), so they must not change.
// Classic keeps the legacy law verbatim -- the vintage tremolo top end is a
// documented quirk of the gated recipe; Standard/Lush get the musical
// retune below.
//------------------------------------------------------------------------

// Standard/Lush rate law: norm^2 * 8 Hz keeps the FULL dial inside the
// spring-drift band (10% -> 0.08 Hz, 50% -> 2 Hz, 100% -> 8 Hz). The legacy
// law put 25-100 Hz (audio-rate tremolo, not spring wobble) at/above mid-
// dial.
constexpr double kSpringModRateMaxHz = 8.0;

// Standard/Lush depth cap: the LFO-modulated tap travel is limited to this
// many milliseconds (rate-scale aware -- converted to samples at the
// prepared rate) instead of up to 0.5 * baseDelay (+-8 ms at the default
// size, +-16.7 ms at max -- the tap slewed faster than real time: extreme
// FM wobble, not spring drift). Gated on the LFO actually moving and applied
// to the derived depth target in setParams -- see the modulation block for
// why (the rate-0 frozen offset is static character, pinned by the Classic
// goldens' prepare-time glide snap and by RateScalingEqualDuration).
constexpr double kSpringLfoDepthCapMs = 2.0;

// Per-coil LFO rate-detune span (audit fix 5): the raw draw is +-4%; the
// retuned modes scale the deviation by this factor (-> +-1% -- at musical
// rates the wider scatter read as random chorusing). Classic keeps the full
// +-4% (bit-identity gated).
constexpr float kSpringDetuneSpanRetuned = 0.25f;

//------------------------------------------------------------------------
// Lush tank (kLush) constants. Deliberately SpringReverb-local (the same
// rule as the character-pass constants above): SpringTankMath.h's values are
// bit-identity-gated for RackReverb's SpringStage and must not change.
//------------------------------------------------------------------------

// Line lengths in ms at 48 kHz (rate-scaled in prepare(), the same
// conversion the coil lines do). Prime-ish values keep the four lines from
// ringing in lockstep.
constexpr double kTankLineMs[4] = {97.0, 127.0, 163.0, 211.0};
// Loop gain: < 1 with the orthogonal Hadamard matrix -> unconditionally
// stable; ~0.78 gives a several-second lush tail at these lengths.
constexpr double kTankLoopGain = 0.78;
// One-pole low-pass inside the loop: the tank's HF loss (voicing).
constexpr double kTankDampHz = 4500.0;
// Input feed and output trims (voicing): the tank sits UNDER the spring sum
// at kLushTankLevel, so both trims are deliberately modest.
constexpr double kTankInputGain = 0.5;
constexpr double kTankOutTrim = 0.5;
// The kLush mix level of the tank under the spring sum (RackReverb's
// hallTankLevel class: 0.40-0.87 across its tank modes).
constexpr double kLushTankLevel = 0.5;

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
  dampingMem = 0.0f;  // classic-law state (unused by the modern law)
  for (auto& a : allpasses)
    a.mem = 0.0f;
}

void SpringReverb::SpringLine::reset() {
  clearSignalState();
  std::memset(coeffs.data(), 0, sizeof(float) * coeffs.size());
}

float SpringReverb::SpringLine::process(float in, float feedback,
                                        float lfoIncrement, float glideCoef,
                                        float env, bool classicLaw) {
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
  if (!classicLaw)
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
  // smear read point smoothly instead of jumping it. The classic law reads
  // the FIXED stored delay instead (964db018, set in setParams).
  constexpr float densityB1 = static_cast<float>(spm::kDensitySmearCoef);
  float delayOut;
  if (classicLaw) {
    delayOut = densityDelay.popSample(0);
  } else {
    const float densDelay =
        juce::jlimit(1.0f, static_cast<float>(densityCap - 1), glideDensity);
    delayOut = densityDelay.popSample(0, densDelay);
  }
  const float y = out + densityB1 * delayOut;
  densityDelay.pushSample(0, y);
  out = delayOut - densityB1 * y;

  // --- Ting / splash tap (character pass, item 4) ---
  // Pre-diffusion band (post-comb, PRE-cascade): a normalized SVF bandpass
  // with its own short decay loop (splashFb = kSplashFbScale * feedback), so
  // the metallic ting survives at any stage count. Added to the output AFTER
  // the saturation below -- outside the feedback loop, where the loop gain is
  // bounded by splashFb < 1 and cannot run away. (The classic law has no
  // splash tap at all -- the block is skipped and the tap state stays zero.)
  if (!classicLaw) {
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

  // Classic law (964db018): the single one-pole damping + the symmetric tanh
  // saturation -- no multi-band split, no envelope, no asymmetry.
  if (classicLaw) {
    dampingMem += dampingCoeff * (out - dampingMem);
    out = dampingMem;
    out = fw::tanhSat(out * static_cast<float>(spm::kTankDriveAmount));
    lastOut = out;
    return out;
  }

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
// SpringReverb::LushTank (mode 3)
//==============================================================================
void SpringReverb::LushTank::prepare(double sampleRate) {
  // Audit-fix-4 pattern: a same-rate re-prepare keeps the contents (the tank
  // runs through oversample toggles like the coil lines).
  if (prepared && preparedSampleRate == sampleRate)
    return;
  // Audit-fix-1 conversion: the line lengths are specified at 48 kHz; scale
  // by rate so the tank keeps its TIME at any prepared rate (the coils' rule).
  const double rateScale = sampleRate / 48000.0;
  juce::dsp::ProcessSpec spec;
  spec.sampleRate = sampleRate;
  spec.numChannels = 1;
  for (int i = 0; i < kLines; ++i) {
    auto& line = lines[static_cast<size_t>(i)];
    const int maxDelay =
        static_cast<int>(std::lround(kTankLineMs[i] * rateScale * 48.0)) + 16;
    line.setMaximumDelayInSamples(maxDelay);
    line.prepare(spec);
  }
  // The in-loop one-pole: exp() coefficient (rate-invariant corner).
  dampCoef = static_cast<float>(
      1.0 - std::exp(-2.0 * M_PI * kTankDampHz / sampleRate));
  prepared = true;
  preparedSampleRate = sampleRate;
  clearSignalState();
}

void SpringReverb::LushTank::clearSignalState() {
  for (auto& l : lines)
    l.reset();
  dampMem.fill(0.0f);
}

inline void SpringReverb::LushTank::process(float inL, float inR,
                                            float& outL, float& outR) {
  // Audit-fix-7 rule at the tank gate: a non-finite host sample clears the
  // state and outputs silence instead of ringing NaN forever.
  if (!std::isfinite(inL) || !std::isfinite(inR)) {
    clearSignalState();
    outL = 0.0f;
    outR = 0.0f;
    return;
  }
  // Read the four lines (fixed per-line lengths, stored in prepare()).
  const float d0 = lines[0].popSample(0);
  const float d1 = lines[1].popSample(0);
  const float d2 = lines[2].popSample(0);
  const float d3 = lines[3].popSample(0);
  // One-pole damping inside the loop (the tank's HF loss).
  dampMem[0] += dampCoef * (d0 - dampMem[0]);
  dampMem[1] += dampCoef * (d1 - dampMem[1]);
  dampMem[2] += dampCoef * (d2 - dampMem[2]);
  dampMem[3] += dampCoef * (d3 - dampMem[3]);
  // Orthogonal Hadamard feedback: H = I - 2*v*v^T/kLines with v = all-ones,
  // so each row is unit-norm and mutually orthogonal -- energy-preserving,
  // and the loop gain alone bounds the decay (unconditional stability).
  const float s = dampMem[0] + dampMem[1] + dampMem[2] + dampMem[3];
  const float halfS = 0.5f * s;
  const float g = static_cast<float>(kTankLoopGain);
  const float in0 = inL * static_cast<float>(kTankInputGain);
  const float in1 = inR * static_cast<float>(kTankInputGain);
  lines[0].pushSample(0, in0 + g * (dampMem[0] - halfS));
  lines[1].pushSample(0, in1 + g * (dampMem[1] - halfS));
  lines[2].pushSample(0, in0 + g * (dampMem[2] - halfS));
  lines[3].pushSample(0, in1 + g * (dampMem[3] - halfS));
  // Decode: the L-fed pair (0, 2) on L, the R-fed pair (1, 3) on R -- the
  // feedback matrix has already mixed them, so the decode keeps the input
  // image while the tail is fully interwoven. (The pushes above MUST feed
  // lines 0/2 from in0 and 1/3 from in1 or the decode crosses the image:
  // first-pass L content landed in the R decode line and vice versa.)
  outL = static_cast<float>(kTankOutTrim) * 0.5f * (d0 + d2);
  outR = static_cast<float>(kTankOutTrim) * 0.5f * (d1 + d3);
}

//==============================================================================
// SpringReverb
//==============================================================================
const char* SpringReverb::modeName(int mode) {
  static const char* names[kNumModes] = {"Standard", "Tape", "Classic", "Lush"};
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
  // The Lush tank's lines prepare at the same (rate-scaled) rate; its state
  // survives a same-rate re-prepare like the coils' (audit fix 4).
  tank_.prepare(sampleRate_);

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
  tank_.clearSignalState();
  tankLevel_ = 0.0f;
  tankRunning_ = false;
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
  // Mode: the save-contract enum; every public entry point already clamps,
  // this is the belt-and-braces floor (params_ = p copied it above).
  params_.mode = juce::jlimit(0, kNumModes - 1, p.mode);
  // The mode law cached for process() -- read once per block there, no
  // per-sample param reads.
  modeLaw_ = params_.mode;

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

  // Tape clamps: dark, fast-decaying tape character on a real-length tank
  // (the 31-83 ms real-tank window above; the legacy [400, 800] plink clamp
  // is retired) -- the tape derived-constant reshape. Mode 1 (Tape) always
  // applies them; mode 2
  // (Classic) applies them only for the engine-internal tapeClamps request
  // (TapeEcho's "Tape" sub-variant: tape feedback/coil/stage clamps on the
  // Classic law; its delay window comes from tapeDelayWindowMin/MaxSmp when
  // set). Never set by the public block: springReverbMode stays the single
  // user-facing mode axis. Reshape the derived constants so the per-coil
  // targets below pick them up.
  const bool tapeLaw = (params_.mode == kTape) ||
                       (params_.mode == kClassic && params_.tapeClamps);
  if (tapeLaw) {
    if (params_.tapeDelayWindowMinSmp > 0.0 &&
        params_.tapeDelayWindowMaxSmp > 0.0) {
      // Caller-requested real-tank window (TapeEcho's spring): clamp the
      // rate-scaled sizeToSamples length directly to [min, max] WITHOUT the
      // shared 0.40x shrink. TapeEcho inverse-maps its knob onto the window,
      // so the clamp is a no-op belt-and-braces there.
      baseDelay_ = juce::jlimit(params_.tapeDelayWindowMinSmp * rateScale,
                                params_.tapeDelayWindowMaxSmp * rateScale,
                                baseDelay_);
    } else if (params_.mode == kTape) {
      // Mode 1's own default (the public block path -- ChainBlock never sets
      // the engine-internal window fields, so they read 0/0 here): the SAME
      // real-tank window [kTapeTankWindowMin/MaxSmp] TapeEcho requests,
      // WITHOUT the 0.40x shrink. The shared 964db018 tape recipe clamped
      // the loop to [400, 800] smp (8.3-16.7 ms, T60 0.1-0.6 s -- the
      // user-reported "still sounds really weak") and left Size dead above
      // ~49% (0.40x sizeToSamples saturates the 800-sample ceiling there).
      // The knob now maps LINEARLY across the window exactly like
      // TapeEcho's springSize (tankSmp = min + size * (max - min)): live end
      // to end, 31.25-83.33 ms at 48 kHz, default size 0.5 -> 2750 smp
      // (57.3 ms) -- a real tank under the tape character clamps below.
      // kClassic+tapeClamps with the window UNSET keeps the legacy recipe
      // byte-identical (the 964db018 ClassicTapeClamps gate pins it).
      baseDelay_ = (kTapeTankWindowMinSmp +
                    params_.size *
                        (kTapeTankWindowMaxSmp - kTapeTankWindowMinSmp)) *
                   rateScale;
    } else {
      baseDelay_ = spm::tapeBaseDelay(baseDelay_, rateScale);
    }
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

  // Modulation. The tape clamps force the per-coil delay modulation off: the
  // wobble read as a "modulated" spring, and the reference recipe uses zero
  // modulation.
  //
  // Classic (mode 2, unclamped) keeps the 964db018 legacy law verbatim --
  // rate norm^2 * 100 Hz, depth 0..0.5 of the base delay -- because the
  // bit-identity goldens include modRate > 0 param sets. The vintage quirk
  // (the dial's top end is audio-rate tremolo, not spring drift) is part of
  // the gated recipe: documented, deliberately NOT fixed here.
  //
  // Standard/Lush get the musical retune: rate norm^2 * kSpringModRateMaxHz
  // (the full dial inside the 0.08-8 Hz spring-drift band) and the LFO tap
  // travel capped at kSpringLfoDepthCapMs milliseconds instead of up to half
  // the base delay.
  if (tapeLaw) {
    lfoRate_ = 0.0f;
    lfoDepth_ = 0.0f;
  } else if (modeLaw_ == kClassic) {
    lfoRate_ = static_cast<float>(spm::modRateHz(params_.modRate));
    lfoDepth_ = static_cast<float>(spm::modDepthFraction(params_.modDepth));
  } else {
    lfoRate_ = static_cast<float>(
        params_.modRate * params_.modRate * kSpringModRateMaxHz);
    // Travel cap, gated on the LFO actually moving. With rate 0 the frozen
    // per-coil offset IS the spring's static comb character -- capping it
    // would (a) perturb prepare()'s default-param glide snap, which the
    // Classic 964db018 goldens bake into their startup transients (measured:
    // every golden digest diverged), and (b) shorten the measured tail time
    // (RateScalingEqualDuration). Once the LFO moves, the travel is wobble
    // and is limited to kSpringLfoDepthCapMs. Target-side, so the existing
    // glide smooths any knob step (no clicks); the cap never raises the
    // depth (tiny tanks keep their linear fraction below the cap).
    const double frac =
        static_cast<double>(spm::modDepthFraction(params_.modDepth));
    lfoDepth_ = (lfoRate_ > 0.0f)
                    ? static_cast<float>(juce::jmin(
                          frac,
                          (kSpringLfoDepthCapMs * sampleRate_) / 1000.0 /
                              (baseDelay_ * pitchScale_)))
                    : static_cast<float>(frac);
  }

  // Per-coil level normalization (keep the sum in range as coils are added).
  normFactor_ = static_cast<float>(spm::coilNormFactor<double>(activeCoils_));

  // Lush (kLush): the tank's mix target under the spring sum; every other
  // mode targets 0 (process() morphs toward it -- a crossfade, never a jump).
  tankTarget_ = (modeLaw_ == kLush) ? static_cast<float>(kLushTankLevel)
                                    : 0.0f;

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

    // Audit fix 5 detune, mode-scaled: Classic keeps the raw +-4% draw
    // (964db018 bit-identity gated -- * 1.0f is exact), the retuned modes
    // narrow to +-1% (kSpringDetuneSpanRetuned).
    s.rateDetune = 1.0f + s.lfoDetuneDev *
                   ((modeLaw_ == kClassic) ? 1.0f : kSpringDetuneSpanRetuned);

    s.numStages = stages_;
    s.baseDamping = effectiveDamping;
    // Classic law (964db018): the single one-pole damping coefficient. The
    // modern law's multi-band split reads baseDamping instead.
    s.dampingCoeff = 1.0f - effectiveDamping;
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
    // Classic law (964db018): the FIXED 223/307-sample density combs,
    // rate- and pitch-scaled, stored on the line and read with popSample(0)
    // in SpringLine::process(). The modern law glides the size-scaled
    // targetDensity above instead and never consults the stored delay.
    if (modeLaw_ == kClassic) {
      const double baseDens = (c % 2) ? spm::kDensityCoilB : spm::kDensityCoilA;
      s.densityDelay.setDelay(static_cast<float>(spm::densityDelaySamples(
          baseDens, rateScale, pitchScale_, densityCapacity_ - 1)));
    }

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

  // Audit fix 5: seeded per-coil LFO phase offsets + a rate-detune deviation
  // so the coils do not modulate in lockstep. Drawn from the SAME stream as
  // the coeffs, so reseedSprings() determinism (the bit-identity tests)
  // holds. The deviation is the raw +-4% draw; setParams scales it per the
  // mode law (Classic +-4% gated, Standard/Lush +-1% retune).
  for (int c = 0; c < SpringReverb::kMaxCoils; ++c) {
    auto& s = springs_[static_cast<size_t>(c)];
    s.lfoPhaseOffset = random_.nextFloat();
    s.lfoDetuneDev = (random_.nextFloat() * 2.0f - 1.0f) * 0.04f;
    s.rateDetune = 1.0f + s.lfoDetuneDev;  // full span until setParams rescales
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
  // The classic law uses the symmetric g = 2*width of 964db018 instead.
  // Mono buffers have no side component: no-op there.
  const bool classicLaw = (modeLaw_ == kClassic);
  const float wg = classicLaw
                       ? static_cast<float>(params_.width * 2.0)
                       : static_cast<float>(params_.width <= 0.5
                                                ? params_.width * 2.0
                                                : 1.0 + (params_.width - 0.5));
  // Lush (kLush): the tank glides in/out behind the block fade -- a morph
  // crossfade, not a jump (RackReverb's morph-coef class: 0.00025 at 24 kHz
  // internal -> ~42 ms tau at 48 kHz). runTank stays true while the glide-out
  // is still audible; once it has faded, the tank state is cleared once so a
  // later re-entry starts fresh instead of resurrecting a frozen tail.
  const bool runTank = (modeLaw_ == kLush) || tankLevel_ > 0.0f;
  if (!runTank && tankRunning_) {
    tank_.clearSignalState();
    tankRunning_ = false;
  }
  const float tankMorph =
      0.00025f * static_cast<float>(sampleRate_ / 24000.0);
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

    // Lush tank: glide the mix level and process the tank UNDER the spring
    // sum (kLush only; the block-level gating above keeps the state clean).
    float tankL = 0.0f;
    float tankR = 0.0f;
    float tankMix = 0.0f;
    if (runTank) {
      tankLevel_ += tankMorph * (tankTarget_ - tankLevel_);
      if (tankTarget_ == 0.0f && tankLevel_ < 1e-6f)
        tankLevel_ = 0.0f;  // snap the asymptote so the state clear can fire
      if (tankLevel_ > 0.0f) {
        tank_.process(inL, inR, tankL, tankR);
        tankRunning_ = true;
        tankMix = tankLevel_;
      }
    }

    float sumL = 0.0f;
    float sumR = 0.0f;

    for (int c = 0; c < safeCoils; ++c) {
      auto& spring = springs_[static_cast<size_t>(c)];
      const int prevIdx = (c == 0) ? (safeCoils - 1) : (c - 1);
      // Classic law: no boom in the drive (964db018). The resonator state
      // still updates above so a mode switch back finds it converged, and
      // the modern association order (driveIn + boom) + prev*xc is preserved
      // bit-for-bit.
      const float coupled =
          (classicLaw ? driveIn : driveIn + boom) +
          springs_[static_cast<size_t>(prevIdx)].lastOut * xc;
      const float out = spring.process(coupled, fb, lfoInc, glideCoef, envMem,
                                       classicLaw);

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

    // The wet sum: the norm-scaled spring sum, plus the tank mixed UNDER it
    // at the gliding kLush level (tankMix == 0 in every other mode -> the
    // spring-only path is bit-identical). Mono lanes take the tank's mid.
    float wetL = sumL * norm;
    float wetR = sumR * norm;
    if (tankMix > 0.0f) {
      wetL += tankMix * tankL;
      wetR += tankMix * (outR ? tankR : 0.5f * (tankL + tankR));
    }
    outL[i] = wetL;
    if (outR) {
      float r = wetR;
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
