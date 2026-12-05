// DSP derived from jpcima/ensemble-chorus (BSL-1.0).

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

    // Ensemble detune (improvement-wave item 6): `random(r)` sets the detune
    // amount 0..1; perform() then applies a per-LFO frequency offset drawn in
    // +-2%·r, redrawn every 50-200 ms and slewed (~20 ms one-pole). The former
    // mapping (r scaled x100 into a PER-SAMPLE random frequency jitter) was
    // phase noise, not detune: +7.7 dB mid-band splatter at knob=1 and fine
    // detune unreachable. rndamt == 0 skips every detune path — bit-identical
    // to the pre-remap engine at knob 0.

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
    unsigned bufsize_ = 0;
    // Per-LFO ensemble-detune state (item 6): current/slewed offset, redraw
    // target, sample countdown, and the per-LFO detuned-frequency rows that
    // perform() fills and the shape loops read.
    std::unique_ptr<float[]> detuneCur_;
    std::unique_ptr<float[]> detuneTgt_;
    std::unique_ptr<uint32_t[]> detuneCnt_;
    std::unique_ptr<float[]> detuneBuf_;
    std::unique_ptr<float[]> phaseoff_;
    std::unique_ptr<float[]> tmpbuf_;
    std::unique_ptr<float[]> last_value_;
    static float wrap_phase(float p);
};

}  // namespace bbdchorus
