// SREngineCore — the Studio Reverb DSP core, framework-free.
//
// It owns the reverb engine and everything the glue around it needs: the
// single shared tank engine, the own voices (the nonlinear burst, the
// section room/chamber/vintage-plate models), the early field around the
// shared engine, the static octave trim, the band limit, the stereo band
// width stage, the damping scaler, the dry/wet mix smoother and the output
// ducker. The engines in legacy/ are used verbatim; the own engines in dsp/
// run outside the shared engine and render through their own output shell.
//
// A voice (one of the factory voices) is installed on the message thread
// with applyVoiceConfig(); the audio thread picks up parameter changes
// through edge-detected pushes in processBlock(). There is no engine
// crossfade: a voice change reconfigures the single engine in place.
//
// Threading: setParameter/getParameter are lock-free (relaxed).
// applyVoiceConfig() is message-thread only; it pushes to the engine and the
// audio thread reads the same state, as the house contract does for the
// other effect blocks.

#pragma once

#include "legacy/SharedReverbEngine.h"
#include "legacy/ReverbDucker.h"
#include "DenormalGuard.hpp"
#include "Algorithms.hpp"
#include "BandLimit.hpp"
#include "DampingScaler.hpp"
#include "EarlyField.hpp"
#include "OctaveTrim.hpp"
#include "ParamTables.hpp"
#include "OutputShell.hpp"
#include "StereoBands.hpp"
#include "dsp/SectionReverbEngine.h"
#include "dsp/NonLinBurstEngine.h"

#include <array>
#include <atomic>
#include <vector>

struct FactoryPreset;

namespace srverb
{

struct SectionReverbRow;   // VoicingTables.hpp

// The optional room variant belongs to the recalled sound across prepare and reset.
enum class RoomVoicing : unsigned char { Factory, EarlyStudy, Matched };

class SREngineCore
{
public:
    SREngineCore() noexcept;

    // May be called repeatedly (rate / block-size changes). Safe to call twice
    // with identical arguments.
    void prepare (double sampleRate, int maxBlockSize);

    // The host has stopped processing. Drops the prepared configuration so the
    // next prepare() genuinely re-prepares, and NOTHING ELSE.
    //
    // Deliberately not a full clear: the shared engine's prepare() does NOT
    // reset everything clearAllBuffers() does — the pre-delay ring, the input
    // diffuser, the early-reflection taps, the reflection-tap ring and the
    // transient-duck envelopes all survive a re-prepare — so clearing them on
    // deactivate would come out of a host deactivate/reactivate cleaner than
    // a mid-session reset and change the sound.
    void releaseResources() noexcept;

    // Hard flush: clearState(), then releases the prepared configuration. Not on
    // the host's deactivate path (see above). Does not touch the parameter values.
    void reset();

    // The realtime half of reset(), for a host reset on the audio thread: clears
    // the engine, the active own voice and every piece of shell state, without
    // allocating. Keeps the prepared configuration, so free-running modulators
    // keep their phase (only a re-prepare resets them, and that allocates).
    // Does not touch the parameter values.
    void clearState() noexcept;

    // In-place safe (out[ch] may alias in[ch]). numSamples <= 0 returns early.
    // numChannels 1 or 2; the reverb always runs in stereo internally and a
    // mono host layout gets the left channel.
    void processBlock (const float* const* in, float* const* out,
                       int numChannels, int numSamples) noexcept;

    // The host tempo arrives via setHostBpm() for the tempo-synced pre-delay.
    // Call once per block before processBlock(); `valid` false keeps the
    // free-running pre-delay value.
    void setHostBpm (double bpm, bool valid) noexcept
    { hostBpm_ = bpm; hostBpmValid_ = valid; }

    // The host reports zero latency; so does this one. The section engine's
    // internal block buffer is an implementation detail, not a sample delay.
    int getLatencySamples() const noexcept { return 0; }

    // ── Parameters ──────────────────────────────────────────────────────────
    // `plainValue` is the value the parameter table's round trips produce
    // (ParamTables.hpp dspFromHost).
    void setParameter (int index, float plainValue) noexcept
    {
        if (index < 0 || index >= kNumParams) return;
        params_[static_cast<size_t> (index)].store (plainValue, std::memory_order_relaxed);
    }
    float getParameter (int index) const noexcept
    {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return params_[static_cast<size_t> (index)].load (std::memory_order_relaxed);
    }

    // ── Factory voices ──────────────────────────────────────────────────────
    // Message thread. The caller writes the voice's parameter values FIRST
    // (collectVoiceParameters), then calls this: it installs the voice's
    // name-keyed engine config (PostTankEQ bands, modulation topology, FDN
    // base delays), the engine patch, the early field, the octave trim, the
    // band limit and the band width stage on the single engine, and re-pushes
    // every parameter to it. A change of voice resets the engine's buffers;
    // a re-apply of the same voice (knob moves) does not.
    void applyVoiceConfig (const FactoryPreset& preset, RoomVoicing room = RoomVoicing::Factory) noexcept;

    const FactoryPreset* currentVoice() const noexcept { return lastVoice_; }

private:
    // The own engines (algorithm >= kNumSharedAlgorithms) run outside the shared
    // engine: the nonlinear burst and the section models. While `active` is set,
    // the core renders through the own voice instead of the shared engine, which
    // sits idle. A voice only becomes active through armOwnVoice(), which clears
    // it, so an idle voice never needs clearing (clearState() skips it).
    struct OwnVoice
    {
        NonLinBurstEngine nonLin;
        SectionReverbEngine sections;
        OutputShell shell;
        int algorithm = kNonLinAlgorithm;          // the own engine this voice plays while active
        // The row installed when the voice was armed, kept until the voice is armed again.
        const SectionReverbRow* sectionRow = nullptr;
        SectionReverbConfig sectionsRequested {};  // what the controls last asked the room or chamber for
        bool sectionsConfigured = false;           // sectionsRequested has reached the engine since arming
        bool active = false;
        bool needsSnap = false;      // armed since the last push: start at the targets, no glide
    };
    // The early field the shared engine plays, and the output stage its post path runs
    // through: added after the engine, the field would otherwise miss the engine's Lo Cut, Hi
    // Cut, Mono Below, Width and Gain Trim.
    struct FieldVoice
    {
        EarlyField field;
        OutputShell shell;
        bool needsSnap = false;      // started over since the last push: land on the controls, no glide
    };
    // Whether the shared engine's field reaches the output: it has a post path, and the
    // shared engine is the one playing (an own voice never plays a field).
    bool fieldPostPlays() const noexcept
    { return field_.field.postEnabled() && ! own_.active; }

    // The early field `preset` plays (nullptr: none), the octave trim (nullptr: flat) and the
    // band limit (nullptr: none), with the tuning-hook overrides winning.
    const EarlyFieldConfig& earlyFieldConfigFor (const FactoryPreset* preset) const noexcept;
    const OctaveTrimGains& octaveTrimGainsFor (const FactoryPreset* preset) const noexcept;
    const BandLimitSetting& bandLimitSettingFor (const FactoryPreset* preset) const noexcept;
    const StereoBands::Gains& stereoBandsFor (const FactoryPreset* preset) const noexcept;
    void installEarlyField (const FactoryPreset* preset) noexcept;
    // Takes `preset`'s Decay calibration for engineDecay() (nullptr: none).
    void installDecayCalibration (const FactoryPreset* preset) noexcept;
    // The decay time the engine is given. Decay itself, except while a voice whose Decay reads
    // its measured tail (PresetCalibration.hpp kDecayShownByName) plays: then the row's decay at
    // that reading, and anything else in proportion. Audio thread (tests: between blocks).
    float engineDecay() const noexcept;
    // The own settings of the shared engine for `preset` (VoicingTables.hpp
    // kEnginePatchByName), after its shared config; nullptr: every feature off.
    void applyEnginePatch (SharedReverbEngine& engine, const FactoryPreset* preset) noexcept;
    // The damping card as the engines receive it: Treble with the Tone macro folded in.
    DampingKnobs dampingKnobs (float toneTreble) const noexcept
    { return { p (BassMult), p (MidMult), p (Damping) * toneTreble, p (Crossover), p (HighCrossover) }; }
    void armOwnVoice (bool own) noexcept;
    void pushShellParameters (OutputShell& shell, float toneHiCut) noexcept;
    void pushOwnParameters (OwnVoice& voice, float preDelayMs, float toneTreble, float toneHiCut) noexcept;
    // The room's or the chamber's settings: its voice's row, moved by the controls.
    void pushSectionParameters (OwnVoice& voice, float preDelayMs, float toneTreble) noexcept;
    void pushFieldParameters (FieldVoice& voice, float toneHiCut) noexcept;
    void renderWet (float* left, float* right, int numSamples) noexcept;
    void addEarlyField (float* left, float* right, int numSamples) noexcept;

    void forcePushAllParametersTo (SharedReverbEngine& target);
    void syncParameterCacheToCurrent();
    void pushSixAPBrightnessTo (SharedReverbEngine& target);
    void writeOut (float* const* out, int numChannels,
                   const float* left, const float* right, int numSamples) noexcept;

    // The engine the Algorithm parameter selects: a Reserved slot resolves to its stand-in.
    int algorithm() const noexcept { return resolveAlgorithm (static_cast<int> (p (Algorithm))); }

    float p (int index) const noexcept
    { return params_[static_cast<size_t> (index)].load (std::memory_order_relaxed); }

    std::array<std::atomic<float>, kNumParams> params_ {};

    SharedReverbEngine engine_;
    OwnVoice own_;
    DampingScaler scaler_;    // tracks what the shared engine holds
    // The field reads one input, written every block, so it starts with the whole history.
    EarlyFieldInput earlyInput_;
    FieldVoice field_;
    EarlyFieldConfig earlyFieldOverride_;
    bool hasEarlyFieldOverride_ = false;
    // One trim on the summed wet: it holds both cascades of a voice change.
    OctaveTrim octaveTrim_;
    StereoBands stereoBands_;            // the engine patch's band width stage, on the summed wet
    OctaveTrimGains octaveTrimOverride_ {};
    bool hasOctaveTrimOverride_ = false;
    // One band limit after the trim, holding both cascades of a voice change like it.
    BandLimit bandLimit_;
    BandLimitSetting bandLimitOverride_ {};
    bool hasBandLimitOverride_ = false;
    // The installed voice's Decay calibration, both values as the core holds them after a recall:
    // Decay at decayShown_ gives the engine decayEngine_, while engine decayAlgorithm_ plays
    // (-1: no calibration).
    float decayShown_ = 0.0f, decayEngine_ = 0.0f;
    int decayAlgorithm_ = -1;
    int pmbSideOverride_ = -1;           // SRVERB2_PMBSIDE (hook builds): -1 the table, else 0 or 1
    float sparseERLpOverride_ = -1.0f;   // SRVERB2_SPARSEERLP (hook builds): below 0 the table, else the corner (0: off)
    std::array<float, 2> dualSlopeOverride_ {};   // SRVERB2_DUALSLOPE (hook builds)
    bool hasDualSlopeOverride_ = false;
    std::array<float, 4> sparseERShapeOverride_ {};   // SRVERB2_SPARSEERSHAPE (hook builds)
    bool hasSparseERShapeOverride_ = false;
    std::array<float, 9> octaveDecayOverride_ {};   // SRVERB2_OCTDECAY (hook builds)
    bool hasOctaveDecayOverride_ = false;
    bool sharedModeSmearHook_ = false;   // SRVERB_MODESMEAR set (hook builds): the patch leaves the smear to it
    bool sharedDensityJitterHook_ = false;   // SRVERB_DENSJIT set (hook builds): the patch leaves the jitter to it
    bool sharedBuildupHook_ = false;    // SRVERB_BUILDUP set (hook builds): the patch leaves the tank's build-up to it
    int denseHallStaticOverride_ = -1;   // SRVERB2_DHSTATIC (hook builds): 0, 1 or 2; -1 the patch's
    bool sharedTankDuckHook_ = false;   // SRVERB_TANKDUCK set (hook builds): the patch leaves the early tank duck to it
    bool sharedSustainLimitMidHook_ = false;   // SRVERB_SUSLIM_MID set (hook builds): the patch leaves that limiter to it
    bool sharedSustainLimitLowHook_ = false;   // SRVERB_SUSLIM_LOW set (hook builds), likewise
    bool sharedFdnDelaysHook_ = false;   // SRVERB_FDN_DELAYS set (hook builds): the patch leaves the delays to it
    std::array<float, 2> fbRotationOverride_ {};   // SRVERB2_FBROT (hook builds)
    bool hasFbRotationOverride_ = false;
    std::array<float, 6> pmbSmearShareOverride_ {};   // SRVERB2_PMBSMEARSHARE (hook builds)
    bool hasPmbSmearShareOverride_ = false;
    std::array<float, 6> pmbDensifierOverride_ {};    // SRVERB2_PMBAPK (hook builds)
    bool hasPmbDensifierOverride_ = false;
    std::array<float, 6> pmbLevelOverride_ {};        // SRVERB2_PMBLEVEL (hook builds)
    bool hasPmbLevelOverride_ = false;
    StereoBands::Gains stereoBandsOverride_ = StereoBands::kOff;   // SRVERB2_STEREOBANDS (hook builds)
    bool hasStereoBandsOverride_ = false;
    const FactoryPreset* lastVoice_ = nullptr;
    RoomVoicing room_ = RoomVoicing::Factory;  // Latched with the voice; part of the sound across reset and prepare.

    // Per-voice SixAPTank brightness/density. Not parameters (not automation
    // targets) but they travel with the session, so the core keeps them.
    struct SixAPBrightnessState
    {
        float densityBaseline = 0.62f;
        float bloomCeiling    = 0.85f;
        float bloomStagger[6] = { 0.7f, 0.8f, 0.9f, 1.0f, 1.1f, 1.2f };
        float earlyMix        = 0.5f;
        float outputTrim      = 1.3f;
    };
    SixAPBrightnessState sixAPBrightness_;

    double hostBpm_ = 0.0;
    bool   hostBpmValid_ = false;

    // Cached PostTankEQ centres, filled at voice-install time.
    float pteqBandFreq_[4] {  80.0f,  500.0f, 3000.0f, 10000.0f };
    float pteqBandQ_   [4] {   1.5f,    1.0f,    1.5f,     0.8f };
    float lastPteqBand0Gain_ = 0.0f, lastPteqBand1Gain_ = 0.0f;
    float lastPteqBand2Gain_ = 0.0f, lastPteqBand3Gain_ = 0.0f;
    // Factory voicing is independent of the gain controls' zero defaults.
    // Only bands actually edited since the last config install override it.
    bool pteqGainOverrides_[4] {};

    // Edge-detected last-pushed values. Sentinels match the original's.
    int   cachedAlgorithm_ = -1;
    float lastDecaySec_ = -1.0f, lastSize_ = -1.0f, lastDamping_ = -1.0f, lastBassMult_ = -1.0f;
    float lastDpvHfShelfDb_ = 9999.0f, lastDpvHfShelfHz_ = 9999.0f, lastDpvStructHfDamp_ = 9999.0f;
    float lastDpvBoxCutDb_ = 9999.0f, lastDpvBoxCutHz_ = 9999.0f, lastDpvBassShelfDb_ = 9999.0f, lastDpvBassShelfHz_ = 9999.0f;
    float lastMidMult_ = -1.0f, lastSubMult_ = -1.0f, lastHiMidMult_ = -1.0f;
    float lastCrossoverSub_ = -1.0f, lastCrossoverAir_ = -1.0f;
    float lastShaperDepth_ = -1.0f, lastShaperTime_ = -1.0f;
    float lastShaperXover_ = -1.0f, lastShaperSens_ = -1.0f;
    float lastInputSubGain_ = -999.0f, lastInputMidGain_ = -999.0f, lastInputHighGain_ = -999.0f;
    float lastCrossover_ = -1.0f, lastHighCrossover_ = -1.0f, lastBassChoke_ = -1.0f;
    float lastSaturation_ = -1.0f, lastDiffusion_ = -1.0f, lastTonalCorr_ = -1.0f;
    float lastModDepth_ = -1.0f, lastModRate_ = -1.0f;
    float lastTailSpinDepth_ = -1.0f, lastTailSpinRate_ = -1.0f;
    float lastERSize_ = -1.0f, lastERLevel_ = -2.0f, lastERBoost_ = -1.0f;
    float lastQtHiMidMult_ = -99.0f, lastQtAirMult_ = -99.0f;
    float lastERRise_ = -1.0f, lastERBusLow_ = -99.0f, lastERBusHigh_ = -99.0f;
    float lastTankLevel_ = -1.0f, lastTankSplitHz_ = -1.0f;
    float lastERStereoNeutral_ = -1.0f, lastERDecorr_ = -1.0f, lastXTalk_ = -1.0f;
    bool  lastMbEnable_ = false;
    float lastMbLow_ = -1.0f, lastMbMid_ = -1.0f, lastMbHigh_ = -1.0f;
    float lastPreDelayMs_ = -1.0f, lastMix_ = -1.0f;
    float lastLoCut_ = -1.0f, lastHiCut_ = -1.0f, lastHiCutShelfDb_ = 999.0f;
    float lastWidth_ = -1.0f, lastGainTrim_ = -999.0f;
    float lastMonoBelow_ = -1.0f, lastMonoBelowDepth_ = -1.0f;
    bool  lastFreeze_ = false, haveLastFreeze_ = false;
    bool  lastGateEnabled_ = true, haveLastGateEnabled_ = false;

    float lastPostBandSub_ = 0.0f, lastPostBandLowMid_ = 0.0f;
    float lastPostBandMidHi_ = 0.0f, lastPostBandAir_ = 0.0f;
    float lastEDTSubAtk_ = 0.0f,    lastEDTSubTau_ = 100.0f;
    float lastEDTLowMidAtk_ = 0.0f, lastEDTLowMidTau_ = 100.0f;
    float lastEDTMidHiAtk_ = 0.0f,  lastEDTMidHiTau_ = 100.0f;
    float lastEDTAirAtk_ = 0.0f,    lastEDTAirTau_ = 100.0f;
    float lastInLoopPeakHz_ = 1000.0f, lastInLoopPeakQ_ = 2.0f, lastInLoopPeakDb_ = 0.0f;
    float lastBassShelfFastFc_ = 400.0f, lastBassShelfSlowFc_ = 200.0f;
    float lastBassShelfFastDb_ = 0.0f,   lastBassShelfSlowDb_ = 0.0f;
    float lastBassShelfTransition_ = 100.0f;

    std::vector<float> dryBufL_, dryBufR_;
    std::vector<float> workL_, workR_;
    std::vector<float> earlyInL_, earlyInR_;   // the field's post path
    OnePoleSmoother mixSmoother_;
    ReverbDucker ducker_;

    double preparedSampleRate_ = 0.0;
    int    preparedBlockSize_  = 0;
};

} // namespace srverb
