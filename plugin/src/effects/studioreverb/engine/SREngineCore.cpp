// See SREngineCore.hpp. The per-voice push order (engine config install,
// patch, damping-scaler capture, early field) and the edge-detected
// parameter pushes below keep the ordering the shared engine's tables were
// tuned against.

#include "SREngineCore.hpp"

#include "VoicingTables.hpp"
#include "EngineConfigTables.h"
#include "PresetCalibration.hpp"
#include "ToneMacro.hpp"
#include "FactoryVoices.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>

namespace srverb
{
namespace
{
constexpr float kHalfPi = 1.5707963267948966f;
} // namespace

SREngineCore::SREngineCore() noexcept
{
    // Message thread: cache the SRVERB_* sweep environment before any audio.
    primeTuningEnvCache();

#if defined (SRVERB2_TUNING_HOOKS) && SRVERB2_TUNING_HOOKS
    // The early-field tuning hook, read once here and never on the audio thread. A config that
    // does not parse is refused whole, and said so: a tuning run that silently fell back to the
    // table would measure the wrong thing.
    if (const char* env = std::getenv ("SRVERB2_EARLYFIELD"); env != nullptr && env[0] != '\0')
    {
        char text[512];
        if (parseEarlyFieldConfig (env, earlyFieldOverride_, text, sizeof (text)))
        {
            hasEarlyFieldOverride_ = true;
            formatEarlyFieldConfig (earlyFieldOverride_, text, sizeof (text));
            std::fprintf (stderr, "Studio Reverb: SRVERB2_EARLYFIELD for every voice: %s\n", text);
        }
        else
            std::fprintf (stderr, "Studio Reverb: SRVERB2_EARLYFIELD ignored, %s\n", text);
    }
    // The octave-trim tuning hook, read and refused the same way.
    if (const char* env = std::getenv ("SRVERB2_OCTAVETRIM"); env != nullptr && env[0] != '\0')
    {
        char text[512];
        if (parseOctaveTrim (env, octaveTrimOverride_, text, sizeof (text)))
        {
            hasOctaveTrimOverride_ = true;
            formatOctaveTrim (octaveTrimOverride_, text, sizeof (text));
            std::fprintf (stderr, "Studio Reverb: SRVERB2_OCTAVETRIM for every voice: %s\n", text);
        }
        else
            std::fprintf (stderr, "Studio Reverb: SRVERB2_OCTAVETRIM ignored, %s\n", text);
    }
    // The band-limit tuning hook, read and refused the same way.
    if (const char* env = std::getenv ("SRVERB2_BANDLIMIT"); env != nullptr && env[0] != '\0')
    {
        char text[512];
        if (parseBandLimit (env, bandLimitOverride_, text, sizeof (text)))
        {
            hasBandLimitOverride_ = true;
            formatBandLimit (bandLimitOverride_, text, sizeof (text));
            std::fprintf (stderr, "Studio Reverb: SRVERB2_BANDLIMIT for every voice: %s\n", text);
        }
        else
            std::fprintf (stderr, "Studio Reverb: SRVERB2_BANDLIMIT ignored, %s\n", text);
    }
    // The engine patch's decorrelated side, forced on (1) or off (0) for every voice that loads.
    if (const char* env = std::getenv ("SRVERB2_PMBSIDE"); env != nullptr && env[0] != '\0')
    {
        if ((env[0] == '0' || env[0] == '1') && env[1] == '\0')
        {
            pmbSideOverride_ = env[0] - '0';
            std::fprintf (stderr, "Studio Reverb: SRVERB2_PMBSIDE=%d for every voice\n", pmbSideOverride_);
        }
        else
            std::fprintf (stderr, "Studio Reverb: SRVERB2_PMBSIDE ignored, not 0 or 1: '%s'\n", env);
    }
    // The engine patch's sparse-ER low-pass corner, for every voice that loads (0: off).
    if (const char* env = std::getenv ("SRVERB2_SPARSEERLP"); env != nullptr && env[0] != '\0')
    {
        double hz = -1.0;
        if (detail::parseNumber (detail::trimmed (env, env + std::strlen (env)), hz) && (hz == 0.0 || (hz >= 1000.0 && hz <= 20000.0)))
        {
            sparseERLpOverride_ = static_cast<float> (hz);
            std::fprintf (stderr, "Studio Reverb: SRVERB2_SPARSEERLP=%g Hz for every voice\n", hz);
        }
        else
            std::fprintf (stderr, "Studio Reverb: SRVERB2_SPARSEERLP ignored, not 0 or 1000-20000 Hz: '%s'\n", env);
    }
    // The engine patch's sparse early field shape, for every voice that loads:
    // "onset ms,decay ms,late-burst gain,level", each below 0 to keep the shared row's.
    if (const char* env = std::getenv ("SRVERB2_SPARSEERSHAPE"); env != nullptr && env[0] != '\0')
    {
        std::array<float, 4> v {};
        if (detail::parseNumberList (env, v, -1.0, 200.0, true) && sparseERShapeValid (v))
        {
            sparseERShapeOverride_ = v;
            hasSparseERShapeOverride_ = true;
            std::fprintf (stderr, "Studio Reverb: SRVERB2_SPARSEERSHAPE=%g,%g,%g,%g for every voice\n", static_cast<double> (v[0]),
                          static_cast<double> (v[1]), static_cast<double> (v[2]), static_cast<double> (v[3]));
        }
        else
            std::fprintf (stderr, "Studio Reverb: SRVERB2_SPARSEERSHAPE ignored, not onset 0-60 ms, decay 10-200 ms, burst 0-4, level 0-2 (or below 0): '%s'\n", env);
    }
    // The engine patch's dual slope, for every voice that loads: "ratio,gain".
    if (const char* env = std::getenv ("SRVERB2_DUALSLOPE"); env != nullptr && env[0] != '\0')
    {
        std::array<float, 2> v {};
        if (detail::parseNumberList (env, v, 0.0, 4.0, true) && (v[0] == 0.0f || (v[0] >= 0.05f && v[0] <= 1.0f)))
        {
            dualSlopeOverride_ = v;
            hasDualSlopeOverride_ = true;
            std::fprintf (stderr, "Studio Reverb: SRVERB2_DUALSLOPE=%g,%g for every voice\n", static_cast<double> (v[0]), static_cast<double> (v[1]));
        }
        else
            std::fprintf (stderr, "Studio Reverb: SRVERB2_DUALSLOPE ignored, not ratio 0 or 0.05-1 and gain 0-4: '%s'\n", env);
    }
    // The engine patch's octave decay multipliers, for every voice that loads.
    if (const char* env = std::getenv ("SRVERB2_OCTDECAY"); env != nullptr && env[0] != '\0')
    {
        if (parseOctaveDecay (env, octaveDecayOverride_))
        {
            hasOctaveDecayOverride_ = true;
            std::fprintf (stderr, "Studio Reverb: SRVERB2_OCTDECAY for every voice: %s\n", env);
        }
        else
            std::fprintf (stderr, "Studio Reverb: SRVERB2_OCTDECAY ignored, not nine multipliers in 0.05..20: '%s'\n", env);
    }
    // The shared mode-smear sweep hook: a sweep measures the smear it sets, not the patch's.
    if (const char* env = std::getenv ("SRVERB_MODESMEAR"); env != nullptr && env[0] != '\0')
        sharedModeSmearHook_ = true;
    // The shared density-jitter sweep hook, likewise.
    if (const char* env = std::getenv ("SRVERB_DENSJIT"); env != nullptr && env[0] != '\0')
        sharedDensityJitterHook_ = true;
    // The engine patch's DenseHall allpasses without modulation, for every voice that loads.
    if (const char* env = std::getenv ("SRVERB2_DHSTATIC"); env != nullptr && env[0] != '\0')
    {
        if (env[0] >= '0' && env[0] <= '2' && env[1] == '\0')
        {
            denseHallStaticOverride_ = env[0] - '0';
            std::fprintf (stderr, "Studio Reverb: SRVERB2_DHSTATIC=%d for every voice\n", denseHallStaticOverride_);
        }
        else
            std::fprintf (stderr, "Studio Reverb: SRVERB2_DHSTATIC ignored, not 0, 1 or 2: '%s'\n", env);
    }
    // The shared tank build-up and early tank duck sweep hooks, likewise.
    if (const char* env = std::getenv ("SRVERB_BUILDUP"); env != nullptr && env[0] != '\0')
        sharedBuildupHook_ = true;
    if (const char* env = std::getenv ("SRVERB_TANKDUCK"); env != nullptr && env[0] != '\0')
        sharedTankDuckHook_ = true;
    // The shared sustain limiter sweep hooks, likewise.
    if (const char* env = std::getenv ("SRVERB_SUSLIM_MID"); env != nullptr && env[0] != '\0')
        sharedSustainLimitMidHook_ = true;
    if (const char* env = std::getenv ("SRVERB_SUSLIM_LOW"); env != nullptr && env[0] != '\0')
        sharedSustainLimitLowHook_ = true;
    // The shared FDN delay sweep hook, likewise.
    if (const char* env = std::getenv ("SRVERB_FDN_DELAYS"); env != nullptr && env[0] != '\0')
        sharedFdnDelaysHook_ = true;
    // The engine patch's feedback rotation, for every voice that loads: "peak radians,rate Hz".
    if (const char* env = std::getenv ("SRVERB2_FBROT"); env != nullptr && env[0] != '\0')
    {
        std::array<float, 2> v {};
        if (detail::parseNumberList (env, v, 0.0, 10.0, true) && fbRotationValid (v))
        {
            fbRotationOverride_ = v;
            hasFbRotationOverride_ = true;
            std::fprintf (stderr, "Studio Reverb: SRVERB2_FBROT=%g,%g for every voice\n", static_cast<double> (v[0]), static_cast<double> (v[1]));
        }
        else
            std::fprintf (stderr, "Studio Reverb: SRVERB2_FBROT ignored, not a peak angle 0-1.5708 rad and a rate 0.01-10 Hz: '%s'\n", env);
    }
    // The engine patch's ParallelMultiband smear shares, for every voice that loads.
    if (const char* env = std::getenv ("SRVERB2_PMBSMEARSHARE"); env != nullptr && env[0] != '\0')
    {
        if (parsePmbSmearShare (env, pmbSmearShareOverride_))
        {
            hasPmbSmearShareOverride_ = true;
            std::fprintf (stderr, "Studio Reverb: SRVERB2_PMBSMEARSHARE for every voice: %s\n", env);
        }
        else
            std::fprintf (stderr, "Studio Reverb: SRVERB2_PMBSMEARSHARE ignored, not six shares in 0..1: '%s'\n", env);
    }
    // The engine patch's ParallelMultiband densifier coefficients and band levels, likewise.
    if (const char* env = std::getenv ("SRVERB2_PMBAPK"); env != nullptr && env[0] != '\0')
    {
        if (parsePmbDensifier (env, pmbDensifierOverride_))
        {
            hasPmbDensifierOverride_ = true;
            std::fprintf (stderr, "Studio Reverb: SRVERB2_PMBAPK for every voice: %s\n", env);
        }
        else
            std::fprintf (stderr, "Studio Reverb: SRVERB2_PMBAPK ignored, not six coefficients in -1..0.75: '%s'\n", env);
    }
    if (const char* env = std::getenv ("SRVERB2_PMBLEVEL"); env != nullptr && env[0] != '\0')
    {
        if (parsePmbLevel (env, pmbLevelOverride_))
        {
            hasPmbLevelOverride_ = true;
            std::fprintf (stderr, "Studio Reverb: SRVERB2_PMBLEVEL for every voice: %s\n", env);
        }
        else
            std::fprintf (stderr, "Studio Reverb: SRVERB2_PMBLEVEL ignored, not six multipliers in 0.1..4: '%s'\n", env);
    }
    // The engine patch's band width stage, for every voice that loads.
    if (const char* env = std::getenv ("SRVERB2_STEREOBANDS"); env != nullptr && env[0] != '\0')
    {
        if (std::string_view (env) == "off")
        {
            // No stage for any voice, a row or not: the engine's own width bands play, as without a row.
            stereoBandsOverride_ = StereoBands::kOff;
            hasStereoBandsOverride_ = true;
            std::fprintf (stderr, "Studio Reverb: SRVERB2_STEREOBANDS off for every voice\n");
        }
        else if (parseStereoBands (env, stereoBandsOverride_))
        {
            hasStereoBandsOverride_ = true;
            std::fprintf (stderr, "Studio Reverb: SRVERB2_STEREOBANDS for every voice: %s\n", env);
        }
        else
            std::fprintf (stderr, "Studio Reverb: SRVERB2_STEREOBANDS ignored, not three gains in 0..%g: '%s'\n",
                          static_cast<double> (StereoBands::kMaxGain), env);
    }
#endif

    const auto& table = paramTable();
    for (int i = 0; i < kNumParams; ++i)
        params_[static_cast<size_t> (i)].store (dspFromHost (table[static_cast<size_t> (i)],
                                                             hostDefault (table[static_cast<size_t> (i)])),
                                                std::memory_order_relaxed);

    // No voice is installed yet: the engine's default tables, voiced at the default knobs.
    scaler_.capture (engine_, dampingKnobs (toneTrebleFactor (p (Tone))), true);
}

void SREngineCore::prepare (double sampleRate, int maxBlockSize)
{
    constexpr int kMinPreparedBlockSize = 4096;
    const int safeBlockSize = std::max (maxBlockSize, kMinPreparedBlockSize);
    const bool needsReprepare =
        (preparedSampleRate_ != sampleRate || safeBlockSize > preparedBlockSize_);

    if (needsReprepare)
    {
        preparedSampleRate_ = sampleRate;
        preparedBlockSize_  = safeBlockSize;
        engine_.prepare (sampleRate, safeBlockSize);

        // Voice installs rebuild the buildup cascade on the message thread. Grow
        // its vectors to the supported maximum here; subsequent assign() calls
        // retain that capacity while restoring each voice's exact delay sizes,
        // masks and modulation state. No engine coefficients are changed.
        engine_.setBuildupTimeScale (3.0f);
        engine_.setBuildupTimeScale (1.0f);

        own_.nonLin.prepare (sampleRate, safeBlockSize);
        own_.sections.prepare (sampleRate);
        own_.shell.prepare (sampleRate);

        scaler_.prepare (sampleRate);
        earlyInput_.prepare (sampleRate, safeBlockSize);
        field_.field.prepare (earlyInput_);
        field_.shell.prepare (sampleRate);
        octaveTrim_.prepare (sampleRate);
        bandLimit_.prepare (sampleRate);
        stereoBands_.prepare (sampleRate);

        dryBufL_ .assign (static_cast<size_t> (safeBlockSize), 0.0f);
        dryBufR_ .assign (static_cast<size_t> (safeBlockSize), 0.0f);
        workL_   .assign (static_cast<size_t> (safeBlockSize), 0.0f);
        workR_   .assign (static_cast<size_t> (safeBlockSize), 0.0f);
        for (auto* buffer : { &earlyInL_, &earlyInR_ })
            buffer->assign (static_cast<size_t> (safeBlockSize), 0.0f);

        // 2 ms matches the engine's old internal mix-smoothing time so user
        // knob movements stay responsive but any voice-driven mix jump ramps
        // instead of stepping.
        mixSmoother_.setSmoothingTime (sampleRate, 2.0f);
        mixSmoother_.reset (p (BusMode) >= 0.5f ? 1.0f : p (Mix));

        ducker_.prepare (sampleRate);

        // Force re-push of every cached value next process() call.
        cachedAlgorithm_ = -1;
        lastDecaySec_ = lastSize_ = lastDamping_ = lastBassMult_ = lastMidMult_ =
        lastCrossover_ = lastHighCrossover_ = lastSaturation_ =
        lastDiffusion_ = lastModDepth_ = lastModRate_ = lastERSize_ = lastPreDelayMs_ =
        lastMix_ = lastLoCut_ = lastHiCut_ = lastWidth_ = lastMonoBelow_ = lastMonoBelowDepth_ =
        lastTonalCorr_ = -1.0f;
        lastERLevel_ = -2.0f;
        lastERBoost_ = -1.0f;
        lastERRise_  = -1.0f;
        lastERBusLow_ = lastERBusHigh_ = -99.0f;
        lastTankLevel_ = -1.0f;
        lastTankSplitHz_ = -1.0f;
        lastERStereoNeutral_ = -1.0f;
        lastERDecorr_ = -1.0f;
        lastXTalk_   = -1.0f;
        lastMbEnable_ = false;
        lastMbLow_ = lastMbMid_ = lastMbHigh_ = -1.0f;
        lastGainTrim_ = -999.0f;
        lastHiCutShelfDb_ = 999.0f;   // out-of-range sentinel forces push
        haveLastFreeze_ = false;
        haveLastGateEnabled_ = false;
    }

    // Re-install the engine config. The host may issue multiple
    // deactivate+activate cycles during init. Each prepare resets ParametricBand
    // coefficients to designUnity, so without this re-install the PostTankEQ /
    // modulation topology / sixAP overrides installed by an earlier voice would
    // be gone by render time.
    if (lastVoice_ != nullptr)
    {
        lastVoice_->applyEngineConfig (engine_);
        // The config re-install resets what the patch sets over it (the PMB band table), so
        // the patch goes back on too, in the install's order: before the scalers capture.
        applyEnginePatch (engine_, lastVoice_);
        // The re-install put the unscaled tables back; the next block rescales them.
        scaler_.capture (engine_, storedDampingKnobs (*lastVoice_), true);
        installEarlyField (lastVoice_);
    }
    // Restore only user overrides: untouched zero-valued controls do NOT mean
    // flat EQ, because applyEngineConfig installs the factory's own voicing.
    // Preserve explicit edits back to zero too. Reinstall after the factory
    // config, including repeated prepare calls that did not resize anything.
    const int gains[] = {PteqBand0GainDb, PteqBand1GainDb, PteqBand2GainDb, PteqBand3GainDb};
    for (int band = 0; band < 4; ++band)
        if (pteqGainOverrides_[band])
            engine_.setPostTankEQBand(band, pteqBandFreq_[band], pteqBandQ_[band], p(gains[band]));
}

void SREngineCore::reset()
{
    clearState();
    releaseResources();
    std::fill_n(pteqGainOverrides_, 4, false);
}

void SREngineCore::clearState() noexcept
{
    engine_.clearAllBuffers();
    // Only a voice that is sounding needs clearing: armOwnVoice() clears a voice whenever it
    // becomes active, so an idle one is cleared before it is heard again, and a host reset on
    // the shared engine does no work for the own voice.
    if (own_.active)
    {
        if (isSectionAlgorithm (own_.algorithm))
            own_.sections.clear();
        else
            own_.nonLin.clear();
        own_.shell.clear();
    }
    // The field's input is what every field installed later starts from, so it is cleared
    // whichever field is installed; a voice's own state is a few floats.
    earlyInput_.clear();
    field_.field.clearState();
    field_.shell.clear();
    field_.needsSnap = true;
    // The trim and the band limit keep the voice's settings; a fade they were in ends with the
    // engine's below.
    octaveTrim_.clear();
    bandLimit_.clear();
    stereoBands_.clear();
    ducker_.reset();

    std::fill (dryBufL_.begin(), dryBufL_.end(), 0.0f);
    std::fill (dryBufR_.begin(), dryBufR_.end(), 0.0f);
    std::fill (workL_.begin(),    workL_.end(),    0.0f);
    std::fill (workR_.begin(),    workR_.end(),    0.0f);
    for (auto* buffer : { &earlyInL_, &earlyInR_ })
        std::fill (buffer->begin(), buffer->end(), 0.0f);

    if (preparedSampleRate_ > 0.0)
        mixSmoother_.reset (p (BusMode) >= 0.5f ? 1.0f : p (Mix));

    // Re-push the algorithm, freeze and gate edges on the next block. The other cached values
    // are not pushed again, so the engine's clearBuffers() must keep the settings it was given.
    cachedAlgorithm_ = -1;
    haveLastFreeze_ = false;
    haveLastGateEnabled_ = false;
}

void SREngineCore::releaseResources() noexcept
{
    // Dropping the prepared configuration makes the next prepare() re-run
    // SharedReverbEngine::prepare() instead of taking its "nothing
    // changed" early-out. That re-prepare is what resets modulator phase, filter
    // state and the smoothers — clearAllBuffers() does not — and without it the
    // core carried LFO phase from one render stimulus into the next while the
    // reference build started each from zero.
    //
    // See the header for why this must NOT also clear the engine.
    preparedSampleRate_ = 0.0;
    preparedBlockSize_  = 0;
}

void SREngineCore::pushSixAPBrightnessTo (SharedReverbEngine& target)
{
    target.setSixAPDensityBaseline (sixAPBrightness_.densityBaseline);
    target.setSixAPBloomCeiling    (sixAPBrightness_.bloomCeiling);
    target.setSixAPBloomStagger    (sixAPBrightness_.bloomStagger);
    target.setSixAPEarlyMix        (sixAPBrightness_.earlyMix);
    target.setSixAPOutputTrim      (sixAPBrightness_.outputTrim);
}

void SREngineCore::applyVoiceConfig (const FactoryPreset& preset, RoomVoicing room) noexcept
{
    // Message thread. The caller has already written the voice's parameter
    // values (collectVoiceParameters). A change of voice resets the engine and
    // re-arms the own voice; a re-apply of the same voice (knob moves) only
    // re-pushes, so the running tail survives.
    const bool voiceChanged = (lastVoice_ != &preset || room_ != room);

    // One pass for the Decay calibration, the engine config and the early field alike.
    // The calibration goes in first: the force-push below gives the engine its decay.
    installDecayCalibration (&preset);
    room_ = room;
    lastVoice_ = &preset;

    if (voiceChanged)
    {
        engine_.clearAllBuffers();
        armOwnVoice (isOwnAlgorithm (algorithm()));
        earlyInput_.clear();
        field_.field.clearState();
        field_.shell.clear();
    }

    forcePushAllParametersTo (engine_);
    preset.applyEngineConfig (engine_);
    applyEnginePatch (engine_, &preset);
    scaler_.capture (engine_, storedDampingKnobs (preset), true);
    installEarlyField (&preset);
    pushSixAPBrightnessTo (engine_);
    engine_.snapSmoothersToTargets();

    // Retarget the shell's mix smoother to the voice's value.
    mixSmoother_.setTarget (p (BusMode) >= 0.5f ? 1.0f : p (Mix));

    // The octave trim, the band limit and the band width stage: the voice's, at once.
    octaveTrim_.swapTo (octaveTrimGainsFor (&preset), 0);
    bandLimit_.swapTo (bandLimitSettingFor (&preset), 0);
    stereoBands_.swapTo (stereoBandsFor (&preset), 0);

    syncParameterCacheToCurrent();
}

void SREngineCore::forcePushAllParametersTo (SharedReverbEngine& target)
{
    // Reads the current parameter values + the cached SixAPBrightness state and
    // pushes everything unconditionally, so a freshly-reset engine starts the
    // new voice already configured.
    // An own algorithm never reaches the shared engine, whose table ends at
    // kNumSharedAlgorithms: the engine keeps its last shared algorithm and sits
    // idle while its own voice renders (see armOwnVoice).
    const int engine = algorithm();
    if (! isOwnAlgorithm (engine))
        target.setAlgorithm (engine);

    // Pre-delay: push the raw value (without tempo-sync resolution). Any
    // sync-driven delta is picked up by the next block's edge detection.
    target.setPreDelay (p (Predelay));

    target.setDecayTime         (engineDecay());
    target.setSize              (p (Size));
    target.setTrebleMultiply    (p (Damping));
    target.setAirTrebleMultiply (p (Damping));
    target.setBassMultiply      (p (BassMult));
    target.setMidMultiply       (p (MidMult));
    target.setSubMultiply       (p (SubMult));
    target.setHiMidMultiply     (p (HiMidMult));
    target.setSubCrossoverFreq  (p (CrossoverSub));
    target.setAirCrossoverFreq  (p (CrossoverAir));
    target.setShaperDepth       (p (TransientShaper));
    target.setShaperTimeMs      (p (ShaperTime));
    target.setShaperXoverHz     (p (ShaperXover));
    target.setShaperSens        (p (ShaperSens));
    target.setInputSubGainDb    (p (InputSubGain));
    target.setInputMidGainDb    (p (InputMidGain));
    target.setInputHighGainDb   (p (InputHighGain));
    target.setCrossoverFreq     (p (Crossover));
    target.setHighCrossoverFreq (p (HighCrossover));
    target.setBassChokeHz       (p (BassChoke));
    target.setSaturation        (p (Saturation));
    target.setDiffusion         (p (Diffusion));
    target.setModDepth          (p (ModDepth));
    target.setModRate           (p (ModRate));
    target.setTailSpinDepth     (p (TailSpinDepth));
    target.setTailSpinRate      (p (TailSpinRate));
    target.setERSize            (p (ErSize));
    target.setERLevel           (p (ErLevel));
    target.setEREarlyBoost      (p (ErBoost));
    target.setQuadHiMidMultiply (p (QtHimidMult));
    target.setQuadAirMultiply   (p (QtAirMult));
    target.setEROnsetRiseMs     (p (ErRise));
    target.setERBusShelves      (p (ErBusLowGain), p (ErBusHighGain));
    target.setTankOutputLevel   (p (TankLevel));
    target.setTankSplitHz       (p (TankSplitHz));
    target.setERStereoNeutral   (p (ErStereoNeutral) >= 0.5f);
    target.setERDecorr          (p (ErDecorr));
    target.setOutputCrossTalk   (p (Xtalk));
    target.setMultibandEnabled  (p (MbEnable) >= 0.5f);
    target.setMultibandDecays   (p (MbLowDecay), p (MbMidDecay), p (MbHighDecay));
    target.setLoCut             (p (LoCut));
    target.setHiCut             (p (HiCut));
    target.setHiCutShelfGainDb  (p (HiCutShelfDb));
    // Force-push at install so the engine can't retain a stale on/off state.
    target.setTonalCorrection   (p (TonalCorrection) >= 0.5f);

    target.setPostTankBandTrimCrossovers (200.0f, 800.0f, 3000.0f);
    target.setPostTankBandTrimGainDb (0, p (PostBandSubDb));
    target.setPostTankBandTrimGainDb (1, p (PostBandLowmidDb));
    target.setPostTankBandTrimGainDb (2, p (PostBandMidhiDb));
    target.setPostTankBandTrimGainDb (3, p (PostBandAirDb));

    target.setPerBandEDTCrossovers (200.0f, 800.0f, 3000.0f);
    target.setPerBandEDTShape (0, p (EdtSubAttackDb),    p (EdtSubTauMs));
    target.setPerBandEDTShape (1, p (EdtLowmidAttackDb), p (EdtLowmidTauMs));
    target.setPerBandEDTShape (2, p (EdtMidhiAttackDb),  p (EdtMidhiTauMs));
    target.setPerBandEDTShape (3, p (EdtAirAttackDb),    p (EdtAirTauMs));

    target.setFDNInLoopPeaking (p (InLoopPeakHz), p (InLoopPeakQ), p (InLoopPeakDb));

    target.setFDNDualBassShelf (p (BassShelfFastFc), p (BassShelfSlowFc),
                                 p (BassShelfFastDb), p (BassShelfSlowDb),
                                 p (BassShelfTransitionMs));

    target.setWidth          (p (Width));
    target.setGainTrim       (p (GainTrim));
    target.setMonoBelow      (p (MonoBelow));
    target.setMonoBelowDepth (p (MonoBelowDepth));

    // Mix lives on the shell — not pushed to the engine.

    target.setFreeze               (p (Freeze) >= 0.5f);
    target.setNonLinearGateEnabled (p (GateEnabled) >= 0.5f);

    pushSixAPBrightnessTo (target);

    target.setDpvHfShelfGainDb   (p (DpvHfShelfDb));
    target.setDpvHfShelfFreqHz   (p (DpvHfShelfHz));
    target.setDpvStructHfDampHz  (p (DpvStructHfDampHz));
    target.setDpvBoxCutGainDb    (p (DpvBoxCutDb));
    target.setDpvBoxCutFreqHz    (p (DpvBoxCutHz));
    target.setDpvBassShelfGainDb (p (DpvBassShelfDb));
    target.setDpvBassShelfFreqHz (p (DpvBassShelfHz));
}

void SREngineCore::syncParameterCacheToCurrent()
{
    // Update the edge-detection cache so the next block doesn't re-push values
    // we just force-pushed to the engine.
    //
    // NOTE: lastTonalCorr_ is deliberately NOT written here, so the next block
    // re-issues setTonalCorrection once. Harmless.
    cachedAlgorithm_   = algorithm();
    lastPreDelayMs_    = p (Predelay);
    lastDecaySec_      = engineDecay();
    lastSize_          = p (Size);
    lastDamping_       = p (Damping);
    lastBassMult_      = p (BassMult);
    lastMidMult_       = p (MidMult);
    lastSubMult_       = p (SubMult);
    lastHiMidMult_     = p (HiMidMult);
    lastCrossoverSub_  = p (CrossoverSub);
    lastCrossoverAir_  = p (CrossoverAir);
    lastShaperDepth_   = p (TransientShaper);
    lastShaperTime_    = p (ShaperTime);
    lastShaperXover_   = p (ShaperXover);
    lastShaperSens_    = p (ShaperSens);
    lastInputSubGain_  = p (InputSubGain);
    lastInputMidGain_  = p (InputMidGain);
    lastInputHighGain_ = p (InputHighGain);
    lastCrossover_     = p (Crossover);
    lastHighCrossover_ = p (HighCrossover);
    lastBassChoke_     = p (BassChoke);
    lastSaturation_    = p (Saturation);
    lastDiffusion_     = p (Diffusion);
    lastModDepth_      = p (ModDepth);
    lastModRate_       = p (ModRate);
    lastTailSpinDepth_ = p (TailSpinDepth);
    lastTailSpinRate_  = p (TailSpinRate);
    lastERSize_        = p (ErSize);
    lastERLevel_       = p (ErLevel);
    lastERBoost_       = p (ErBoost);
    lastQtHiMidMult_   = p (QtHimidMult);
    lastQtAirMult_     = p (QtAirMult);
    lastERRise_        = p (ErRise);
    lastERBusLow_      = p (ErBusLowGain);
    lastERBusHigh_     = p (ErBusHighGain);
    lastTankLevel_     = p (TankLevel);
    lastTankSplitHz_   = p (TankSplitHz);
    lastERStereoNeutral_ = p (ErStereoNeutral);
    lastERDecorr_      = p (ErDecorr);
    lastXTalk_         = p (Xtalk);
    lastMbEnable_      = p (MbEnable) >= 0.5f;
    lastMbLow_         = p (MbLowDecay);
    lastMbMid_         = p (MbMidDecay);
    lastMbHigh_        = p (MbHighDecay);
    lastLoCut_         = p (LoCut);
    lastHiCut_         = p (HiCut);
    lastHiCutShelfDb_  = p (HiCutShelfDb);
    lastWidth_         = p (Width);
    lastGainTrim_      = p (GainTrim);
    lastMonoBelow_     = p (MonoBelow);
    lastMonoBelowDepth_= p (MonoBelowDepth);
    lastDpvHfShelfDb_    = p (DpvHfShelfDb);
    lastDpvHfShelfHz_    = p (DpvHfShelfHz);
    lastDpvStructHfDamp_ = p (DpvStructHfDampHz);
    lastDpvBoxCutDb_     = p (DpvBoxCutDb);
    lastDpvBoxCutHz_     = p (DpvBoxCutHz);
    lastDpvBassShelfDb_  = p (DpvBassShelfDb);
    lastDpvBassShelfHz_  = p (DpvBassShelfHz);

    lastPostBandSub_    = p (PostBandSubDb);
    lastPostBandLowMid_ = p (PostBandLowmidDb);
    lastPostBandMidHi_  = p (PostBandMidhiDb);
    lastPostBandAir_    = p (PostBandAirDb);

    lastEDTSubAtk_    = p (EdtSubAttackDb);
    lastEDTSubTau_    = p (EdtSubTauMs);
    lastEDTLowMidAtk_ = p (EdtLowmidAttackDb);
    lastEDTLowMidTau_ = p (EdtLowmidTauMs);
    lastEDTMidHiAtk_  = p (EdtMidhiAttackDb);
    lastEDTMidHiTau_  = p (EdtMidhiTauMs);
    lastEDTAirAtk_    = p (EdtAirAttackDb);
    lastEDTAirTau_    = p (EdtAirTauMs);

    lastInLoopPeakHz_ = p (InLoopPeakHz);
    lastInLoopPeakQ_  = p (InLoopPeakQ);
    lastInLoopPeakDb_ = p (InLoopPeakDb);

    lastBassShelfFastFc_     = p (BassShelfFastFc);
    lastBassShelfSlowFc_     = p (BassShelfSlowFc);
    lastBassShelfFastDb_     = p (BassShelfFastDb);
    lastBassShelfSlowDb_     = p (BassShelfSlowDb);
    lastBassShelfTransition_ = p (BassShelfTransitionMs);

    lastMix_ = p (BusMode) >= 0.5f ? 1.0f : p (Mix);

    lastFreeze_          = p (Freeze) >= 0.5f;
    haveLastFreeze_      = true;
    lastGateEnabled_     = p (GateEnabled) >= 0.5f;
    haveLastGateEnabled_ = true;
}

void SREngineCore::armOwnVoice (bool own) noexcept
{
    own_.active = own;
    if (own)
    {
        own_.algorithm = resolveAlgorithm (algorithm());
        if (isSectionAlgorithm (own_.algorithm))
        {
            own_.sectionRow = &sectionRowFor (lastVoice_ != nullptr ? std::string_view (lastVoice_->name) : std::string_view {},
                                              sectionModelFor (own_.algorithm));
            own_.sections.clear();
        }
        else
        {
            own_.sectionRow = nullptr;
            own_.nonLin.clear();
        }
        own_.sectionsConfigured = false;
        own_.shell.clear();
        own_.needsSnap = true;
    }
}

// Lo Cut, Hi Cut (the Tone macro folded in, as for the shared engine) and its shelf depth, Width
// and the output trim, with the values the shared engine is given.
void SREngineCore::pushShellParameters (OutputShell& shell, float toneHiCut) noexcept
{
    shell.setLoCut (p (LoCut));
    shell.setHiCut (effectiveHiCut (p (HiCut), toneHiCut));
    shell.setHiCutShelfDb (p (HiCutShelfDb));
    shell.setWidth (p (Width));
    shell.setGainTrim (p (GainTrim));
}

static_assert (NonLinBurstEngine::kMaxDecaySeconds == kNonLinMaxDecaySeconds,
               "the host text shows the burst's own longest Decay");

void SREngineCore::pushOwnParameters (OwnVoice& voice, float preDelayMs, float toneTreble, float toneHiCut) noexcept
{
    if (isSectionAlgorithm (voice.algorithm))
    {
        pushSectionParameters (voice, preDelayMs, toneTreble);
        pushShellParameters (voice.shell, toneHiCut);
        if (voice.needsSnap)
        {
            voice.shell.snap();
            voice.needsSnap = false;
        }
        return;
    }
    // The shared controls keep the meaning they have on every engine: Decay is the
    // time to -60 dB, Treble Multiply under 1 darkens (the Tone macro folded in as
    // for the shared engine), then Pre-Delay, Lo Cut, Hi Cut and its shelf depth,
    // Width and the output trim. The rest have no counterpart in this engine.
    voice.nonLin.setKnee (NonLinBurstEngine::kneeForDecaySeconds (engineDecay()));
    voice.nonLin.setHfDamp (NonLinBurstEngine::hfDampHzForTreble (p (Damping) * toneTreble));
    voice.nonLin.setPreDelay (preDelayMs);
    pushShellParameters (voice.shell, toneHiCut);
    if (voice.needsSnap)
    {
        voice.shell.snap();
        voice.needsSnap = false;
    }
}

static_assert (static_cast<int> (SectionReverbModel::Room) == sectionModelFor (kRoomAlgorithm)
               && static_cast<int> (SectionReverbModel::Chamber) == sectionModelFor (kChamberAlgorithm)
               && static_cast<int> (SectionReverbModel::VintagePlate) == sectionModelFor (kSectionPlateAlgorithm),
               "each section algorithm plays its own model");

void SREngineCore::pushSectionParameters (OwnVoice& voice, float preDelayMs, float toneTreble) noexcept
{
    // Each control moves the row's configuration by its ratio to the value the row belongs to
    // (Pre-Delay, Diffusion and ER Level by their difference), so the voice at its own values
    // plays exactly the row and every control the editor draws undimmed is heard. Where the row
    // holds 0, which no ratio moves, the control adds in proportion to its range instead.
    const int model = sectionModelFor (voice.algorithm);
    const SectionReverbRow& row = voice.sectionRow != nullptr ? *voice.sectionRow : sectionRowFor ({}, model);
    const auto ratio = [] (float value, float base) { return base > 0.0f ? value / base : 1.0f; };
    const auto follow = [&ratio] (float value, float knob, float rowKnob, float span) {
        return value > 0.0f ? value * ratio (knob, rowKnob) : std::max (0.0f, span * (knob - rowKnob));
    };
    SectionReverbConfig c = row.config;
    // The decay time goes with how far the reverb time sits above the table's shortest step, so
    // Decay scales that span: double Decay, double the tail.
    const float shortest = SectionReverbEngine::rtSecondsForStep (model, 0);
    c.reverbTime = shortest + (c.reverbTime - shortest) * ratio (engineDecay(), row.decay);
    c.sizeMeters *= std::exp2 (2.0f * (p (Size) - row.size));
    c.rtHiCutHz *= ratio (p (Damping) * toneTreble, row.damping);
    c.bassRt *= ratio (p (BassMult), row.bassMult);
    c.bassXoverHz *= ratio (p (Crossover), row.crossover);
    c.wanderMs = follow (c.wanderMs, p (ModDepth), row.modDepth, 24.0f);
    c.spinHz = follow (c.spinHz, p (ModRate), row.modRate, 4.0f);
    c.diffusion += 100.0f * (p (Diffusion) - row.diffusion);
    c.earlyLevelDb += 20.0f * std::log10 (std::max (p (ErLevel), 1.0e-3f) / std::max (row.erLevel, 1.0e-3f));
    if (model == static_cast<int> (SectionReverbModel::Room))
    {
        c.earlyPredelayMs += preDelayMs - row.predelayMs;
        c.roomScale *= (0.25f + p (ErSize)) / (0.25f + row.erSize);
    }
    else
    {
        c.predelayMs += preDelayMs - row.predelayMs;
        c.spread = follow (c.spread, 0.25f + p (ErSize), 0.25f + row.erSize, 100.0f);
    }
    // The engine clamps and rounds every value to its range.
    static_assert (std::is_trivially_copyable_v<SectionReverbConfig>, "compared byte for byte");
    if (voice.sectionsConfigured && std::memcmp (&c, &voice.sectionsRequested, sizeof c) == 0)
        return;
    voice.sectionsRequested = c;
    voice.sectionsConfigured = true;
    voice.sections.configure (c);
}

void SREngineCore::pushFieldParameters (FieldVoice& voice, float toneHiCut) noexcept
{
    // Every control of the engine's output stage, Mono Below included: the field's post path
    // then moves with the reverb's.
    pushShellParameters (voice.shell, toneHiCut);
    voice.shell.setMonoBelow (p (MonoBelow));
    voice.shell.setMonoBelowDepth (p (MonoBelowDepth));
    if (voice.needsSnap)
    {
        voice.shell.snap();
        voice.needsSnap = false;
    }
}

const EarlyFieldConfig& SREngineCore::earlyFieldConfigFor (const FactoryPreset* preset) const noexcept
{
    if (preset == nullptr)
        return kNoEarlyField;          // no voice identity: neutral, like the engine config
    return hasEarlyFieldOverride_ ? earlyFieldOverride_ : earlyFieldFor (preset->name);
}

const OctaveTrimGains& SREngineCore::octaveTrimGainsFor (const FactoryPreset* preset) const noexcept
{
    if (preset == nullptr)
        return kFlatOctaveTrim;        // no voice identity: flat, as the early field is none
    return hasOctaveTrimOverride_ ? octaveTrimOverride_ : octaveTrimFor (preset->name);
}

const BandLimitSetting& SREngineCore::bandLimitSettingFor (const FactoryPreset* preset) const noexcept
{
    if (preset == nullptr)
        return kNoBandLimit;           // no voice identity: none, as the trim is flat
    if (hasBandLimitOverride_) return bandLimitOverride_;
    return room_ != RoomVoicing::Factory && preset->name == kBigDrumRoomBase ? kNoBandLimit : bandLimitFor (preset->name);
}

const StereoBands::Gains& SREngineCore::stereoBandsFor (const FactoryPreset* preset) const noexcept
{
    if (preset == nullptr)
        return StereoBands::kOff;      // no voice identity: no stage, like the field and the trim
    return hasStereoBandsOverride_ ? stereoBandsOverride_ : enginePatchFor (preset->name).stereoBands;
}

void SREngineCore::applyEnginePatch (SharedReverbEngine& engine, const FactoryPreset* preset) noexcept
{
    // Every feature is set, on or off, so a reused engine never keeps the last voice's; the mode
    // smear and the octave decay change what the shared config has just installed.
    if (room_ != RoomVoicing::Factory && preset && preset->name == kBigDrumRoomBase)
    {
        if (room_ == RoomVoicing::Matched)
            engine.setReflectionTap (48.0f, 0.65f, 2500.0f);
        else
            engine.setReflectionTap (95.0f, 0.85f, 1000.0f);
    }
    // Gain automation uses the same band centre and Q as prepare and voice recall.
    const bool sweptEq = resolvePteqFreqQ (preset ? preset->name : "", pteqBandFreq_, pteqBandQ_);
    if (preset && !sweptEq)
        for (const auto& band : kTankTrebleEq)
            if (band.name == preset->name)
            {
                pteqBandFreq_[3] = band.hz;
                pteqBandQ_[3] = band.q;
                engine.setPostTankEQBand (3, band.hz, band.q, band.gainDb);
                break;
            }

    const EnginePatch& patch = preset != nullptr ? enginePatchFor (preset->name) : kNoEnginePatch;
    const bool side = preset != nullptr && pmbSideOverride_ >= 0 ? pmbSideOverride_ == 1 : patch.pmbDecorrelatedSide;
    engine.setPmbDecorrelatedSide (side);
    engine.setSparseERTone (preset != nullptr && sparseERLpOverride_ >= 0.0f ? sparseERLpOverride_ : patch.sparseERLowpassHz);
    // Over what the shared config has just set for this voice, so nothing here outlives it.
    const std::array<float, 4>& shape = preset != nullptr && hasSparseERShapeOverride_ ? sparseERShapeOverride_ : patch.sparseERShape;
    if (shape[0] >= 0.0f)
        engine.setSparseFieldOnsetMs (shape[0]);
    if (shape[1] >= 0.0f)
        engine.setSparseFieldDecayMs (shape[1]);
    if (shape[2] >= 0.0f)
        engine.setSparseFieldBurst2Gain (shape[2]);
    if (shape[3] >= 0.0f)
        engine.setSparseERGain (shape[3]);
    // At level 0 the Dattorro composite has nothing left to add (its tank passes at unity), so it
    // is switched off and the sparse field is not run: the same samples for less processing.
    if (shape[3] == 0.0f)
        engine.setDattorroEarlyField (false);
    // The tank's onset over the shared row's. The time scale after the shared one only ever
    // shortens the cascade here (a row asks for less than its shared row), which fits the buffers
    // the shared call has just sized.
    if (! sharedBuildupHook_)
    {
        if (patch.tankOnset[0] >= 0.0f)
            engine.setBuildupAmount (patch.tankOnset[0]);
        if (patch.tankOnset[1] >= 0.0f)
            engine.setBuildupTimeScale (patch.tankOnset[1]);
    }
    if (patch.tankOnset[2] >= 0.0f && ! sharedTankDuckHook_)
        engine.setEarlyTankDuck (patch.tankOnset[2], patch.tankOnset[3], patch.tankOnset[4]);
    const int still = preset != nullptr && denseHallStaticOverride_ >= 0 ? denseHallStaticOverride_ : patch.denseHallStaticAllpasses;
    engine.setDenseHallAllpassModulation (still < 1, still < 2);
    if (const auto& m = patch.sustainLimitMid; m[0] >= 0.0f && ! sharedSustainLimitMidHook_)
        engine.setSustainLimiterMid (m[0], m[1], m[2], m[3], m[4], m[5], m[6]);
    if (const auto& l = patch.sustainLimitLow; l[0] >= 0.0f && ! sharedSustainLimitLowHook_)
        engine.setSustainLimiterLow (l[0], l[1], l[2], l[3], l[4], l[5], l[6]);
    const std::array<float, 2>& dual = preset != nullptr && hasDualSlopeOverride_ ? dualSlopeOverride_ : patch.dualSlope;
    engine.setFDNDualSlope (dual[0], dual[1]);
    const std::array<float, 2>& rot = preset != nullptr && hasFbRotationOverride_ ? fbRotationOverride_ : patch.fbRotation;
    engine.setFeedbackRotation (rot[0], rot[1]);
    for (int b = 0; b < static_cast<int> (patch.pmbWidth.size()); ++b)
        if (const float width = patch.pmbWidth[static_cast<size_t> (b)]; width >= 0.0f)
            engine.setPmbBand (b, engine.getPmbBandT60 (b), engine.getPmbBandLevel (b), engine.getPmbBandDirect (b), width);

    // The 16-line tanks' delays over the set the shared config has just installed; the 32-entry
    // array the engine forwards gets the default tail, which no 16-line tank reads.
    if (patch.fdnDelays[0] != 0 && ! sharedFdnDelaysHook_)
    {
        static constexpr int kDefaultTail[16] = { 1213, 1361, 1531, 1721, 1933, 2153, 2417, 2713,
                                                  3041, 3413, 3833, 4297, 4817, 5417, 6079, 6469 };
        int delays[32];
        std::copy (patch.fdnDelays.begin(), patch.fdnDelays.end(), delays);
        std::copy (std::begin (kDefaultTail), std::end (kDefaultTail), delays + 16);
        engine.setFDNBaseDelays (delays);
    }

    if (patch.modeSmear[0] >= 0.0f && ! sharedModeSmearHook_)
        engine.setDattorroModeSmear (patch.modeSmear[0], patch.modeSmear[1]);
    const std::array<float, 6>& share = preset != nullptr && hasPmbSmearShareOverride_ ? pmbSmearShareOverride_ : patch.pmbSmearShare;
    for (int b = 0; b < static_cast<int> (share.size()); ++b)
        engine.setPmbModeSmearBandShare (b, share[static_cast<size_t> (b)]);

    // The Dattorro density allpasses' jitter over the shared config's, which applyEngineConfig sets
    // for every voice just before this (so a row-less voice has its own, never the last row's).
    if (patch.densityJitter >= 0.0f && ! sharedDensityJitterHook_)
        engine.setDattorroDensityJitter (patch.densityJitter);

    // The band width stage replaces the engine's one-pole width bands: theirs go to unity
    // (the legacy single multiply by Width) whenever the stage plays.
    if (StereoBands::playing (stereoBandsFor (preset)))
        engine.setWidthBands (1.0f, 1.0f, 1.0f);

    // The ParallelMultiband bands' in-loop allpass coefficients (every band, every voice: below 0
    // is the tank's own) and their levels over the shared row's.
    const bool hooked = preset != nullptr;
    const std::array<float, 6>& densifier = hooked && hasPmbDensifierOverride_ ? pmbDensifierOverride_ : patch.pmbDensifier;
    const std::array<float, 6>& level = hooked && hasPmbLevelOverride_ ? pmbLevelOverride_ : patch.pmbLevel;
    for (int b = 0; b < 6; ++b)
    {
        engine.setPmbDensifierCoeff (b, densifier[static_cast<size_t> (b)]);
        if (const float m = level[static_cast<size_t> (b)]; m != 1.0f)
            engine.setPmbBand (b, engine.getPmbBandT60 (b), engine.getPmbBandLevel (b) * m, engine.getPmbBandDirect (b),
                               engine.getPmbBandWidth (b));
    }

    // Octave decay: each octave of whichever per-octave table the engine plays, times its
    // multiplier; the ParallelMultiband bands take the geometric mean of the octaves they span.
    const std::array<float, 9>& octave = preset != nullptr && hasOctaveDecayOverride_ ? octaveDecayOverride_ : patch.octaveDecay;
    if (std::all_of (octave.begin(), octave.end(), [] (float m) { return m == 1.0f; }))
        return;
    for (int k = 0; k < static_cast<int> (octave.size()); ++k)
    {
        const float m = octave[static_cast<size_t> (k)];
        if (m == 1.0f)
            continue;
        if (engine.isDattorroOctaveT60Active())
            engine.setDattorroOctaveT60 (k, engine.getDattorroOctaveT60 (k) * m);
        if (engine.isAccurateHallOctaveT60Active())
            engine.setAccurateHallOctaveT60 (k, engine.getAccurateHallOctaveT60 (k) * m);
        if (engine.isDenseHallOctaveT60Active())
            engine.setDenseHallOctaveT60 (k, engine.getDenseHallOctaveT60 (k) * m);
    }
    // Bands <120 / 120-350 / 350-1k / 1k-3k / 3k-8k / >8k against octaves 63 ... 16k.
    static constexpr int kBandOctaves[6][2] = { { 0, 0 }, { 1, 2 }, { 3, 3 }, { 4, 5 }, { 6, 6 }, { 7, 8 } };
    for (int b = 0; b < 6; ++b)
    {
        const float m = std::sqrt (octave[static_cast<size_t> (kBandOctaves[b][0])] * octave[static_cast<size_t> (kBandOctaves[b][1])]);
        if (m != 1.0f)
            engine.setPmbBand (b, engine.getPmbBandT60 (b) * m, engine.getPmbBandLevel (b), engine.getPmbBandDirect (b),
                               engine.getPmbBandWidth (b));
    }
}

void SREngineCore::installDecayCalibration (const FactoryPreset* preset) noexcept
{
    const float* shown = preset != nullptr ? decayShownFor (preset->name) : nullptr;
    decayAlgorithm_ = shown != nullptr ? resolveAlgorithm (preset->algorithm) : -1;
    if (shown == nullptr)
        return;
    const ParamDesc& d = paramDesc (Decay);
    decayShown_  = dspFromPlain (d, *shown);
    decayEngine_ = dspFromPlain (d, preset->decay);
}

float SREngineCore::engineDecay() const noexcept
{
    const float decay = p (Decay);
    if (decayAlgorithm_ != algorithm())
        return decay;
    // Exact at the reading itself whatever the engine flags make of the division, as the
    // damping scaler's C == S is (DampingScaler.hpp): the voice sounds as it did.
    return decay == decayShown_ ? decayEngine_ : decayEngine_ * (decay / decayShown_);
}

void SREngineCore::installEarlyField (const FactoryPreset* preset) noexcept
{
    // The input is shared, so the field already has the whole history.
    auto config = earlyFieldConfigFor (preset);
    if (!hasEarlyFieldOverride_ && room_ != RoomVoicing::Factory && preset && preset->name == kBigDrumRoomBase)
    {
        // The cluster is separate from the supporting reflection.
        config.burstDb = -20.0f;
        config.burstStartMs = 53.0f;
        config.burstMs = 7.0f;
        config.burstLowpassHz = 3800.0f;
        if (room_ == RoomVoicing::Matched)
        {
            config.directDb = -31.035f;
            config.burstLowpassHz = 2400.0f;
        }
    }
    field_.field.configure (config);
    field_.needsSnap = true;
}

void SREngineCore::renderWet (float* left, float* right, int numSamples) noexcept
{
    if (! own_.active)
    {
        // The field's pre path feeds the engine, whose output stage then covers it; its post
        // path is added after the engine (addEarlyField).
        if (const EarlyField& field = field_.field; field.enabled())
            field.preEngine (earlyInput_, left, right, numSamples);
        engine_.process (left, right, numSamples);
        return;
    }
    if (isSectionAlgorithm (own_.algorithm))
        own_.sections.process (left, right, left, right, numSamples);
    else
        own_.nonLin.process (left, right, left, right, numSamples);
    own_.shell.process (left, right, numSamples);
}

void SREngineCore::addEarlyField (float* left, float* right, int numSamples) noexcept
{
    if (! fieldPostPlays())
        return;                                    // no field: the wet is the engine's alone
    field_.field.renderPost (earlyInput_, earlyInL_.data(), earlyInR_.data(), numSamples);
    field_.shell.process (earlyInL_.data(), earlyInR_.data(), numSamples);
    for (int i = 0; i < numSamples; ++i)
    {
        left[i]  += earlyInL_[static_cast<size_t> (i)];
        right[i] += earlyInR_[static_cast<size_t> (i)];
    }
}

void SREngineCore::processBlock (const float* const* in, float* const* out,
                                 int numChannels, int numSamples) noexcept
{
    srverb::ScopedFlushDenormals noDenormals;

    if (numSamples <= 0 || numChannels <= 0 || out == nullptr || in == nullptr)
        return;

    if (preparedBlockSize_ <= 0)
    {
        // Not prepared. The host contract says this cannot happen, but leaving
        // the output untouched would hand the host whatever was in the buffer;
        // pass the input through instead, which is the least surprising thing a
        // reverb can do with no state.
        const size_t passBytes = static_cast<size_t> (numSamples) * sizeof (float);
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const float* source = in[ch];
            if (out[ch] != nullptr && source != nullptr && out[ch] != source)
                std::memcpy (out[ch], source, passBytes);
        }
        return;
    }
    // Defensive clamp; the shell sizes the scratch to the host's declared maximum
    // block, but some hosts overshoot on tempo-sync edge cases. Cap at
    // preparedBlockSize_ so the worst case is a partially-processed block rather
    // than an overrun; the unprocessed tail is zeroed so the host never sees
    // stale data past the boundary.
    if (numSamples > preparedBlockSize_)
    {
        for (int ch = 0; ch < numChannels; ++ch)
            if (out[ch] != nullptr)
                std::memset (out[ch] + preparedBlockSize_, 0,
                             static_cast<size_t> (numSamples - preparedBlockSize_) * sizeof (float));
        numSamples = preparedBlockSize_;
    }

    float* const left  = workL_.data();
    float* const right = workR_.data();
    const size_t bytes = static_cast<size_t> (numSamples) * sizeof (float);

    // Promote mono input to stereo before any other processing.
    std::memcpy (left,  in[0], bytes);
    std::memcpy (right, numChannels > 1 && in[1] != nullptr ? in[1] : in[0], bytes);

    // ---- Push parameter changes to the engine on edges only ----
    const int algoIdx = algorithm();
    if (algoIdx != cachedAlgorithm_)
    {
        cachedAlgorithm_ = algoIdx;
        if (isOwnAlgorithm (algoIdx))
        {
            // A fresh start, nothing to fade: an idle voice, or one a host reset or
            // re-prepare (which drop the cache) left playing another own engine. A
            // voice already on this engine stays as it is.
            if (! own_.active || own_.algorithm != resolveAlgorithm (algoIdx))
                armOwnVoice (true);
        }
        else
        {
            if (own_.active)
            {
                // A fresh start back on the shared engine (after a re-prepare or a
                // host reset): it sat idle while its own voice rendered, and a
                // re-prepare does not clear it, so what it holds is stale.
                own_.active = false;
                engine_.clearAllBuffers();
            }
            engine_.setAlgorithm (algoIdx);
        }
    }

    // Pre-delay (with optional tempo sync)
    float preDelayMs = p (Predelay);
    const int syncIndex = static_cast<int> (p (PredelaySync));
    if (syncIndex > 0)
    {
        static constexpr float kNoteBeats[] = { 0.125f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f };
        const float beats = kNoteBeats[syncIndex - 1];
        if (hostBpmValid_ && hostBpm_ > 0.0)
            preDelayMs = std::clamp (60000.0f / static_cast<float> (hostBpm_) * beats, 0.0f, 250.0f);
    }
    if (preDelayMs != lastPreDelayMs_)
    {
        lastPreDelayMs_ = preDelayMs;
        engine_.setPreDelay (preDelayMs);
    }

    auto pushIfChanged = [] (float& last, float current, auto setter) {
        if (current != last) { last = current; setter (current); }
    };

    // ── Macro / morph layer ── folded into the base values below so they layer
    // on every space. Tone = spectral tilt; Character = movement/grit. Defaults
    // (0, 0) -> factor 1.0 / +0.0 -> effective == base -> bit-null.
    const float tone = p (Tone);
    const float chr  = p (Character);
    const float toneTreble = toneTrebleFactor (tone);
    const float toneHiCut  = toneHiCutFactor (tone);
    const DampingKnobs knobs = dampingKnobs (toneTreble);

    pushIfChanged (lastDecaySec_,  engineDecay(), [this] (float v) { engine_.setDecayTime (v); });
    pushIfChanged (lastSize_,      p (Size),   [this] (float v) { engine_.setSize (v); });
    pushIfChanged (lastDamping_,   p (Damping) * toneTreble, [this] (float v) {
        engine_.setTrebleMultiply (v);
        // setTrebleMultiply writes FDNReverb::trebleMultiply_, which the loop
        // never reads; setAirTrebleMultiply is what drives the per-line gHigh.
        engine_.setAirTrebleMultiply (v);
    });
    pushIfChanged (lastBassMult_,  p (BassMult),  [this] (float v) { engine_.setBassMultiply (v); });
    pushIfChanged (lastMidMult_,   p (MidMult),   [this] (float v) { engine_.setMidMultiply (v); });
    pushIfChanged (lastSubMult_,   p (SubMult),   [this] (float v) { engine_.setSubMultiply (v); });
    pushIfChanged (lastHiMidMult_, p (HiMidMult), [this] (float v) { engine_.setHiMidMultiply (v); });
    pushIfChanged (lastCrossoverSub_, p (CrossoverSub), [this] (float v) { engine_.setSubCrossoverFreq (v); });
    pushIfChanged (lastCrossoverAir_, p (CrossoverAir), [this] (float v) { engine_.setAirCrossoverFreq (v); });
    pushIfChanged (lastShaperDepth_, p (TransientShaper), [this] (float v) { engine_.setShaperDepth (v); });
    pushIfChanged (lastShaperTime_,  p (ShaperTime),  [this] (float v) { engine_.setShaperTimeMs (v); });
    pushIfChanged (lastShaperXover_, p (ShaperXover), [this] (float v) { engine_.setShaperXoverHz (v); });
    pushIfChanged (lastShaperSens_,  p (ShaperSens),  [this] (float v) { engine_.setShaperSens (v); });
    pushIfChanged (lastInputSubGain_,  p (InputSubGain),  [this] (float v) { engine_.setInputSubGainDb (v); });
    pushIfChanged (lastInputMidGain_,  p (InputMidGain),  [this] (float v) { engine_.setInputMidGainDb (v); });
    pushIfChanged (lastInputHighGain_, p (InputHighGain), [this] (float v) { engine_.setInputHighGainDb (v); });
    pushIfChanged (lastCrossover_,     p (Crossover),     [this] (float v) { engine_.setCrossoverFreq (v); });
    pushIfChanged (lastHighCrossover_, p (HighCrossover), [this] (float v) { engine_.setHighCrossoverFreq (v); });
    pushIfChanged (lastBassChoke_,     p (BassChoke),     [this] (float v) { engine_.setBassChokeHz (v); });
    pushIfChanged (lastSaturation_,    std::clamp (p (Saturation) + chr * 0.35f, 0.0f, 1.0f), [this] (float v) { engine_.setSaturation (v); });
    pushIfChanged (lastDiffusion_,     p (Diffusion),     [this] (float v) { engine_.setDiffusion (v); });
    pushIfChanged (lastTonalCorr_,     p (TonalCorrection), [this] (float v) { engine_.setTonalCorrection (v >= 0.5f); });
    pushIfChanged (lastModDepth_,      std::clamp (p (ModDepth) + chr * 0.5f, 0.0f, 1.0f), [this] (float v) { engine_.setModDepth (v); });
    pushIfChanged (lastModRate_,       p (ModRate),       [this] (float v) { engine_.setModRate (v); });
    pushIfChanged (lastTailSpinDepth_, p (TailSpinDepth), [this] (float v) { engine_.setTailSpinDepth (v); });
    pushIfChanged (lastTailSpinRate_,  p (TailSpinRate),  [this] (float v) { engine_.setTailSpinRate (v); });
    pushIfChanged (lastERSize_,        p (ErSize),        [this] (float v) { engine_.setERSize (v); });
    pushIfChanged (lastERLevel_,       p (ErLevel),       [this] (float v) { engine_.setERLevel (v); });
    pushIfChanged (lastERBoost_,       p (ErBoost),       [this] (float v) { engine_.setEREarlyBoost (v); });
    // The QuadTank hi-mid and air multipliers override Treble above the high crossover; the
    // scaler carries the damping card into them (the raw values at the voice's own knobs).
    const DampingScaler& scaler = scaler_;
    pushIfChanged (lastQtHiMidMult_, scaler.quadMultiplier (p (QtHimidMult), DampingScaler::kQuadHiMidHz, knobs),
                   [this] (float v) { engine_.setQuadHiMidMultiply (v); });
    pushIfChanged (lastQtAirMult_,   scaler.quadMultiplier (p (QtAirMult), DampingScaler::kQuadAirHz, knobs),
                   [this] (float v) { engine_.setQuadAirMultiply (v); });
    pushIfChanged (lastERRise_,        p (ErRise),        [this] (float v) { engine_.setEROnsetRiseMs (v); });
    // ER-bus shelves take both gains at once; push if EITHER changed.
    {
        const float lo = p (ErBusLowGain), hi = p (ErBusHighGain);
        if (lo != lastERBusLow_ || hi != lastERBusHigh_)
        {
            lastERBusLow_ = lo; lastERBusHigh_ = hi;
            engine_.setERBusShelves (lo, hi);
        }
    }
    pushIfChanged (lastTankLevel_,   p (TankLevel),   [this] (float v) { engine_.setTankOutputLevel (v); });
    pushIfChanged (lastTankSplitHz_, p (TankSplitHz), [this] (float v) { engine_.setTankSplitHz (v); });
    pushIfChanged (lastERStereoNeutral_, p (ErStereoNeutral), [this] (float v) { engine_.setERStereoNeutral (v >= 0.5f); });
    pushIfChanged (lastERDecorr_,    p (ErDecorr),    [this] (float v) { engine_.setERDecorr (v); });
    pushIfChanged (lastXTalk_,       p (Xtalk),       [this] (float v) { engine_.setOutputCrossTalk (v); });
    {
        const bool  mbEn = p (MbEnable) >= 0.5f;
        const float mbLo = p (MbLowDecay);
        const float mbMi = p (MbMidDecay);
        const float mbHi = p (MbHighDecay);
        if (mbEn != lastMbEnable_) { lastMbEnable_ = mbEn; engine_.setMultibandEnabled (mbEn); }
        if (mbLo != lastMbLow_ || mbMi != lastMbMid_ || mbHi != lastMbHigh_)
        {
            lastMbLow_ = mbLo; lastMbMid_ = mbMi; lastMbHigh_ = mbHi;
            engine_.setMultibandDecays (mbLo, mbMi, mbHi);
        }
    }
    pushIfChanged (lastLoCut_, p (LoCut), [this] (float v) { engine_.setLoCut (v); });
    pushIfChanged (lastHiCut_, effectiveHiCut (p (HiCut), toneHiCut), [this] (float v) { engine_.setHiCut (v); });
    pushIfChanged (lastHiCutShelfDb_, p (HiCutShelfDb), [this] (float v) { engine_.setHiCutShelfGainDb (v); });

    pushIfChanged (lastPteqBand0Gain_, p (PteqBand0GainDb),
                   [this] (float v) { engine_.setPostTankEQBand (0, pteqBandFreq_[0], pteqBandQ_[0], v); pteqGainOverrides_[0] = true; });
    pushIfChanged (lastPteqBand1Gain_, p (PteqBand1GainDb),
                   [this] (float v) { engine_.setPostTankEQBand (1, pteqBandFreq_[1], pteqBandQ_[1], v); pteqGainOverrides_[1] = true; });
    pushIfChanged (lastPteqBand2Gain_, p (PteqBand2GainDb),
                   [this] (float v) { engine_.setPostTankEQBand (2, pteqBandFreq_[2], pteqBandQ_[2], v); pteqGainOverrides_[2] = true; });
    pushIfChanged (lastPteqBand3Gain_, p (PteqBand3GainDb),
                   [this] (float v) { engine_.setPostTankEQBand (3, pteqBandFreq_[3], pteqBandQ_[3], v); pteqGainOverrides_[3] = true; });

    pushIfChanged (lastPostBandSub_,    p (PostBandSubDb),
                   [this] (float v) { engine_.setPostTankBandTrimGainDb (0, v); });
    pushIfChanged (lastPostBandLowMid_, p (PostBandLowmidDb),
                   [this] (float v) { engine_.setPostTankBandTrimGainDb (1, v); });
    pushIfChanged (lastPostBandMidHi_,  p (PostBandMidhiDb),
                   [this] (float v) { engine_.setPostTankBandTrimGainDb (2, v); });
    pushIfChanged (lastPostBandAir_,    p (PostBandAirDb),
                   [this] (float v) { engine_.setPostTankBandTrimGainDb (3, v); });

    auto pushEDT = [this] (int region, float& lastAtk, float& lastTau, int atkId, int tauId) {
        const float atk = p (atkId);
        const float tau = p (tauId);
        if (atk != lastAtk || tau != lastTau) {
            engine_.setPerBandEDTShape (region, atk, tau);
            lastAtk = atk;
            lastTau = tau;
        }
    };
    pushEDT (0, lastEDTSubAtk_,    lastEDTSubTau_,    EdtSubAttackDb,    EdtSubTauMs);
    pushEDT (1, lastEDTLowMidAtk_, lastEDTLowMidTau_, EdtLowmidAttackDb, EdtLowmidTauMs);
    pushEDT (2, lastEDTMidHiAtk_,  lastEDTMidHiTau_,  EdtMidhiAttackDb,  EdtMidhiTauMs);
    pushEDT (3, lastEDTAirAtk_,    lastEDTAirTau_,    EdtAirAttackDb,    EdtAirTauMs);

    {
        const float pHz = p (InLoopPeakHz);
        const float pQ  = p (InLoopPeakQ);
        const float pDb = p (InLoopPeakDb);
        if (pHz != lastInLoopPeakHz_ || pQ != lastInLoopPeakQ_ || pDb != lastInLoopPeakDb_)
        {
            engine_.setFDNInLoopPeaking (pHz, pQ, pDb);
            lastInLoopPeakHz_ = pHz;
            lastInLoopPeakQ_  = pQ;
            lastInLoopPeakDb_ = pDb;
        }
    }

    {
        const float fastFc = p (BassShelfFastFc);
        const float slowFc = p (BassShelfSlowFc);
        const float fastDb = p (BassShelfFastDb);
        const float slowDb = p (BassShelfSlowDb);
        const float trans  = p (BassShelfTransitionMs);
        if (fastFc != lastBassShelfFastFc_ || slowFc != lastBassShelfSlowFc_
            || fastDb != lastBassShelfFastDb_ || slowDb != lastBassShelfSlowDb_
            || trans  != lastBassShelfTransition_)
        {
            engine_.setFDNDualBassShelf (fastFc, slowFc, fastDb, slowDb, trans);
            lastBassShelfFastFc_     = fastFc;
            lastBassShelfSlowFc_     = slowFc;
            lastBassShelfFastDb_     = fastDb;
            lastBassShelfSlowDb_     = slowDb;
            lastBassShelfTransition_ = trans;
        }
    }

    pushIfChanged (lastWidth_,     p (Width),     [this] (float v) { engine_.setWidth (v); });
    pushIfChanged (lastGainTrim_,  p (GainTrim),  [this] (float v) { engine_.setGainTrim (v); });
    if (own_.active)
        pushOwnParameters (own_, preDelayMs, toneTreble, toneHiCut);
    if (fieldPostPlays())
        pushFieldParameters (field_, toneHiCut);
    pushIfChanged (lastMonoBelow_, p (MonoBelow), [this] (float v) { engine_.setMonoBelow (v); });
    pushIfChanged (lastMonoBelowDepth_, p (MonoBelowDepth), [this] (float v) { engine_.setMonoBelowDepth (v); });

    pushIfChanged (lastDpvHfShelfDb_,    p (DpvHfShelfDb),      [this] (float v) { engine_.setDpvHfShelfGainDb   (v); });
    pushIfChanged (lastDpvHfShelfHz_,    p (DpvHfShelfHz),      [this] (float v) { engine_.setDpvHfShelfFreqHz   (v); });
    pushIfChanged (lastDpvStructHfDamp_, p (DpvStructHfDampHz), [this] (float v) { engine_.setDpvStructHfDampHz  (v); });
    pushIfChanged (lastDpvBoxCutDb_,     p (DpvBoxCutDb),       [this] (float v) { engine_.setDpvBoxCutGainDb    (v); });
    pushIfChanged (lastDpvBoxCutHz_,     p (DpvBoxCutHz),       [this] (float v) { engine_.setDpvBoxCutFreqHz    (v); });
    pushIfChanged (lastDpvBassShelfDb_,  p (DpvBassShelfDb),    [this] (float v) { engine_.setDpvBassShelfGainDb (v); });
    pushIfChanged (lastDpvBassShelfHz_,  p (DpvBassShelfHz),    [this] (float v) { engine_.setDpvBassShelfFreqHz (v); });

    // The per-band decay tables the damping card does not reach on its own.
    if (! own_.active)
        scaler_.update (engine_, algoIdx, knobs, numSamples);

    // Mix: bus mode forces 100 % wet. The mix smoother lives on the shell so the
    // dry is added AFTER the engine and stays correlated with it.
    const bool busMode = p (BusMode) >= 0.5f;
    const float mixVal = busMode ? 1.0f : p (Mix);
    pushIfChanged (lastMix_, mixVal, [this] (float v) { mixSmoother_.setTarget (v); });

    const bool freezeNow = p (Freeze) >= 0.5f;
    if (! haveLastFreeze_ || freezeNow != lastFreeze_)
    {
        engine_.setFreeze (freezeNow);
        lastFreeze_     = freezeNow;
        haveLastFreeze_ = true;
    }

    const bool gateEnabledNow = p (GateEnabled) >= 0.5f;
    if (! haveLastGateEnabled_ || gateEnabledNow != lastGateEnabled_)
    {
        engine_.setNonLinearGateEnabled (gateEnabledNow);
        lastGateEnabled_     = gateEnabledNow;
        haveLastGateEnabled_ = true;
    }

    // Save the dry input BEFORE the engine consumes it. The engines output
    // WET-ONLY, so the dry/wet mix is applied here after the engine — this
    // keeps the dry correlated and eliminates the +3 dB midpoint swell that
    // equal-power blending of separate dries produced.
    std::memcpy (dryBufL_.data(), left,  bytes);
    std::memcpy (dryBufR_.data(), right, bytes);

    // The early field's input takes the block before the engine reads it, whichever field
    // plays. Frozen, it fades to silence (and back after): the fields hear nothing new while
    // the engine holds its tail, and drain over their windows. An engine that cannot hold its
    // tail (algorithmFreezes) keeps its field listening too, so Freeze acts on all of it or nothing.
    earlyInput_.write (left, right, numSamples, freezeNow && algorithmFreezes (algorithm()));

    renderWet (left, right, numSamples);

    // The early field's post path, through its output stage.
    addEarlyField (left, right, numSamples);

    // The voice's band width stage on the summed wet. No row leaves it untouched.
    stereoBands_.process (left, right, numSamples);

    // The voice's octave trim on the summed wet. A flat one leaves it untouched.
    octaveTrim_.process (left, right, numSamples);

    // The voice's band limit after it. No row leaves the wet untouched.
    bandLimit_.process (left, right, numSamples);

    // ---- Wet ducking ----
    // Sidechained off the dry snapshot. Depth 0 -> ReverbDucker early-outs and
    // the wet is untouched, so non-ducked voices stay bit-identical.
    {
        ducker_.setDepth (p (Duck));
        ducker_.process (dryBufL_.data(), dryBufR_.data(), left, right, numSamples);
    }

    // ---- Dry/wet mix ----
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const float mix = mixSmoother_.next();
            const float wetGain = std::sin (mix * kHalfPi);
            const float dryGain = std::cos (mix * kHalfPi);
            const size_t idx = static_cast<size_t> (i);
            left[i]  = dryBufL_[idx] * dryGain + left[i]  * wetGain;
            right[i] = dryBufR_[idx] * dryGain + right[i] * wetGain;
        }
    }

    writeOut (out, numChannels, left, right, numSamples);
}

void SREngineCore::writeOut (float* const* out, int numChannels,
                             const float* left, const float* right, int numSamples) noexcept
{
    const size_t bytes = static_cast<size_t> (numSamples) * sizeof (float);
    if (out[0] != nullptr) std::memcpy (out[0], left, bytes);
    if (numChannels > 1 && out[1] != nullptr) std::memcpy (out[1], right, bytes);
    // Anything above the second output channel is silence.
    for (int ch = 2; ch < numChannels; ++ch)
        if (out[ch] != nullptr) std::memset (out[ch], 0, bytes);
}

} // namespace srverb
