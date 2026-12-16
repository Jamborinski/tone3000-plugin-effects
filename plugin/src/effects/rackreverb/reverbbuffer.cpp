//------------------------------------------------------------------------
// Rack Reverb DSP core implementation (see reverbbuffer.h for the module
// overview and the tone3000 extension list).
//------------------------------------------------------------------------

#include "reverbbuffer.h"
#include "RBDenormals.hpp"  // tone3000 (audit A3): scoped FTZ|DAZ guard
#include <algorithm>
#include <cmath>

namespace wetverbbuf {

static const int PRIMES[] = {
    31, 37, 41, 43, 47, 53, 59, 61, 67, 71, 73, 79, 83, 89, 97, 101, 103,
    107, 109, 113, 127, 131, 137, 139, 149, 151, 157, 163, 167, 173
};
static const int NUM_PRIMES = sizeof(PRIMES) / sizeof(PRIMES[0]);

// tone3000 (audit C2, Schroeder per-comb damping): the delay-length exponent
// p in r_c = (D_min/D_c)^p -- longer combs get a proportionally lower
// in-loop band corner (darker). Selected by measurement (late-tail band
// energy + tail autocorrelation at p=0.25 vs p=0.5; see the C2 commit
// message for the numbers and the rejected alternative).
static constexpr float kCombDampDelayExp = 0.25f;

// tone3000 (fix S1): gated mono re-injection constants -- see the gate block
// in processStereo. kMonoReinjectK = 1.0 feeds balanced material the pre-C1
// mono sum (measured: Plate tail side/mid 1.3328 vs baseline 1.3329 at width
// 1.0, corr -0.2798 == baseline; Rich Plate 1.8564 vs 1.9584 pre-fix).
// Hard-pan renders stay bit-identical to the per-channel feed (the gate
// closes on a silent channel); mirror renders move off the post-C1 baseline
// BY DESIGN on the comb path (digest re-record in this commit) and stay
// bit-identical on the tank path (deviation form -- see the gate block).
// Retune path: the measured k-curve on Plate is k 0.35 -> 1.774, 0.5 ->
// 1.644, 0.7 -> 1.484, 1.0 -> 1.333 side/mid, so k = 0.7 is the
// conservative knee if the full mono character ever needs walking back --
// the energy-balance gate keeps hard-panned image-following exact at ANY k
// (kReinject = k * balance, balance == 0 on a silent channel).
static constexpr float kMonoReinjectK = 1.0f;
// One-pole coefficient on |input|: ~104 ms envelope at the 48 kHz internal
// rate. Slow enough that the gate tracks pan POSITION, not per-sample
// dynamics; fast enough that a panned move re-opens the per-channel feed
// within an envelope time constant.
static constexpr float kGateEnvelopeCoef = 0.0002f;

// tone3000 (audit C2): fast log2/exp2 for the per-comb damping factors --
// see the comb block in processStereo. Bit-trick + series forms (~10 ns per
// call) replacing libm (~0.3 us per call in this build). Verified against
// std::log2/std::exp2 over the engine's ranges: log2 max abs err 4.8e-7 on
// [0.015, 2]; exp2 max rel err 3.3e-6 on [-8, 8]; end-to-end coefficient
// error < 3e-6. Both are exact at the anchor points the bit-identity relies
// on: fastLog2f(1.0f) == 0.0f and fastExp2f(0.0f) == 1.0f.
static inline float fastLog2f(float x)
{
    union { float f; int32_t i; } u;
    u.f = x;
    float e = static_cast<float>(u.i >> 23) - 127.0f;
    float m = 1.0f + static_cast<float>(u.i & 0x007FFFFF) * (1.0f / 8388608.0f);
    if (m > 1.4142135623730951f)  // sqrt(2): fold into [0.707, 1.414)
    {
        m *= 0.5f;
        e += 1.0f;
    }
    // log2(m) via the atanh form: z in [-0.172, 0.172], truncation < 5e-8.
    const float z = (m - 1.0f) / (m + 1.0f);
    const float z2 = z * z;
    const float s = z * (1.0f + z2 * (1.0f / 3.0f
                  + z2 * (1.0f / 5.0f + z2 * (1.0f / 7.0f))));
    return e + s * 2.8853900817779265f;  // 2/ln2
}

static inline float fastExp2f(float x)
{
    // 2^x = 2^n * 2^f with n = round(x) (the 1.5*2^23 magic constant forces
    // round-to-nearest-even into the mantissa), f in [-0.5, 0.5].
    const float n = (x + 12582912.0f) - 12582912.0f;
    const float f = x - n;
    const float u = f * 0.6931471805599453f;  // f * ln2, |u| <= 0.347
    // 2^f = 1 + u + u^2/2 + u^3/6 + u^4/24 + u^5/120; truncation < 2.5e-6.
    const float p = 1.0f + u * (1.0f + u * (0.5f + u * (1.0f / 6.0f
                  + u * (1.0f / 24.0f + u * (1.0f / 120.0f)))));
    union { float f; int32_t i; } v;
    v.f = p;
    v.i += static_cast<int32_t>(n) << 23;  // exact 2^n scaling (result normal)
    return v.f;
}

//------------------------------------------------------------------------
// Early reflection tap patterns per program
// Each tap: { delayMs, gainL, gainR }
// L/R gains differ slightly for stereo imaging.
// Gains decay with distance to simulate absorption.
//------------------------------------------------------------------------
const EarlyReflectionPattern EARLY_REFLECTION_PATTERNS[7] = {
    // Room: small space, tight reflections 3-25ms
    { 6, {
        {  3.1f, 0.40f, 0.34f },
        {  7.3f, 0.33f, 0.38f },
        { 11.7f, 0.28f, 0.25f },
        { 16.1f, 0.21f, 0.24f },
        { 19.8f, 0.15f, 0.13f },
        { 24.3f, 0.09f, 0.11f },
        {  0.0f, 0.00f, 0.00f },
        {  0.0f, 0.00f, 0.00f },
    }},
    // Plate: dense, 5 taps at 2-17ms
    { 5, {
        {  1.7f, 0.36f, 0.33f },
        {  4.3f, 0.34f, 0.36f },
        {  7.9f, 0.31f, 0.29f },
        { 11.3f, 0.28f, 0.31f },
        { 16.7f, 0.24f, 0.22f },
        {  0.0f, 0.00f, 0.00f },
        {  0.0f, 0.00f, 0.00f },
        {  0.0f, 0.00f, 0.00f },
    }},
    // Hall: wider spacing, 7 taps at 8-53ms
    { 7, {
        {  8.3f, 0.36f, 0.30f },
        { 15.7f, 0.30f, 0.34f },
        { 22.1f, 0.25f, 0.22f },
        { 29.9f, 0.20f, 0.24f },
        { 37.3f, 0.16f, 0.14f },
        { 44.7f, 0.11f, 0.13f },
        { 53.1f, 0.07f, 0.06f },
        {  0.0f, 0.00f, 0.00f },
    }},
    // Cathedral: wide spacing, 8 taps at 12-79ms
    { 8, {
        { 12.1f, 0.32f, 0.26f },
        { 21.7f, 0.28f, 0.31f },
        { 31.3f, 0.23f, 0.20f },
        { 41.9f, 0.19f, 0.22f },
        { 52.7f, 0.15f, 0.13f },
        { 61.3f, 0.11f, 0.13f },
        { 71.9f, 0.07f, 0.06f },
        { 79.3f, 0.04f, 0.05f },
    }},
    // Ambient: sparse, ethereal, 6 taps at 15-92ms
    { 6, {
        { 15.3f, 0.28f, 0.22f },
        { 31.7f, 0.24f, 0.27f },
        { 49.1f, 0.19f, 0.16f },
        { 63.9f, 0.14f, 0.17f },
        { 78.3f, 0.09f, 0.07f },
        { 91.7f, 0.05f, 0.06f },
        {  0.0f, 0.00f, 0.00f },
        {  0.0f, 0.00f, 0.00f },
    }},
    // tone3000 (audit C3): Chamber -- a small hard-surfaced room: denser and
    // closer than the Hall pattern (7 taps at 4.7-32.5 ms vs 8.3-53.1). The
    // gain envelope tracks Hall (L sum 1.47 / R sum 1.44 vs 1.45 / 1.43) so
    // the re-voiced modes barely move in level; the tighter spacing reads as
    // a smaller, brighter room because the index-based tap darkening covers
    // less time.
    { 7, {
        {  4.7f, 0.33f, 0.29f },
        {  8.9f, 0.30f, 0.33f },
        { 12.8f, 0.26f, 0.23f },
        { 16.9f, 0.22f, 0.25f },
        { 21.3f, 0.17f, 0.15f },
        { 26.7f, 0.12f, 0.13f },
        { 32.5f, 0.07f, 0.06f },
        {  0.0f, 0.00f, 0.00f },
    }},
    // tone3000 (audit C3): Concert Hall -- wider and more spacious than the
    // Hall pattern: 8 taps (full MAX_TAPS) at 11.2-82.4 ms. The eighth tap
    // takes coef 0.60 under the index ramp (Hall's last is 0.65), darkening
    // the far reflections a touch more. Gain envelope L 1.47 / R 1.45.
    { 8, {
        { 11.2f, 0.33f, 0.28f },
        { 19.6f, 0.29f, 0.32f },
        { 28.4f, 0.24f, 0.21f },
        { 37.5f, 0.20f, 0.24f },
        { 47.1f, 0.16f, 0.14f },
        { 57.3f, 0.12f, 0.13f },
        { 69.8f, 0.08f, 0.07f },
        { 82.4f, 0.05f, 0.06f },
    }},
};

//------------------------------------------------------------------------
// tone3000: image-source early taps (Room mode, earlyStyle = 1). Five
// discrete reflections: fixed delays, per-tap gains and stereo pan
// (p = fraction to the left: gainL = g*p, gainR = g*(1-p)). The scale
// normalises the total early energy (sum of squared per-channel gains,
// mono input) to the legacy Room pattern's early burst (0.8311) -- the
// raw taps sum to 0.1824, so the scale is sqrt(0.8311/0.1824) ~= 2.1348.
// Delays land AFTER the pre-delay (5 ms Room preset), i.e. 6.2-11.3 ms
// after the dry hit.
//------------------------------------------------------------------------
static const float IMAGE_TAP_DELAY_MS[5] = {1.2f, 2.1f, 3.4f, 4.8f, 6.3f};
static const float IMAGE_TAP_GAIN[5] = {0.34f, 0.28f, 0.22f, 0.18f, 0.15f};
static const float IMAGE_TAP_PAN[5] = {0.8f, 0.7f, 0.5f, 0.3f, 0.2f};
static const float IMAGE_TAP_SCALE = 2.1348f;

//------------------------------------------------------------------------
// tone3000: SpringStage implementation (RackReverb mode 6 "Spring")
//------------------------------------------------------------------------

void SpringStage::prepare(double sampleRate)
{
    rate_ = sampleRate > 0.0 ? sampleRate : 24000.0;
    const float rateScale = static_cast<float>(rate_ / kBaseRate);

    // --- User's reference recipe (0..1 normalized) ---
    // tone3000 (de-delay pass): the original 2-coil / 1-allpass / 0.71-fb
    // loop repeated coherently every ~90 ms with a slow decay -- it sounded
    // like a discrete delay, not a spring. Real springs smear the repeat
    // across MANY coils + allpass diffusion. So: 4 coils (was 2), a wider
    // coil fan, ~26 allpass stages of diffusion (was 1), and a shorter decay
    // (resonance 0.69 -> 0.64).
    constexpr float kSize = 0.70f;
    constexpr float kResonance = 0.66f;  // slightly longer decay
    constexpr float kDamping = 0.30f;  // more resonant / metallic (less damped)
    constexpr float kCoupling = 0.32f;
    constexpr float kSpread = 0.95f;  // more coil spread = more "boing" wobble
    constexpr float kPitch = 0.40f;
    constexpr float kCoils = 0.62f;  // 4->5 coils, more interactions
    constexpr float kStages = 0.03f;  // 26->~8 allpass stages: less smoothing = more metallic, less rack-like
    constexpr float kModRate = 0.0f;
    constexpr float kModDepth = 0.0f;

    // --- Derive DSP constants (shared tank math, t3k::spring -- the same
    // functions the standalone SpringReverb uses; float instantiation at
    // this stage's 44.1 kHz-denominated recipe precision) ---
    activeCoils_ = t3k::spring::coilsFromNorm(kCoils);
    stages_ = t3k::spring::stagesFromNorm(kStages);

    // Size: 50..4000 samples at 44.1k, converted to the engine's rate.
    baseDelaySamp_ = t3k::spring::sizeToSamples(kSize) * rateScale;

    // Pitch: -32..+32 semitones -> delay-length scale.
    pitchScale_ = t3k::spring::pitchScaleFromSemitones(
        t3k::spring::pitchToSemitones(kPitch));
    const float pitchDampingOffset = t3k::spring::pitchDampingOffset(pitchScale_);

    // Feedback: resonance 0..1 -> 0..~1.05, minus coupling bleed.
    feedback_ = t3k::spring::feedbackFromResonance(kResonance, kCoupling);
    xCouple_ = t3k::spring::crossCoupleFromCoupling(kCoupling);

    // Modulation (off in the reference recipe).
    lfoRate_ = t3k::spring::modRateHz(kModRate);
    lfoDepth_ = t3k::spring::modDepthFraction(kModDepth);

    // Normalization.
    normFactor_ = t3k::spring::coilNormFactor<float>(activeCoils_);

    // --- Size delay lines for the worst case at 48 kHz ---
    const int maxDelay = static_cast<int>(kDelayCapacity44k * 48000.0 / kBaseRate) + 64;
    const int maxDensity = static_cast<int>(kDensityMax44k * 48000.0 / kBaseRate) + 64;

    for (auto& c : coils_)
    {
        c.delay.alloc(maxDelay);
        c.densityDelay.alloc(maxDensity);
    }

    // --- Per-coil targets ---
    const float effectiveDamping =
        t3k::spring::effectiveDamping(kDamping, pitchDampingOffset);
    const int safeCoils = std::min(activeCoils_, kMaxCoils);

    for (int c = 0; c < kMaxCoils; ++c)
    {
        auto& coil = coils_[static_cast<size_t>(c)];
        coil.numStages = stages_;
        coil.dampingCoeff = 1.0f - effectiveDamping;

        // Spread: coil lengths fan out around the base.
        const float spreadFactor = t3k::spring::spreadFanFactor(c, safeCoils, kSpread);

        const int cap = maxDelay - 1;
        coil.targetDelay = t3k::spring::coilTargetDelay(
            baseDelaySamp_, pitchScale_, spreadFactor, cap);
        coil.targetDepth = t3k::spring::modDepthSamples(
            baseDelaySamp_, lfoDepth_, pitchScale_);

        // Density comb delay (A/B alternating), pitch-scaled, at the engine's
        // rate. (The shared helper's product order is bit-identical to this
        // stage's historical order at both engine rates -- see the note on
        // densityDelaySamples in SpringTankMath.h.)
        const float baseDens = (c % 2)
            ? static_cast<float>(t3k::spring::kDensityCoilB)
            : static_cast<float>(t3k::spring::kDensityCoilA);
        coil.densityDelay.setDelay(static_cast<int>(
            t3k::spring::densityDelaySamples(baseDens, rateScale, pitchScale_,
                                             maxDensity - 1)));
    }

    // --- Allpass coefficients (deterministic LCG) ---
    buildCoeffs();

    // --- Stage-internal coloration ---
    buildColoration();

    reset();
    prepared_ = true;
}

void SpringStage::buildCoeffs()
{
    // Randomized curved allpass profile (the house spring's "Random Allpass"):
    // 0.65 + 0.3*(i/N)^2 ± 0.02, clamped to [0.1, 0.95] -- the curve math is
    // shared with the standalone SpringReverb (t3k::spring), evaluated in THIS
    // stage's historical association order (coilCurveScaled; the two orders are
    // not bit-equivalent -- see SpringTankMath.h). Deterministic LCG (same
    // PRNG as FdnDiffuser's g-table) for reproducible renders -- the draw
    // source is this stage's policy; SpringReverb draws from juce::Random.
    uint32_t s = 0x5A5A5A5Au;
    for (int c = 0; c < kMaxCoils; ++c)
    {
        t3k::spring::fillCoilCoefCurve(
            coils_[static_cast<size_t>(c)].coeffs.data(), kMaxStages,
            &t3k::spring::coilCurveScaled, [&s] { return lcgNext(s); });
    }
}

void SpringStage::buildColoration()
{
    const double r = rate_;

    // 250 Hz 1-pole HP.
    hp250_.setCoefficients(r, 250.0, OnePoleFilter::Type::HighPass);
    // 4.5 kHz 1-pole LP.
    lp4500_.setCoefficients(r, 4500.0, OnePoleFilter::Type::LowPass);

    // +4 dB peaking mid @ 1.7 kHz (RBJ biquad, Q=1).
    const double w0 = 2.0 * 3.14159265358979323846 * 1700.0 / r;
    const double A = std::pow(10.0, 4.0 / 20.0);  // 4 dB
    const double alpha = std::sin(w0) / 2.0;     // Q = 1
    const double b0 = 1.0 + alpha * A;
    const double b1 = -2.0 * std::cos(w0);
    const double b2 = 1.0 - alpha * A;
    const double a0 = 1.0 + alpha / A;
    const double a1 = -2.0 * std::cos(w0);
    const double a2 = 1.0 - alpha / A;
    eqB0_ = static_cast<float>(b0 / a0);
    eqB1_ = static_cast<float>(b1 / a0);
    eqB2_ = static_cast<float>(b2 / a0);
    eqA1_ = static_cast<float>(a1 / a0);
    eqA2_ = static_cast<float>(a2 / a0);
    eqX1L_ = eqX2L_ = eqY1L_ = eqY2L_ = 0.0f;
    eqX1R_ = eqX2R_ = eqY1R_ = eqY2R_ = 0.0f;
}

void SpringStage::reset()
{
    for (auto& c : coils_) c.clear();
    hp250_.reset();
    lp4500_.reset();
    eqX1L_ = eqX2L_ = eqY1L_ = eqY2L_ = 0.0f;
    eqX1R_ = eqX2R_ = eqY1R_ = eqY2R_ = 0.0f;
}

void SpringStage::process(float monoIn, float& outL, float& outR)
{
    if (!prepared_) { outL = 0.0f; outR = 0.0f; return; }

    const float driveIn = std::tanh(monoIn * kInputDrive);
    const int safeCoils = std::min(activeCoils_, kMaxCoils);

    float sumL = 0.0f, sumR = 0.0f;

    for (int c = 0; c < safeCoils; ++c)
    {
        auto& coil = coils_[static_cast<size_t>(c)];
        const int prevIdx = (c == 0) ? (safeCoils - 1) : (c - 1);
        const float coupled = driveIn +
            coils_[static_cast<size_t>(prevIdx)].lastOut * xCouple_;

        // LFO (off when lfoRate_ == 0, which is the reference recipe).
        // tone3000 (CPU): at lfoDepth_ == 0 the modDepthSamples derivation
        // (base * 0.0f * pitch, all positive factors) puts EXACTLY +0.0f in
        // coil.targetDepth, so lfo * targetDepth is +/-0.0f and targetDelay
        // + (+/-0.0f) == targetDelay exactly (targetDelay is clamped >= 1):
        // skipping the sin and keeping lfo = +0.0f reproduces the old
        // modDelay bits (same int cast downstream). The guard keys on the
        // same depth value the multiply consumes -- setModulation()/prepare()
        // re-derive targetDepth from lfoDepth_ together, so lfoDepth_ == 0
        // <=> targetDepth == 0 at every process() call. The PHASE ADVANCE
        // stays unconditional: lfoPhase is state, and when a depth glide
        // opens the gate (depth > 0) the first live sin must see the phase
        // the old code would have carried.
        float lfo = 0.0f;
        if (lfoRate_ > 0.0f)
        {
            coil.lfoPhase += lfoRate_ / static_cast<float>(rate_);
            coil.lfoPhase -= std::floor(coil.lfoPhase);
            if (lfoDepth_ != 0.0f)
                lfo = std::sin(coil.lfoPhase * 6.283185307179586f);
        }

        // Modulated delay tap (integer, clamped to the allocated capacity).
        const int modDelay = std::max(1, static_cast<int>(
            std::min(static_cast<float>(coil.delay.buf.size()) - 1.0f,
                     coil.targetDelay + lfo * coil.targetDepth)));
        coil.delay.setDelay(modDelay);

        // Feedback + DC block (the spring's "splash" control).
        const float feedbackSig = coil.lastOut * feedback_;
        coil.hpMem += kDcBlockCoef * (feedbackSig - coil.hpMem);
        const float inner = coupled + feedbackSig - coil.hpMem;

        // Delay line.
        coil.delay.write(inner);
        float out = coil.delay.read();

        // Density comb (pre-diffusion smear).
        const float delayOut = coil.densityDelay.read();
        const float y = out + kDensityCoef * delayOut;
        coil.densityDelay.write(y);
        out = delayOut - kDensityCoef * y;

        // Allpass dispersion chain.
        for (int i = 0; i < coil.numStages; ++i)
            out = coil.allpasses[static_cast<size_t>(i)].process(
                out, coil.coeffs[static_cast<size_t>(i)]);

        // 1-pole LP damping.
        coil.dampingMem += coil.dampingCoeff * (out - coil.dampingMem);
        out = coil.dampingMem;

        // tanh soft-clip (the spring's metallic drive).
        out = std::tanh(out * kDriveAmount);

        coil.lastOut = out;

        // Stereo split (even coils -> L, odd -> R).
        if (c % 2) sumR += out;
        else sumL += out;
    }

    // Normalize (normFactor_ * levelScale_ brings the spring output in line
    // with the comb-body modes' wet-trimmed level).
    const float scale = normFactor_ * levelScale_;
    float l = sumL * scale;
    float r = sumR * scale;

    // Stage-internal coloration (250 Hz HP -> 4.5 kHz LP -> +4 dB @1.7 kHz).
    l = hp250_.process(l);
    r = hp250_.process(r);
    l = lp4500_.process(l);
    r = lp4500_.process(r);

    // Biquad peaking EQ (direct form II transposed, per channel).
    {
        const float yl = eqB0_ * l + eqB1_ * eqX1L_ + eqB2_ * eqX2L_
                       - eqA1_ * eqY1L_ - eqA2_ * eqY2L_;
        eqX2L_ = eqX1L_; eqX1L_ = l;
        eqY2L_ = eqY1L_; eqY1L_ = yl;
        l = yl;
    }
    {
        const float yr = eqB0_ * r + eqB1_ * eqX1R_ + eqB2_ * eqX2R_
                       - eqA1_ * eqY1R_ - eqA2_ * eqY2R_;
        eqX2R_ = eqX1R_; eqX1R_ = r;
        eqY2R_ = eqY1R_; eqY1R_ = yr;
        r = yr;
    }

    // Safety clamp.
    l = std::max(-4.0f, std::min(4.0f, l));
    r = std::max(-4.0f, std::min(4.0f, r));

    outL = l;
    outR = r;
}

//------------------------------------------------------------------------
ReverbBuffer::ReverbBuffer()
: hostSampleRate(44100.0)
, maxDelaySamples(0)
, rng(std::random_device{}())
, dist(-1.0f, 1.0f)
{
}

//------------------------------------------------------------------------
ReverbBuffer::~ReverbBuffer()
{
}

//--- tone3000 parameter setters (stock defaults = the upstream behaviour) ---

void ReverbBuffer::setBitDepth(int idx)
{
    // 8/12/16/24-bit -> 256/4096/65536/16777216 levels (idx 1 = 12-bit = the
    // stock LEVELS = 4096). 1<<24 fits int32; the dither amplitude scales down
    // with the grid, so 24-bit is transparent with no special-case branch.
    static const int kLevels[4] = {256, 4096, 65536, 16777216};
    const int clamped = std::max(0, std::min(3, idx));
    quantLevels_ = kLevels[clamped];
}

void ReverbBuffer::setNoise(float n)
{
    noise_ = static_cast<float>(std::max(0.0, std::min(1.0, static_cast<double>(n))));
}

void ReverbBuffer::setInternalRate(double rate)
{
    internalRate_ = (rate > 32000.0) ? kMaxInternalRate : kDefaultInternalRate;
    // Re-arm the anti-alias / reconstruction filters at the new rate's cutoff
    // (10 kHz @ 24k, 19 kHz @ 48k). The character HP/LP filters are re-armed by
    // the setOutputFilters() call the wrapper makes immediately after.
    const double aaHz = antiAliasCutoff();
    antiAliasL.setCoefficients(hostSampleRate, aaHz, OnePoleFilter::Type::LowPass);
    antiAliasR.setCoefficients(hostSampleRate, aaHz, OnePoleFilter::Type::LowPass);
    reconstructL.setCoefficients(hostSampleRate, aaHz, OnePoleFilter::Type::LowPass);
    reconstructR.setCoefficients(hostSampleRate, aaHz, OnePoleFilter::Type::LowPass);
    // The steep hi-fi cascade (audit Wave E) is armed at the host rate in
    // prepare(); its coefficients do not depend on the internal rate, and
    // the reset() below clears its state on the rate switch.
    // tone3000: re-arm the low-mid fill's rate-constant coefficients at the new
    // rate (the reset() below clears the filter states with the line clear).
    lowMidFillL_.prepare(rate);
    lowMidFillR_.prepare(rate);
    // tone3000 (Hall family uniqueness pass A): re-arm the FDN LFOs at the
    // new rate (the LFO phase increments depend on the sample rate).
    fdnL_.prepare(internalRate_);
    fdnR_.prepare(internalRate_);
    // tone3000 (Hall/Plate uniqueness pass B): re-arm the spectral biquads at
    // the new rate (the PEQ/shelf coefficients depend on the internal rate).
    rebuildCombPeak();
    rebuildHfShelf();
    // tone3000 (audit A2): re-prepare the rate-scaled stages. HallTank scales
    // every delay/LFO by its stored rate_ and SpringStage scales its coil
    // delays by rate_/44100 and arms its biquads at the rate -- without this
    // they would keep the previous rate's geometry on the new line (tank T60
    // colour an octave off, spring delays/LFOs mis-scaled). The wrapper
    // re-applies the level/modulation setters right after setInternalRate, so
    // the re-prepare's state clear is covered by the same contract as the
    // FDN re-arm above.
    hallTank_.prepare(internalRate_);
    springStage_.prepare(internalRate_);
    // The stored samples are in the previous rate's time units: clear the line
    // (a clean reset on the rate switch, like WetDelayBuffer::setInternalRate).
    reset();
}

void ReverbBuffer::setOutputFilters(double hpHz, double lpHz)
{
    highPassL.setCoefficients(internalRate_, hpHz, OnePoleFilter::Type::HighPass);
    highPassR.setCoefficients(internalRate_, hpHz, OnePoleFilter::Type::HighPass);
    lowPassL.setCoefficients(internalRate_, lpHz, OnePoleFilter::Type::LowPass);
    lowPassR.setCoefficients(internalRate_, lpHz, OnePoleFilter::Type::LowPass);
    // tone3000: arm the matched-dither low-pass at the SAME dark cutoff as the
    // signal low-pass, so the dither floor's high end tracks the tail's
    // darkening (the "noisy below 9 kHz" fix). See the ditherLpL/R member note.
    ditherLpL.setCoefficients(internalRate_, lpHz, OnePoleFilter::Type::LowPass);
    ditherLpR.setCoefficients(internalRate_, lpHz, OnePoleFilter::Type::LowPass);
}

void ReverbBuffer::setDrive(float linGain)
{
    driveGain_ = linGain;
}

void ReverbBuffer::setCombModulation(double rateHz, float depth)
{
    lfoRate_ = static_cast<float>(rateHz > 0.0 ? rateHz : 0.0);
    lfoDepth_ = static_cast<float>(
        std::max(0.0, std::min(1.0, static_cast<double>(depth))));
}

//------------------------------------------------------------------------
void ReverbBuffer::prepare(double sampleRate, float maxDecaySeconds)
{
    hostSampleRate = sampleRate;
    
    // Clamp sample rate to reasonable range
    if (hostSampleRate < 22050.0) hostSampleRate = 22050.0;
    if (hostSampleRate > 192000.0) hostSampleRate = 192000.0;
    
    // tone3000: size the state for the FAST (48 kHz) internal rate's worst
    // case so a 24k<->48k switch (setInternalRate) never reallocates; the
    // ms->sample math below uses the CURRENT internalRate_ (24 kHz default).
    // tone3000 (audit A6): the comb banks are sized from the engine's ACTUAL
    // worst-case comb read delay, not the decay-time headroom. The old
    // (maxDecaySeconds + 0.1) * 48 kHz sizing (484,801 floats x 24 banks
    // ~= 46.6 MB per instance) over-allocated ~18x for a ~27k-sample demand.
    // Envelope at kMaxInternalRate, from the engine's own delay formulas
    // (processStereo comb block + setupCombs prime offsets):
    //   base    <= 40 ms (the wrapper's Size-knob ceiling) * 1.08 (comb-LFO
    //            peak: lfoPeak = 0.08 * baseSamp * depth)
    //   prime   <= max(PRIMES) 173 * 0.25 ms * MAX_COMBS = 519 ms
    //   spread  <= 0.25 ms * stereoSpread (mode-table max 1.5); 2 ms covers
    //            any caller
    // CombFilter::setDelay still clamps every request to the bank size, so an
    // out-of-envelope baseDelayMs degrades (shorter delay), never overruns.
    // maxDecaySeconds no longer feeds the sizing (kept for API compat).
    (void)maxDecaySeconds;
    constexpr double kCombEnvelopeMs = 40.0 * 1.08 + 173.0 * 0.25 * MAX_COMBS + 2.0;
    maxDelaySamples = static_cast<int>(kCombEnvelopeMs * kMaxInternalRate / 1000.0) + 512;
    
    for (int i = 0; i < MAX_COMBS; i++)
    {
        combsL[i].prepare(maxDelaySamples);
        combsR[i].prepare(maxDelaySamples);
    }
    
    for (int i = 0; i < MAX_ALLPASSES; i++)
    {
        allpassL[i].prepare(static_cast<int>(kMaxInternalRate * 0.05));
        allpassR[i].prepare(static_cast<int>(kMaxInternalRate * 0.05));
    }
    
    preDelayL.prepare(static_cast<int>(kMaxInternalRate * 0.15));
    preDelayR.prepare(static_cast<int>(kMaxInternalRate * 0.15));
    
    // Early reflections: max 500ms at internal rate (enough for prime delays up to 200ms)
    earlyReflections.prepare(static_cast<int>(kMaxInternalRate * 0.5));

    // tone3000: the image-tap stage needs the same headroom (its longest
    // tap is 6.3 ms, so this is far more than it uses).
    earlyImageTaps.prepare(static_cast<int>(kMaxInternalRate * 0.5));
    
    // tone3000: the 64-line FDN stages carry no delay lines beyond their
    // 1-sample states; the g-tables are (re)generated here deterministically.
    fdnL_.prepare(internalRate_);
    fdnR_.prepare(internalRate_);
    
    // tone3000: the modulated Dattorro figure-eight tank (Hall mode) sizes its
    // delay/density buffers for the current internal rate.
    hallTank_.prepare(internalRate_);
    
    // tone3000: the digital-spring stage (Spring mode) sizes its delay lines
    // for the 48 kHz worst case (same as the combs) and computes its
    // derived params + coloration filters at the current internal rate.
    springStage_.prepare(internalRate_);

    // tone3000: the low-mid fill stage (CD Plate) caches its rate-constant
    // peaking coefficients at the current internal rate.
    lowMidFillL_.prepare(internalRate_);
    lowMidFillR_.prepare(internalRate_);
    
    // tone3000: the shimmer tail is a ~90 ms feedback line (+/-4 samples of
    // LFO depth); 0.1 s @48k + margin covers the worst case without the
    // multi-second comb headroom.
    shimmerLineL_.prepare(static_cast<int>(kMaxInternalRate * 0.1) + 8);
    shimmerLineR_.prepare(static_cast<int>(kMaxInternalRate * 0.1) + 8);  // tone3000 (audit C1)
    
    // Size buffers for max block size
    // tempDownL/R at host rate (8192 samples max)
    // tempInternalL/R, tempOut/LR at internal rate (48 kHz worst case)
    int maxHost = 8192;
    // tone3000 (audit A7): size from the actual host->internal ratio with no
    // arbitrary ceiling. The old 16,384 cap starved the legal 22.05 kHz host
    // + 48 kHz internal case: 8,192 host samples need ~17,833 internal
    // outputs, LinearResampler::downsample stops at maxOutputSamples, and the
    // block tail was dropped every block (FIX-1/2 degraded to sample-and-hold
    // + phase-wrap). hostSampleRate is clamped to >= 22050 above, bounding
    // this at ~17.9k samples (~286 KB across the four temp buffers) -- memory
    // stays sane without the cap.
    int maxInternal = static_cast<int>(maxHost * kMaxInternalRate / hostSampleRate) + 64;
    if (maxInternal < 256) maxInternal = 256;
    
    tempDownL.resize(maxHost, 0.0f);
    tempDownR.resize(maxHost, 0.0f);
    tempInternalL.resize(maxInternal, 0.0f);
    tempInternalR.resize(maxInternal, 0.0f);
    tempOutL.resize(maxInternal, 0.0f);
    tempOutR.resize(maxInternal, 0.0f);
    
    antiAliasL.setCoefficients(hostSampleRate, antiAliasCutoff(), OnePoleFilter::Type::LowPass);
    antiAliasR.setCoefficients(hostSampleRate, antiAliasCutoff(), OnePoleFilter::Type::LowPass);
    reconstructL.setCoefficients(hostSampleRate, antiAliasCutoff(), OnePoleFilter::Type::LowPass);
    reconstructR.setCoefficients(hostSampleRate, antiAliasCutoff(), OnePoleFilter::Type::LowPass);
    // tone3000 (audit Wave E): arm the steep hi-fi cascade at the host rate
    // (its coefficients depend on hostSampleRate only; the per-block gate in
    // processStereo selects it against the one-pole path). prepare() ends
    // with reset(), which clears these stages' state.
    hiFiAAL.arm(hostSampleRate, kHiFiSteepFc);
    hiFiAAR.arm(hostSampleRate, kHiFiSteepFc);
    hiFiReconL.arm(hostSampleRate, kHiFiSteepFc);
    hiFiReconR.arm(hostSampleRate, kHiFiSteepFc);
    highPassL.setCoefficients(internalRate_, 80.0, OnePoleFilter::Type::HighPass);
    highPassR.setCoefficients(internalRate_, 80.0, OnePoleFilter::Type::HighPass);
    // Late output filter (gentle rolloff at ~6kHz for warmth)
    lowPassL.setCoefficients(internalRate_, 6000.0, OnePoleFilter::Type::LowPass);
    lowPassR.setCoefficients(internalRate_, 6000.0, OnePoleFilter::Type::LowPass);
    // tone3000: matched-dither low-pass defaults (re-armed at the mode's dark
    // cutoff by the wrapper's setOutputFilters() call after prepare).
    ditherLpL.setCoefficients(internalRate_, 6000.0, OnePoleFilter::Type::LowPass);
    ditherLpR.setCoefficients(internalRate_, 6000.0, OnePoleFilter::Type::LowPass);
    // tone3000 (Hall/Plate uniqueness pass B): arm the spectral biquads at the
    // current internal rate (the PEQ/shelf coefficients depend on the rate).
    rebuildCombPeak();
    rebuildHfShelf();
    
    reset();
}

//------------------------------------------------------------------------
// tone3000: the per-comb delay structure. The L bank base delay is
// baseDelayMs + the prime-term offset; the R bank runs a fixed small spread
// longer (free L/R decorrelation, ~0.25 ms). The base part is re-derived per
// internal sample from the gliding baseDelayMs in processStereo(); only the
// (constant) prime offsets and the spread are cached here.
void ReverbBuffer::setupCombs(int numCombs)
{
    // tone3000 (Hall family uniqueness pass A): the per-mode stereo spread
    // scale multiplies the base 0.25 ms L/R comb delay offset. 1.0 = stock.
    spreadSamp_ = static_cast<int>(std::lround(0.00025 * internalRate_ * stereoSpread_));
    if (spreadSamp_ < 1) spreadSamp_ = 1;
    for (int i = 0; i < numCombs && i < MAX_COMBS; i++)
    {
        int primeIdx = (i * 7 + 3) % NUM_PRIMES;
        combOffsetSamp_[i] = static_cast<int>(
            static_cast<float>(PRIMES[primeIdx]) * 0.25f * (i + 1) *
            internalRate_ / 1000.0);
    }
}

//------------------------------------------------------------------------
void ReverbBuffer::setupAllpasses()
{
    for (int i = 0; i < MAX_ALLPASSES; i++)
    {
        int primeIdx = (i * 11 + 7) % NUM_PRIMES;
        float delayMs = static_cast<float>(PRIMES[primeIdx]) * 0.05f + 0.3f;
        int samples = std::max(3, static_cast<int>(delayMs * internalRate_ / 1000.0));
        
        allpassL[i].setDelay(samples);
        allpassR[i].setDelay(samples + 1);
    }
}

//------------------------------------------------------------------------
void ReverbBuffer::setupEarlyReflections(int pattern)
{
    // tone3000 (audit C3): the table grew to 7 entries (5 Chamber,
    // 6 Concert Hall); the clamp tracks the table size.
    int idx = std::max(0, std::min(pattern, 6));
    const EarlyReflectionPattern& pat = EARLY_REFLECTION_PATTERNS[idx];
    earlyReflections.setTaps(pat.taps, pat.numTaps, internalRate_, earlyTapSlope_);
}

//------------------------------------------------------------------------
// tone3000: arm the image-source early taps (fixed table, re-derived on the
// current internal rate so the 24k/48k switch keeps the ms delays exact).
void ReverbBuffer::setupImageTaps()
{
    EarlyReflectionTap taps[5];
    for (int i = 0; i < 5; ++i)
    {
        taps[i].delayMs = IMAGE_TAP_DELAY_MS[i];
        taps[i].gainL = IMAGE_TAP_GAIN[i] * IMAGE_TAP_PAN[i] * IMAGE_TAP_SCALE;
        taps[i].gainR = IMAGE_TAP_GAIN[i] * (1.0f - IMAGE_TAP_PAN[i]) * IMAGE_TAP_SCALE;
    }
    earlyImageTaps.setTaps(taps, 5, internalRate_, earlyTapSlope_);
}

//------------------------------------------------------------------------
// tone3000 (Hall/Plate uniqueness pass B): re-derive the comb-feedback PEQ
// coefficients at the current internal rate for every comb (L and R). The
// combPeakDb_ == 0 case is handled inside setPeak (peaOn = false, bypass).
// tone3000 (Hall/Plate uniqueness pass B): re-derive the post-comb PEQ
// coefficients (RBJ peaking, direct-form-II transposed, shared L/R) at the
// current internal rate. Applied to the summed comb output (feedforward),
// not the feedback path. combPeakDb_ == 0 -> peqOn_ = false (bypass).
void ReverbBuffer::rebuildCombPeak()
{
    if (combPeakDb_ == 0.0f) { peqOn_ = false; return; }
    const double w0 = 2.0 * 3.14159265358979323846 * combPeakHz_ / internalRate_;
    const float cw = static_cast<float>(std::cos(w0));
    const float sw = static_cast<float>(std::sin(w0));
    const float alpha = sw / (2.0f * combPeakQ_);
    const float A = static_cast<float>(std::pow(10.0, combPeakDb_ / 20.0));
    const float b0 = 1.0f + alpha * A;
    const float b1 = -2.0f * cw;
    const float b2 = 1.0f - alpha * A;
    const float a0 = 1.0f + alpha / A;
    const float a1 = -2.0f * cw;
    const float a2 = 1.0f - alpha / A;
    peqB0_ = b0 / a0; peqB1_ = b1 / a0; peqB2_ = b2 / a0;
    peqA1_ = a1 / a0; peqA2_ = a2 / a0;
    peqOn_ = true;
}

//------------------------------------------------------------------------
// tone3000 (Hall/Plate uniqueness pass B): re-derive the post-tank high-shelf
// coefficients (RBJ high-shelf, direct-form-II transposed) at the current
// internal rate. hfShelfDb_ == 0 -> shelfOn_ = false (bypass, bit-identical).
void ReverbBuffer::rebuildHfShelf()
{
    // tone3000 (audit A5): the alpha below is sqrt(2*(A - 1/A)), NaN for any
    // negative gain (A < 1). No table row is negative today, but
    // setTankHfShelf is a public setter: clamp the gain to >= 0 (a negative
    // request degenerates to the 0 dB bypass) instead of poisoning the
    // coefficients. The b0/b2 deviation from RBJ is a known deliberate
    // measured tuning -- do NOT change it here.
    const float gainDb = std::max(0.0f, hfShelfDb_);
    if (gainDb == 0.0f) { shelfOn_ = false; return; }
    const double w0 = 2.0 * 3.14159265358979323846 * hfShelfHz_ / internalRate_;
    const float s = static_cast<float>(std::sin(w0));
    const float c = static_cast<float>(std::cos(w0));
    const float A = static_cast<float>(std::pow(10.0, gainDb / 40.0));
    const float alpha = 0.5f * s * std::sqrt(2.0f * (A - 1.0f / A));
    const float b0 = A * ((A + 1.0f) - (A - 1.0f) * c + 2.0f * A * alpha);
    const float b1 = 2.0f * A * ((A - 1.0f) - (A + 1.0f) * c);
    const float b2 = A * ((A + 1.0f) - (A - 1.0f) * c - 2.0f * A * alpha);
    const float a0 = (A + 1.0f) + (A - 1.0f) * c + 2.0f * std::sqrt(A) * alpha;
    const float a1 = -2.0f * ((A - 1.0f) + (A + 1.0f) * c);
    const float a2 = (A + 1.0f) + (A - 1.0f) * c - 2.0f * std::sqrt(A) * alpha;
    shelfB0_ = b0 / a0; shelfB1_ = b1 / a0; shelfB2_ = b2 / a0;
    shelfA1_ = a1 / a0; shelfA2_ = a2 / a0;
    shelfOn_ = true;
}

//------------------------------------------------------------------------
void ReverbBuffer::processStereo(float* leftIn, float* leftOut,
                               float* rightIn, float* rightOut,
                               int numSamples,
                               float preDelayMs,
                               float hfDampHz,
                               int numCombs,
                               float feedback,
                               float allpassFeedback,
                               int earlyPattern,
                               int earlyStyle,
                               float earlyLevel,
                               float lateLevel,
                               float baseDelayMs,
                               float inLoopHpCoef,
                               float wetTrim,
                               float fdnLevel,
                               float shimmerLevel,
                               float hallTankLevel,
                               float springLevel,
                               float fillLevel)
{
    // tone3000 (audit A3): scoped FTZ|DAZ for the whole render (house guard
    // pattern -- see RBDenormals.hpp). The comb/FDN/HallTank/SpringStage
    // recursions decay through slow poles into denormal range on multi-second
    // quiet tails; x86 without FTZ|DAZ pays a 4-10x per-operation penalty
    // exactly when the tail is quiet. The guard lives at the engine's render
    // entry so every direct consumer is covered; non-denormal arithmetic is
    // untouched (bit-identity renders unchanged).
    const ScopedFlushDenormals denormalsGuard;

    if (tempDownL.empty() || numSamples <= 0) return;

    // Clamp numSamples to buffer size to prevent overrun
    numSamples = std::min(numSamples, static_cast<int>(tempDownL.size()));
    numCombs = std::min(numCombs, MAX_COMBS);

    // Safety clamps
    feedback = std::max(0.0f, std::min(0.98f, feedback));
    allpassFeedback = std::max(0.0f, std::min(0.85f, allpassFeedback));
    inLoopHpCoef = std::max(0.0f, std::min(0.95f, inLoopHpCoef));
    wetTrim = std::max(0.0f, std::min(4.0f, wetTrim));
    // tone3000: per-mode stage levels (0 = stage off = bit-identical).
    fdnLevel = std::max(0.0f, std::min(1.0f, fdnLevel));
    shimmerLevel = std::max(0.0f, std::min(1.0f, shimmerLevel));
    hallTankLevel = std::max(0.0f, std::min(1.0f, hallTankLevel));
    springLevel = std::max(0.0f, std::min(1.0f, springLevel));
    fillLevel = std::max(0.0f, std::min(1.0f, fillLevel));

    // tone3000: morph targets for the fourteen engine-driving values. The
    // derived dampCoef stands in for hfDampHz (same curve, no per-sample
    // exp()). Discrete values (numCombs, earlyPattern) snap immediately.
    float dampCoefTgt = static_cast<float>(1.0 - std::exp(-2.0 * 3.14159265358979323846 * std::min(hfDampHz, 10000.0f) / internalRate_));
    dampCoefTgt = std::max(0.02f, std::min(0.98f, dampCoefTgt));
    morphTgt_[0] = preDelayMs;
    morphTgt_[1] = dampCoefTgt;
    morphTgt_[2] = feedback;
    morphTgt_[3] = allpassFeedback;
    morphTgt_[4] = earlyLevel;
    morphTgt_[5] = lateLevel;
    morphTgt_[6] = baseDelayMs;
    morphTgt_[7] = inLoopHpCoef;
    morphTgt_[8] = wetTrim;
    morphTgt_[9] = fdnLevel;
    morphTgt_[10] = shimmerLevel;
    morphTgt_[11] = hallTankLevel;
    morphTgt_[12] = springLevel;
    morphTgt_[13] = fillLevel;
    morphCoef_ = 0.00025f * static_cast<float>(internalRate_ / 24000.0);

    // tone3000: after prepare/reset the current values snap to the targets
    // (a fresh engine starts settled, no fade-in from zero).
    if (!morphPrimed_)
    {
        for (int m = 0; m < 14; ++m) morphCur_[m] = morphTgt_[m];
        morphPrimed_ = true;
    }

    setupCombs(numCombs);
    setupAllpasses();
    setupEarlyReflections(earlyPattern);
    setupImageTaps();  // tone3000: store-only, no state touched (bit-identity safe)

    const int preDelayMaxSamp = static_cast<int>(internalRate_ * 0.12);

    // tone3000: input DC-block coefficient (60 Hz one-pole per channel)
    const float dcR = static_cast<float>(1.0 - 2.0 * 3.14159265358979323846 * 60.0 / internalRate_);

    // tone3000: comb read-tap modulation; lfoDepth_ == 0 skips the term
    // entirely (bit-identical to off). The wobble AMOUNT (lfoPeak) is a
    // fraction of the base delay, computed where baseSamp is in scope below.
    const bool lfoOn = lfoDepth_ > 0.0f;
    const float lfoStep = (numCombs > 1) ? 2.0f * 3.14159265358979323846f /
                                         static_cast<float>(numCombs) : 0.0f;
    const float lfoPiHalf = 1.5707963267948966f;

    // Step 1: Anti-alias
    // tone3000: drive gain is applied to the input before the anti-alias
    // stage; driveGain_ == 1.0f is the stock path
    // (x * 1.0f == x is exact in IEEE-754).
    // tone3000 (audit Wave E): on the hi-fi branch (internal 48k) with a
    // host rate above 48 kHz, the 6 dB/oct one-pole is swapped for the
    // 24 dB/oct cascade -- that is the only regime where resampling folds
    // ultrasonic content into the audible band (input decimation maps
    // (24k, fs/2) onto |f - 48k|; the output interpolation mirrors it as
    // images). At ratio 1.0 (48k host) folding cannot occur, and the
    // vintage 24k branch keeps its one-pole character: both stay on the
    // one-pole path below, bit-identically.
    const bool hiFiSteep = (internalRate_ > 32000.0) && (hostSampleRate > 48000.0);
    // tone3000 (Hall/Plate uniqueness pass B): per-comb gain taper (a linear
    // output-gain ramp 1.0 -> combTaperEnd across the bank). combTaperEnd ==
    // 1.0 -> flat (taperStep 0, every comb gains 1.0; x * 1.0f == x ->
    // bit-identical).
    // tone3000 (CPU): taperGain hoist. taperStep is a pure function of
    // (combTaperEnd_, numCombs) -- a member and a call parameter, both
    // invariant for the whole call (setters run between calls) -- and c is
    // the loop index, so the per-comb gains are loop-invariant. Precompute
    // the bank once: each entry is the SAME deterministic expression over
    // the SAME values as the old in-loop computation, hence bit-identical;
    // the hot loop drops one sub + one mul per comb per sample (the same
    // bit-steady = free, bit-exact law as the combDampPre_ cache below).
    const float taperStep = (numCombs > 1)
        ? (combTaperEnd_ - 1.0f) / static_cast<float>(numCombs - 1) : 0.0f;
    float taperGainPre[MAX_COMBS];
    for (int c = 0; c < MAX_COMBS; ++c)
        taperGainPre[c] = 1.0f + taperStep * static_cast<float>(c);
    for (int i = 0; i < numSamples; ++i)
    {
        const float drvL = leftIn[i] * driveGain_;
        const float drvR = rightIn[i] * driveGain_;
        tempDownL[i] = hiFiSteep ? hiFiAAL.process(drvL) : antiAliasL.process(drvL);
        tempDownR[i] = hiFiSteep ? hiFiAAR.process(drvR) : antiAliasR.process(drvR);
    }
    
    // Step 2: Downsample to the internal rate (into tempInternal buffers)
    int maxInternal = static_cast<int>(tempInternalL.size());
    int internalSamples = downsamplerL.downsample(tempDownL.data(), numSamples,
                                                    tempInternalL.data(), maxInternal,
                                                    hostSampleRate, internalRate_);
    int actualR = downsamplerR.downsample(tempDownR.data(), numSamples,
                                            tempInternalR.data(), maxInternal,
                                            hostSampleRate, internalRate_);
    int actualInternal = std::min(internalSamples, actualR);
    if (actualInternal <= 0) actualInternal = 1;
    
    // tone3000 (audit C7): noise hoist. noise_ is written per block by the
    // wrapper (applyToEngine -> setNoise) and is constant for the whole
    // call, so the 12-bit quantizer's RNG/dither chain gates as a unit on
    // it: at noise_ == 0 the draws, the shaping one-poles (lpL_/lpR_), the
    // matched-dither LPs (ditherLpL/R) and the blend all FREEZE -- the
    // quantizer floors the undithered signal on the same grid. For a fresh /
    // never-noisy instance the frozen dither residual is exactly 0.0f (the
    // LP states start at 0 and a zero-gated input keeps them at 0), so the
    // noise == 0 render is bit-identical to the old gated path; across an
    // automation 0-crossing the RNG continuity and the frozen dither-LP
    // residual move by design (state-stream change; pinned by
    // RackReverb.NoiseAutomationDigestBitIdentity). The noise_ > 0 path is
    // the old chain VERBATIM -- bit-identical by construction.
    const bool quantDitherArmed = noise_ > 0.0f;

    // Step 3: Process reverb into tempOut buffers
    for (int i = 0; i < actualInternal; ++i)
    {
        // tone3000: one-pole mode morph -- glide every engine-driving value
        // toward its target (tau ~166 ms @24 kHz, half at 48 kHz).
        // tone3000 (audit A1): all FOURTEEN targets glide -- the old 12-bound
        // froze morphCur_[12] (springLevel) and morphCur_[13] (fillLevel) at
        // their primed values, so a live switch into a spring/fill-bearing
        // mode left those stages gated off (silent output / missing fills).
        for (int m = 0; m < 14; ++m)
            morphCur_[m] += morphCoef_ * (morphTgt_[m] - morphCur_[m]);
        const float curPreMs = morphCur_[0];
        const float curDampCoef = morphCur_[1];
        const float curFb = morphCur_[2];
        const float curApFb = morphCur_[3];
        const float curEarly = morphCur_[4];
        const float curLate = morphCur_[5];
        const float curBaseMs = morphCur_[6];
        const float curHpA = morphCur_[7];
        const float curTrim = morphCur_[8];
        const float curFdn = morphCur_[9];      // tone3000: FDN mix
        const float curShim = morphCur_[10];    // tone3000: shimmer-tail mix
        const float curTank = morphCur_[11];    // tone3000: Hall modulated-tank mix
    const float curSpring = morphCur_[12];  // tone3000: Spring digital-spring mix
    const float curFill = morphCur_[13];    // tone3000: CD Plate low-mid fill

        // tone3000: input DC-block (per channel, before the pre-delay):
        // y[n] = x[n] - x[n-1] + r*y[n-1]
        const float xL = tempInternalL[i];
        const float xR = tempInternalR[i];
        float inPreL = xL - dcPrevL_ + dcR * dcStateL_;
        float inPreR = xR - dcPrevR_ + dcR * dcStateR_;
        dcPrevL_ = xL; dcStateL_ = inPreL;
        dcPrevR_ = xR; dcStateR_ = inPreR;

        // Pre-delay (gliding)
        // tone3000 (CPU): setDelay bit-equality skip. preDelaySamp is a pure
        // integer function of (curPreMs, internalRate_, preDelayMaxSamp) and
        // setDelay only stores the clamped length into integer-indexed reads,
        // so while those inputs are bit-equal, skipping the recompute leaves
        // delayLength -- and every read position -- identical. curPreMs glides
        // per sample via morphCur_[0]: recompute while its bits move, skip
        // once locked -- the same bit-equality-key law as the combDampPre_
        // cache below. Buffer sizes and preDelayMaxSamp change only via
        // prepare()/setInternalRate(), which end in reset() and invalidate
        // the cache (sentinels never match).
        if (curPreMs != cachedPreDelayMs_
            || internalRate_ != cachedPreDelayRate_
            || preDelayMaxSamp != cachedPreDelayMaxSamp_)
        {
            int preDelaySamp = static_cast<int>(curPreMs * internalRate_ / 1000.0);
            preDelaySamp = std::max(1, std::min(preDelaySamp, preDelayMaxSamp));
            preDelayL.setDelay(preDelaySamp);
            preDelayR.setDelay(preDelaySamp + 1);
            cachedPreDelayMs_ = curPreMs;
            cachedPreDelayRate_ = internalRate_;
            cachedPreDelayMaxSamp_ = preDelayMaxSamp;
        }

        preDelayL.write(inPreL);
        preDelayR.write(inPreR);
        float inL = preDelayL.read();
        float inR = preDelayR.read();
        
        // Mono sum -- spring feed only since audit C1/C3 (comb/tank/early are
        // per-channel).
        float monoIn = (inL + inR) * 0.5f;
        
        // tone3000 (audit C1): near-Nyquist safety average, PER CHANNEL.
        // The legacy shared feed 0.5*(inL + inR) -- with the R channel one
        // pre-delay sample behind L -- acted as a 1-sample two-tap average
        // with a transmission ZERO at Nyquist; it kept ultrasonic content
        // out of the comb bank (measured: a 23 kHz sine reached the tail
        // 15.3x weaker than the un-averaged feed predicts). The per-channel
        // feed must not lose that conditioning, so each channel's comb/tank
        // feed goes through its OWN 0.5*(x[n] + x[n-1]). Mirror input then
        // reproduces the legacy HF behaviour (the two banks differ only by
        // the 1-sample pre-delay offset), while a hard-panned input still
        // drives one bank only (its average is silent where the channel is).
        // tone3000 (audit C3): this averaged feed now ALSO drives the early
        // stage -- hoisted above it so the early stage and the comb bank
        // consume the same per-channel samples (value-neutral for the comb:
        // the average is a pure function of inL/inR and the previous
        // samples, and nothing between the two positions touches them).
        const float combInL = 0.5f * (inL + combInLPrev_);
        const float combInR = 0.5f * (inR + combInRPrev_);
        combInLPrev_ = inL;
        combInRPrev_ = inR;

        // tone3000 (fix S1): GATED mono re-injection into the per-channel
        // comb/tank feed. Audit C1's fully-independent banks turned
        // uncorrelated stereo into two echo machines -- the user-heard
        // "ping-pong delay" on Plate/Rich Plate/Room+, stronger at high
        // width (measured: Plate tail side/mid 1.97 vs pre-C1 1.33, corr
        // -0.59 vs -0.28). Re-injecting the mono sum shares the correlated
        // component between the banks; the energy-balance gate keeps C1's
        // win exactly: kReinject collapses to 0 while one input channel is
        // silent (hard-panned material keeps the per-channel feed
        // BIT-IDENTICALLY -- HardPanLateFieldFollowsImage and the near-Nyquist
        // average are unchanged there), and opens to kMonoReinjectK for
        // balanced material.
        //
        // The two feed paths take different algebraic forms because the
        // mirror-input identity and the ping fix cannot share one
        // expression (measured trilemma). On mirror input (L==R) monoIn ==
        // combInL exactly, and monoIn delayed one sample == combInR exactly
        // (preDelayR = preDelayL + 1).
        //   COMB -- mixture form, both banks fed the SAME monoIn. Feeding
        //   the R bank the R-aligned (one-sample-late) source instead keeps
        //   the mirror render bit-identical but re-opens the ping WORSE
        //   than pre-fix (measured Plate side/mid 2.70 vs 1.97): at 48 kHz
        //   one sample is ~half a period above ~4 kHz, so an offset
        //   "shared" mono lands in the two banks one sample apart and
        //   converts to side energy at HF. The comb path therefore owns the
        //   mirror render move: k=1 restores the pre-C1 shared-feed
        //   relationship (Plate side/mid lands on the pre-C1 baseline,
        //   1.3328 vs 1.3329), and mirror renders of comb modes move off
        //   the post-C1 (audit C1) baseline BY DESIGN -- absorbed by the
        //   digest re-record in this commit (the freeze/vintage digests pin
        //   the render, not the voice; Wave D precedent). The near-Nyquist
        //   conditioning measured by NearNyquistCombFeedSuppressed is kept
        //   on the L line.
        gateEnvL_ += kGateEnvelopeCoef * (std::fabs(inL) - gateEnvL_);
        gateEnvR_ += kGateEnvelopeCoef * (std::fabs(inR) - gateEnvR_);
        const float gateLo = gateEnvL_ < gateEnvR_ ? gateEnvL_ : gateEnvR_;
        const float gateHi = gateEnvL_ > gateEnvR_ ? gateEnvL_ : gateEnvR_;
        const float gateBal = gateHi > 1e-9f ? gateLo / gateHi : 0.0f;
        const float kReinject = kMonoReinjectK * gateBal;
        const float combFeedL = (1.0f - kReinject) * combInL + kReinject * monoIn;
        const float combFeedR = (1.0f - kReinject) * combInR + kReinject * monoIn;
        //   TANK -- deviation form with the R-line-aligned source. The
        //   deviation form is EXACT when its source equals the per-channel
        //   feed, so on mirror input the tank sees (combInL, combInR)
        //   bitwise: the pure-tank modes (7/11, numCombs=0) render
        //   bit-identically to pre-S1 (PlateT60Swell pinned). That identity
        //   is load-bearing: the figure-8 tank sloshes on identical L/R
        //   feed -- feeding both tank sides the same monoIn measured Lush
        //   Plate swell 1.69 -> 6.54 dB, and no tankGain restores T60
        //   <= 2.5 with swell <= 1.85 under that feed. On uncorrelated
        //   input the tank still shares the mono component (Rich Plate
        //   side/mid 1.8564 vs 1.9584 pre-fix); the one-sample offset adds
        //   a negligible HF side term (+0.012 vs an identical-mono feed).
        const float monoInD1 = monoInPrev_;
        monoInPrev_ = monoIn;
        const float tankFeedL = combInL + kReinject * (monoIn - combInL);
        const float tankFeedR = combInR + kReinject * (monoInD1 - combInR);

        // Early reflections: tapped delay line with stereo output.
        // tone3000 (audit C3): PER-CHANNEL feed -- the L line carries
        // combInL, the R line combInR, and each channel's tap one-poles see
        // their own line, so a hard-panned input drives one channel's early
        // taps only (the early field follows the input image, like the C1
        // late field). A mono input reproduces the old mono-sourced early
        // render: with preDelayR = preDelayL + 1, inR[n] == inL[n-1], so
        // combInL == 0.5*(inL + inR) == monoIn EXACTLY on the L line and the
        // R line carries the same sequence one sample later -- outL is
        // bit-identical, outR is the old output delayed one sample (sonically
        // the legacy render, NOT bit-identical -- the C1 comb-feed semantics).
        // tone3000: earlyStyle = 1 (Room/Small Room) routes through the
        // discrete image-source taps; earlyStyle = 0 takes the legacy
        // pattern burst -- the image stage is neither written nor read, so
        // its one-pole tap-filter states never advance.
        // tone3000 (wetness restore 2026-12-10): earlyFeedMono_ rows (Rich
        // Plate 16; Chamber 2 / Ambient 4 added by the 2026-12-10 "ok do it"
        // measurement extension) restore the trusted mono-sourced early feed
        // -- the C3 per-channel feed de-glued the uncorrelated render (crest
        // 9.83 -> 13.23 at identical RMS). Mirror renders are bit-identical
        // either way (combInL == monoIn there), so the level law and the
        // mirror digests do not move.
        const float earlyFeedL = earlyFeedMono_ ? monoIn : combInL;
        const float earlyFeedR = earlyFeedMono_ ? monoIn : combInR;
        earlyReflections.writeStereo(earlyFeedL, earlyFeedR);  // tone3000: legacy stage
        float erL = 0.0f, erR = 0.0f;
        if (earlyStyle != 0)
        {
            earlyImageTaps.writeStereo(earlyFeedL, earlyFeedR);
            earlyImageTaps.processToStereo(erL, erR);
        }
        else
        {
            earlyReflections.processToStereo(erL, erR);
        }
        // Audit W2-3: the early taps had no finite gate -- the late path
        // gates lateL/lateL+/-4 below, but a non-finite sample reaching the
        // early taps (glide math under extreme params, poisoned input) rode
        // the taps out unclamped. Same isfinite law as the late path (no +/-4
        // bound needed here: earlyLevel is bounded by the earlyKnobLaw gain
        // mapping, so the taps cannot drift beyond the finite domain).
        if (!(std::isfinite(erL)))
            erL = 0.0f;
        if (!(std::isfinite(erR)))
            erR = 0.0f;
        
        // Parallel comb filters (late reverb). tone3000: the per-comb delays
        // are re-derived per sample from the gliding base delay; the R bank
        // runs a fixed spread longer (decorrelation), and with lfoOn each
        // comb's read tap wobbles by a per-comb-phased sine (pi/2 between
        // L and R).
        // tone3000 (audit C1): PER-CHANNEL feed -- the L bank takes combInL,
        // the R bank combInR (computed above the early stage, where the C1
        // near-Nyquist averaging rationale lives), replacing the shared mono
        // sum. A hard-panned input now drives one bank at full level and the
        // other through whatever cross-stages remain (tank figure-8 /
        // per-channel FDN), so the late field follows the input image instead
        // of re-mixing to a centre wash. A mono input (inL == inR) feeds both
        // banks the same signal apart from the 1-sample pre-delay offset
        // between the channels (preDelayR runs +1 sample) -- sonically the
        // old mono-sourced render, NOT bit-identical. Uncorrelated stereo
        // raises each bank's feed ~3 dB vs the mono sum -- the deliberate
        // retune (the mono-probe level law is power-neutral: the two banks'
        // energies sum to the same total).

        float combOutL = 0.0f;
        float combOutR = 0.0f;
        const int baseSamp = std::max(10, static_cast<int>(curBaseMs * internalRate_ / 1000.0));
        // tone3000: comb mod depth as a FRACTION of the base delay (8% peak at
        // full depth) instead of a fixed sample count -- so the wobble is
        // audibly present on long (hall) combs and gently scaled on short
        // (plate) combs. lfoDepth_ 0 -> lfoPeak 0 (bit-identical).
        const float lfoPeak = (0.08f * static_cast<float>(baseSamp)) * lfoDepth_;
        // tone3000 (audit C2, Schroeder per-comb damping): scale each comb's
        // in-loop bandpass top corner with its delay length --
        // fc_c = fc_master * (D_min/D_c)^p. The master curve is
        // a = 1-exp(-2*pi*fc/rate) (see the dampCoefTgt derivation), so the
        // scaling is exact in coefficient space:
        //     a_c = 1 - (1-a_master)^r_c,   r_c = (D_min/D_c)^p.
        // The shortest comb (r=1) reproduces the master coefficient exactly
        // at every knob position, so knob range and the dark-knob extremes
        // are preserved by construction. Longer combs ring darker, which
        // smears the metallic equalized-comb-peak "zzz" (the aligned
        // prime-offset partials the tail autocorrelation picks up at the
        // long-comb periods). combOffsetSamp_[0] is the smallest offset
        // (prime 41 * 0.25 ms * 1; every c >= 1 has prime >= 37 * 0.25 ms * 2).
        const float dampFloor = 1.0f - curDampCoef;
        // tone3000 (audit C2): per-comb damping coefficients are recomputed
        // ONLY when their exact inputs change: dampFloor (the master damping
        // coefficient -- moves every block while parameter glides converge,
        // bit-steady once locked), baseSamp and numCombs (integers; change on
        // mode/size changes). Measured on this build (RackReverbModeCpuGuard/
        // Baseline A/B vs HEAD): the fastExp2/fastLog2 chain costs ~0.2-0.4 us
        // per comb WHEN EXECUTED INSIDE processStereo, vs ~3-9 ns per comb in
        // a standalone benchmark of the identical code -- codegen verified
        // clean (no spills, no libm calls, movd-based union punning), and the
        // amplification follows computation FREQUENCY, not placement (a
        // separate precompute loop inside this function measured the same as
        // computing in the comb loop). Cost scales with glide activity. So:
        // skip the whole block while the inputs are bit-steady (steady state =
        // free, bit-exact) and let the hot loop below load combDampPre_[c]
        // -- the same profile as the legacy loop-invariant curDampCoef.
        if (dampFloor != cachedDampFloor_
            || baseSamp != cachedRatioBaseSamp_
            || numCombs != cachedRatioNumCombs_)
        {
            const float minCombDelay =
                static_cast<float>(baseSamp + combOffsetSamp_[0]);
            const float logFloor = fastLog2f(dampFloor);
            for (int c = 0; c < numCombs && c < MAX_COMBS; ++c)
            {
                // r_c = (D_min/D_c)^p via fastExp2(fastLog2) instead of
                // std::pow: same frequency-space scaling, but libm measured
                // ~0.3 us per call in this build. Coefficient accuracy
                // verified < 3e-6 absolute vs std::pow over the engine's
                // ranges (log2 max abs err 4.8e-7, exp2 max rel err 3.3e-6;
                // exact at the anchors fastLog2f(1)==0, fastExp2f(0)==1).
                const float dampRatio = minCombDelay /
                    static_cast<float>(baseSamp + combOffsetSamp_[c]);
                combDampRatioCache_[c] =
                    fastExp2f(kCombDampDelayExp * fastLog2f(dampRatio));
            }
            // The clamp matches the master dampCoefTgt bounds [0.02, 0.98];
            // the dampR==1 branch keeps the shortest comb bit-identical to
            // the master coefficient at every knob position.
            for (int c = 0; c < numCombs && c < MAX_COMBS; ++c)
            {
                const float dampR = combDampRatioCache_[c];
                combDampPre_[c] = (dampR >= 1.0f)
                    ? curDampCoef
                    : std::min(0.98f, std::max(0.02f,
                            1.0f - fastExp2f(dampR * logFloor)));
            }
            cachedRatioBaseSamp_ = baseSamp;
            cachedRatioNumCombs_ = numCombs;
            cachedDampFloor_ = dampFloor;
        }

        // tone3000 (CPU): comb setDelay bit-equality skip. dL/dR are pure
        // integer functions of (baseSamp, combOffsetSamp_[c], spreadSamp_,
        // lfoOn, lfoPhase_, lfoStep, lfoPeak) and setDelay only stores the
        // clamped length, so skipping a recompute whose inputs are bit-equal
        // leaves delayLength -- and every integer read position -- identical.
        // lfoPhase_ advances ONCE per processStereo call (after this loop), so
        // the LFO term is constant within a call; baseSamp/lfoPeak glide
        // per sample via morphCur_[6] and are bit-steady once the glide
        // locks -- skip while steady, recompute exactly as before during a
        // glide. Same bit-equality-key law as the combDampPre_ cache above.
        // combOffsetSamp_[c] and the bank buffer sizes are pure functions of
        // (numCombs, internalRate_) / prepare(); the key's numCombs and the
        // reset() invalidation cover both -- the same assumption the damping
        // cache already makes.
        const bool combDelaySteady =
            (baseSamp == cachedDelayBaseSamp_)
            && (numCombs == cachedDelayNumCombs_)
            && (spreadSamp_ == cachedDelaySpread_)
            && (lfoOn == cachedDelayLfoOn_)
            && (lfoPeak == cachedDelayLfoPeak_)
            && (lfoPhase_ == cachedDelayLfoPhase_);
        for (int c = 0; c < numCombs && c < MAX_COMBS; ++c)
        {
            if (!combDelaySteady)
            {
                int dL = baseSamp + combOffsetSamp_[c];
                int dR = dL + spreadSamp_;
                if (lfoOn)
                {
                    const float ph = 2.0f * 3.14159265358979323846f * lfoPhase_ + c * lfoStep;
                    dL += static_cast<int>(std::lround(std::sin(ph) * lfoPeak));
                    dR += static_cast<int>(std::lround(std::sin(ph + lfoPiHalf) * lfoPeak));
                }
                combsL[c].setDelay(dL);
                combsR[c].setDelay(dR);
            }
            // tone3000 (CPU): loop-invariant taper gain, hoisted above the
            // sample loop (bit-identical -- see the taperGainPre comment).
            const float taperGain = taperGainPre[c];
            // Audit C2: per-comb damping coefficient, precomputed above only
            // when its inputs changed (see the combDampPre_ comment -- the
            // hot loop must stay at one indexed load per comb).
            const float combDamp = combDampPre_[c];
            // tone3000 (fix S1): the gated re-injection feed, not the raw
            // per-channel average (see the gate block above).
            combOutL += combsL[c].process(combFeedL, curFb, combDamp, curHpA) * taperGain;
            combOutR += combsR[c].process(combFeedR, curFb, combDamp, curHpA) * taperGain;
        }
        if (!combDelaySteady)
        {
            cachedDelayBaseSamp_ = baseSamp;
            cachedDelayNumCombs_ = numCombs;
            cachedDelaySpread_ = spreadSamp_;
            cachedDelayLfoOn_ = lfoOn;
            cachedDelayLfoPeak_ = lfoPeak;
            cachedDelayLfoPhase_ = lfoPhase_;
        }
        if (numCombs > 0)
        {
            combOutL /= static_cast<float>(numCombs) * 1.5f;
            combOutR /= static_cast<float>(numCombs) * 1.5f;
            // tone3000: per-comb-count wet trim (8-comb reference level) so
            // the output level stays roughly constant across 4..12 combs.
            combOutL *= curTrim;
            combOutR *= curTrim;
            // tone3000 (Hall/Plate uniqueness pass B): post-comb PEQ (RBJ
            // peaking, direct-form-II transposed, per-channel state). A
            // feedforward colouration on the summed comb output -- NOT in the
            // feedback path (a boost there pushes the loop gain > 1 at fb ~0.78
            // and destabilises the comb). peqOn_ = false (gainDb 0) -> bypassed
            // exactly (combOutL/R pass through unchanged, bit-identical).
            if (peqOn_)
            {
                const float yl = peqB0_ * combOutL + peqB1_ * peqLX1_ + peqB2_ * peqLX2_
                                  - peqA1_ * peqLY1_ - peqA2_ * peqLY2_;
                peqLX2_ = peqLX1_; peqLX1_ = combOutL;
                peqLY2_ = peqLY1_; peqLY1_ = yl;
                combOutL = yl;
                const float yr = peqB0_ * combOutR + peqB1_ * peqRX1_ + peqB2_ * peqRX2_
                                  - peqA1_ * peqRY1_ - peqA2_ * peqRY2_;
                peqRX2_ = peqRX1_; peqRX1_ = combOutR;
                peqRY2_ = peqRY1_; peqRY1_ = yr;
                combOutR = yr;
            }
        }
        
        float lateL = combOutL;
        float lateR = combOutR;

        if (numCombs > 0) {
            for (int a = 0; a < MAX_ALLPASSES; ++a)
            {
                lateL = allpassL[a].process(lateL, curApFb);
                lateR = allpassR[a].process(lateR, curApFb);
            }
        }

        // tone3000: 64-line FDN diffusion (Cathedral mode). Input: the
        // comb+allpass late output (per channel); output mixed into the late
        // sum at the gliding fdnLevel. curFdn == 0 -> the FDN is neither
        // updated nor read (bit-identical; its 1-sample delay states never
        // advance).
        if (curFdn > 0.0f)
        {
            // tone3000 (CPU): the 8-group LFO wobble + read-position clamps
            // are computed ONCE per sample on fdnL_ and shared by both
            // chains. Bit-identity: fdnL_/fdnR_ carry bit-identical LFO
            // state (same prepare(rate)/reset()/setFdnLfoLevel mutators,
            // input-independent phase advance, adjacent calls under this one
            // gate), so the shared wobble/readPos values are exactly the
            // ones each instance computed for itself before. fdnR_'s phase
            // state is unused from here (reset/prepare still clear it).
            FdnDiffuser::LfoFrame fdnFrame;
            fdnL_.fillLfoFrame(fdnFrame);
            // tone3000 (CPU): both chains interleave in ONE loop (same
            // per-chain op order as the per-chain kernel -- bit-identical,
            // see processStereoPair); the accumulations and the curFdn
            // scaling keep the old per-chain expression order.
            float fdnOutL = 0.0f;
            float fdnOutR = 0.0f;
            FdnDiffuser::processStereoPair(fdnL_, fdnR_, lateL, lateR,
                                           fdnOutL, fdnOutR, fdnFrame);
            lateL += curFdn * fdnOutL;
            lateR += curFdn * fdnOutR;
        }

        // tone3000: "shimmer" detuning tail (Ambient mode): long feedback
        // delay lines (~90 ms, fb 0.6) whose delay is wobbled by a 0.1 Hz LFO
        // at +/-4 samples @24k (8 @48k) so the re-injected tail drifts in
        // pitch. curShim == 0 -> the lines are neither written nor read
        // (bit-identical). The LFO PHASE ACCUMULATOR always advances (below,
        // with the comb LFO) -- like the comb-modulation LFO it is
        // independent of the buffers/outputs; only its CONSUMPTION (the
        // setDelay term) is gated on curShim > 0.
        // tone3000 (audit C1): per-channel lines -- L fed by lateL, R by
        // lateR (shared delay + LFO phase), replacing the mono late-sum
        // feed. A mono input keeps both lines driven by the same content
        // (apart from the comb banks' 1-sample input offset, as above --
        // sonically the old single-line render, not bit-identical); a
        // hard-panned input no longer re-injects one channel's echo into the
        // other side.
        if (curShim > 0.0f)
        {
            const int shBase = std::max(1, static_cast<int>(90.0f * internalRate_ / 1000.0));
            const float shPeak = 4.0f * static_cast<float>(internalRate_ / 24000.0);
            const int shDelay = shBase + static_cast<int>(
                std::lround(std::sin(2.0f * 3.14159265358979326f * shimmerLfoPhase_) * shPeak));
            shimmerLineL_.setDelay(shDelay);
            shimmerLineR_.setDelay(shDelay);
            const float shDelayedL = shimmerLineL_.read();
            const float shDelayedR = shimmerLineR_.read();
            float shFbL = lateL + 0.6f * shDelayedL;
            float shFbR = lateR + 0.6f * shDelayedR;
            if (!(shFbL > -4.0f && shFbL < 4.0f)) shFbL = 0.0f;
            if (!(shFbR > -4.0f && shFbR < 4.0f)) shFbR = 0.0f;
            shimmerLineL_.write(shFbL);
            shimmerLineR_.write(shFbR);
            lateL += curShim * shDelayedL;
            lateR += curShim * shDelayedR;
        }

        // tone3000: modulated Dattorro figure-eight tank (Hall mode):
        // per-channel late input (audit C1) -> 7-tap stereo output mixed into
        // the late sum at the gliding hallTankLevel. curTank == 0 -> the tank
        // is neither updated nor read (bit-identical; its LFOs only advance
        // inside process()). tone3000 (fix S1): the tank takes the gated
        // re-injection feed in deviation form (see the gate block above) --
        // one gate serving both feed paths; the figure-8's deliberate
        // hard-pan crossfill is unchanged because a silent channel closes the
        // gate to the per-channel feed (measured: Rich Plate hard-pan ratio
        // 0.7555 == HEAD exactly).
        if (curTank > 0.0f)
        {
            float tankL = 0.0f, tankR = 0.0f;
            hallTank_.process(tankFeedL, tankFeedR, tankL, tankR);
            // tone3000 (Hall/Plate uniqueness pass B): post-tank HF shelf (on the
            // tank output only). shelfOn_ = false (gainDb 0) -> bypassed exactly
            // (tankL/R pass through unchanged, the biquad states never advance ->
            // bit-identical).
            if (shelfOn_)
            {
                const float yl = shelfB0_ * tankL + shelfB1_ * shelfLX1_ +
                                 shelfB2_ * shelfLX2_ - shelfA1_ * shelfLY1_ -
                                 shelfA2_ * shelfLY2_;
                shelfLX2_ = shelfLX1_; shelfLX1_ = tankL;
                shelfLY2_ = shelfLY1_; shelfLY1_ = yl;
                tankL = yl;
                const float yr = shelfB0_ * tankR + shelfB1_ * shelfRX1_ +
                                 shelfB2_ * shelfRX2_ - shelfA1_ * shelfRY1_ -
                                 shelfA2_ * shelfRY2_;
                shelfRX2_ = shelfRX1_; shelfRX1_ = tankR;
                shelfRY2_ = shelfRY1_; shelfRY1_ = yr;
                tankR = yr;
            }
            lateL += curTank * tankL;
            lateR += curTank * tankR;
        }

        // tone3000: digital-spring reverb stage (Spring mode, mode 6):
        // mono input -> cross-coupled coil stereo output mixed into the
        // late sum at the gliding springLevel. curSpring == 0 -> the stage
        // is neither updated nor read (bit-identity).
        // tone3000 (audit C1): the spring KEEPS the mono-summed feed on
        // purpose -- a spring reverb is a physical mono-in device and the
        // stage's even/odd coil split already produces its L/R difference;
        // a per-channel feed would need two coil banks (2x the spring CPU)
        // and would re-voice the tuned spring character. The comb/tank/FDN/
        // shimmer late paths are the per-channel ones (audit C1).
        if (curSpring > 0.0f)
        {
            float springL = 0.0f, springR = 0.0f;
            springStage_.process(monoIn, springL, springR);
            lateL += curSpring * springL;
            lateR += curSpring * springR;
        }

        // Catch NaN/Inf from feedback runaway
        if (!(std::isfinite(lateL))) lateL = 0.0f;
        if (!(std::isfinite(lateR))) lateR = 0.0f;
        lateL = std::max(-4.0f, std::min(4.0f, lateL));
        lateR = std::max(-4.0f, std::min(4.0f, lateR));

        // tone3000: low-mid fill (CD Plate tuned mode): a gentle +6*curFill dB
        // peaking @ 250 Hz (Q 0.7) on the wet late sum, closing the systematic
        // 125-500 Hz tail dip. Applied AFTER every comb/tank/spring stage (the
        // dip is in the reverb body) and just before the late LPF. curFill == 0
        // -> the stage is neither updated nor read (bit-identical; its biquad
        // states never advance, like the other gated stages).
        if (curFill > 0.0f)
        {
            lateL = lowMidFillL_.process(lateL, curFill);
            lateR = lowMidFillR_.process(lateR, curFill);
        }

        // Late LPF
        lateL = lowPassL.process(lateL);
        lateR = lowPassR.process(lateR);
        
        float finalL = curEarly * erL + curLate * lateL;
        float finalR = curEarly * erR + curLate * lateR;
        
        finalL = highPassL.process(finalL);
        finalR = highPassR.process(finalR);
        
        // Output gain (before quantization so noise floor isn't amplified)
        constexpr float OUTPUT_GAIN = 5.0f;
        finalL *= OUTPUT_GAIN;
        finalR *= OUTPUT_GAIN;

        // Safety saturation to prevent runaway from high feedback (audit A4):
        // the house C1 saturator -- identity to the old +-2.0 bound, tanh
        // knee above it -- instead of a hard corner feeding the dither/
        // quantizer. Renders inside the bound are bit-identical.
        finalL = saturateWet(finalL);
        finalR = saturateWet(finalR);
        
        // Gain-stepping: boost before quantization for lower noise floor
        // (the classic DAC gain-ranging technique)
        constexpr float QUANT_GAIN = 2.0f;
        finalL *= QUANT_GAIN;
        finalR *= QUANT_GAIN;

        // 12-bit dither (tone3000: parameterised depth + floor blend, the
        // WetDelayBuffer pattern). quantLevels_ selects 8/12/16/24-bit; the
        // noise_ blend shapes the dither out of band: shaped = white - lp(white)
        // with the per-channel one-pole lp = a*lp + (1-a)*white, a = 0.1.
        // Blend: dither = (1-clarity)*tpdf + clarity*shaped with clarity =
        // 1 - noise_; at noise_ = 1 the blend is EXACTLY the TPDF term
        // (x*1.0f == x, x + (±0) == x in IEEE-754), bit-identical to the
        // upstream path. The chain gates on quantDitherArmed (audit C7,
        // hoisted once per call): the noise_ > 0 branch is the pre-hoist
        // chain VERBATIM; the noise_ == 0 branch skips the draws, the
        // one-pole updates and the blend entirely -- the CPU saving on the
        // common (Noise knob at 0) case.
        const float levels = static_cast<float>(quantLevels_);
        if (quantDitherArmed)
        {
            const float ditherAmp = 0.5f / levels;
            const float wL = dist(rng) + dist(rng);
            const float wR = dist(rng) + dist(rng);
            lpL_ = 0.1f * lpL_ + 0.9f * wL;
            lpR_ = 0.1f * lpR_ + 0.9f * wR;
            const float shapedL = wL - lpL_;
            const float shapedR = wR - lpR_;
            const float clarity = 1.0f - noise_;
            float ditherL = ((1.0f - clarity) * wL + clarity * shapedL) * ditherAmp;
            float ditherR = ((1.0f - clarity) * wR + clarity * shapedR) * ditherAmp;
            // tone3000: MATCHED DITHER -- low-pass the dither itself to track the
            // dark cutoff (ditherLpL/R, armed at lpHz in setOutputFilters) so the
            // floor's high end drops as you darken and tracks the tail's darkening
            // (the "noisy below 9 kHz" fix). Without this the dither -- added AFTER
            // the signal low-pass -- stays full-spectrum at every dark setting.
            const float ditherLm = ditherLpL.process(ditherL);
            const float ditherRm = ditherLpR.process(ditherR);
            finalL = std::floor((finalL + ditherLm) * levels) / levels;
            finalR = std::floor((finalR + ditherRm) * levels) / levels;
        }
        else
        {
            // tone3000 (user spec: "I want the noise when off to not generate
            // noise"): the Noise knob at 0 (OFF -- the factory default, and the
            // value BOTH Vint-latch seeds write) must GENERATE no noise from its
            // path. The blend above is NOT silent at noise_ = 0 on its own: the
            // shaped term (w - lp(w), ~0.055 RMS * ditherAmp) is RNG-driven
            // hiss, so the quiet branch gates the whole chain -- no draws, no
            // lpL_/lpR_ or ditherLpL/R state advance, no blend -- and floors
            // the undithered signal on the same grid (the pin
            // RackReverb.NoiseKnobOffGeneratesNoNoise freezes the
            // seed-invariance). The deterministic rounding grid belongs to the
            // bits knob, not this one.
            finalL = std::floor(finalL * levels) / levels;
            finalR = std::floor(finalR * levels) / levels;
        }

        // Remove gain-stepping boost
        finalL /= QUANT_GAIN;
        finalR /= QUANT_GAIN;
        
        tempOutL[i] = finalL;
        tempOutR[i] = finalR;
    }
    
    // tone3000: advance the comb-modulation LFO by this call's internal-sample
    // count (rateHz cycles/sec at the internal rate). The accumulator is
    // independent of the buffers/outputs, so it never disturbs the depth-0
    // bit-identity.
    if (lfoRate_ > 0.0f)
    {
        lfoPhase_ += static_cast<float>(actualInternal) * lfoRate_ /
                     static_cast<float>(internalRate_);
        lfoPhase_ -= static_cast<float>(std::floor(lfoPhase_));
    }
    
    // tone3000: the shimmer-tail LFO phase (0.1 Hz at the internal rate)
    // advances ALWAYS -- even at shimmerLevel == 0 -- mirroring the comb-LFO
    // convention: the accumulator touches no buffer/output state, so the
    // level-0 bit-identity holds; only the delay-modulation consumption is
    // gated off. Wraps like the comb LFO so it stays in [0,1).
    shimmerLfoPhase_ += static_cast<float>(actualInternal) * 0.1f /
                        static_cast<float>(internalRate_);
    shimmerLfoPhase_ -= static_cast<float>(std::floor(shimmerLfoPhase_));
    
    // Step 4: Upsample back to host rate
    upsamplerL.upsample(tempOutL.data(), actualInternal,
                       leftOut, numSamples,
                       internalRate_, hostSampleRate);
    upsamplerR.upsample(tempOutR.data(), actualInternal,
                       rightOut, numSamples,
                       internalRate_, hostSampleRate);
    
    // Step 5: Reconstruction filter
    // tone3000 (audit Wave E): same gate as Step 1 -- the steep cascade
    // replaces the one-pole reconstruct on the hi-fi x host>48k path, so
    // the interpolation images above the internal Nyquist are removed too.
    for (int i = 0; i < numSamples; ++i)
    {
        leftOut[i] = hiFiSteep ? hiFiReconL.process(leftOut[i])
                               : reconstructL.process(leftOut[i]);
        rightOut[i] = hiFiSteep ? hiFiReconR.process(rightOut[i])
                                : reconstructR.process(rightOut[i]);
    }
}

//------------------------------------------------------------------------
void ReverbBuffer::reset()
{
    for (int i = 0; i < MAX_COMBS; ++i)
    {
        combsL[i].reset();
        combsR[i].reset();
    }
    for (int i = 0; i < MAX_ALLPASSES; ++i)
    {
        allpassL[i].reset();
        allpassR[i].reset();
    }
    preDelayL.reset();
    preDelayR.reset();
    combInLPrev_ = 0.0f;  // tone3000 (audit C1): per-channel feed average state
    combInRPrev_ = 0.0f;
    gateEnvL_ = 0.0f;  // tone3000 (fix S1): mono re-injection gate envelopes --
    gateEnvR_ = 0.0f;  // cleared like all state so a mid-lifecycle reset
                       // (bypass/preset/rate) restarts cold, matching a fresh
                       // construction bit-for-bit.
    monoInPrev_ = 0.0f;  // tone3000 (fix S1): the R-line-aligned tank
                         // re-injection source (monoIn delayed one sample).
    cachedRatioBaseSamp_ = -1;  // tone3000 (audit C2): force r_c recompute
    cachedRatioNumCombs_ = -1;
    cachedDampFloor_ = 0.0f;    // tone3000 (audit C2): 0.0f never matches the
                                // [0.02,0.98] dampFloor range -> forces the
                                // coefficient recompute on the first block
    // tone3000 (CPU): force the setDelay bit-equality caches to recompute
    // (prepare()/setInternalRate() land here; the sentinels never match the
    // real input ranges -- see the member notes).
    cachedPreDelayMs_ = -1.0f;
    cachedPreDelayRate_ = -1.0;
    cachedPreDelayMaxSamp_ = -1;
    cachedDelayBaseSamp_ = -1;
    cachedDelayNumCombs_ = -1;
    cachedDelaySpread_ = -1;
    cachedDelayLfoOn_ = false;
    cachedDelayLfoPeak_ = -1.0f;
    cachedDelayLfoPhase_ = -1.0f;
    earlyReflections.reset();
    earlyImageTaps.reset();  // tone3000
    fdnL_.reset();           // tone3000
    fdnR_.reset();           // tone3000
    shimmerLineL_.reset();   // tone3000
    shimmerLineR_.reset();   // tone3000 (audit C1: per-channel lines)
    shimmerLfoPhase_ = 0.0f; // tone3000
    hallTank_.reset();       // tone3000
    springStage_.reset();    // tone3000
    lowMidFillL_.reset();    // tone3000
    lowMidFillR_.reset();    // tone3000
    // tone3000 (Hall/Plate uniqueness pass B): post-comb PEQ + post-tank HF
    // shelf biquad states (both are ReverbBuffer member biquads, per-channel).
    peqLX1_ = peqLX2_ = peqLY1_ = peqLY2_ = 0.0f;
    peqRX1_ = peqRX2_ = peqRY1_ = peqRY2_ = 0.0f;
    shelfLX1_ = shelfLX2_ = shelfLY1_ = shelfLY2_ = 0.0f;
    shelfRX1_ = shelfRX2_ = shelfRY1_ = shelfRY2_ = 0.0f;
    
    antiAliasL.reset();
    antiAliasR.reset();
    reconstructL.reset();
    reconstructR.reset();
    hiFiAAL.reset();  // tone3000 (audit Wave E)
    hiFiAAR.reset();
    hiFiReconL.reset();
    hiFiReconR.reset();
    highPassL.reset();
    highPassR.reset();
    lowPassL.reset();
    lowPassR.reset();
    ditherLpL.reset();  // tone3000: matched-dither low-pass
    ditherLpR.reset();  // tone3000: matched-dither low-pass
    
    downsamplerL.reset();
    downsamplerR.reset();
    upsamplerL.reset();
    upsamplerR.reset();
    
    std::fill(tempDownL.begin(), tempDownL.end(), 0.0f);
    std::fill(tempDownR.begin(), tempDownR.end(), 0.0f);
    std::fill(tempInternalL.begin(), tempInternalL.end(), 0.0f);
    std::fill(tempInternalR.begin(), tempInternalR.end(), 0.0f);
    std::fill(tempOutL.begin(), tempOutL.end(), 0.0f);
    std::fill(tempOutR.begin(), tempOutR.end(), 0.0f);
    
    lpL_ = 0.0f;
    lpR_ = 0.0f;
    lfoPhase_ = 0.0f;
    dcPrevL_ = 0.0f; dcPrevR_ = 0.0f;
    dcStateL_ = 0.0f; dcStateR_ = 0.0f;
    for (int m = 0; m < 14; ++m) { morphCur_[m] = 0.0f; morphTgt_[m] = 0.0f; }
    morphPrimed_ = false;
}

//------------------------------------------------------------------------
} // namespace wetverbbuf