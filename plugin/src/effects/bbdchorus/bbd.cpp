// DSP derived from jpcima/ensemble-chorus (BSL-1.0); BBD line model after C. Raffel (MIT, DAFX 2010).

// Implementation notes
//     filter computations for any sample rate
//     5th order Legendre as anti-aliasing filter
//     bilinear transform instead of MATLAB's invfreqz
//
// Ported from jpcima/ensemble-chorus @ 59baeb86b (sources/core/bbd.cc):
// pimpl dropped; DspFilters Butterworth replaced with juce::dsp::IIRFilter.
#include "effects/bbdchorus/bbd.h"

#include <string.h>
#include <cmath>

namespace bbdchorus {

// Compressor-divider floor (see the process() comment): the minimum value of
// the compressor's smoothed-amplitude denominator, capping automatic gain at
// ~40 dB in a silent line instead of the reference's ~94 dB.
constexpr float kCompressorDividerFloor = 0.01f;

// Clock-feedthrough impulse per write tick, ~-70 dBFS (MN3200-class charge
// injection; see the process() comment).
constexpr float kClockFeedthrough = 3.16e-4f;

// Rail soft-clip (item 9): linear below the knee, tanh-saturating to the rails.
constexpr float kRailKnee = 0.8f;
constexpr float kRailAsymptote = 1.6f;

BBD_Line::BBD_Line() = default;
BBD_Line::~BBD_Line() = default;

// Bilinear-transform ONE analog section H(s) = (s^2 + a1*s + a0)^-1 (a0 =
// w^2 for the real-pole section) into digital z^-1 coefficients. Done per
// section because transforming/merging the full 5th-order polynomial in one
// shot loses the poles to catastrophic cancellation in double: the binomial
// sum mixes large terms into coefficients O(5), leaving a denominator of
// (1 - z^-1)^5 with a pole at |z| = 1.0011 (the line then diverges ~1.9x per
// 512-sample block). The AA therefore runs as a CASCADE of these per-section
// biquads (each 3-tap, stable in double) instead of one merged 5th-order
// filter. The analog polynomial is in NORMALIZED frequency (w = 2*pi*f/fs,
// T = 1), so the bilinear transform uses c = 2 — the same convention
// DspFilters::Butterworth uses.
// Computed in long double: the Q ~ 2.6 section's digital root pair sits at
// |z| ~ 0.99999, and the double-precision coefficients round the (negative)
// discriminant to +8e-9, yielding a REAL pole at 1.0000334 — outside the
// unit circle. Extra mantissa keeps the pair complex and the section stable.
// The numerator is a0 (not 1): H(s) = a0 / (s^2 + a1 s + a0) has unity DC
// gain, matching DspFilters::Butterworth. The unnormalized 1/(s^2+a1 s+a0)
// section carries DC gain 1/w^2 (~4e-10 at these w), so the cascade
// attenuates the line output to ~1e-17 and the chorus is inaudible.
static void section_bilinear(double a1, double a0, double /*fs*/, double out_b[3], double out_a[3]) {
    const long double c = 2.0L;  // T = 1: w is already normalized (2*pi*f/fs)
    const long double a1L = (long double)a1, a0L = (long double)a0;
    const long double d0 = c * c + c * a1L + a0L;
    const long double d1 = 2.0L * (a0L - c * c);
    const long double d2 = c * c - c * a1L + a0L;
    out_b[0] = (double)(a0L / d0);
    out_b[1] = (double)(2.0L * a0L / d0);
    out_b[2] = (double)(a0L / d0);
    out_a[0] = 1.0;
    out_a[1] = (double)(d1 / d0);
    out_a[2] = (double)(d2 / d0);
}

void BBD_Line::setup_aa() {
    // 5th-order Butterworth low-pass: the three analog sections
    //   (s^2 + 0.618034 w s + w^2), (s^2 + 2.618034 w s + w^2), (s + w)
    // (cutoff w = 2*pi*aa_freq/samplerate), each bilinear-transformed and
    // cascaded — the same transfer function DspFilters::Butterworth<5> built.
    // (0.618034 = 2*cos(72°), 1.618034 = 2*cos(36°): the two complex-pair
    // coefficients of a 5th-order Butterworth, plus the real pole s + w.)
    const double w = 2.0 * M_PI * aa_freq_ / samplerate_;
    double sb[3], sa[3];
    section_bilinear(0.6180339887 * w, w * w, samplerate_, sb, sa);
    aaflt_[0] = dsp::iir_t<double>(dsp::coef_t<double>{{sb[0], sb[1], sb[2]},
                                                       {sa[0], sa[1], sa[2]}});
    section_bilinear(1.6180339887 * w, w * w, samplerate_, sb, sa);
    aaflt_[1] = dsp::iir_t<double>(dsp::coef_t<double>{{sb[0], sb[1], sb[2]},
                                                       {sa[0], sa[1], sa[2]}});
    {   // real pole: H(s) = w/(s + w) -> w(1 + z^-1) / (1 + (w - 2)/(2 + w) z^-1)
        // (unity DC gain, as above; normalized frequency, c = 2)
        const double d0 = 2.0 + w;
        const double k = 1.0 / d0;
        aaflt_[2] = dsp::iir_t<double>(
            dsp::coef_t<double>{{w * k, w * k, 0.0}, {1.0, (w - 2.0) * k, 0.0}});
    }
}

bool BBD_Line::setup(float samplerate, float /*maxclockrate*/, unsigned nstages,
                     BBD_Line* /*other*/) {
    samplerate_ = samplerate;

    this->nstages(nstages);

    // anti aliasing filter (each line carries its own identical filter; the
    // original shared one object between lines, which is coefficient-identical)
    setup_aa();

    // reconstruction filter 1
    {
        double R = 10e3, C1 = .0022e-6, C2 = .033e-6, C3 = .001e-6;
        dsp::coef_t<double> analog;
        analog.b = {1};
        analog.a = {R * R * R * C1 * C2 * C3, R * R * 2 * C1 * C3 + R * R * 2 * C2 * C3,
                    R * C1 + R * C3, 1};
        dsp::coef_t<double> r1coef = dsp::bilinear<double>(analog, samplerate);
        r1flt_ = dsp::iir_t<double>(r1coef);
    }
    // reconstruction filter 2
    {
        double R = 10e3, C1 = .039e-6, C2 = .00033e-6;
        dsp::coef_t<double> analog;
        analog.b = {1};
        analog.a = {R * R * C1 * C2, 2 * R * C2, 1};
        dsp::coef_t<double> r2coef = dsp::bilinear<double>(analog, samplerate);
        r2flt_ = dsp::iir_t<double>(r2coef);
    }
    // averager
    {
        double C = .82e-6;
        double smoothing = (1 / samplerate) / (10000 * C + (1 / samplerate));
        dsp::coef_t<double> avgcoef;
        avgcoef.b = {smoothing, 0};
        avgcoef.a = {1, -1 + smoothing};
        compflt_ = dsp::iir_t<double>(avgcoef);
        expdflt_ = dsp::iir_t<double>(avgcoef);
    }

    return true;
}

void BBD_Line::process(unsigned n, float* inout, const float* clock) {
    auto& r1flt = r1flt_;
    auto& r2flt = r2flt_;
    auto& compflt = compflt_;
    auto& expdflt = expdflt_;

    const unsigned nstages = nstages_;
    float* stages = stages_;
    unsigned istage = istage_;
    // Per-stage noise scale (item 8, grit-wave revision): quarter-power so the
    // expander-squared audible floor grows gently with stage count (~+3 dB per
    // doubling, was +6 with sqrt). The fix wave's sqrt law spread the idle
    // floor -118.1 -> -93.5 dBFS across the Stages knob (+24.6 dB); the user
    // heard the top end as too much grit. Quarter-power + the -6 dB base below
    // keeps the authenticity direction (more delay time = more noise) at half
    // the spread: measured idle floors -127.8 (512) .. -115.8 dBFS (8192),
    // every detent below the pre-wave flat -112 dBFS.
    const float noiseStageScale = std::pow(nstages / 1024.0f, 0.25f);

    const float regen = regen_;
    float prevcompout = prevcompout_;
    float prevbbdout = prevbbdout_;
    float bbdout = bbdout_;
    float previnval = previnval_;
    uint32_t rndseed = rndseed_;

    for (unsigned i = 0; i < n; ++i) {
        float clkin = clock[i];
        // Compress
        // stabilization (deviation from the jpcima reference 0.5/1.0): loop
        // gain < 1. The reference line diverges 1.00123x/block at 2.4 kHz
        // single-line, and the prevbbdout feedback runs the line away at full
        // regen; 0.495/0.9 keep the loop gain under 1 at the max regen the
        // plugin maps (0.2, see BbdChorus.cpp).
        // Divider floor: the reference's +1e-5f leaves ~94 dB of automatic gain
        // in a quiet line — any onset-from-silence gets a +51..+68 dB burst
        // ~55-65 ms later (measured). max(avg, floor) caps the compressor's
        // gain at silence like the physical companding models (Raffel/Huiloinen)
        // while staying bit-identical to the reference in steady state (avg >>
        // floor) — the additive avg+floor first tried cost -0.3 dB steady fund
        // and eroded the Clean-toggle odd-harmonic margin (BbdChorusTest.
        // CleanToggleReducesOddHarmonics needs >40% drop). The bbdin clamp
        // (+-4) bounds pathological regen stacks; it is inert below |4|.
        const float compAvg = (float)compflt.tick(std::fabs(prevcompout));
        float bbdin = (0.495f * inout[i] + 0.9f * prevbbdout) /
                      std::max(compAvg, kCompressorDividerFloor);
        bbdin = std::clamp(bbdin, -4.0f, 4.0f);
        // Remember the COMPRESSOR output (pre-hook). The mode hooks below ride
        // DOWNSTREAM of the compander and must NOT re-enter its normalization:
        // sampling prevcompout post-hook made compAvg track the damped/saturated
        // level, so the compressor boosted the pre-hook signal to compensate --
        // a runaway for the damper (measured 7x level / 125x HF at regen max)
        // and hard clipping for the saturation (measured 17x HF). With the
        // pre-hook reference the write path only ever ATTENUATES the feedback
        // energy vs Standard, so the regen-max boundedness law carries over.
        // (Modes without a hook hard-skip below: bbdin is unchanged and this is
        // bit-identical to the pre-hook law.)
        prevcompout = bbdin;
        // Warm / Damped (mode-gated; 0 = hard skip -- the M0 bit-identity
        // law), on the compressor sum -- the value written into the line
        // (the input + the regen feedback enter here together).
        // Warm: the BbdDelay warm-stage law -- a gentle warmth one-pole
        // (kWarmLpfHz corner, set in warm_write) THEN the unit
        // small-signal-gain saturation tanh(x*g)/g: slope 1 at 0, so small
        // passes never lose level (the unit-gain loop-clip law); the rail
        // clip + the 0.2 regen cap + the compressor divider floor keep the
        // argument bounded at regen max (verified by
        // BbdChorusModeTest.AllModesBoundedAndFinite).
        // Damped: the per-generation damper one-pole (the BbdDelay damper
        // bank's cubic ease-out tone law adapted to the write path -- every
        // pass/lap darkens a touch more, the aged vintage character); the
        // one-pole |H| <= 1 keeps the loop bounded.
        if (warmWrite_ > 0.0f) {
            if (warmA_ > 0.0f) {
                warmPrev_ += warmA_ * (bbdin - warmPrev_);
                bbdin = warmPrev_;
            }
            bbdin = std::tanh(bbdin * warmWrite_) / warmWrite_;
        }
        if (dampA_ > 0.0f) {
            dampPrev_ += dampA_ * (bbdin - dampPrev_);
            bbdin = dampPrev_;
        }
        // Anti-aliasing filter (cascade of three biquads)
        bbdin = (float)aaflt_[2].tick((float)aaflt_[1].tick((float)aaflt_[0].tick(bbdin)));
        // Sampled input/output. The READ is the main BBD grain: the original
        // only updates bbdout on clock ticks (sample-and-hold), so the output
        // is held/quantized between ticks. Blend the held read (grain) with a
        // linearly-interpolated fractional read (clean): grain_ 1 = the original
        // held read (bit-identical), 0 = fully interpolated (grain-free). The
        // write is grain_-blended toward the clean input the same way.
        // readOff_ (Doubler) offsets the S&H read index by a STATIC sub-lap
        // number of stages -- the value read is (nstages - readOff_) ticks old,
        // a fixed inter-line delay spacing that never touches clock_f (so the
        // spacing does not drift). readOff_ == 0 gives rstage == istage: the
        // bit-identical pre-wave read.
        {
            const unsigned rstage = (istage + readOff_) % nstages;
            const float held = stages[rstage];
            const float interp = (1.f - clkin) * stages[rstage] +
                                 clkin * stages[(rstage + 1) % nstages];
            bbdout = grain_ * held + (1.f - grain_) * interp;
        }
        if (clkin > 0) {
            float delayin =
                grain_ * (clkin * bbdin + (1.f - clkin) * previnval) + (1.f - grain_) * bbdin;
            stages[istage] = delayin;
            istage = (istage + 1) % nstages;
            // Clock feedthrough (charge injection): a real BBD (MN3200-class,
            // Huovilainen DAFx-05) couples a small charge burst into the output
            // node on EVERY clock edge — the "plumbing" at f_clk and its
            // harmonics under the S&H grain. The port had none (silence floor
            // was pure white, grain1+noise0 bit-silent). Same-polarity impulse
            // per write tick, ~-70 dBFS, scaled by grain_ so Clarity/Clean
            // (grain 0) still kills it — the recon filters + shaper give it the
            // chip's coloration.
            bbdout += grain_ * kClockFeedthrough;
        }

        // Waveshaping nonlinearity (blended toward linear by shaper_ for the Clean toggle)
        {
            float x = bbdout;
            constexpr float poly[] = {0.0, 1.0, -1.0 / 166, -1.0 / 32};
            constexpr float deriv[3] = {poly[1], 2 * poly[2], 3 * poly[3]};
            float shaped;
            if (x < -1) {
                const float a = dsp::polyval(deriv, -1.0f, 3);
                shaped = a * (x + 1) + dsp::polyval(poly, -1.0f, 4);
            } else if (x > 1) {
                const float a = dsp::polyval(deriv, 1.0f, 3);
                shaped = a * (x - 1) + dsp::polyval(poly, 1.0f, 4);
            } else
                shaped = dsp::polyval(poly, x, 4);
            // shaper_ 1 = full shaping (the BBD character), 0 = linear (clean, no
            // odd harmonics). Blending the shaped with the unshaped removes the
            // odd-harmonic grit directly, without re-tuning the compressor/expander
            // (a gain-stage does that and adds grit back).
            bbdout = shaper_ * shaped + (1.f - shaper_) * x;
        }
        // Rail/clip character (improvement-wave item 9): the shaper extends
        // tangent-linear beyond +-1, so hot signals grew without bound until
        // the host clipped — "infinitely compliant" where a real BBD output
        // stage slew-limits at its rails. Soft-knee tanh rail: transparent
        // below kRailKnee (|x| 0.8), saturating to the +-kRailAsymptote rails.
        // It also caps the regen feedback path, which is what makes max-regen
        // safe on hot sources (item 11): the line can no longer grow past the
        // rail no matter the source level.
        {
            const float ax = std::fabs(bbdout);
            if (ax > kRailKnee) {
                const float over = (ax - kRailKnee) / (kRailAsymptote - kRailKnee);
                const float y = kRailKnee + (kRailAsymptote - kRailKnee) * std::tanh(over);
                bbdout = (bbdout < 0.f) ? -y : y;
            }
        }

        // Add in the synth noise (scaled by grain_ so Clarity removes it, AND
        // by noise_ so the Clean toggle can remove it independently of the S&H
        // grain). At grain_=0 or noise_=0 the noise is 0. Scaled by
        // noiseStageScale (improvement-wave item 8, grit-wave revision): real
        // BBD noise grows with the delay time — every stage adds noise. The
        // AUDIBLE floor grows ~2.2x the pre-expander sigma in dB because the
        // capped expander squares it at quiet levels (measured: -13 dB per
        // amplitude halving), so the quarter-power law keeps the floor at ~+3
        // dB per stage doubling. Base 1e-3 (was 2e-3; the fix wave's sqrt law
        // spread the idle floor -118.1 -> -93.5 dBFS across the Stages knob
        // and the user heard the top end as too much grit). Measured idle
        // floors after: -127.8 (512) / -125.0 (1024 default) / -122.1 (2048) /
        // -118.9 (4096) / -115.8 dBFS (8192) — every detent >=9.7 dB below the
        // wave and below the pre-wave flat -112 dBFS, while the under-signal
        // sound is untouched: the added noise is fully buried under signal
        // (inter-harmonic band power identical to 0.03 dB with the noise lever
        // at 1 vs 0.5, and vs noise fully off). The grit lives in the idle /
        // between-phrases floor only (compressor divider-floor recirculation
        // amplifies it; measured -102 dBFS 100-400 ms after a phrase stops).
        // Pinned by BbdChorusTest.SynthNoiseIdleFloorStaysClean.
        bbdout += grain_ * noise_ * 1e-3f * noiseStageScale * (dsp::white<float>(&rndseed) - 0.5f);

        // Reconstruction filters
        float recout = r1flt.tick(bbdout);
        recout = r2flt.tick(recout);
        // Expand
        // stabilization: cap the expander at unity gain. Uncapped it multiplies
        // by its own smoothed amplitude (loop gain 2*A^2 > 1 at audio level),
        // which runs the line away to the shaper clip (peak ~145 at the
        // defaults). Capped, quiet material is still expanded and hot material
        // passes at most at unity.
        recout *= std::min(1.0f, (float)expdflt.tick(std::fabs(recout)));

        inout[i] = recout;
        prevbbdout = regen * recout;
        previnval = bbdin;
    }

    istage_ = istage;
    prevcompout_ = prevcompout;
    bbdout_ = bbdout;
    prevbbdout_ = prevbbdout;
    previnval_ = previnval;
    rndseed_ = rndseed;
}

void BBD_Line::regen(float r) {
    regen_ = r;
}

void BBD_Line::nstages(unsigned n) {
    n = adjust_nstages(n);

    istage_ = 0;
    nstages_ = n;
    memset(stages_, 0, nstages_max * sizeof(float));
}

void BBD_Line::aa_cutoff(float cutoff) {
    aa_freq_ = cutoff;
    setup_aa();
}

void BBD_Line::grain(float g) {
    grain_ = std::max(0.0f, std::min(1.0f, g));
}

void BBD_Line::shaper(float s) {
    shaper_ = std::max(0.0f, std::min(1.0f, s));
}

void BBD_Line::noise(float n) {
    noise_ = std::max(0.0f, std::min(1.0f, n));
}

void BBD_Line::warm_write(float drive, float warmCoef) {
    warmWrite_ = std::max(0.0f, drive);
    warmA_ = std::max(0.0f, warmCoef);
}

void BBD_Line::damp_write(float dampCoef) {
    dampA_ = std::max(0.0f, dampCoef);
}

void BBD_Line::read_offset(unsigned m) {
    // Clamp below one full lap so the read stays a positive sub-lap delay; the
    // process() modulo keeps it valid even if nstages_ later shrinks.
    readOff_ = std::min(m, nstages_max - 1);
}

void BBD_Line::aa_reset() {
    for (auto& f : aaflt_) f.reset();
}

void BBD_Line::reset() {
    for (auto& f : aaflt_) f.reset();
    r1flt_.reset();
    r2flt_.reset();
    compflt_.reset();
    expdflt_.reset();
    istage_ = 0;
    prevcompout_ = 1;
    bbdout_ = 0;
    prevbbdout_ = 0;
    previnval_ = 0;
    // The Warm/Damped write-stage memories are part of the render memory:
    // a reset must leave the line bit-identical to a freshly constructed one
    // (the churn-digest law).
    warmPrev_ = 0;
    dampPrev_ = 0;
    // Re-seed the noise PRNG so a reset engine is bit-identical to a freshly
    // constructed one (the churn-digest law; inert at noise_ == 0 because the
    // draw is multiplied out, but the reset contract must hold for every
    // lever position).
    rndseed_ = 0;
    memset(stages_, 0, nstages_max * sizeof(float));
}

unsigned BBD_Line::adjust_nstages(unsigned n) {
    n = std::clamp<unsigned>(n, nstages_min, nstages_max);
    unsigned ilog = 0;
    while ((n >> 1) > 0) {
        n >>= 1;
        ++ilog;
    }
    return 1u << ilog;
}

}  // namespace bbdchorus
