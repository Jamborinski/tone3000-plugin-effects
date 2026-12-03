//          Copyright Jean Pierre Cimalando 2018.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE or copy at
//          http://www.boost.org/LICENSE_1_0.txt)
//
// Ported from jpcima/ensemble-chorus @ 59baeb86b (sources/core/lfos.h):
// pimpl dropped (members are private inline state).
#pragma once

#include <cstdint>
#include <memory>

namespace bbdchorus {

class LFOs {
public:
    enum class Shape {
        Sine, Square, Saw, Ramp, Triangle
    };

    LFOs();
    ~LFOs();

    bool setup(float samplerate, unsigned bufsize, unsigned max_lfos);

    Shape shape() const noexcept;
    void shape(Shape s) noexcept;

    float random() const noexcept;
    void random(float r) noexcept;

    const float* last_value() const noexcept;

    unsigned phases(float* p) const noexcept;
    void phases(const float* p, unsigned n) noexcept;

    void perform(float f_hz, float* outs[], unsigned n) noexcept;
    void perform(const float* f_hz, float* outs[], unsigned n) noexcept;

    void reset() noexcept;

private:
    float fs_ = 0;
    float f_ = 0;
    float phase_ = 0;
    Shape shape_ = Shape::Sine;
    unsigned nlfos_ = 0;
    float rndamt_ = 0;
    uint32_t rndseed_ = 0;
    unsigned max_lfos_ = 0;
    std::unique_ptr<float[]> phaseoff_;
    std::unique_ptr<float[]> tmpbuf_;
    std::unique_ptr<float[]> last_value_;
    static float wrap_phase(float p);
};

}  // namespace bbdchorus
