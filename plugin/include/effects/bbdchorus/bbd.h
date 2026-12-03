/* Digital model of a bucket brigade delay (BBD)
 *
 * Puredata adaptation of software located at
 *     http://colinraffel.com/software/bbdmodeling/echo.cpp
 *
 * References
 *     Raffel, C., & Smith, J. (2010, September).
 *     Practical modeling of bucket-brigade device circuits.
 *
 * Copyright (C) 2017-2018 Jean-Pierre Cimalando.
 * Copyright (C) 2010 Colin Raffel.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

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
    dsp::iir_t<double> aaflt_;
    dsp::iir_t<double> r1flt_;
    dsp::iir_t<double> r2flt_;
    dsp::iir_t<double> compflt_;
    dsp::iir_t<double> expdflt_;
    float regen_ = 0.02f;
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
