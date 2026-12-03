//          Copyright Jean Pierre Cimalando 2018.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE or copy at
//          http://www.boost.org/LICENSE_1_0.txt)
//
// Ported from jpcima/ensemble-chorus @ 59baeb86b (sources/core/lfos.cc):
// pimpl dropped.
#include "effects/bbdchorus/lfos.h"
#include "effects/bbdchorus/dsp.h"

#include <cmath>
#include <cstring>

namespace bbdchorus {

static constexpr unsigned lfos_sintablen = 512;
static float lfos_sintable[lfos_sintablen + 1];
static float* lfos_sintabptr = nullptr;

LFOs::LFOs() {
    if (!lfos_sintabptr) {
        for (unsigned i = 0; i < lfos_sintablen + 1; ++i)
            lfos_sintable[i] = 0.5f * (1 + std::sin(2 * M_PI * i / lfos_sintablen));
        lfos_sintabptr = lfos_sintable;
    }
}

LFOs::~LFOs() = default;

bool LFOs::setup(float samplerate, unsigned bufsize, unsigned max_lfos) {
    fs_ = samplerate;
    phaseoff_.reset(new float[max_lfos]());
    tmpbuf_.reset(new float[bufsize]);
    last_value_.reset(new float[max_lfos]());
    max_lfos_ = max_lfos;
    return true;
}

LFOs::Shape LFOs::shape() const noexcept {
    return shape_;
}

void LFOs::shape(Shape s) noexcept {
    shape_ = s;
}

float LFOs::random() const noexcept {
    return rndamt_;
}

void LFOs::random(float r) noexcept {
    rndamt_ = r;
}

const float* LFOs::last_value() const noexcept {
    return last_value_.get();
}

unsigned LFOs::phases(float* p) const noexcept {
    unsigned n = nlfos_;

    const float* phaseoffs = phaseoff_.get();
    for (unsigned i = 0; i < n; ++i)
        p[i] = phaseoffs[i];

    return n;
}

void LFOs::phases(const float* p, unsigned n) noexcept {
    n = (n < max_lfos_) ? n : max_lfos_;
    nlfos_ = n;

    float* phaseoffs = phaseoff_.get();
    for (unsigned i = 0; i < n; ++i)
        phaseoffs[i] = p[i];
}

void LFOs::perform(float f_hz, float* outs[], unsigned n) noexcept {
    float* tmpbuf = tmpbuf_.get();
    for (unsigned i = 0; i < n; ++i)
        tmpbuf[i] = f_hz;

    perform(tmpbuf, outs, n);
}

void LFOs::perform(const float* f_hz, float* outs[], unsigned n) noexcept {
    if (n <= 0)
        return;

    const float fs = fs_;
    const float ts = 1 / fs;

    const unsigned nlfos = nlfos_;
    const float phase0 = phase_;
    const Shape shape = shape_;
    const float rndamt = rndamt_;
    uint32_t rndseed = rndseed_;
    const float* phaseoffs = phaseoff_.get();
    float* last = last_value_.get();

    if (rndamt != 0) {
        float* tmpbuf = tmpbuf_.get();
        for (unsigned i = 0; i < n; ++i) {
            float f = f_hz[i];
            f *= 1 + rndamt * ((int32_t)dsp::fastrandom(&rndseed) * (1.0f / INT32_MAX));
            tmpbuf[i] = f;
        }
        f_hz = tmpbuf;
    }

    float phase = 0;
    for (unsigned ilfo = 0; ilfo < nlfos; ++ilfo) {
        float* out = outs[ilfo];
        const float phaseoff = phaseoffs[ilfo];
        phase = phase0;

        switch (shape) {
        case Shape::Sine:
            for (unsigned i = 0; i < n; ++i) {
                float f = f_hz[i];
                float p = wrap_phase(phase + phaseoff);
                const float* tab = lfos_sintabptr;
                float index = p * lfos_sintablen;
                unsigned i0 = (unsigned)index;
                float delta = index - i0;
                out[i] = tab[i0] * (1 - delta) + tab[i0 + 1] * delta;
                phase += f * ts;
            }
            break;

        case Shape::Square:
            for (unsigned i = 0; i < n; ++i) {
                float f = f_hz[i];
                float p = wrap_phase(phase + phaseoff);
                out[i] = (p < 0.5f) ? 0 : 1;
                phase += f * ts;
            }
            break;

        case Shape::Saw:
            for (unsigned i = 0; i < n; ++i) {
                float f = f_hz[i];
                float p = wrap_phase(phase + phaseoff);
                out[i] = 1 - p;
                phase += f * ts;
            }
            break;

        case Shape::Ramp:
            for (unsigned i = 0; i < n; ++i) {
                float f = f_hz[i];
                float p = wrap_phase(phase + phaseoff);
                out[i] = p;
                phase += f * ts;
            }
            break;

        case Shape::Triangle:
            for (unsigned i = 0; i < n; ++i) {
                float f = f_hz[i];
                float p = wrap_phase(phase + phaseoff);
                float ramp = 2 * p;
                out[i] = (p < 0.5f) ? ramp : (2 - ramp);
                phase += f * ts;
            }
            break;
        }

        last[ilfo] = out[n - 1];
    }

    phase_ = wrap_phase(phase);
    rndseed_ = rndseed;
}

void LFOs::reset() noexcept {
    phase_ = 0;
    std::fill(last_value_.get(), last_value_.get() + max_lfos_, 0.0f);
}

float LFOs::wrap_phase(float p) {
    p -= (int)p;
    return (p < 0) ? (p + 1) : p;
}

}  // namespace bbdchorus
