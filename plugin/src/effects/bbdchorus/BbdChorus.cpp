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
    // 5 ms one-pole rate for the mode transition ramps (the JuneChorus law).
    smoothRate_ = (float)(1.0 - std::exp(-1.0 / (0.005 * sampleRate_)));
    prepared_ = true;
    applyParams();
}

void BbdChorus::reset() {
    if (engine_)
        engine_->reset();
    // The clarity LPF state is part of the render memory: a reset must leave
    // the wrapper bit-identical to a freshly prepared one (the churn-digest
    // law), so its history is re-seeded here too.
    for (int c = 0; c < 2; ++c) {
        clarityLpf_[c][0].reset();
        clarityLpf_[c][1].reset();
    }
    // Re-sync the mode latch + the mode dynamics (the JuneChorus reset law):
    // a cold start never inherits a previous mode's walk/pump phase, and the
    // transition ramps snap to their exact hard-skip endpoints.
    lastMode_ = juce::jlimit(0, kNumModes - 1, params_.mode);
    resetModeDynamics();
    wideAdd_ = 0.0f;
    throbMix_ = 1.0f;
}

void BbdChorus::setParamsFromState(const Params& p) {
    // Pre-sync the latch so a restored mode does NOT fire the live mode-edge
    // dynamics over the saved values (the JuneChorus/BbdDelay precedent).
    lastMode_ = juce::jlimit(0, kNumModes - 1, p.mode);
    setParams(p);
}

void BbdChorus::setParams(const Params& pIn) {
    Params p = pIn;
    p.mode = juce::jlimit(0, kNumModes - 1, p.mode);
    // The mode edge fires AFTER the latch comparison and resets the mode
    // dynamics BEFORE the new mode's params land (the JuneChorus law order).
    const bool modeEdge = (p.mode != lastMode_);
    if (modeEdge)
        resetModeDynamics();
    lastMode_ = p.mode;
    mode_ = p.mode;
    params_ = p;
    if (prepared_ && engine_)
        applyParams();
}

void BbdChorus::resetModeDynamics() {
    throbPhase_ = 0.0f;
    if (engine_)
        engine_->reset_warped_walk();
    // The transition ramps (wideAdd_/throbMix_) are NOT cleared here: they
    // are transition smoothers, not mode dynamics -- they glide (the
    // click-free law) and reset() (cold start) snaps them to endpoints.
}

void BbdChorus::setLane(int lane) {
    lane_ = lane;
}

void BbdChorus::applyParams() {
    if (!engine_)
        return;
    // --- Mode-internal floors (the zero-seed law): whole-term selects on
    // LOCAL copies -- params_ keeps the user's values verbatim (no knob is
    // ever moved by a mode change) and every knob stays an overlay. The ONE
    // approved exception: the Damped/Chip grain override forces the engine-side
    // grain lever in-mode (the Clarity knob keeps its wet-LPF law).
    double depthEff = juce::jlimit(0.0, 1.0, params_.depth);
    double regenEff = juce::jlimit(0.0, 1.0, params_.regen);
    double lpfEff = juce::jlimit(0.0, 1.0, params_.lpfFreq);
    const bool cleanOn = params_.clean > 0.5;
    // Clarity + the Clean toggle both reduce the BBD grain. Clarity is a
    // continuous 0..1 knob (S&H interpolation + noise); the Clean toggle makes
    // the cubic shaper linear (no odd harmonics) AND fully interpolates the S&H
    // read. grain 1 = the full lo-fi BBD, 0 = the clean smoothed line (the BBD
    // character -- waveshaper, compressor, delay -- stays when only Clarity is up).
    float grainEff = 1.0f - (float)juce::jlimit(0.0, 1.0, params_.clarity);
    if (cleanOn)
        grainEff = 0.0f;  // the Clean toggle fully interpolates the S&H read (eliminates the static)
    float noiseEff = cleanOn ? 0.0f : 1.0f;
    switch (static_cast<Mode>(mode_)) {
    case kEnsemble:
        depthEff = std::max(depthEff, (double)kEnsembleDepthFloor);
        break;
    case kWarped:
        depthEff = std::max(depthEff, (double)kWarpedDepthFloor);
        break;
    case kWarm:
        regenEff = std::max(regenEff, (double)kWarmRegenFloor);
        break;
    case kDamped:
        grainEff = std::max(grainEff, kDampedGrainFloor);  // forced grain override
        noiseEff = std::max(noiseEff, kDampedNoiseFloor);  // aged synth-noise bed
        break;
    case kChip:
        grainEff = kChipGrainFloor;  // full hold, no interpolation
        noiseEff = std::max(noiseEff, kChipNoiseFloor);  // charge-transfer bed
        break;
    default:
        break;
    }
    engine_->delay((float)juce::jlimit(0.0, 1.0, params_.delay));
    engine_->nstages(stagesFromParam(params_.stages));
    // Regen is capped at engine value 0.2 (stabilization deviation from the
    // jpcima reference mapping): the feedback line runs away once regen is
    // high enough -- a 2 s 0.5-amp 440 Hz tone peaks at ~3.5 with regen 0.35
    // and ~9.8 (pre-makeup) at 0.5, while 0.2 stays at ~0.38. The cap keeps
    // the max-regen knob audible without letting the line grow into clipping.
    engine_->regen((float)(regenEff * 0.2));
    // LFO wave: 5 detents (Sine..Triangle); the engine takes the raw 0..4
    // index (jpcima core.cc passes the detent straight to slow_wave/fast_wave).
    const unsigned w = juce::jlimit(0, 4, (int)std::lround(params_.wave * 4.0));
    engine_->slow_wave(w);
    engine_->fast_wave(w);
    engine_->slow_rate((float)juce::jlimit(0.0, 1.0, params_.slowRate));
    engine_->fast_rate((float)juce::jlimit(0.0, 1.0, params_.fastRate));
    engine_->mod_range((float)depthEff);
    engine_->slow_rand((float)juce::jlimit(0.0, 1.0, params_.detune));
    engine_->fast_rand((float)juce::jlimit(0.0, 1.0, params_.detune));
    const double aa = 5000.0 + juce::jlimit(0.0, 1.0, params_.aa) * 17000.0;
    engine_->aa_cutoff((float)aa);
    const double lpf = 500.0 + lpfEff * 19500.0;
    engine_->lpf((float)lpf, (float)juce::jlimit(0.05, 1.0, params_.lpfQ));
    engine_->grain(grainEff);
    // The Clean toggle blends the cubic shaper toward linear (shaper 0 = no
    // odd-harmonic grit). A gain-stage would re-tune the compressor/expander and
    // add grit back, so the toggle blends the shaper directly instead.
    engine_->shaper(cleanOn ? 0.0f : 1.0f);
    // The Clean toggle also removes the BBD white noise (the faint hiss;
    // base 1e-3 x the quarter-power stage law -- see the noise comment in
    // bbd.cpp for the grit-wave before/after floor numbers) independently of
    // the S&H grain scaling.
    engine_->noise(noiseEff);
    // --- Mode-gated engine hooks (all OFF/identity outside their modes --
    // M0 never reads them and the pre-wave render is bit-identical).
    // Ensemble: the per-line STATIC clock-RATE spread (fractions of clock_freq
    // -- the lines beat from the very first sample; the rate spread IS
    // Ensemble's beating character, the burst-domain static-character law).
    // Doubler: NO rate spread -- a STATIC read-position offset per line
    // (line_read_offset) instead, so the double-track spacing never drifts
    // (the spec-compliance fix: a clock-rate spread is motion, not static).
    // Doubler also carries the per-line output-gain imbalance (the double-track
    // body); its rate knobs are NEVER floored (the sub-25 ms short-delay law:
    // doubler character is static).
    const bool isEnsemble = (mode_ == kEnsemble);
    const bool isDoubler = (mode_ == kDoubler);
    engine_->static_clock_frac(0, isEnsemble ? kEnsembleFrac0 : 0.0f);
    engine_->static_clock_frac(1, isEnsemble ? kEnsembleFrac1 : 0.0f);
    engine_->static_clock_frac(2, isEnsemble ? kEnsembleFrac2 : 0.0f);
    engine_->line_read_offset(0, isDoubler ? kDoublerReadOff0 : 0u);
    engine_->line_read_offset(1, isDoubler ? kDoublerReadOff1 : 0u);
    engine_->line_read_offset(2, isDoubler ? kDoublerReadOff2 : 0u);
    engine_->line_gain(0, 1.0f);
    engine_->line_gain(1, isDoubler ? kDoublerLineGain1 : 1.0f);
    engine_->line_gain(2, isDoubler ? kDoublerLineGain2 : 1.0f);
    // Engine-side level makeup for the two quiet modes (the quiet-mode
    // normalization law -- never a positive trim); EXACTLY 1.0f elsewhere.
    modeMakeup_ = isEnsemble ? kEnsembleMakeup : (isDoubler ? kDoublerMakeup : 1.0f);
    // Warped: the deterministic golden-ratio beat walk on the clock (the
    // JuneChorus Warped law -- no PRNG). The walk rate rides the user's
    // slow-LFO Hz with a 4 Hz floor (the BBD line is 23-200 ms design, so the
    // short-delay vibrato law does not bite here -- the wander IS the
    // character); the amp scales with the floored depth; the L/R decorrelation
    // is per-line inside the engine (the centre line stays calm).
    if (mode_ == kWarped) {
        const double slowHz = 0.01 + juce::jlimit(0.0, 1.0, params_.slowRate) * 1.99;
        const double walkRate = std::max(slowHz, (double)kWarpedWalkRateFloorHz);
        engine_->warped_walk(true, walkRate, (float)(depthEff * kWarpedAmpHz),
                             kWarpedTauSec);
    } else {
        engine_->warped_walk(false, 1.0, 0.0f, kWarpedTauSec);
    }
    // Warm: the write-path warmth one-pole (the BbdDelay warm-stage law --
    // the gentle kWarmLpfHz corner) THEN the unit-gain write saturation
    // (tanh(x*g)/g -- slope 1 at 0, so the loop never loses level: the
    // unit-gain loop-clip law; verified bounded + still ringing at regen max
    // by BbdChorusModeTest). Hard-skipped (0, 0) in every other mode.
    if (mode_ == kWarm) {
        const float warmA = (float)(1.0 -
                                    std::exp(-2.0 * M_PI * kWarmLpfHz /
                                             sampleRate_));
        engine_->warm_write(kWarmWriteDrive, warmA);
    } else {
        engine_->warm_write(0.0f, 0.0f);
    }
    // Damped: the per-generation write damper -- the BbdDelay damper-bank
    // cubic ease-out tone law adapted (endpoint-exact: LpfFreq 0 -> the
    // 400 Hz dark end, 1 -> the 12 kHz bright end, the curve brightening
    // fast so the factory mid stays musical): brightness = 1-(1-t)^3 maps
    // the user's LpfFreq onto a geometric 400 Hz..12 kHz damper corner, and
    // the one-pole rides the WRITE so every pass/lap darkens a touch more
    // (the aged vintage character). The user's LpfFreq/Clarity/Clean stay as
    // overlays. Hard-skipped (0) in every other mode.
    if (mode_ == kDamped) {
        const double u = 1.0 - lpfEff;
        const double bright = 1.0 - u * u * u;
        const double dampCut =
            kDampedDarkHz * std::pow(kDampedBrightHz / kDampedDarkHz, bright);
        engine_->damp_write((float)(1.0 -
                                    std::exp(-2.0 * M_PI * dampCut /
                                             sampleRate_)));
    } else {
        engine_->damp_write(0.0f);
    }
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

    // Mode stages (post clarity, per-sample): the transition ramps, the Width
    // M/S side-gain and the Throb wet-bus pump -- ALL hard-skipped at their
    // endpoints, so M0 (and every settled non-mode state) is bit-identical to
    // the pre-wave path: the Width branch at wideAdd_ == 0 IS the stock
    // expression (g = 2.0*width) and throbMix_ is EXACTLY 1.0f outside Throb.
    // Width (the M/S law itself -- JuneChorus cited it while its width was
    // inert under the mono-lane law; JuneChorus now applies the same law to
    // its 2ch wet): g = 2.0*width: 0 = mono collapse, 0.5 = unity side
    // (bit-identical to the pre-width path), 1 = extended. The DRY is
    // untouched (the block Mix blends this wet against the dry copy). Mono
    // lane: no side to scale.
    {
        float* d0 = buffer.getWritePointer(0);
        float* d1 = (numCh == 2) ? buffer.getWritePointer(1) : nullptr;
        // Ramp targets (the mode the params were pushed in; mode_ cannot
        // change mid-buffer -- setParams runs on the message thread like
        // every other param read here).
        const float wideTgt = (mode_ == kWide) ? 1.0f : 0.0f;
        const float widthG = 2.0f * (float)juce::jlimit(0.0, 1.0, params_.width);
        for (int i = 0; i < n; ++i) {
            // Transition ramps (5 ms one-poles, snap at the hard-skip
            // endpoints -- the JuneChorus click-free law: a hard step on the
            // side signal / wet stage measured a click at the edge).
            wideAdd_ += (wideTgt - wideAdd_) * smoothRate_;
            if (wideAdd_ < 1e-6f)
                wideAdd_ = 0.0f;
            else if (wideAdd_ > 1.0f - 1e-6f)
                wideAdd_ = 1.0f;
            float x0 = d0[i];
            float x1 = (numCh == 2) ? d1[i] : 0.0f;
            // Width M/S (ramped; the stock expression at wideAdd_ == 0).
            if (numCh == 2) {
                const float g = (wideAdd_ > 0.0f)
                                    ? widthG + wideAdd_ * kWideSideGainAdd
                                    : widthG;
                const float M = 0.5f * (x0 + x1);
                const float S = 0.5f * (x0 - x1);
                x0 = M + g * S;
                x1 = M - g * S;
            }
            // Throb (hard-skip at the endpoint): the downward-only pump rides
            // the WHOLE wet-bus output (post-M/S) -- the 2026-12-14 wet-bus
            // law. throbMix_ glides to EXACTLY 1.0f outside Throb, so M0 and
            // any settled non-Throb state are bit-identical and a Throb edge
            // fades the pump over 5 ms instead of stepping.
            if (mode_ == kThrob) {
                throbPhase_ += (float)(kThrobHz / sampleRate_);
                if (throbPhase_ >= 1.0f)
                    throbPhase_ -= 1.0f;
                throbMix_ = (1.0f -
                             kThrobDepth *
                                 (0.5f - 0.5f * std::cos(6.28318530718f * throbPhase_))) *
                            kThrobMakeup;
            } else if (throbMix_ != 1.0f) {
                throbMix_ += (1.0f - throbMix_) * smoothRate_;
                if (std::fabs(1.0f - throbMix_) < 1e-6f)
                    throbMix_ = 1.0f;
            }
            if (throbMix_ != 1.0f) {
                x0 *= throbMix_;
                x1 *= throbMix_;
            }
            // Ensemble/Doubler engine-side level makeup (the quiet-mode
            // normalization law): EXACTLY 1.0f outside those modes (hard-skip
            // endpoint + M0 bit-identity); applied to the settled wet so the
            // two quiet modes land inside the +-3 dB parity band without a
            // positive trim.
            if (modeMakeup_ != 1.0f) {
                x0 *= modeMakeup_;
                x1 *= modeMakeup_;
            }
            d0[i] = x0;
            if (numCh == 2)
                d1[i] = x1;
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
