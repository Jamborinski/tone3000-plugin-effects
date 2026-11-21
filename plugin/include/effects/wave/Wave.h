// Wave — test-tone generator.
//
// A source block: replaces the buffer content with a fixed-frequency tone
// (440 Hz) of a selectable shape. Not a processor-of-input: the dry copy
// made by the block's In/Out/Mix machinery is the incoming signal, and at
// full mix the output is purity of the generated wave, which is the point
// (a reference tone for testing).
//
// Two modes: constant (a continuous tone, the legacy behaviour) and BURST
// (the new default) — the tone is gated into periodic hits, like a strummed
// note, which is a far better testbed for guitar-like effects (a reverb tail
// is audible against the silence between bursts; a constant tone drowns it).
// Burst Rate = how often a hit fires; Burst Length = how long each hit
// lasts. The gate is smoothed (a few ms attack/release) so the hits are
// click-free.
//
// Zero-latency (running phase, no look-ahead), zero-allocation after
// prepare(), no state beyond the phase + the shape crossfade + the burst
// gate. Shape switches click-free via an 8 ms smoothstep crossfade between
// the old and new shape (same mechanism as the tremolo's LFO) — no clicks
// when the shape knob is turned at any rate.
//
// The five shapes are the shared test-tone set (index 0..4):
//   0 sine, 1 triangle, 2 saw (up-ramp), 3 saw (down-ramp), 4 square.
// Square/saw carry hard edges at the full-scale level; the crossfade is
// what keeps the transitions silent, not a slew on the waveform itself
// (a slew would round the very edges the user selected).

#pragma once

#include <algorithm>
#include <cmath>

#include "juce_audio_processors/juce_audio_processors.h"


class Wave {
public:
    // Bounds + the fixed tone frequency. Shared with the UI scales.
    static constexpr double kMinLevel = 0.0;
    static constexpr double kMaxLevel = 1.0;
    static constexpr double kFreqHz = 440.0;
    static constexpr int kMinShape = 0;
    static constexpr int kMaxShape = 4;
    static constexpr int kNumShapes = 5;
    // Modes: 0 = constant (a continuous tone), 1 = burst (periodic hits, the
    // new default — a better guitar-like testbed).
    static constexpr int kMinMode = 0;
    static constexpr int kMaxMode = 1;
    static constexpr int kNumModes = 2;
    // Burst Rate: how often a hit fires (Hz). 0.5..10.
    static constexpr double kMinBurstRate = 0.5;
    static constexpr double kMaxBurstRate = 10.0;
    // Burst Length: how long each hit lasts (ms). 50..1000.
    static constexpr double kMinBurstMs = 50.0;
    static constexpr double kMaxBurstMs = 1000.0;

    struct Params {
        double level = 0.25;   // 0..1 output level (-12 dBFS; 0.5 read as "really loud")
        int shape = 0;         // kMinShape..kMaxShape (0 = sine)
        int mode = 1;          // kMinMode..kMaxMode (1 = burst, the new default)
        double burstRate = 2.0;   // kMinBurstRate..kMaxBurstRate (Hz)
        double burstMs = 200.0;   // kMinBurstMs..kMaxBurstMs (ms)
    };

    void prepare(double sampleRate) {
        if (sampleRate <= 0.0)
            return;
        rate_ = static_cast<float>(sampleRate);
        // Idempotent: prepare() must NOT reset shape_ (the restore funnel
        // runs setParams THEN prepareBlockForChainRate; resetting here
        // would silently drop the restored shape back to sine) or
        // phase_/level_ (a re-prepare would bump the running tone).
        shapeCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.008 * sampleRate)));
        gateCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.005 * sampleRate)));
    }

    void setParams(const Params& p) {
        level_ = static_cast<float>(juce::jlimit(kMinLevel, kMaxLevel, p.level));
        const int s = static_cast<int>(juce::jlimit(kMinShape, kMaxShape, p.shape));
        if (s != shape_) {
            prevShape_ = shape_;
            shape_ = s;
            shapeMix_ = 0.0f;
        }
        mode_ = static_cast<int>(juce::jlimit(kMinMode, kMaxMode, p.mode));
        burstRate_ = static_cast<float>(juce::jlimit(kMinBurstRate, kMaxBurstRate, p.burstRate));
        burstMs_ = static_cast<float>(juce::jlimit(kMinBurstMs, kMaxBurstMs, p.burstMs));
        if (rate_ > 0.0f) {
            burstInc_ = burstRate_ / rate_;
            burstOnSamples_ = burstMs_ * 0.001f * rate_;
        }
    }

    // The five test-tone waveforms on phase [0,1). Shared shape set with
    // the tremolo LFO (our own implementation in both places).
    static float shape(int index, float phase, float twoPi) {
        switch (index) {
        case 1:  // triangle
            return (phase < 0.25f) ? phase * 4.0f
                 : (phase < 0.75f) ? (2.0f - phase * 4.0f)
                                   : (phase * 4.0f - 4.0f);
        case 2:  // saw, up-ramp
            return phase * 2.0f - 1.0f;
        case 3:  // saw, down-ramp
            return 1.0f - 2.0f * phase;
        case 4:  // square
            return (phase < 0.5f) ? -1.0f : 1.0f;
        default: // sine
            return std::sin(twoPi * phase);
        }
    }

    void process(juce::AudioBuffer<float>& buffer) {
        const int n = buffer.getNumSamples();
        const float inc = static_cast<float>(kFreqHz / rate_);
        const float twoPi = static_cast<float>(2.0 * juce::MathConstants<double>::pi);
        const float gain = level_;
        // The burst gate (burst mode): a smoothed 0/1 that opens for burstMs
        // out of every 1/burstRate period. Constant mode = gate 1.
        const float onFrac = burstInc_ > 0.0f
            ? std::min(1.0f, static_cast<float>(burstOnSamples_ * burstInc_))
            : 1.0f;

        for (int i = 0; i < n; ++i) {
            phase_ += inc;
            if (phase_ >= 1.0f)
                phase_ -= 1.0f;

            float w;
            if (shapeMix_ < 1.0f) {
                shapeMix_ += shapeCoef_;
                if (shapeMix_ > 1.0f)
                    shapeMix_ = 1.0f;
                const float m = shapeMix_ * shapeMix_ * (3.0f - 2.0f * shapeMix_);
                w = shape(prevShape_, phase_, twoPi)
                    + (shape(shape_, phase_, twoPi) - shape(prevShape_, phase_, twoPi)) * m;
            } else {
                w = shape(shape_, phase_, twoPi);
            }

            float gate = 1.0f;
            if (mode_ == 1) {
                phaseBurst_ += burstInc_;
                if (phaseBurst_ >= 1.0f)
                    phaseBurst_ -= 1.0f;
                const float rawGate = (phaseBurst_ < onFrac) ? 1.0f : 0.0f;
                gate_ += (rawGate - gate_) * gateCoef_;
                gate = gate_;
            }

            const float s = w * gain * gate;
            for (int c = 0; c < buffer.getNumChannels(); ++c)
                buffer.getWritePointer(c)[i] = s;
        }
    }

private:
    float rate_ = 48000.0f;
    float phase_ = 0.0f;
    float level_ = 0.25f;  // -12 dBFS default (the old 0.5f read as "really loud")
    int shape_ = 0;
    int prevShape_ = 0;
    float shapeMix_ = 1.0f;
    float shapeCoef_ = 0.0f;
    // Burst mode state.
    int mode_ = 1;
    float burstRate_ = 2.0f;
    float burstMs_ = 200.0f;
    float burstInc_ = 0.0f;       // 1-sample phase increment (burstRate_ / rate_)
    float burstOnSamples_ = 0.0f; // the on-time in samples (burstMs_ * rate_)
    float phaseBurst_ = 0.0f;     // the burst phase [0,1) over one period
    float gate_ = 1.0f;           // the smoothed gate (0..1)
    float gateCoef_ = 0.0f;       // the gate smoothing coefficient (~5 ms)
};
