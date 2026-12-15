// DSP derived from jpcima/ensemble-chorus (BSL-1.0).

// Ported from jpcima/ensemble-chorus @ 59baeb86b (sources/core/chorus.h):
// pimpl dropped; the DspFilters smoothed RBJ low-pass is a plain
// juce::dsp::IIRFilter (2-pole RBJ low-pass, no per-tap smoothing); regen()
// and reset() helpers added for the tone3000 house interface.
#pragma once

#include <juce_dsp/juce_dsp.h>

#include "bbd.h"
#include "lfos.h"
#include <memory>

namespace bbdchorus {

enum ec_channel_layout {
    ECC_STEREO,
    ECC_MONO
};

class Chorus {
public:
    Chorus();
    ~Chorus();

    void setup(float samplerate, unsigned bufsize);
    void process(float* inout[2], unsigned nframes, ec_channel_layout ecc,
                 const unsigned line_routing[6]);

    unsigned id() const;
    void id(unsigned i);

    void delay(float r_delay);
    void delays(const float phases[], const unsigned nums[], unsigned count);

    void nstages(unsigned n);
    void mod_range(float r);
    void slow_rate(float r);
    void fast_rate(float r);

    static constexpr unsigned lfo_wave_count = 5;
    void slow_wave(unsigned w);
    void fast_wave(unsigned w);

    void slow_rand(float r);
    void fast_rand(float r);

    void modulation_depth(unsigned lfo, float depth);

    void lpf(float cutoff, float r_q);

    void aa_cutoff(float cutoff);

    void regen(float r);
    void grain(float g);
    void shaper(float s);
    void noise(float n);
    // --- Mode-wave hooks (2026-12 BbdChorus mode wave) ----------------------
    // All default OFF/identity, so the pre-wave render path is bit-identical
    // (Law 1): staticClockFrac_ 0 -> the clock term is untouched; lineGain_ 1
    // -> the identity multiply; warped_ false / warm writes 0 / damp 0 ->
    // hard-skipped.
    // Per-line STATIC clock offset as a fraction of clock_freq (Ensemble /
    // Doubler static spread -- the lines beat from the very first sample).
    void static_clock_frac(unsigned line, float frac);
    // Per-line output gain (Doubler's double-track gain imbalance).
    void line_gain(unsigned line, float g);
    // Doubler: static read-position offset per line, in stages -- a fixed
    // sub-lap inter-line delay spacing that never touches the clock rate (the
    // STATIC double-track: spacing without rate-spread motion). 0 = identity.
    void line_read_offset(unsigned line, unsigned m);
    // Warped: the deterministic golden-ratio beat walk on the clock (the
    // JuneChorus Warped law -- no PRNG). ampHz is the walk amplitude in clock
    // Hz; the L/R decorrelation is per-line (the centre line stays calm).
    void warped_walk(bool on, double rateHz, float ampHz, double tauSec);
    void reset_warped_walk();
    // Warm: the write-path warmth one-pole + unit-gain saturation drive
    // (forwards to every line).
    void warm_write(float drive, float warmCoef);
    // Damped: the per-generation write damper one-pole (forwards to every
    // line).
    void damp_write(float dampCoef);
    void reset();

    float current_slow_modulation(unsigned lfo) const;
    float current_fast_modulation(unsigned lfo) const;

private:
    unsigned id_ = 0;

    float samplerate_ = 0;
    unsigned bufsize_ = 0;

    unsigned num_delay_lines_ = 0;
    unsigned id_delay_line_[6] = {};
    float lfo_slow_freq_ = 0;
    float lfo_fast_freq_ = 0;
    float clock_freq_ = 0;
    float clock_mod_range_ = 0;
    float clock_mod_depth_[6] = {};
    float delay_ = 0;
    float r_delay_ = 0;
    unsigned nstages_ = 0;
    // Depth-normalization factor (item 5): scales mod_depth by kDepthNormRefS2/D²
    // so the delay excursion is stage-count independent. Recomputed in
    // update_clock_freq() whenever delay or nstages change.
    float depth_norm_ = 1.0f;

    // --- Mode-wave state (2026-12 BbdChorus mode wave): all OFF/identity by
    // default, so the pre-wave render path is bit-identical (Law 1).
    float staticClockFrac_[6] = {};
    float lineGain_[6] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    bool warped_ = false;
    float warpAmp_ = 0.0f;   // walk amplitude (clock Hz)
    float warpCoef_ = 0.0f;  // one-pole coefficient for warpSmooth_
    float warpPhase_[6] = {};
    float warpSign_[6] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    float warpStep_[6] = {};
    float warpPhase2_[6] = {};
    float warpSign2_[6] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    float warpStep2_[6] = {};
    float warpSmooth_[6] = {};
    // Per-line walk sign base: the L-only line walks +, the centre (L|R) line
    // stays calm, the R-only line walks - (the L/R decorrelation).
    float warpSignBase_[6] = {1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f};

    BBD_Clock clock_[6];
    BBD_Line delay_line_[6];
    LFOs lfos_slow_;
    LFOs lfos_fast_;

    juce::dsp::IIR::Filter<float> lpf_[2];

    std::unique_ptr<float[]> tmpbuf_;

    void update_clock_freq();
};

}  // namespace bbdchorus
