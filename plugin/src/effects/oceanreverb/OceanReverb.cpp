#include "OceanReverb.h"

#include "FastWaveTables.h"
#include "ODenormals.hpp"

#include <bit>
#include <cmath>

namespace {
constexpr double kTwoPi = 6.283185307179586;

// 0..1 -> base-delay scale 0.1..kMaxSizeScale (linear).
double sizeScaleFromNorm(double n) {
  return 0.1 + n * (OceanReverb::kMaxSizeScale - 0.1);
}
// 0..1 -> feedback 0..1.2 (linear); the 0.7 reference sits at ~0.58. The
// loop-gain cap law (audit F2) hard-caps the DERIVED target at kMaxLoopGain
// in setParams -- the dial shape itself is untouched (the musical retune of
// the dial law is the NEXT wave's job).
double feedbackFromNorm(double n) { return n * 1.2; }
// 0..1 -> LP cutoff 20000..200 Hz (log); 0 = bright, 1 = dark. CHARACTER
// PASS (2026-12-12, measured): the exponent is SQUARED (n*n) so the dial
// keeps the bright half of its range bright and concentrates the darkness at
// the top. Justification (test/src/ocean_reverb_character_probe.cpp vs the
// 0.0 Deep Blue 40 bed family): the linear-log law put the default dial 0.3
// at ~5 kHz, and the cascaded two-pole LP compounds over ~12 loop passes/s,
// leaving the default tail 10 dB down at 2 kHz / 13 dB at 12 kHz vs the
// beds' dark-but-full shape (beds: flat to ~2 kHz, only -6..-16 by 12 kHz).
// n*n maps the default 0.3 to old-dial 0.09 (~13 kHz), whose measured band
// shape matches the beds; endpoints are untouched (0 -> 20 kHz, 1 -> 200 Hz).
// The stored 0..1 contract is unchanged (law-only edit, no renumbering).
double lpHzFromNorm(double n) {
  const double x = juce::jlimit(0.0, 1.0, n);
  return 20000.0 * std::pow(200.0 / 20000.0, x * x);
}
// 0..1 -> HP cutoff 20..2000 Hz (log).
double hpHzFromNorm(double n) {
  return 20.0 * std::pow(2000.0 / 20.0, juce::jlimit(0.0, 1.0, n));
}
// 0..1 -> mod rate 0.01..8 Hz (log).
double modRateFromNorm(double n) { return 0.01 * std::pow(800.0, juce::jlimit(0.0, 1.0, n)); }
// 0..1 -> mod depth in MILLISECONDS. The legacy law was "0..50 samples" at
// 48 kHz (= 1.0417 ms); audit F3 restates it in ms so the depth keeps its
// TIME at any prepared rate (converted to samples at sampleRate_ in
// setParams/prepare -- the house 48 kHz scaling law).
double modDepthMsFromNorm(double n) { return n * (50.0 / 48.0); }

// M1 (kTape, dossier §3.1c): the damping LP law with a MODE-SELECTABLE top
// of the dial. Hall evaluates lpHzFromNorm VERBATIM (fTop = 20000 baked in
// the original expression, bit-identical); tape lowers the dial-0 ceiling to
// kTapeHfCeilingHz (10 kHz), converging on the SAME 200 Hz floor at dial 1
// (the transport's rolled-off HF response). At dial 0.3 the tape ceiling
// sits at ~8.0 kHz vs hall's ~13 kHz; the two-pole in-loop cascade compounds
// over ~12 loop passes/s into a dark-but-full top.
double lpHzFromNormTop(double n, double fTop) {
  const double x = juce::jlimit(0.0, 1.0, n);
  return fTop * std::pow(200.0 / fTop, x * x);
}

// M1 (kTape) law constants (dossier §3.1). All are dial-law floats/rates --
// no sample-count constants, so the 48 kHz scaling law does not apply to
// them (the depth fan multiplies the rate-scaled mModDepth at the call site).
constexpr double kTapeRateDetuneSpan = 0.12;  // ±12% golden-angle rate fan
constexpr double kTapeDepthFanMin = 0.7;      // depth fan [0.7 .. 1.3]x
constexpr double kTapeDepthFanSpan = 0.6;
constexpr double kTapeHfCeilingHz = 10000.0;  // tape dial-0 LP ceiling
constexpr float kTapeDrive = 1.8f;       // 2x the hall drive into the tanh
constexpr float kTapeDriveNorm = 0.555f;  // 1.111/2: small-signal slope 1.0

// M2 (kGated, dossier §3.2) law constants. TIME constants only -- the 48 kHz
// law enters via the per-block one-pole coefficient forms (rate-invariant)
// and the rate-scaled hold countdown (kGateHoldSec * sampleRate_ in
// prepare()). The hold of 1.3 s keeps ~2-3 s tails (Deep Blue median T60
// ~2.1 s) reading as "gated" (audible cut) rather than "short reverb".
constexpr double kGateAttackSec = 0.001;   // detector attack ~1 ms
constexpr double kGateReleaseSec = 0.050;  // detector release ~50 ms
constexpr double kGateOpenThresh = 0.003;  // ~-50 dBFS absolute (full-scale ref)
constexpr double kGateHoldSec = 1.3;
constexpr double kGateRampTauSec = 0.008;  // gateGain glide tau both edges
                                           // (~8 ms; 5 tau ~ 40 ms close)

// M3 (kShimmer, dossier §3.3) law constants -- the octave-up shifted read
// heads. LINE SET: the dossier's literal {2,6,10,14} is parity-homogeneous
// (all even) and the bloom parity-pan maps even lines -> L, so it would
// shimmer only one side -- contradicting the dossier's own both-parities
// rationale. The approved set (supervisor 2026-12-12) keeps one line per
// quadrant AND alternates parity: {2,5,10,13} = E,O,E,O. No sample-count
// constants: the shift rate is samples-per-output-sample (dimensionless) and
// the wrap window is the rate-scaled baseDelay, so the 48 kHz law enters via
// the existing per-sample baseDelay write.
constexpr std::array<int, 4> kShimmerLines = {2, 5, 10, 13};
// Energy-normalized shifted-feedback mix (dossier §3.3 stability law):
// fbOut = (out + k*shifted) * norm keeps the per-line feedback energy at
// (1 + k^2) * norm^2 = 1 for uncorrelated components, so the
// orthonormal-Hadamard loop-gain argument is untouched and the loop gain
// stays <= mCompFb <= kMaxLoopGain (the raw add breaks that law).
constexpr float kShimmerFb = 0.35f;
// 1/sqrt(1 + 0.35^2) = 0.94385835636... rounded to float32 (the dossier's
// float-expression chain folds 1 ulp lower -- immaterial: (1+k^2)*norm^2 =
// 0.9999999 either way, still <= 1).
constexpr float kShimmerFbNorm = 0.9438584f;
// The shifted layer's wet contribution, summed PRE-parity-pan (inherits the
// bloom/width laws like every line output; upstream of the M2 gate block --
// see the FDNLine::process placement note).
constexpr float kShimmerOutTrim = 0.5f;

// Audit F11: deterministic per-stage allpass spread factors. One shared
// coeff for every tank stage (and every input-diffusion tap) gives periodic
// metallic colouring; a golden-angle sine walk over the stage index spreads
// the coefficients by +-15% WITHOUT a Random stream, so renders stay
// bit-identical (the determinism gate pins this). Factors live in [0.70,
// 1.00]; the < 0.95 stability clamp is applied at the use site.
constexpr double kGoldenAngle = 2.399963229728653;  // pi * (3 - sqrt(5))

void fillSpreadFactors(float* out, int count) {
  for (int i = 0; i < count; ++i)
    out[i] = static_cast<float>(0.85 + 0.15 * std::sin(static_cast<double>(i) * kGoldenAngle));
}
}  // namespace

//==============================================================================
// OceanReverb
//==============================================================================
const char* OceanReverb::modeName(int mode) {
  static const char* const names[kNumModes] = {"Hall", "Tape", "Gated", "Shimmer"};
  return names[juce::jlimit(0, kNumModes - 1, mode)];
}

void OceanReverb::buildMatrix() {
  // Normalised signed Hadamard diffusion matrix: h(r,c) = (-1)^popcount(r&c),
  // scaled by 1/sqrt(N) so each row is unit-norm (an orthonormal FDN mix).
  // Audit F12: kNumLines == kFdnOrder == 16, so the matrix is exactly the
  // orthonormal 16x16 Hadamard the loop-gain cap law assumes -- no sub-block
  // scale factor is needed (the old sqrt(32/16) feedback multiplier is GONE,
  // audit F2).
  const float norm = 1.0f / std::sqrt(static_cast<float>(kNumLines));
  for (int r = 0; r < kNumLines; ++r)
    for (int c = 0; c < kNumLines; ++c) {
      const int pc = std::popcount(static_cast<unsigned>(r & c));
      const float h = (pc % 2) ? -1.0f : 1.0f;
      mixMatrix[static_cast<size_t>(r) * kNumLines + c] = h * norm;
    }
}

void OceanReverb::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;

  // Audit F3 (48 kHz scaling law): the delay-line capacity is specified at
  // 48 kHz; scale it by rate so chain oversampling (the chain prepares at
  // 48000 x factor, Processor.cpp) never shrinks the lines below the largest
  // rate-scaled base delay (Spring's audit-fix-1 conversion).
  const double rateScale = sampleRate_ / 48000.0;
  const int capacity =
      static_cast<int>(std::lround(static_cast<double>(kMaxDelaySamples) * rateScale));

  // Audit F7 (house audit-fix-4 pattern): a same-rate, same-capacity
  // re-prepare keeps the line contents AND the input-diffusion / smoother
  // state -- the wash runs through oversample toggles instead of being cut.
  // Anything else (first prepare, rate or capacity change) is a full rebuild.
  const bool sameRateReprepare =
      preparedEngine_ && preparedSampleRate_ == sampleRate_ && preparedCapacity_ == capacity;
  preparedEngine_ = true;
  preparedSampleRate_ = sampleRate_;
  preparedCapacity_ = capacity;

  buildMatrix();

  for (auto& line : fdnLines) line.prepare(sampleRate_, capacity);

  if (!sameRateReprepare) {
    for (auto& ap : inputDiffL) ap.reset();
    for (auto& ap : inputDiffR) ap.reset();
  }

  if (!sameRateReprepare) {
    // Seed the smoothers from the current parameter state so the first block
    // is not a step from silence.
    auto initSm = [&](juce::SmoothedValue<float>& sm, float v) {
      sm.reset(sampleRate_, kSmoothTimeSec);
      sm.setCurrentAndTargetValue(v);
    };

    const float twoPiOverSr = static_cast<float>(kTwoPi / sampleRate_);
    // M1 (kTape): the LP seed carries the same mode branch as setParams --
    // mode 0 evaluates the original lpHzFromNorm expression (bit-identical).
    const double initLpHz = (modeLaw_ == kTape)
                                ? lpHzFromNormTop(params_.damping, kTapeHfCeilingHz)
                                : lpHzFromNorm(params_.damping);
    const float initSize = static_cast<float>(sizeScaleFromNorm(params_.size));
    // Audit F2: loop-gain cap law -- the feedback target is hard-capped at
    // kMaxLoopGain for EVERY dial value; the old sqrt(32/16) matrix scale is
    // gone from the feedback path (its level compensation moved to mWetNorm).
    const float initFb = static_cast<float>(
        juce::jmin(feedbackFromNorm(params_.feedback), OceanReverb::kMaxLoopGain));
    // Audit F2b: output normalisation carries the sqrt(2) level compensation
    // (sqrt(2)/sqrt(16*0.5) = 0.5, i.e. the OLD 1/sqrt(16*0.5) = 0.3536 times
    // sqrt(2)) so the wet level stays comparable to the pre-fix engine at the
    // default dial. Same expression as setParams' mWetNorm.
    const float initWetNorm =
        std::sqrt(2.0f) / std::sqrt(static_cast<float>(kFdnOrder) * 0.5f);
    initSm(smSize, initSize);
    initSm(smCompFb, initFb);
    initSm(smWetNorm, initWetNorm);
    initSm(smLpCoeff, 1.0f - std::exp(-twoPiOverSr * static_cast<float>(initLpHz)));
    initSm(smHpCoeff, 1.0f - std::exp(-twoPiOverSr * static_cast<float>(hpHzFromNorm(params_.loCut))));
    initSm(smPreDiff, static_cast<float>(params_.preDiffuse * 0.95));
    initSm(smTankDiff, static_cast<float>(params_.tankDiffuse * 0.95));
    initSm(smModRate, static_cast<float>(modRateFromNorm(params_.modRate)));
    // Audit F3: mod depth converts ms -> samples at the PREPARED rate.
    initSm(smModDepth, static_cast<float>(modDepthMsFromNorm(params_.modDepth) *
                                          sampleRate_ / 1000.0));
    // Audit F4: spread is per-block (not smoothed); only bloom keeps a
    // per-sample smoother (it scales the pan gains).
    mBloomSm.reset(sampleRate_, kSmoothTimeSec);
    mBloomSm.setCurrentAndTargetValue(static_cast<float>(params_.bloom));
  }

  // Audit F3: pre-scale the base-delay table to the prepared rate ONCE (the
  // per-sample write law -- baseDelay = scaledBase[i] * curSize -- is kept;
  // openwiki/systems/reverb-families.md: a stale/zero baseDelay collapses the
  // lines and kills the Size knob).
  const auto base = baseDelays();
  for (int i = 0; i < kNumLines; ++i)
    scaledBaseDelays[static_cast<size_t>(i)] =
        static_cast<float>(base[static_cast<size_t>(i)]) * static_cast<float>(rateScale);

  setParams(params_);

  // M1 (kTape, dossier §3.1a): a FULL rebuild just reset every line, so seed
  // the per-mode LFO phase fan here -- a fresh tape engine starts decorrelated
  // instead of phase-locked at t=0. A same-rate re-prepare (F7) keeps the
  // running phase untouched (its contents survive). Mode 0: every offset is
  // 0.0, so lfoPhase = 0.0 exactly -- the hall golden gate is unaffected.
  if (!sameRateReprepare)
    for (auto& line : fdnLines)
      line.lfoPhase = line.lfoPhaseOffset;

  // M2 (kGated): the hold is a TIME constant (the house 48 kHz law enters via
  // the rate): kGateHoldSec seconds at every sample rate. A full rebuild also
  // zeroes the gate state (a re-entry into kGated starts fresh, never a
  // resurrected frozen tail); a same-rate re-prepare (F7) keeps the running
  // gate glide -- its contents survive.
  gateHoldSamples = static_cast<float>(std::lround(kGateHoldSec * sampleRate_));
  if (!sameRateReprepare) {
    gateEnv = 0.0f;
    gateGain = 1.0f;
    gateHold = 0.0f;
  }
}

void OceanReverb::reset() {
  // Audit F8 (documented, deliberately NOT changed): reset() is never wired
  // from the block layer -- same as SpringReverb. It stays part of the engine
  // API for direct consumers/tests.
  for (auto& line : fdnLines) line.reset();
  for (auto& ap : inputDiffL) ap.reset();
  for (auto& ap : inputDiffR) ap.reset();
  // M2 (kGated): the gate state machine is signal state -- reset() zeroes it
  // (dossier §3.2: reset/clear path zeroes ALL gate state). M3 review fix:
  // gateHoldSamples joins the zeroed set so the comment is literally true;
  // behaviorally safe -- prepare() refills it unconditionally (the CPU
  // guard's prepare->reset order only sees a timing-neutral closed gate).
  gateEnv = 0.0f;
  gateGain = 1.0f;
  gateHold = 0.0f;
  gateHoldSamples = 0.0f;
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
  // Mode axis (save contract): clamp into the enum, then cache the law for
  // the per-mode branches (the SpringReverb setParams idiom). M0: no law
  // branches on it yet -- every mode renders the hall law bit-identically.
  params_.mode = juce::jlimit(0, kNumModes - 1, static_cast<int>(p.mode));
  modeLaw_ = params_.mode;

  mSize = static_cast<float>(sizeScaleFromNorm(params_.size));
  mPreDiff = static_cast<float>(params_.preDiffuse * 0.95);
  mTankDiff = static_cast<float>(params_.tankDiffuse * 0.95);
  mModRate = static_cast<float>(modRateFromNorm(params_.modRate));
  mSpread = static_cast<float>(params_.spread);
  mBloom = static_cast<float>(params_.bloom);
  // Audit F11: refresh the deterministic per-stage spread factors (same
  // values every call -- no Random stream; the determinism gate pins this).
  fillSpreadFactors(tankSpread.data(), kTankStages);
  fillSpreadFactors(inputSpread.data(), kTapAmount);

  // M1 (kTape, dossier §3.1a): the per-line LFO detune/depth/phase fan is a
  // deterministic golden-angle walk (the fillSpreadFactors pattern -- no
  // Random stream, so renders stay bit-identical). Filled UNCONDITIONALLY
  // (process() only reads these tables in tape mode); the per-line phase
  // offsets are zeroed for every non-tape mode so reset()/rebuild seeding
  // keeps lfoPhase = 0.0 exactly at mode 0 (the hall golden gate).
  for (int i = 0; i < kNumLines; ++i) {
    const double g = static_cast<double>(i) * kGoldenAngle;
    const double gd = g * 1.7 + 0.3;
    tapeRateOff[static_cast<size_t>(i)] =
        static_cast<float>(1.0 + kTapeRateDetuneSpan * std::sin(g));
    tapeDepthFac[static_cast<size_t>(i)] =
        static_cast<float>(kTapeDepthFanMin +
                           kTapeDepthFanSpan * (gd - std::floor(gd)));
    fdnLines[static_cast<size_t>(i)].lfoPhaseOffset =
        (modeLaw_ == kTape)
            ? static_cast<float>(g - std::floor(g))  // frac(i * kGoldenAngle)
            : 0.0f;
  }

  // M1 (kTape, dossier §3.1b): the pre-feedback drive law. Hall keeps the
  // 0.9f/1.111f tanh shaping verbatim (small-signal slope 0.9*1.111 ~ 1.0,
  // soft-clip onset |out| ~ 1.1); tape doubles the drive INTO the tanh and
  // halves the output norm -- same unity small-signal slope, onset ~0.55
  // (the "into the red" push). LOOP-GAIN LAW: tanhSat bounds the feedback
  // register at |out| <= driveNorm, which tape LOWERS (0.555 < 1.111), so
  // the per-line output bound can only shrink and the <= kMaxLoopGain cap on
  // mCompFb is untouched -- tape adds harmonics, never loop energy.
  if (modeLaw_ == kTape) {
    mDriveIn = kTapeDrive;
    mDriveNorm = kTapeDriveNorm;
  } else {
    mDriveIn = 0.9f;
    mDriveNorm = 1.111f;
  }

  if (sampleRate_ <= 0.0)
    return;  // not prepared yet; process() is a no-op until prepare().

  // Audit F3: mod depth in samples at the PREPARED rate (ms domain keeps its
  // TIME under chain oversampling).
  mModDepth = static_cast<float>(modDepthMsFromNorm(params_.modDepth) *
                                 sampleRate_ / 1000.0);

  const float twoPiOverSr = static_cast<float>(kTwoPi / sampleRate_);
  // Audit F2 (loop-gain cap law): tail is pinned to 0, so clamped feedback ==
  // min(feedback, kMaxLoopGain) for EVERY dial value -- no matrix scale rides
  // on the feedback path any more.
  mCompFb = static_cast<float>(
      juce::jmin(feedbackFromNorm(params_.feedback), OceanReverb::kMaxLoopGain));
  // Audit F2b: the sqrt(2) level compensation that used to inflate the loop
  // moved here -- output normalisation only.
  mWetNorm = std::sqrt(2.0f) / std::sqrt(static_cast<float>(kFdnOrder) * 0.5f);
  // M1 (kTape, dossier §3.1c): the damping LP carries the same mode branch
  // -- mode 0 evaluates lpHzFromNorm(params_.damping) VERBATIM (bit-
  // identical); tape converges to the same 200 Hz floor under a 10 kHz top.
  mLpCoeff = 1.0f - std::exp(-twoPiOverSr * static_cast<float>(
      (modeLaw_ == kTape)
          ? lpHzFromNormTop(params_.damping, kTapeHfCeilingHz)
          : lpHzFromNorm(params_.damping)));
  mHpCoeff = 1.0f - std::exp(-twoPiOverSr * static_cast<float>(hpHzFromNorm(params_.loCut)));
}

void OceanReverb::process(juce::AudioBuffer<float>& buffer) {
  if (sampleRate_ <= 0.0)
    return;

  // Audit F13: engine-local denormal guard (house rule: effects never
  // cross-include each other's guards; the plugin-wide
  // juce::ScopedNoDenormals in Processor.cpp covers the host path, but the
  // DspTests drive the engine directly and the FDN's long decays sit in
  // denormal territory for seconds). Restores the previous FPU state.
  oceanverb::ScopedFlushDenormals denormalGuard;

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
  mBloomSm.setTargetValue(mBloom);

  // Audit F4 (M/S width landmark law): the width gain is derived PER BLOCK
  // from the spread target with Spring's tapered piecewise law --
  // g = 2w below unity (w <= 0.5), g = 1 + (w - 0.5) above -- so the three
  // landmarks hold exactly: 0 = mono, 0.5 = unity (reshape skipped,
  // bit-transparent), 1 = extended (g = 1.5). Mono buffers have no side
  // component: the reshape is a no-op there (Spring's rule).
  const float w = mSpread;
  const float wg = (w <= 0.5f) ? (2.0f * w) : (1.0f + (w - 0.5f));

  // Per-line base delays (rate-scaled table, audit F3) + LFO offsets.
  const auto lfoOff = lfoOffsets();

  // M1 (kTape, dossier §3.1a): the mode law selects the per-line LFO tables
  // ONCE PER BLOCK -- hall keeps the static lfoOffsets() rate table with
  // unity depth factors (curModDepth * 1.0f is exact, so the hall
  // arithmetic is bit-identical); tape REPLACES the rate table with its
  // golden-angle detune fan and scales the shared depth by its fan.
  const bool tapeLaw = (modeLaw_ == kTape);
  std::array<float, kNumLines> rateMul, depthFac;
  for (int i = 0; i < kNumLines; ++i) {
    rateMul[static_cast<size_t>(i)] =
        tapeLaw ? tapeRateOff[static_cast<size_t>(i)]
                : lfoOff[static_cast<size_t>(i)];
    depthFac[static_cast<size_t>(i)] =
        tapeLaw ? tapeDepthFac[static_cast<size_t>(i)] : 1.0f;
  }

  // M3 (kShimmer, dossier §3.3): the per-line shifted-head selection, filled
  // ONCE PER BLOCK (the M1 rateMul pattern). Outside kShimmer every entry is
  // false and FDNLine::process hard-skips the entire shifted-read +
  // energy-normalized-feedback block (the M2 gateActive precedent: when
  // inactive the block is skipped entirely, not even a x0.0f multiply) --
  // modes 0/1/2 carry ZERO shimmer arithmetic (the hall golden gate + the
  // TapeGatedRendersBitUnaffectedByShimmerWave isolation digests pin it).
  std::array<bool, kNumLines> shimmerLine;
  shimmerLine.fill(false);
  if (modeLaw_ == kShimmer)
    for (int li : kShimmerLines)
      shimmerLine[static_cast<size_t>(li)] = true;

  // M2 (kGated, dossier §3.2): the gate law's per-block one-pole coefficient
  // forms (the time constants above -> rate-invariant coefficients). The gate
  // runs when gatedLaw is set OR the mode-exit glide still has a gain to walk
  // home (gateGain < 1.0f); once it snaps to 1.0 the per-sample block is
  // skipped entirely, so modes 0/1/3 carry ZERO gate arithmetic once any
  // glide-out has finished (and at every fresh engine gateGain starts at
  // 1.0f exactly -- the hall golden gate never sees a gate op).
  const bool gatedLaw = (modeLaw_ == kGated);
  const bool gateActive = gatedLaw || gateGain < 1.0f;
  const float gateAttackCoef =
      gateActive ? static_cast<float>(1.0 - std::exp(-1.0 / (kGateAttackSec * sr))) : 0.0f;
  const float gateReleaseCoef =
      gateActive ? static_cast<float>(1.0 - std::exp(-1.0 / (kGateReleaseSec * sr))) : 0.0f;
  const float gateRampCoef =
      gateActive ? static_cast<float>(1.0 - std::exp(-1.0 / (kGateRampTauSec * sr))) : 0.0f;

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
    const float curBloom = mBloomSm.getNextValue();

    // Drive each line's base delay from the smoothed size (this is what makes
    // the `size` knob change the wash length); the LFO then modulates on top.
    // BASEDELAY WRITE LAW (kept verbatim, audit F3): rewritten EVERY SAMPLE
    // from the rate-scaled table -- see the class doc.
    for (int i = 0; i < fdnOrder; ++i)
      fdnLines[static_cast<size_t>(i)].baseDelay =
          scaledBaseDelays[static_cast<size_t>(i)] * curSize;

    // Read input + input diffusion (per-channel allpass pre-smear).
    // Audit F5 (documented, deliberately NOT changed): a stereo input is
    // mono-collapsed into the FDN drive -- the house convention (SpringReverb
    // also drives its coils from the mid sum); the stereo image comes from the
    // output panning/width stage, not from channel-separated drive.
    float inL = chL[n];
    float inR = chR ? chR[n] : inL;
    // Audit F1 (NaN-recovery law, engine gate): a non-finite host sample is
    // treated as silence HERE, so the poison can never reach the input-
    // diffusion allpasses (their state would latch NaN and never recover).
    if (!std::isfinite(inL)) inL = 0.0f;
    if (!std::isfinite(inR)) inR = 0.0f;
    float diffL = inL, diffR = inR;
    for (int i = 0; i < tapAmount; ++i) {
      // Audit F11: per-tap coeff spread (clamped < 0.95 at the use site).
      const float c = juce::jmin(curPreDiff * inputSpread[static_cast<size_t>(i)], 0.949f);
      diffL = inputDiffL[static_cast<size_t>(i)].process(diffL, c);
      diffR = inputDiffR[static_cast<size_t>(i)].process(diffR, c);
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
                                                   curModRate * rateMul[static_cast<size_t>(i)],
                                                   curModDepth * depthFac[static_cast<size_t>(i)],
                                                   curTankDiff, tankSpread.data(), tankStages,
                                                   mDriveIn, mDriveNorm,
                                                   shimmerLine[static_cast<size_t>(i)],
                                                   kShimmerFb, kShimmerFbNorm,
                                                   kShimmerOutTrim, sr);

    // Stereo output summing. Audit F4 (bloom law): bloom is an INDEPENDENT
    // decorrelation amount -- it scales the even/odd line parity panning
    // (gain 0.5 +- bloom*0.5*panDir) and is NOT multiplied with spread (the
    // old spread*bloom product made the default output mono and left spread
    // inert; the dead `(i^1) < fdnOrder` test is gone). The lane hint flips
    // the image so the two lanes of a stereo chain mirror each other and stay
    // wide; inert in mono-chain mode (the buffer carries both).
    const float panDir = (lane_ > 0) ? -1.0f : 1.0f;
    float outL = 0.0f, outR = 0.0f;
    for (int i = 0; i < fdnOrder; ++i) {
      const bool isLeft = (i % 2) == 0;
      const float leftGain = 0.5f + (isLeft ? 1.0f : -1.0f) * curBloom * 0.5f * panDir;
      const float rightGain = 0.5f + (!isLeft ? 1.0f : -1.0f) * curBloom * 0.5f * panDir;
      outL += lineOuts[static_cast<size_t>(i)] * leftGain;
      outR += lineOuts[static_cast<size_t>(i)] * rightGain;
    }
    outL *= curWetNorm;
    outR *= curWetNorm;

    // M2 (kGated, dossier §3.2): the gate state machine -- POST-FDN, on the
    // WET sum only (the block's Mix machinery crossfades the untouched dry,
    // so "dry stays, reverb cuts" falls out of the wet-only contract). It is
    // entirely OUTSIDE the feedback loop: the FDN keeps circulating while
    // gated (energy bounded by kMaxLoopGain as always), only the OUTPUT is
    // chopped -- which is also why the release sounds like a gate on the
    // return, not a kill of the engine, and why the detector reads the
    // PRE-gate level (the gate never starves itself).
    if (gateActive) {
      float gateTarget;
      if (gatedLaw) {
        const float lvl = juce::jmax(std::fabs(outL), std::fabs(outR));  // pre-gate
        gateEnv += (lvl > gateEnv ? gateAttackCoef : gateReleaseCoef) *
                   (lvl - gateEnv);
        if (gateEnv > kGateOpenThresh)
          gateHold = gateHoldSamples;  // level live: (re)start the hold
        else if (gateHold > 0.0f)
          gateHold -= 1.0f;
        gateTarget = (gateHold > 0.0f) ? 1.0f : 0.0f;
      } else {
        gateTarget = 1.0f;  // mode-exit glide: a leaving mode never chops
      }
      gateGain += gateRampCoef * (gateTarget - gateGain);  // click-free edges
      outL *= gateGain;
      outR *= gateGain;
      if (!gatedLaw && gateGain >= 1.0f - 1e-4f) {
        // At unity outside kGated: snap and zero the state so re-entry starts
        // fresh (no resurrected frozen tail) and every later sample skips the
        // gate block (gateActive false -- gateGain == 1.0f exactly).
        // M2 measured deviation from the dossier's 1e-6 epsilon: the float
        // one-pole STICKS at 1 - ~2.3e-5 (the increment rampCoef*(1-gain)
        // rounds below ulp(1)/2 before 1.0f is reachable), so a 1e-6 test
        // would never fire; 1e-4 clears the stick band and the snap step is
        // <= 1e-4 * level -- click-free (M3 review fix: this mode-EXIT snap
        // is bounded by the GatedModeExitGlidesOut glide window; the
        // derivative gates pin the IN-GATED open/release edges).
        gateGain = 1.0f;
        gateHold = 0.0f;
        gateEnv = 0.0f;
      }
    }

    // Audit F4: M/S width reshape of the wet stereo sum (per-block wg above).
    // g == 1.0 (spread = 0.5) is bit-transparent and skips the reshape.
    if (chR && wg != 1.0f) {
      const float mid = 0.5f * (outL + outR);
      const float side = 0.5f * (outL - outR);
      outL = mid + wg * side;
      outR = mid - wg * side;
    }

    // The block's Mix machinery crossfades this WET sum against the dry copy it
    // already made; write the wet to the buffer (replacing the dry input).
    chL[n] = outL;
    if (chR)
      chR[n] = outR;
  }
}