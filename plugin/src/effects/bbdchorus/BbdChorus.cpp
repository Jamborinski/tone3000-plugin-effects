// BbdChorus wrapper around the ported jpcima ensemble-chorus engine.
// setParams() (message thread) pushes the normalised params into the engine;
// process() (audio thread) only ticks — no allocation, no locks. The house
// contract is wet-only: the buffer is replaced by the chorus return and the
// block Mix blends the dry copy; bbdChorusMix is a sqrt-law wet gain
// (0.5 -> 0.707, the jpcima M_SQRT1_2 default).
#include "effects/bbdchorus/BbdChorus.h"

#include "effects/bbdchorus/chorus.h"

#include <cmath>

namespace {
constexpr unsigned kBufSize = 4096;  // engine scratch buffer; process() chunks to it
}  // namespace

void BbdChorus::prepare(double sampleRate) {
    sampleRate_ = sampleRate;
    if (sampleRate_ <= 0.0) {
        prepared_ = false;
        engine_.reset();
        return;
    }
    engine_ = std::make_unique<bbdchorus::Chorus>();
    engine_->setup((float)sampleRate_, kBufSize);
    // 3 delay lines, jpcima default phases 0/1/3/2/3, all lines routed L|R
    // (the plugin default routing).
    const float phases[3] = {0.0f, 1.0f / 3.0f, 2.0f / 3.0f};
    const unsigned nums[3] = {0, 1, 2};
    engine_->delays(phases, nums, 3);
    for (unsigned i = 0; i < 6; ++i)
        engine_->modulation_depth(i, 0.5f);  // jpcima ECP per-line depth default
    prepared_ = true;
    applyParams();
}

void BbdChorus::reset() {
    if (engine_)
        engine_->reset();
}

void BbdChorus::setParams(const Params& p) {
    params_ = p;
    if (prepared_ && engine_)
        applyParams();
}

void BbdChorus::setLane(int lane) {
    lane_ = lane;
}

void BbdChorus::applyParams() {
    if (!engine_)
        return;
    engine_->delay((float)juce::jlimit(0.0, 1.0, params_.delay));
    engine_->nstages(stagesFromParam(params_.stages));
    engine_->regen((float)(juce::jlimit(0.0, 1.0, params_.regen) * 0.5));
    const unsigned w = stagesFromParam(params_.wave);  // 5 detents, same mapping
    engine_->slow_wave(w);
    engine_->fast_wave(w);
    engine_->slow_rate((float)juce::jlimit(0.0, 1.0, params_.slowRate));
    engine_->fast_rate((float)juce::jlimit(0.0, 1.0, params_.fastRate));
    engine_->mod_range((float)juce::jlimit(0.0, 1.0, params_.depth));
    engine_->slow_rand((float)juce::jlimit(0.0, 1.0, params_.detune));
    engine_->fast_rand((float)juce::jlimit(0.0, 1.0, params_.detune));
    const double aa = 5000.0 + juce::jlimit(0.0, 1.0, params_.aa) * 17000.0;
    engine_->aa_cutoff((float)aa);
    const double lpf = 500.0 + juce::jlimit(0.0, 1.0, params_.lpfFreq) * 19500.0;
    engine_->lpf((float)lpf, (float)juce::jlimit(0.0, 1.0, params_.lpfQ));
}

unsigned BbdChorus::stagesFromParam(double v) {
    v = juce::jlimit(0.0, 1.0, v);
    return 512u << (int)juce::jlimit(0, 4, (int)std::lround(v * 4.0));
}

void BbdChorus::process(juce::AudioBuffer<float>& buffer) {
    if (!prepared_ || !engine_ || buffer.getNumSamples() == 0)
        return;

    const int numCh = (buffer.getNumChannels() > 2) ? 2 : 1;
    const int n = buffer.getNumSamples();

    float* inouts[2] = {buffer.getWritePointer(0), buffer.getWritePointer(1)};
    if (numCh == 1)
        inouts[1] = inouts[0];  // mono: both channel pointers on the same data
    const bbdchorus::ec_channel_layout ecc =
        (numCh == 2) ? bbdchorus::ECC_STEREO : bbdchorus::ECC_MONO;
    const unsigned routing[6] = {3, 3, 3, 3, 3, 3};  // L|R for every line

    // The engine's scratch buffers are kBufSize-sized; chunk like jpcima's
    // core.cc does for longer frames.
    int index = 0;
    while (index < n) {
        const int curr = std::min(n - index, (int)kBufSize);
        engine_->process(inouts, (unsigned)curr, ecc, routing);
        index += curr;
    }

    const float wet = (float)std::sqrt(juce::jlimit(0.0, 1.0, params_.mix));
    if (wet != 1.0f) {
        for (int c = 0; c < numCh; ++c) {
            float* d = buffer.getWritePointer(c);
            for (int i = 0; i < n; ++i)
                d[i] *= wet;
        }
    }
}
