// DSP derived from jpcima/ensemble-chorus (BSL-1.0).

// Ported from jpcima/ensemble-chorus @ 59baeb86b (sources/core/chorus.cc):
// pimpl dropped; SmoothedFilter LPF replaced with a plain juce 2-pole RBJ
// low-pass (createLowPass); the upstream nstages() bug (line.nstages(d)
// instead of line.nstages(n)) is fixed; regen()/reset() added.
#include "effects/bbdchorus/chorus.h"

#include <cmath>
#include <cstring>
#include <cassert>

namespace bbdchorus {

static constexpr float min_clock_rate = 1500;
static constexpr float max_clock_rate = 22050;
static constexpr float clock_mod_depth_range = 0.25;  // in Hz/stages
static constexpr float chorus_max_delay = 100e-3;
static constexpr float lfo_slow_freq_min = 0.01;
static constexpr float lfo_slow_freq_max = 2.0;
static constexpr float lfo_fast_freq_min = 2.0;
static constexpr float lfo_fast_freq_max = 10.0;
static constexpr float lowpass_q_min = 0.05;
static constexpr float lowpass_q_max = 1.0;
// Depth-normalization reference D² (item 5): the default detent's design delay
// (delay param 0.12 @ 1024 stages = 32.43 ms) squared, so the normalizer is
// ~1.0 at the default and the default depth lands on today's excursion.
static constexpr float kDepthNormRefS2 = 1.0519e-3f;
// Warped walk: the golden-ratio conjugate -- walker 1 runs at this ratio of
// the walk rate, so the two triangles' PRODUCT is a non-harmonic beat that
// never repeats in an audible window (the JuneChorus Warped law).
static constexpr double kWarpedBeatRatio = 0.6180339887498949;

// Triangle walker (the JuneChorus nextTri law, standalone): phase walks +-1,
// `step` per sample with the sign flip at the endpoints.
static float nextTri(float& phase, float& sign, float step) {
    if (phase >= 1.0f) {
        sign = -1.0f;
    } else if (phase <= -1.0f) {
        sign = 1.0f;
    }
    phase += step * sign;
    return phase;
}

Chorus::Chorus() = default;
Chorus::~Chorus() = default;

void Chorus::setup(float samplerate, unsigned bufsize) {
    samplerate_ = samplerate;
    bufsize_ = bufsize;

    float r_delay = 0.5;
    unsigned nstages = 2048;
    unsigned num_delay_lines = 3;
    float lfo_slow_freq = 1.0;
    float lfo_fast_freq = 6.0;

    num_delay_lines_ = num_delay_lines;
    lfo_slow_freq_ = lfo_slow_freq;
    lfo_fast_freq_ = lfo_fast_freq;
    clock_mod_range_ = 1.0;
    for (unsigned i = 0; i < 6; ++i)
        clock_mod_depth_[i] = 1.0;
    nstages_ = nstages;
    delay(r_delay);

    for (unsigned i = 0; i < 6; ++i) {
        BBD_Line& line = delay_line_[i];
        BBD_Line* other = (i > 0) ? &delay_line_[0] : nullptr;
        line.setup(samplerate, max_clock_rate, nstages, other);
    }

    lfos_slow_.setup(samplerate, bufsize, 6);
    lfos_fast_.setup(samplerate, bufsize, 6);

    float phases[6];
    for (unsigned i = 0; i < num_delay_lines; ++i)
        phases[i] = i / (float)num_delay_lines;
    lfos_slow_.phases(phases, num_delay_lines);
    lfos_fast_.phases(phases, num_delay_lines);

    // jpcima ECP defaults: LPF cutoff 22000, r_q M_SQRT1_2
    lpf(22000, 0.70710678f);

    tmpbuf_.reset(new float[(4 + 2 * 6) * bufsize]);
}

void Chorus::process(float* inout[2], unsigned nframes, ec_channel_layout ecc,
                     const unsigned line_routing[6]) {
    float fs = samplerate_;
    float ts = 1 / fs;
    unsigned bufsize = bufsize_;
    unsigned num_delay_lines = num_delay_lines_;
    float clock_freq = clock_freq_;
    float clock_mod_range = clock_mod_range_;
    const float* clock_mod_depth = clock_mod_depth_;
    unsigned nstages = nstages_;
    const float depth_norm = depth_norm_;
    float* tmp = tmpbuf_.get();

    float* tmp_in[2] = {tmp, tmp + bufsize};
    tmp += 2 * bufsize;
    float* tmp_out = tmp;
    tmp += bufsize;
    float* tmp_clock = tmp;
    tmp += bufsize;

    for (unsigned c = 0; c < 2; ++c) {
        float* channel_inout = inout[c];
        std::memcpy(tmp_in[c], channel_inout, nframes * sizeof(float));
        std::memset(channel_inout, 0, nframes * sizeof(float));
    }

    float* lfo_slow_outs[6];
    float* lfo_fast_outs[6];
    for (unsigned d = 0; d < num_delay_lines; ++d) {
        lfo_slow_outs[d] = tmp;
        tmp += bufsize;
        lfo_fast_outs[d] = tmp;
        tmp += bufsize;
    }

    float lfo_slow_freq = lfo_slow_freq_;
    float lfo_fast_freq = lfo_fast_freq_;
    lfos_slow_.perform(lfo_slow_freq, lfo_slow_outs, nframes);
    lfos_fast_.perform(lfo_fast_freq, lfo_fast_outs, nframes);

    ///
    enum { L = 1, R = 2 };
    const unsigned mono_input_channel[6] = {L | R, L | R, L | R, L | R, L | R, L | R};
    const unsigned stereo_input_channel[6] = {L, L | R, R, L, L | R, R};
    ///
    const unsigned* input_channel = (ecc == ECC_STEREO) ? stereo_input_channel
                                                        : mono_input_channel;

    for (unsigned d = 0; d < num_delay_lines; ++d) {
        unsigned id = id_delay_line_[d];
        BBD_Clock& clock = clock_[d];
        BBD_Line& line = delay_line_[d];
        float* lfo_slow_out = lfo_slow_outs[d];
        float* lfo_fast_out = lfo_fast_outs[d];

        float mod_depth = clock_mod_range * clock_mod_depth[d] * clock_mod_depth_range * nstages *
                          depth_norm;  // depth_norm: ms-normalized across Stages (item 5)
        // Mode-wave hooks hoisted OUT of the sample loop (Law 1: at the
        // defaults every branch below is hard-skipped or an identity, so the
        // pre-wave render is bit-identical).
        const bool hasSpread = staticClockFrac_[d] != 0.0f;
        const float spreadMul = 1.0f + staticClockFrac_[d];
        for (unsigned i = 0; i < nframes; ++i) {
            float clock_mod = (lfo_slow_out[i] - 0.5f) + (lfo_fast_out[i] - 0.5f);
            float clock_f = clock_freq + clock_mod * mod_depth;
            if (hasSpread)
                clock_f *= spreadMul;
            if (warped_) {
                // Deterministic golden-ratio beat walk (the JuneChorus Warped
                // law): two triangle walkers at an irrational ratio, their
                // PRODUCT is a non-harmonic beat, one-pole smoothed and
                // sign-decorrelated per line (the centre line stays calm).
                const float beat = nextTri(warpPhase_[d], warpSign_[d], warpStep_[d]) *
                                   nextTri(warpPhase2_[d], warpSign2_[d], warpStep2_[d]);
                warpSmooth_[d] +=
                    warpCoef_ * (beat * warpSignBase_[d] * warpAmp_ - warpSmooth_[d]);
                clock_f += warpSmooth_[d];
            }
            tmp_clock[i] = clock.tick(clock_f * ts);
        }

        std::memset(tmp_out, 0, nframes * sizeof(float));

        float input_gain = (input_channel[id] == (L | R)) ? 0.70710678f : 1.0f;
        if (input_channel[id] & L) {
            const float* channel_inout = tmp_in[0];
            for (unsigned i = 0; i < nframes; ++i)
                tmp_out[i] += input_gain * channel_inout[i];
        }
        if (input_channel[id] & R) {
            const float* channel_inout = tmp_in[1];
            for (unsigned i = 0; i < nframes; ++i)
                tmp_out[i] += input_gain * channel_inout[i];
        }

        line.process(nframes, tmp_out, tmp_clock);

        float routing_gain = (line_routing[id] == (L | R)) ? 0.70710678f : 1.0f;
        // Doubler's per-line output gain (the identity 1.0f outside the mode
        // -- the bit-identical hoisted-constant multiply the trim applier uses).
        routing_gain *= lineGain_[d];
        if (line_routing[id] & L) {
            float* channel_inout = inout[0];
            for (unsigned i = 0; i < nframes; ++i)
                channel_inout[i] += routing_gain * tmp_out[i];
        }
        if (line_routing[id] & R) {
            float* channel_inout = inout[1];
            for (unsigned i = 0; i < nframes; ++i)
                channel_inout[i] += routing_gain * tmp_out[i];
        }
    }

    for (juce::dsp::IIR::Filter<float>& lpf : lpf_) {
        juce::dsp::AudioBlock<float> blockL(&inout[0], 1, nframes);
        lpf.process(juce::dsp::ProcessContextReplacing<float>(blockL));
        juce::dsp::AudioBlock<float> blockR(&inout[1], 1, nframes);
        lpf.process(juce::dsp::ProcessContextReplacing<float>(blockR));
    }
}

unsigned Chorus::id() const {
    return id_;
}

void Chorus::id(unsigned i) {
    id_ = i;
}

void Chorus::delay(float r_delay) {
    unsigned nstages = nstages_;

    float min_delay = BBD_Clock::delay_for_hz_rate(max_clock_rate, nstages);
    float max_delay = BBD_Clock::delay_for_hz_rate(min_clock_rate, nstages);
    max_delay = std::min(max_delay, chorus_max_delay);
    float delay = min_delay + r_delay * (max_delay - min_delay);

    delay_ = delay;
    r_delay_ = r_delay;
    update_clock_freq();
}

void Chorus::delays(const float phases[], const unsigned nums[], unsigned count) {
    assert(count <= 6);

    num_delay_lines_ = count;
    for (unsigned i = 0; i < count; ++i)
        id_delay_line_[i] = nums[i];
    lfos_slow_.phases(phases, count);
    lfos_fast_.phases(phases, count);
}

void Chorus::nstages(unsigned n) {
    for (unsigned d = 0; d < 6; ++d) {
        BBD_Line& line = delay_line_[d];
        line.nstages(n);  // upstream passed d here (a bug); the stage count is n
    }
    nstages_ = n;
    delay(r_delay_);
}

void Chorus::mod_range(float r) {
    clock_mod_range_ = 2 * r;
}

void Chorus::slow_rate(float r) {
    lfo_slow_freq_ = lfo_slow_freq_min + r * (lfo_slow_freq_max - lfo_slow_freq_min);
}

void Chorus::fast_rate(float r) {
    lfo_fast_freq_ = lfo_fast_freq_min + r * (lfo_fast_freq_max - lfo_fast_freq_min);
}

void Chorus::slow_wave(unsigned w) {
    lfos_slow_.shape((LFOs::Shape)w);
}

void Chorus::fast_wave(unsigned w) {
    lfos_fast_.shape((LFOs::Shape)w);
}

void Chorus::slow_rand(float r) {
    // Ensemble detune (item 6): the amount passes through 0..1; LFOs maps it to
    // per-LFO frequency offsets in +-2%·r (redrawn 50-200 ms, slewed). The old
    // x100 scaling fed a PER-SAMPLE random jitter (phase noise, +7.7 dB
    // mid-band splatter at knob=1); detune is now musical widening.
    lfos_slow_.random(r);
}

void Chorus::fast_rand(float r) {
    lfos_fast_.random(r);
}

void Chorus::modulation_depth(unsigned lfo, float depth) {
    clock_mod_depth_[lfo] = depth;
}

void Chorus::lpf(float cutoff, float r_q) {
    float q = lowpass_q_min + r_q * (lowpass_q_max - lowpass_q_min);
    // 2-pole RBJ low-pass biquad with the Q the parameter selects — JUCE's
    // makeLowPass is the same RBJ design DspFilters' SmoothedFilter wrapped.
    // reset() after reassigning: JUCE 9 reallocates the state buffer there.
    for (juce::dsp::IIR::Filter<float>& lpf : lpf_) {
        lpf.coefficients =
            juce::dsp::IIR::Coefficients<float>::makeLowPass(samplerate_, (float)cutoff, (float)q);
        lpf.reset();
    }
}

void Chorus::aa_cutoff(float cutoff) {
    delay_line_[0].aa_cutoff(cutoff);
    for (unsigned i = 1; i < 6; ++i)
        delay_line_[i].aa_cutoff(cutoff);
    for (unsigned i = 0; i < 6; ++i)
        delay_line_[i].aa_reset();
}

void Chorus::regen(float r) {
    for (unsigned i = 0; i < 6; ++i)
        delay_line_[i].regen(r);
}

void Chorus::grain(float g) {
    for (unsigned i = 0; i < 6; ++i)
        delay_line_[i].grain(g);
}

void Chorus::shaper(float s) {
    for (unsigned i = 0; i < 6; ++i)
        delay_line_[i].shaper(s);
}

void Chorus::noise(float n) {
    for (unsigned i = 0; i < 6; ++i)
        delay_line_[i].noise(n);
}

void Chorus::static_clock_frac(unsigned line, float frac) {
    if (line < 6)
        staticClockFrac_[line] = frac;
}

void Chorus::line_gain(unsigned line, float g) {
    if (line < 6)
        lineGain_[line] = g;
}

void Chorus::line_read_offset(unsigned line, unsigned m) {
    if (line < 6)
        delay_line_[line].read_offset(m);
}

void Chorus::warped_walk(bool on, double rateHz, float ampHz, double tauSec) {
    warped_ = on;
    warpAmp_ = ampHz;
    warpCoef_ =
        on ? (float)(1.0 - std::exp(-1.0 / (tauSec * (double)samplerate_))) : 0.0f;
    const float step = (float)(4.0 * rateHz * kWarpedBeatRatio / (double)samplerate_);
    const float step2 = (float)(4.0 * rateHz / (double)samplerate_);
    for (unsigned i = 0; i < 6; ++i) {
        warpStep_[i] = step;
        warpStep2_[i] = step2;
    }
}

void Chorus::reset_warped_walk() {
    for (unsigned i = 0; i < 6; ++i) {
        warpPhase_[i] = 0.0f;
        warpSign_[i] = 1.0f;
        warpPhase2_[i] = 0.0f;
        warpSign2_[i] = 1.0f;
        warpSmooth_[i] = 0.0f;
    }
}

void Chorus::warm_write(float drive, float warmCoef) {
    for (unsigned i = 0; i < 6; ++i)
        delay_line_[i].warm_write(drive, warmCoef);
}

void Chorus::damp_write(float dampCoef) {
    for (unsigned i = 0; i < 6; ++i)
        delay_line_[i].damp_write(dampCoef);
}

void Chorus::reset() {
    for (unsigned i = 0; i < 6; ++i) {
        clock_[i].reset();
        delay_line_[i].reset();
    }
    lfos_slow_.reset();
    lfos_fast_.reset();
    reset_warped_walk();
    for (juce::dsp::IIR::Filter<float>& lpf : lpf_)
        lpf.reset();
}

float Chorus::current_slow_modulation(unsigned lfo) const {
    return lfos_slow_.last_value()[lfo];
}

float Chorus::current_fast_modulation(unsigned lfo) const {
    return lfos_fast_.last_value()[lfo];
}

void Chorus::update_clock_freq() {
    float delay = delay_;
    unsigned nstages = nstages_;

    float clock_hz = BBD_Clock::hz_rate_for_delay(delay, nstages);
    clock_freq_ = clock_hz;
    // Depth normalization (item 5): the delay excursion of the clock modulation
    // is E = 2·D²·Δf/nstages (D = design delay), so the raw mod_depth (∝ nstages)
    // makes E grow with D² — measured ±0.12 ms @512 stages up to ±15.5 ms @8192.
    // The normalizer divides by D² against the reference D² (32.44 ms — the
    // default detent's design delay), so peak excursion is a constant
    // 0.526 ms·depth at EVERY Stages detent and the default lands bit-near
    // today's sound (norm ≈ 1.000 at the default). Recomputed whenever the
    // delay or stage count changes (delay()/nstages() both call this).
    depth_norm_ = kDepthNormRefS2 / (delay * delay);
}

}  // namespace bbdchorus
