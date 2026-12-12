// DSP derived from jpcima/ensemble-chorus (BSL-1.0).

#include "effects/bbdchorus/BbdChorus.h"

#include "effects/bbdchorus/chorus.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr unsigned kBufSize = 4096;  // engine scratch buffer; process() chunks to it
// Wet makeup gain — a deliberate product-level deviation from the jpcima
// reference: the wet return is trimmed so the chorus sits at an audible level
// against the block Mix's dry share at the default mix (the reference return
// runs low after the line's expander stage).
constexpr float kWetMakeup = 0.5f;
// Clean toggle (internal, the In/Out knobs are untouched): 12 dB down into the
// grain stage (the S&H + shaper + compressor + expander are level-dependent, so
// a quieter signal = less grit) + 8 dB make-up after, so the output is only ~4
// dB lower than without the toggle (the level is mostly preserved). This is the
// one grit control that actually works — a full 12 dB make-up re-tunes the
// compressor/expander and adds the grit back, so the make-up is deliberately 8
// dB (not 12) to keep the net reduction audible.
constexpr float kCleanPreGain = 0.25f;   // 10^(-12/20)
constexpr float kCleanMakeup = 2.512f;   // 10^(8/20) — the sweet spot (14 dB over-amplifies the harmonics back up)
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
    // Regen is capped at engine value 0.2 (stabilization deviation from the
    // jpcima reference mapping): the feedback line runs away once regen is
    // high enough — a 2 s 0.5-amp 440 Hz tone peaks at ~3.5 with regen 0.35
    // and ~9.8 (pre-makeup) at 0.5, while 0.2 stays at ~0.38. The cap keeps
    // the max-regen knob audible without letting the line grow into clipping.
    engine_->regen((float)(juce::jlimit(0.0, 1.0, params_.regen) * 0.2));
    // LFO wave: 5 detents (Sine..Triangle); the engine takes the raw 0..4
    // index (jpcima core.cc passes the detent straight to slow_wave/fast_wave).
    const unsigned w = juce::jlimit(0, 4, (int)std::lround(params_.wave * 4.0));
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
    // Clarity + the Clean toggle both reduce the BBD grain. Clarity is a
    // continuous 0..1 knob (S&H interpolation + noise); the Clean toggle makes
    // the cubic shaper linear (no odd harmonics) AND fully interpolates the S&H
    // read. grain 1 = the full lo-fi BBD, 0 = the clean smoothed line (the BBD
    // character — waveshaper, compressor, delay — stays when only Clarity is up).
    float grain = 1.0f - (float)juce::jlimit(0.0, 1.0, params_.clarity);
    if (params_.clean > 0.5)
        grain = 0.0f;  // the Clean toggle fully interpolates the S&H read (eliminates the static)
    engine_->grain(grain);
    // The Clean toggle blends the cubic shaper toward linear (shaper 0 = no
    // odd-harmonic grit). A gain-stage would re-tune the compressor/expander and
    // add grit back, so the toggle blends the shaper directly instead.
    engine_->shaper(params_.clean > 0.5 ? 0.0f : 1.0f);
    // The Clean toggle also removes the BBD white noise (the faint hiss;
    // base 1e-3 x the quarter-power stage law — see the noise comment in
    // bbd.cpp for the grit-wave before/after floor numbers) independently of
    // the S&H grain scaling.
    engine_->noise(params_.clean > 0.5 ? 0.0f : 1.0f);
    // Clarity low-pass (4th order) on the wet: complements the grain scaling so
    // the knob is audibly effective at any delay. THE documented Clarity law
    // (single source of truth, mirrored in BbdChorus.h and ChainBlock.h):
    // cutoff = 24 kHz * (6 kHz / 24 kHz)^clarity — exponential 24 kHz (clarity
    // 0, >= Nyquist/2: effectively a no-op on the audible band) -> 6 kHz
    // (clarity 1). The knob is ALWAYS live: the Clean toggle does NOT override
    // it (Clean keeps its own grain/shaper/noise/gain levers; overriding Clarity
    // here made the knob bit-inert whenever Clean was on — the default — which
    // failed BbdChorusTest.ClarityRemovesGrain and EveryKnobMovesTheSound).
    // Saved-project identity for clean=1 + clarity<1 is preserved by the
    // one-time state migration in ProcessorState.cpp (clean=1 stamps clarity=1).
    const double cl = juce::jlimit(0.0, 1.0, params_.clarity);
    const double clCut = 24000.0 * std::pow(6000.0 / 24000.0, cl);
    const auto clC = juce::IIRCoefficients::makeLowPass(sampleRate_, clCut);
    for (int c = 0; c < 2; ++c) {
        clarityLpf_[c][0].setCoefficients(clC);
        clarityLpf_[c][1].setCoefficients(clC);
    }
}

unsigned BbdChorus::stagesFromParam(double v) {
    v = juce::jlimit(0.0, 1.0, v);
    return 512u << (int)juce::jlimit(0, 4, (int)std::lround(v * 4.0));
}

void BbdChorus::process(juce::AudioBuffer<float>& buffer) {
    if (!prepared_ || !engine_ || buffer.getNumSamples() == 0)
        return;

    const int numCh = std::min(2, buffer.getNumChannels());
    const int n = buffer.getNumSamples();

    float* inouts[2] = {buffer.getWritePointer(0), buffer.getWritePointer(1)};
    if (numCh == 1)
        inouts[1] = inouts[0];  // mono: both channel pointers on the same data
    const bbdchorus::ec_channel_layout ecc =
        (numCh == 2) ? bbdchorus::ECC_STEREO : bbdchorus::ECC_MONO;
    const bool cleanOn = params_.clean > 0.5;
    if (cleanOn) {
        // 12 dB down into the grain stage: the S&H + shaper + compressor +
        // expander are level-dependent, so a quieter signal = less grit. The
        // 8 dB make-up is applied after the engine (see the wet makeup below),
        // so the net is ~4 dB lower (the level is mostly preserved).
        for (int c = 0; c < numCh; ++c) {
            float* d = buffer.getWritePointer(c);
            for (int i = 0; i < n; ++i)
                d[i] *= kCleanPreGain;
        }
    }
    // Line routing matches the engine's stereo input pattern {L, L|R, R, L,
    // L|R, R} so the three lines feed L, both, and R respectively (L and R come
    // out different, not mono-aliased); each L|R line carries the 0.7071 gain.
    const unsigned routing[6] = {1, 3, 2, 1, 3, 2};

    // The engine's scratch buffers are kBufSize-sized; chunk like jpcima's
    // core.cc does for longer frames.
    int index = 0;
    while (index < n) {
        const int curr = std::min(n - index, (int)kBufSize);
        engine_->process(inouts, (unsigned)curr, ecc, routing);
        index += curr;
    }

    // Wet makeup gain (see kWetMakeup) + the clarity low-pass (per-channel
    // filter instances -- a shared instance would cross-contaminate L/R state).
    for (int c = 0; c < numCh; ++c) {
        float* d = buffer.getWritePointer(c);
        const float mk = kWetMakeup * (cleanOn ? kCleanMakeup : 1.0f);
        for (int i = 0; i < n; ++i)
            d[i] *= mk;
        clarityLpf_[c][0].processSamples(d, n);
        clarityLpf_[c][1].processSamples(d, n);
    }

    // Width: the M/S side-gain on the WET (the M/S law itself — JuneChorus
    // cited it while its width was inert under the mono-lane law; JuneChorus
    // now applies the same law to its 2ch wet;
    // g = 2.0*width: 0 = mono collapse, 0.5 = unity side (bit-identical to
    // the pre-width path), 1 = extended). The DRY is untouched (the block
    // Mix blends this wet against the dry copy). Mono lane: no side to scale.
    if (numCh == 2) {
        const float g = 2.0f * (float)juce::jlimit(0.0, 1.0, params_.width);
        float* L = buffer.getWritePointer(0);
        float* R = buffer.getWritePointer(1);
        for (int i = 0; i < n; ++i) {
            const float M = 0.5f * (L[i] + R[i]);
            const float S = 0.5f * (L[i] - R[i]);
            L[i] = M + g * S;
            R[i] = M - g * S;
        }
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
