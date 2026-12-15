// DSP derived from jpcima/ensemble-chorus (BSL-1.0); BBD line model after C. Raffel (MIT, DAFX 2010).

// Ported from jpcima/ensemble-chorus @ 59baeb86b (sources/core/bbd.h +
// bbd.tcc): pimpl dropped; the DspFilters::Butterworth<5> anti-aliasing
// filter is the same bilinear-transformed 5th-order analog Butterworth built
// with the ported dsp::bilinear/dsp::iir_t machinery (identical transfer
// function to DspFilters, which JUCE 9 no longer wraps); a reset() helper was
// added for the tone3000 house interface.
#pragma once

#include "dsp.h"

#include <algorithm>
#include <cstdint>
#include <limits>

namespace bbdchorus {

class BBD_Line {
public:
    BBD_Line();
    ~BBD_Line();
    bool setup(float samplerate, float maxclockrate, unsigned nstages, BBD_Line* other);
    void process(unsigned n, float* inout, const float* clock);
    void regen(float r);
    void nstages(unsigned n);
    void aa_cutoff(float cutoff);
    void grain(float g);
    void shaper(float s);
    void noise(float n);
    // Warm mode-wave hook (2026-12-14 Grit->Warm replacement): a gentle
    // warmth one-pole (the BbdDelay warm-stage law, coefficient warmCoef)
    // THEN the unit small-signal-gain saturation tanh(x*g)/g on the
    // compressor sum -- the value written into the line (the input + the
    // regen feedback enter here together, the JuneChorus lineInput law).
    // drive = 0 AND warmCoef = 0 hard-skip the whole stage (the M0
    // bit-identity law); the slope-1-at-0 shape never kills the loop like a
    // raw gain clip (the unit-gain loop-clip law).
    void warm_write(float drive, float warmCoef);
    // Damped mode-wave hook (2026-12-14 LoFi->Damped replacement): a
    // per-generation damper one-pole on the write (coefficient dampCoef --
    // the BbdDelay damper-bank cubic ease-out tone law lands here as a
    // per-pass darkening; every recirculation darkens a touch more, the
    // aged-vintage character). dampCoef = 0 hard-skips the stage (the M0
    // bit-identity law); the one-pole |H| <= 1 keeps the loop bounded.
    void damp_write(float dampCoef);
    // Doubler mode-wave hook (2026-12): a STATIC read-position offset. Reading
    // the S&H at (istage + m) % nstages instead of istage yields a fixed
    // (nstages - m)-tick delay -- a static sub-lap inter-line spacing that
    // never touches the clock rate (so the per-line LFO modulation scale is
    // untouched and the spacing does not drift: a STATIC double-track, not a
    // rate-spread beat). m = 0 is the identity (the M0 bit-identical law).
    void read_offset(unsigned m);
    void aa_reset();
    void reset();

    static constexpr float min_delay = 1e-5f;

    static constexpr unsigned supported_nstages_count = 5;
    static constexpr unsigned nstages_min = 512;
    static constexpr unsigned nstages_max = 8192;

    static unsigned adjust_nstages(unsigned n);

private:
    static constexpr unsigned AA_order = 5;
    float aa_freq_ = 15e3f;
    // 5th-order Butterworth AA as a CASCADE of three 2nd-order biquads (one per
    // analog section). A single merged 6-tap direct-form-II runs the near-
    // unit-circle pole pair at |z| ~ 1.001 in double and diverges ~1.9x per
    // 512-sample block; keeping the sections separate (each 3-tap, computed in
    // long double) is the stable realization DspFilters::Butterworth<5> used.
    dsp::iir_t<double> aaflt_[AA_order / 2 + 1];
    dsp::iir_t<double> r1flt_;
    dsp::iir_t<double> r2flt_;
    dsp::iir_t<double> compflt_;
    dsp::iir_t<double> expdflt_;
    float regen_ = 0.02f;
    // Grain amount 0..1 (1 = the full BBD sample-and-hold + noise, 0 = a clean
    // smoothed line). Driven by 1 - clarity from BbdChorus so the Clarity knob
    // removes the grain like a dither control while keeping the BBD character.
    float grain_ = 1.0f;
    // Shaper blend 0..1 (1 = the full cubic waveshaper, 0 = linear/no shaping).
    // Driven by the Clean toggle: makes the shaper more linear (less odd-harmonic
    // grit) without touching the compressor/expander (a gain-stage re-tunes those
    // and adds grit back, so the Clean toggle blends the shaper instead).
    float shaper_ = 1.0f;
    // Noise amount 0..1 (1 = the full -54 dB BBD white noise, 0 = no noise).
    // Driven by the Clean toggle: scaling it to 0 removes the faint hiss.
    float noise_ = 1.0f;
    // Warm write stage: unit-gain saturation drive + the warmth one-pole
    // coefficient (both 0 = hard skip; see warm_write()).
    float warmWrite_ = 0.0f;
    float warmA_ = 0.0f;
    float warmPrev_ = 0.0f;
    // Damped write damper: the per-generation one-pole coefficient
    // (0 = hard skip; see damp_write()).
    float dampA_ = 0.0f;
    float dampPrev_ = 0.0f;
    // Doubler static read-position offset in stages (0 = identity read at
    // istage; see read_offset()).
    unsigned readOff_ = 0;
    float prevcompout_ = 1;
    float bbdout_ = 0;
    float prevbbdout_ = 0;
    float previnval_ = 0;
    uint32_t rndseed_ = 0;
    unsigned istage_ = 0;
    unsigned nstages_ = 0;
    float stages_[nstages_max] = {};
    float samplerate_ = 0;

    void setup_aa();
};

class BBD_Clock {
public:
    void reset() { p_ = 0; }
    float tick(float rate);
    static float hz_rate_for_delay(float delay, unsigned stages);
    static float delay_for_hz_rate(float rate, unsigned stages);

private:
    float p_ = 0;
};

inline float BBD_Clock::tick(float rate) {
    float p = p_ + rate;
    int i = (int)p;
    p_ = p - i;
    p = std::max(p - 1, std::numeric_limits<float>::epsilon());
    return (i > 0) ? p : 0;
}

inline float BBD_Clock::hz_rate_for_delay(float delay, unsigned stages) {
    return stages / (2 * delay);
}

inline float BBD_Clock::delay_for_hz_rate(float rate, unsigned stages) {
    return stages / (2 * rate);
}

}  // namespace bbdchorus
