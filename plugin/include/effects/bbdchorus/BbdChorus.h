// BbdChorus: the BBD Chorus effect block — a 3-line port of the
// jpcima/ensemble-chorus DAFX-2010 bucket-brigade chorus model
// (plugin/src/effects/bbdchorus). House effect interface: wet-only
// process(), setParams() precomputes on the message thread, process()
// allocates nothing.
#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <memory>

#include "chorus.h"  // full bbdchorus::Chorus definition. The std::unique_ptr<Chorus>
// deleter instantiates ~unique_ptr() -> default_delete::operator() which does
// sizeof(Chorus), so every TU that includes this header (via ChainBlock.h) needs
// the COMPLETE type, not just a forward declaration. A forward declaration alone
// is what broke the mingw cross-compile (NodeView.cpp / the many ChainBlock.h
// consumers): Linux happened to pull chorus.h in transitively, mingw did not.

class BbdChorus {
public:
    struct Params {
        double mix = 0.5;          // 0..1 -> wet gain sqrt(mix) (0.5 -> 0.707); the dry copy is the block Mix
        double delay = 0.25;       // 0..1 -> 4..100 ms linear
        double regen = 0.04;       // 0..1 -> BBD line regen 0..0.5
        double stages = 0.25;      // 0..1 -> 5 detents 512/1024/2048/4096/8192
        double wave = 0.0;         // 0..1 -> 5 detents Sine/Square/Saw/Ramp/Triangle
        double slowRate = (0.35 - 0.01) / 1.99;  // 0..1 -> 0.01..2 Hz
        double fastRate = 0.25;    // 0..1 -> 2..10 Hz (0.25 = 4 Hz)
        double depth = 0.5;        // 0..1 -> clock-mod depth range scale
        double detune = 0.0;       // 0..1 -> per-LFO random detune up to 100x r
        double aa = (15000.0 - 5000.0) / 17000.0;  // 0..1 -> AA cutoff 5k..22 kHz
        double lpfFreq = (8000.0 - 500.0) / 19500.0;  // 0..1 -> output LPF 500..20000 Hz
        double lpfQ = (0.7 - 0.05) / 0.95;           // 0..1 -> LPF Q 0.05..1.0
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
};
