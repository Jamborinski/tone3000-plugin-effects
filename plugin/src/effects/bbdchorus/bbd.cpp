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

// Implementation notes
//     filter computations for any sample rate
//     5th order Legendre as anti-aliasing filter
//     bilinear transform instead of MATLAB's invfreqz
//
// Ported from jpcima/ensemble-chorus @ 59baeb86b (sources/core/bbd.cc):
// pimpl dropped; DspFilters Butterworth replaced with juce::dsp::IIRFilter.
#include "effects/bbdchorus/bbd.h"

#include <string.h>

namespace bbdchorus {

BBD_Line::BBD_Line() = default;
BBD_Line::~BBD_Line() = default;

void BBD_Line::setup_aa() {
    // 5th-order Butterworth low-pass: the analog prototype
    //   s^5 + 3.2361 w s^4 + 4.2361 w^2 s^3 + 4.2361 w^3 s^2 + 3.2361 w^4 s + w^5
    // (cutoff w = 2*pi*aa_freq/samplerate), bilinear-transformed — the same
    // transfer function DspFilters::Butterworth<5> built.
    const double w = 2.0 * M_PI * aa_freq_ / samplerate_;
    dsp::coef_t<double> analog;
    analog.b = {1};
    analog.a = {1, 3.2360679775 * w, 4.2360679775 * w * w, 4.2360679775 * w * w * w,
                3.2360679775 * w * w * w * w, w * w * w * w * w};
    aaflt_ = dsp::iir_t<double>(dsp::bilinear<double>(analog, samplerate_));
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

    const float regen = regen_;
    float prevcompout = prevcompout_;
    float prevbbdout = prevbbdout_;
    float bbdout = bbdout_;
    float previnval = previnval_;
    uint32_t rndseed = rndseed_;

    dsp::iir_t<double>& aa_filter = aaflt_;

    for (unsigned i = 0; i < n; ++i) {
        float clkin = clock[i];
        // Compress
        float bbdin = (0.5f * inout[i] + prevbbdout) /
                      ((float)compflt.tick(std::fabs(prevcompout)) + 1e-5f);
        // Remember compressor output
        prevcompout = bbdin;
        // Anti-aliasing filter
        bbdin = (float)aa_filter.tick(bbdin);
        // Sampled input/output
        if (clkin > 0) {
            // Tick in linearly interpolated value, get out value
            float delayin = clkin * bbdin + (1 - clkin) * previnval;
            bbdout = stages[istage];
            stages[istage++] = delayin;
            istage = (istage != nstages) ? istage : 0;
        }

        // Waveshaping nonlinearity
        {
            float x = bbdout;
            constexpr float poly[] = {0.0, 1.0, -1.0 / 166, -1.0 / 32};
            constexpr float deriv[3] = {poly[1], 2 * poly[2], 3 * poly[3]};
            if (x < -1) {
                const float a = dsp::polyval(deriv, -1.0f, 3);
                bbdout = a * (x + 1) + dsp::polyval(poly, -1.0f, 4);
            } else if (x > 1) {
                const float a = dsp::polyval(deriv, 1.0f, 3);
                bbdout = a * (x - 1) + dsp::polyval(poly, 1.0f, 4);
            } else
                bbdout = dsp::polyval(poly, x, 4);
        }

        // Add in -60 dB noise
        bbdout += 2e-3f * (dsp::white<float>(&rndseed) - 0.5f);

        // Reconstruction filters
        float recout = r1flt.tick(bbdout);
        recout = r2flt.tick(recout);
        // Expand
        recout *= (float)expdflt.tick(std::fabs(recout));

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

void BBD_Line::aa_reset() {
    aaflt_.reset();
}

void BBD_Line::reset() {
    aaflt_.reset();
    r1flt_.reset();
    r2flt_.reset();
    compflt_.reset();
    expdflt_.reset();
    istage_ = 0;
    prevcompout_ = 1;
    bbdout_ = 0;
    prevbbdout_ = 0;
    previnval_ = 0;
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
