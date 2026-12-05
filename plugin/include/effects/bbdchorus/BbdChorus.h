// DSP derived from jpcima/ensemble-chorus (BSL-1.0).

#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <memory>

#include "chorus.h"  // full bbdchorus::Chorus definition (complete type needed by
// std::unique_ptr<Chorus> deleter -> sizeof(Chorus) in every consumer TU).

class BbdChorus {
public:
    struct Params {
        double mix = 0.5;          // 0..1 -> wet gain sqrt(mix) (0.5 -> 0.707); the dry copy is the block Mix
        double delay = 0.25;       // 0..1 -> design delay nstages/(2·clock), clock clamped by the knob range; the ACTUAL line delay is one full lap ≈ 2× the design value (upstream jpcima convention — see ChainBlock.h bbdChorusDelay for the per-detent table)
        double regen = 0.04;       // 0..1 -> BBD line regen 0..0.5
        double stages = 0.25;      // 0..1 -> 5 detents 512/1024/2048/4096/8192
        double wave = 0.0;         // 0..1 -> 5 detents Sine/Square/Saw/Ramp/Triangle
        double slowRate = (0.35 - 0.01) / 1.99;  // 0..1 -> 0.01..2 Hz
        double fastRate = 0.25;    // 0..1 -> 2..10 Hz (0.25 = 4 Hz)
        double depth = 0.5;        // 0..1 -> clock-mod depth range scale
        double detune = 0.0;       // 0..1 -> per-LFO ensemble detune ±2%·r (redrawn 50-200 ms, slewed; 0 = bit-identical to no detune)
        double aa = (15000.0 - 5000.0) / 17000.0;  // 0..1 -> AA cutoff 5k..22 kHz
        double lpfFreq = (8000.0 - 500.0) / 19500.0;  // 0..1 -> output LPF 500..20000 Hz
        double lpfQ = (0.7 - 0.05) / 0.95;           // 0..1 -> LPF Q 0.05..1.0
        double width = 0.5;          // 0..1 -> M/S side gain on the WET (0=mono, 0.5=stock/unity, 1=extended) — the JuneChorus width curve
        double clarity = 0.0;        // 0..1 -> BBD grain amount (1 - clarity) + wet LPF 24 kHz->6 kHz (exponential; the one documented Clarity law, see BbdChorus.cpp applyParams): 0=full lo-fi grain, 1=clean smoothed line
        double clean = 1.0;          // 0/1 toggle (default ON) -> gain-stage down into the grain stage + make up after + shaper/noise off (Clarity is NOT overridden — it stays live under Clean)
    };

    void prepare(double sampleRate);
    void reset();
    void setParams(const Params& p);
    void setLane(int lane);
    void process(juce::AudioBuffer<float>& buffer);
    int latencySamples() const { return 0; }
    const Params& params() const { return params_; }

private:
    void applyParams();
    static unsigned stagesFromParam(double v);

    Params params_;
    double sampleRate_ = 0.0;
    int lane_ = 0;
    bool prepared_ = false;
    std::unique_ptr<bbdchorus::Chorus> engine_;
    // Clarity low-pass (4th order: two cascaded 2nd-order sections) on the wet.
    // Complements the engine's grain scaling: at high Clarity the S&H is
    // interpolated AND the high-frequency shimmer is low-passed, giving a
    // pronounced, audible "clean" at any delay. THE documented Clarity law
    // (single source of truth, mirrored in BbdChorus.cpp and ChainBlock.h):
    // cutoff = 24 kHz * (6 kHz / 24 kHz)^clarity — exponential 24 kHz (clarity 0)
    // -> 6 kHz (clarity 1). The knob is always live, including under Clean.
    // PER-CHANNEL instances: a shared IIRFilter would leak channel 0's
    // delay-line state into channel 1 (cross-talk) and destroy the L-R
    // relationship the Width M/S side-gain needs.
    juce::IIRFilter clarityLpf_[2][2];
};
