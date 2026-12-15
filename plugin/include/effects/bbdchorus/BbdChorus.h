// DSP derived from jpcima/ensemble-chorus (BSL-1.0).

#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <memory>

#include "chorus.h"  // full bbdchorus::Chorus definition (complete type needed by
// std::unique_ptr<Chorus> deleter -> sizeof(Chorus) in every consumer TU).

class BbdChorus {
public:
    // Mode axis (the 2026-12 BBD Chorus mode wave; the JuneChorus/BbdDelay
    // SAVE CONTRACT pattern). The mode is persisted as the int bbdChorusMode
    // in 0..kNumModes-1 and the numbers are NEVER renumbered -- appending a
    // new mode at the end is save-safe (BbdChorus never carried a mode axis
    // before this wave, so every index is free). M0 kStandard is the pre-wave
    // law bit-identically (the golden digest in bbd_chorus_tests.cpp pins
    // this): every mode-specific block in process()/applyParams() is a
    // HARD-SKIPPED whole-term branch swap (the original code stays in the
    // else branch -- never multiply-by-0), and every mode dynamics state
    // resets on a mode change. ZERO entry seeds (the 2026-12 zero-seed
    // ruling): no knob is ever re-seeded on a mode change -- all character
    // comes from mode-internal always-on FLOORS (max(user, floor) whole-term
    // selects on local copies) so the knobs stay where the user put them and
    // remain overlays. The ONE approved exception: the Damped/Chip grain
    // override forces the grain lever in-mode (the Clarity knob keeps its
    // wet-LPF law; the engine-side grain is the mode's character floor).
    // The UI categories (Standard / Ensemble / Motion / Character) are
    // DISPLAY-ONLY grouping -- the menu column headers carry the true mode
    // int.
    enum Mode {
        kStandard = 0,  // the original three-line BBD chorus law, bit-identically (default)
        kEnsemble = 1,  // static inter-line clock spread (beats from the first sample) + depth floor
        kWide = 2,      // boosted M/S side-gain law on the wet (ramped), Width knob overlays
        kWarped = 3,    // deterministic golden-ratio beat walk on the clock, L/R decorrelated
        kDoubler = 4,   // static double-track: fixed inter-line spread + per-line gain imbalance
        kThrob = 5,     // amplitude pump: downward-only envelope on the whole wet-bus output
        kWarm = 6,      // creamy warm saturation on the write path (unit-gain) + warmth one-pole + regen floor
        kDamped = 7,    // vintage aged/damped: per-generation write damper (cubic ease-out tone law) + forced grain + noise bed
        kChip = 8,      // max stair-step: forced full hold + clock-feedthrough/synth-noise floors
    };
    static constexpr int kNumModes = 9;
    static const char* modeName(int index) {
        // Display names only -- the mode INTS are the save-compat contract
        // and never move (the mode menu, the strip's mode line and the
        // display-name pins all read this table).
        static const char* names[kNumModes] = {"Standard", "Ensemble", "Wide",
                                               "Warped",   "Doubler",  "Throb",
                                               "Warm",     "Damped",   "Chip"};
        return names[juce::jlimit(0, kNumModes - 1, index)];
    }

    struct Params {
        double mix = 0.5;          // 0..1 -> wet gain sqrt(mix) (0.5 -> 0.707); the dry copy is the block Mix
        double delay = 0.12;       // 0..1 -> design delay nstages/(2·clock), clock clamped by the knob range; the ACTUAL line delay is one full lap ≈ 2× the design value (upstream jpcima convention — see ChainBlock.h bbdChorusDelay for the per-detent table)
        double regen = 0.08;       // 0..1 -> BBD line regen 0..0.2 (engine cap — the stabilization deviation documented in BbdChorus.cpp applyParams)
        double stages = 0.25;      // 0..1 -> 5 detents 512/1024/2048/4096/8192
        double wave = 0.0;         // 0..1 -> 5 detents Sine/Square/Saw/Ramp/Triangle
        double slowRate = 0.35;    // 0..1 -> 0.01..2 Hz
        double fastRate = 0.3;     // 0..1 -> 2..10 Hz (0.3 = 4.4 Hz)
        double depth = 0.5;        // 0..1 -> clock-mod depth range scale
        double detune = 0.0;       // 0..1 -> per-LFO ensemble detune ±2%·r (redrawn 50-200 ms, slewed; 0 = bit-identical to no detune)
        double aa = 0.4;           // 0..1 -> AA cutoff 5k..22 kHz
        double lpfFreq = 0.4;      // 0..1 -> output LPF 500..20000 Hz (2026-12-14: raised 0.3->0.4 per the user ruling so the AA knob is audible at the defaults -- at 0.3 the 6.35 kHz LPF masked AA to a 1.10x HF ratio; at 0.4 it measures 4.29x)
        double lpfQ = 0.65;        // 0..1 -> LPF Q 0.05..1.0
        double width = 0.5;          // 0..1 -> M/S side gain on the WET (0=mono, 0.5=stock/unity, 1=extended) — the JuneChorus width curve
        double clarity = 0.0;        // 0..1 -> BBD grain amount (1 - clarity) + wet LPF 24 kHz->6 kHz (exponential; the one documented Clarity law, see BbdChorus.cpp applyParams): 0=full lo-fi grain, 1=clean smoothed line
        double clean = 1.0;          // 0/1 toggle (default ON) -> gain-stage down into the grain stage + make up after + shaper/noise off (Clarity is NOT overridden — it stays live under Clean)
        // --- Mode axis (appended LAST -- the positional packer order in
        // ChainBlock.h must match). The mode is the save contract
        // (0..kNumModes-1, append-only ints); the ZERO-seed law means no
        // live mode transition ever moves any other field.
        int mode = 0;
    };

    void prepare(double sampleRate);
    void reset();
    void setParams(const Params& p);
    /** Non-latching restore (the JuneChorus/BbdDelay precedent): pre-sync the
     * mode latch so a restored Ensemble/Warm/... state does NOT fire the live
     * mode-edge dynamics over the saved values. */
    void setParamsFromState(const Params& p);
    void setLane(int lane);
    void process(juce::AudioBuffer<float>& buffer);
    int latencySamples() const { return 0; }
    const Params& params() const { return params_; }

private:
    void applyParams();
    static unsigned stagesFromParam(double v);
    // The mode-gated dynamics state (throb phase, the engine's warped walk):
    // reset on the live mode edge (setParams) and on reset(); a mode change
    // must never inherit another mode's walk/pump phase. The transition RAMPS
    // (wideAdd_/throbMix_) are NOT cleared here -- they glide (the click-free
    // law) and reset() (cold start) snaps them to their exact hard-skip
    // endpoints.
    void resetModeDynamics();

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

    // --- Mode-wave state (the JuneChorus law set) --------------------------
    int mode_ = kStandard;     // the latched mode (clamped in setParams)
    int lastMode_ = kStandard; // the previous push's mode (the edge detector)
    // 5 ms one-pole smoother rate for the mode transition ramps (set in
    // prepare(); the JuneChorus smoothRate_ law).
    float smoothRate_ = 0.0f;
    // Wide: the side-gain add ramp (0 = hard-skip endpoint; glides 0<->1
    // across the Wide edges -- a hard +1.0 step on the side signal measured a
    // click at the edge in the June wave).
    float wideAdd_ = 0.0f;
    // Throb: the wet-bus pump carrier. EXACTLY 1.0f outside Throb (hard-skip
    // endpoint + M0 bit-identity); inside Throb it is the downward-only
    // envelope (1-depth) * kThrobMakeup recomputed per sample.
    float throbPhase_ = 0.0f;
    float throbMix_ = 1.0f;
    // Ensemble/Doubler engine-side level makeup (the quiet-mode normalization
    // law): EXACTLY 1.0f outside those modes (hard-skip endpoint + M0
    // bit-identity); set in applyParams from kEnsembleMakeup/kDoublerMakeup.
    float modeMakeup_ = 1.0f;

    // --- Mode-internal character constants (the zero-seed floors + stage
    // laws; all mode-gated, M0 never reads them) -----------------------------
    // Ensemble: per-line STATIC clock offsets as fractions of clock_freq --
    // the three lines beat from the very first sample (the burst-domain
    // static-character law: immediate body, motion as overlay).
    static constexpr float kEnsembleFrac0 = 0.010f;
    static constexpr float kEnsembleFrac1 = -0.007f;
    static constexpr float kEnsembleFrac2 = 0.004f;
    static constexpr float kEnsembleDepthFloor = 0.45f;
    // Engine-side level makeup (the quiet-mode normalization law -- NEVER a
    // positive TRIM): the static spread's inter-line cancellation sits this mode
    // ~5.5 dB (sustained sine) / ~3 dB (pluck) under Standard at factory dials.
    // This mode-gated gain (EXACTLY 1.0f outside the mode -- hard-skipped, M0
    // never reads it) lifts BOTH probes back inside the +-3 dB parity band.
    // Sized from BbdChorusModeTest.ModeLevelParityAtFactoryDials.
    static constexpr float kEnsembleMakeup = 1.585f;  // +4.0 dB
    // Wide: the side-gain add (vs the stock g = 2*width law).
    static constexpr float kWideSideGainAdd = 1.0f;
    // Warped: the deterministic golden-ratio beat walk (the JuneChorus
    // Warped law): two triangle walkers, walker 1 at kWarpedBeatRatio of the
    // walk rate; their product never repeats in an audible window. The walk
    // rides a depth floor (the motion is the character) and an amp in clock Hz.
    static constexpr float kWarpedDepthFloor = 0.6f;
    static constexpr float kWarpedWalkRateFloorHz = 4.0f;
    static constexpr float kWarpedAmpHz = 500.0f;  // at depth 1.0
    static constexpr float kWarpedTauSec = 0.015f;
    // Doubler: static double-track -- a fixed inter-line SPACING + a per-line
    // output-gain imbalance (the two "performances"); the user's rate knobs stay
    // exactly where they are (the sub-25 ms vibrato law: doubler character is
    // STATIC, rates are never floored). The spacing is a STATIC read-position
    // offset (stages) -- a sub-lap delay offset that never touches clock_f, so
    // the spacing does NOT drift (the clock-RATE spread this replaces was motion,
    // not static: the spec-compliance fix -- see line_read_offset). Line 0 stays
    // at the full lap; lines 1/2 are read k stages deeper (shorter delay).
    static constexpr unsigned kDoublerReadOff0 = 0u;
    static constexpr unsigned kDoublerReadOff1 = 5u;
    static constexpr unsigned kDoublerReadOff2 = 10u;
    static constexpr float kDoublerLineGain1 = 0.80f;
    static constexpr float kDoublerLineGain2 = 0.65f;
    // Engine-side level makeup (the quiet-mode normalization law): the gain
    // imbalance + static spacing sit the mode ~4.6 dB (sine) / ~3.3 dB (pluck)
    // under Standard at factory dials; this mode-gated gain (EXACTLY 1.0f
    // outside the mode -- hard-skipped, M0 never reads it) lifts both probes
    // inside the +-3 dB parity band. Sized from the parity test.
    static constexpr float kDoublerMakeup = 1.496f;  // +3.5 dB
    // Throb: the wet-bus pump (the 2026-12-14 wet-bus law: the pump rides the
    // WHOLE wet output post-M/S; the quiet mode is normalized ENGINE-side via
    // kThrobMakeup = 1/(1-depth/2) about unity -- never by a positive trim).
    static constexpr double kThrobHz = 2.75;
    static constexpr float kThrobDepth = 0.75f;
    static constexpr float kThrobMakeup = 1.0f / (1.0f - 0.5f * kThrobDepth);
    // Warm: the creamy warm write stage -- the unit-gain saturation
    // (tanh(x*g)/g -- slope 1 at 0, so the loop never loses level on small
    // passes: the unit-gain loop-clip law) at a musical drive, preceded by a
    // gentle warmth one-pole (the BbdDelay kWarmLpfHz warm-stage anchor),
    // plus the regen floor the user's Regen knob overlays. No coarse/fold wet
    // stage (the 2026-12-14 Grit->Warm replacement: the coarse character was
    // the part the user rejected).
    static constexpr float kWarmWriteDrive = 2.0f;
    static constexpr float kWarmRegenFloor = 0.3f;
    static constexpr double kWarmLpfHz = 6000.0;  // the warmth one-pole corner
    // Damped: the vintage aged/damped character -- the per-generation write
    // damper (the BbdDelay damper-bank cubic ease-out tone law adapted: the
    // brightness endpoint-exact curve maps the user's LpfFreq onto a
    // geometric 400 Hz..12 kHz damper corner, every pass darkening a touch
    // more), the forced grain floor (the approved in-mode grain override),
    // and a gentle synth-noise bed floor (Clean stays an overlay: the floor
    // is max(user, floor)). No ZOH hold, no quantisation.
    static constexpr float kDampedGrainFloor = 1.0f;
    static constexpr float kDampedNoiseFloor = 0.35f;
    static constexpr double kDampedDarkHz = 400.0;    // the tone-law dark endpoint
    static constexpr double kDampedBrightHz = 12000.0;  // the tone-law bright endpoint
    // Chip: the charge-transfer artifact floors -- the full hold (grain 1,
    // no interpolation) restores the clock feed-through, and the synth noise
    // is forced on in-mode (max(user, floor) over the Clean toggle).
    static constexpr float kChipGrainFloor = 1.0f;
    static constexpr float kChipNoiseFloor = 1.0f;
};