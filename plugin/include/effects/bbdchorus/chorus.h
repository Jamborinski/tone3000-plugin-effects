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

    BBD_Clock clock_[6];
    BBD_Line delay_line_[6];
    LFOs lfos_slow_;
    LFOs lfos_fast_;

    juce::dsp::IIR::Filter<float> lpf_[2];

    std::unique_ptr<float[]> tmpbuf_;

    void update_clock_freq();
};

}  // namespace bbdchorus
