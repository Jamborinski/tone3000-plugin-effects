#pragma once

#include <algorithm>
#include <cmath>

// SpringTankMath.h -- the parameter/coefficient math shared by the two
// spring-tank implementations in this repo:
//   * SpringReverb (EffectKind::SpringReverb, the standalone effect block;
//     plugin/src/effects/springreverb/SpringReverb.cpp)
//   * RackReverb's SpringStage (mode 6 "Spring" / mode 14 "B15 Spring";
//     plugin/src/effects/rackreverb/reverbbuffer.{h,cpp})
// (StudioReverb's SpringEngine is a DIFFERENT algorithm -- input-side
// dispersion with prime delays -- and deliberately does not use this header.)
//
// Both implementations were ported from the same house-spring recipe, so
// their parameter derivations are mathematically identical but numerically
// distinct: SpringReverb derives in double (its Params are doubles) and
// scales its sample-count constants from a 48 kHz base rate; SpringStage
// derives in float (its recipe constants are floats) and its recipe is
// denominated at 44.1 kHz (its kBaseRate). The functions here are templated
// on the scalar type and take the rate-scaled values from the caller, so
// each site instantiates at its own precision and base rate and both
// outputs stay bit-identical to the pre-extraction code.
//
// CONSTANT CONVENTION: every recipe constant below is a `constexpr double`
// holding an exactly-representable decimal value, so the float instantiation
// T(k...) == the original float literal at both call sites (double->float
// rounding of an exactly-rounded decimal is the same float the literal
// produces). Float-domain helpers (the coil-coefficient curve, the spread
// fan) cast explicitly.
//
// The randomized allpass curve has TWO evaluation orders in-tree that are
// NOT bit-equivalent (probed: 18 of 256 stages differ by 1 ULP between
// base + span*(n*n) and base + (span*n)*n). Both spring implementations are
// output-gated (SpringReverb: suite-pinned; SpringStage: RackReverb's
// level-0 bit-identity gate), so coilCurveSq() / coilCurveScaled() keep the
// two historical orders side by side -- do NOT unify them without
// re-recording both gates.

namespace t3k::spring {

//------------------------------------------------------------------------
// Engine topology limits (shared by both implementations).
//------------------------------------------------------------------------
constexpr int kMaxCoils = 7;    // spring coils / lines
constexpr int kMaxStages = 256;  // allpass dispersion stages per coil

//------------------------------------------------------------------------
// Delay-length domain. These are the recipe numbers in the CALLER'S
// base-rate domain: SpringReverb specifies them at 48 kHz and scales by
// sampleRate/48000; SpringStage's recipe is denominated at 44.1 kHz and
// scales by engineRate/kBaseRate.
//------------------------------------------------------------------------
constexpr int kMinDelaySamples = 50;   // size = 0 base spring length
constexpr int kMaxDelaySamples = 4000;  // size = 1 base spring length
// The modulated main delay line is allocated a little larger than the max
// base length so the LFO depth can push the tap past the base delay.
constexpr int kDelayCapacity = kMaxDelaySamples * 3 / 2;  // 6000
constexpr int kDensityMaxSamples = 1000;  // the density-comb delay cap

//------------------------------------------------------------------------
// Density-comb delays, alternating per coil (the original's "Pre-Diffuse"
// / "Tank-Diffuse" defaults), in the caller's base-rate domain.
//------------------------------------------------------------------------
constexpr double kDensityCoilA = 223.0;
constexpr double kDensityCoilB = 307.0;

//------------------------------------------------------------------------
// Tank mapping constants (the house-spring recipe curves).
//------------------------------------------------------------------------
constexpr double kResonanceScale = 1.05;    // resonance -> feedback scale
constexpr double kCouplingBleed = 0.05;     // per-unit coupling feedback pull-down
constexpr double kFeedbackCeiling = 1.2;    // feedback clamp ceiling (self-osc headroom)
constexpr double kXCoupleScale = 0.15;      // coupling -> cross-couple gain
constexpr double kSpreadScale = 0.15;       // spread -> per-coil length fan
constexpr double kPitchDampingScale = 0.15;  // (pitchScale - 1) -> damping offset
constexpr double kDampingCeiling = 0.99;     // effective damping clamp ceiling
constexpr double kNormLevelNumerator = 1.2;  // coil-count normalization numerator
constexpr double kNormCoilSqrt = 0.4;        // coil-count normalization sqrt coefficient
constexpr double kModRateMaxHz = 100.0;      // modRate = 1 -> 100 Hz (quadratic law)
constexpr double kModDepthMax = 0.5;         // modDepth = 1 -> fraction 0.5 of base delay
constexpr double kSemitoneSpan = 64.0;       // pitch 0..1 -> -32..+32 semitones
constexpr double kSemitoneOffset = -32.0;
constexpr double kOctaveDivisor = 12.0;

// Tape mode (used by SpringReverb only; grouped here so the whole feedback /
// delay mapping lives in one place).
constexpr double kTapeDelayScale = 0.40;   // tape base delay = 0.40x standard
constexpr double kTapeDelayMin = 400.0;    // clamped, base-rate domain
constexpr double kTapeDelayMax = 800.0;
constexpr double kTapeFeedbackMin = 0.70;
constexpr double kTapeFeedbackMax = 0.88;

//------------------------------------------------------------------------
// Per-sample tank signal constants (float domain at both call sites).
//------------------------------------------------------------------------
constexpr double kDensitySmearCoef = -0.6;  // the density comb's fixed coefficient
constexpr double kDcBlockCoef = 0.06;       // feedback DC-block one-pole
constexpr double kInputDrive = 0.75;        // the tank input drive (the original's 0.5*1.5)
constexpr double kTankDriveAmount = 1.2;    // the per-coil tanh output drive

//------------------------------------------------------------------------
// Randomized allpass ("Random Allpass") coefficient curve constants.
//------------------------------------------------------------------------
constexpr double kCoefCurveBase = 0.65;    // curve floor at stage 0
constexpr double kCoefCurveSpan = 0.3;     // curved rise across the chain
constexpr double kCoefVarianceSpan = 0.04;  // per-stage variance span (±0.02)
constexpr double kCoefVarianceHalf = 0.02;
constexpr double kCoefClampMin = 0.1;
constexpr double kCoefClampMax = 0.95;

//========================================================================
// Parameter derivations. Each function instantiates at the caller's scalar
// type (double for SpringReverb, float for SpringStage); the expression
// order matches the pre-extraction code at BOTH sites so neither output
// changes.
//========================================================================

// size 0..1 -> base delay length in samples (linear; the tail comes from the
// feedback, so a modest base length gives a long spring), in the caller's
// base-rate domain.
template <typename T>
inline T sizeToSamples(T norm) {
  return T(kMinDelaySamples) + norm * (T(kMaxDelaySamples) - T(kMinDelaySamples));
}

// pitch 0..1 -> semitones (-32..+32).
template <typename T>
inline T pitchToSemitones(T norm) {
  return norm * T(kSemitoneSpan) + T(kSemitoneOffset);
}

// Semitones -> delay-length pitch scale (lower pitch = longer/deeper).
template <typename T>
inline T pitchScaleFromSemitones(T semitones) {
  return std::pow(T(2.0), -semitones / T(kOctaveDivisor));
}

// coils 0..1 -> 1..kMaxCoils coils.
template <typename T>
inline int coilsFromNorm(T norm) {
  const int c = static_cast<int>(std::lround(norm * T(kMaxCoils - 1))) + 1;
  return std::clamp(c, 1, kMaxCoils);
}

// stages 0..1 -> 1..kMaxStages dispersion stages.
template <typename T>
inline int stagesFromNorm(T norm) {
  const int s = static_cast<int>(std::lround(norm * T(kMaxStages - 1))) + 1;
  return std::clamp(s, 1, kMaxStages);
}

// Feedback: resonance 0..1 -> 0..~1.05 (a little self-oscillation headroom),
// minus a coupling-dependent bleed (more coupling = more inter-coil energy,
// so pull the per-coil feedback down to stay stable).
template <typename T>
inline T feedbackFromResonance(T resonance, T coupling) {
  return std::clamp(resonance * T(kResonanceScale) - coupling * T(kCouplingBleed),
                    T(0.0), T(kFeedbackCeiling));
}

// Tape-mode feedback clamp: a small, dark, fast spring character.
template <typename T>
inline T tapeFeedbackClamp(T feedback) {
  return std::clamp(feedback, T(kTapeFeedbackMin), T(kTapeFeedbackMax));
}

// Tape-mode base delay: 0.40x the standard length, clamped to
// [kTapeDelayMin, kTapeDelayMax] scaled by the caller's rateScale.
template <typename T>
inline T tapeBaseDelay(T baseDelay, T rateScale) {
  return std::clamp(baseDelay * T(kTapeDelayScale), T(kTapeDelayMin) * rateScale,
                    T(kTapeDelayMax) * rateScale);
}

// Coupling -> per-coil cross-couple gain.
template <typename T>
inline T crossCoupleFromCoupling(T coupling) {
  return coupling * T(kXCoupleScale);
}

// (pitchScale - 1) -> the damping offset (deeper pitch smears more).
template <typename T>
inline T pitchDampingOffset(T pitchScale) {
  return (pitchScale - T(1.0)) * T(kPitchDampingScale);
}

// Effective damping: the damping param plus the pitch offset, clamped.
template <typename T>
inline T effectiveDamping(T damping, T offset) {
  return std::clamp(damping + offset, T(0.0), T(kDampingCeiling));
}

// Per-coil-count level normalization (keep the sum in range as coils are
// added). Note: the body evaluates in double even when instantiated at float
// (std::sqrt over the static_cast<double> coil count, double promotions,
// float return); a float-exact variant would require re-gating the
// bit-identity tests.
template <typename T>
inline T coilNormFactor(int coils) {
  return T(kNormLevelNumerator) /
         (T(1.0) + std::sqrt(static_cast<double>(coils)) * T(kNormCoilSqrt));
}

// Modulation: rate 0..1 -> 0..kModRateMaxHz Hz (quadratic: slow at the low
// end); depth 0..1 -> a fraction (0..kModDepthMax) of the base delay.
template <typename T>
inline T modRateHz(T norm) {
  return norm * norm * T(kModRateMaxHz);
}

template <typename T>
inline T modDepthFraction(T norm) {
  return norm * T(kModDepthMax);
}

// Spread: the coil lengths fan out around the base length. Float domain at
// both call sites (the fan math was float in both pre-extraction versions).
inline float spreadFanFactor(int coil, int safeCoils, float spread) {
  if (safeCoils <= 1)
    return 1.0f;
  const float invCoilCount = 1.0f / static_cast<float>(safeCoils - 1);
  const float spreadOffset = static_cast<float>(coil) * invCoilCount;
  return 1.0f +
         (spreadOffset - 0.5f) * spread * static_cast<float>(kSpreadScale);
}

// One coil's modulated-delay tap target: base * pitch * spread, clamped to
// [1, cap] so the LFO can never read past the allocated capacity.
template <typename T>
inline T coilTargetDelay(T baseDelay, T pitchScale, float spreadFactor, int cap) {
  return std::clamp(baseDelay * pitchScale * spreadFactor, T(1.0), T(cap));
}

// One coil's LFO depth in samples (fraction of the base delay, pitch-scaled).
template <typename T>
inline T modDepthSamples(T baseDelay, T depthFraction, T pitchScale) {
  return baseDelay * depthFraction * pitchScale;
}

// Density-comb delay: the A/B recipe number scaled to the engine rate and
// pitch, clamped to [1, cap].
// NOTE the product order (base * rateScale) * pitchScale: SpringReverb's
// historical order. SpringStage historically evaluated
// (base * pitchScale) * rateScale; probed to be bit-identical in float at
// both rates SpringStage can ever see (24000 / 48000 over its 44.1 kHz
// base, both density constants), so the shared order is safe for its
// bit-identity gate -- but a NEW base rate would need re-probing.
template <typename T>
inline T densityDelaySamples(T baseDensity, T rateScale, T pitchScale, int cap) {
  return std::clamp(baseDensity * rateScale * pitchScale, T(1.0), T(cap));
}

//========================================================================
// Randomized allpass coefficient curve (the tank's "Random Allpass"
// character): curve(n) = kCoefCurveBase + kCoefCurveSpan * n^2 for
// n = i/(N-1), plus a per-stage variance draw of ±0.02, clamped to
// [kCoefClampMin, kCoefClampMax].
//
// The two curve orders below are NOT bit-equivalent (18 of 256 stages differ
// by 1 ULP); each spring implementation keeps its own historical order
// because both outputs are gated. See the header comment.
//========================================================================
inline float coilCurveSq(float n) {  // SpringReverb's historical order
  const float nSq = n * n;
  return static_cast<float>(kCoefCurveBase) +
         static_cast<float>(kCoefCurveSpan) * nSq;
}

inline float coilCurveScaled(float n) {  // SpringStage's historical order
  return static_cast<float>(kCoefCurveBase) + static_cast<float>(kCoefCurveSpan) * n * n;
}

// Per-stage variance from a unit draw in [0,1).
inline float coilCoefVariance(float unitDraw) {
  return unitDraw * static_cast<float>(kCoefVarianceSpan) -
         static_cast<float>(kCoefVarianceHalf);
}

// Clamp a dispersion coefficient to the stable range.
inline float clampCoilCoef(float a) {
  return std::clamp(a, static_cast<float>(kCoefClampMin),
                    static_cast<float>(kCoefClampMax));
}

// Fill one coil's randomized allpass coefficient bank. `curve` is one of the
// two coilCurve* evaluators above; `draw` is the implementation's random
// source (POLICY): SpringReverb draws from juce::Random, SpringStage from a
// deterministic LCG seeded 0x5A5A5A5A. Callers draw in (coil, stage) order
// so their historical streams stay bit-identical.
// Precondition: numStages >= 2 (the i/(numStages - 1) parameterisation
// divides by numStages - 1; numStages == 1 would yield inf, clamped to
// kCoefClampMax). Both current callers pass 256.
template <typename CurveFn, typename Draw>
inline void fillCoilCoefCurve(float* coeffs, int numStages, CurveFn curve, Draw draw) {
  const float invNumStages = 1.0f / static_cast<float>(numStages - 1);
  for (int i = 0; i < numStages; ++i) {
    const float n = static_cast<float>(i) * invNumStages;
    const float variance = coilCoefVariance(draw());
    coeffs[static_cast<size_t>(i)] = clampCoilCoef(curve(n) + variance);
  }
}

}  // namespace t3k::spring