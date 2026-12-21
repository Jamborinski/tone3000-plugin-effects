#include "Processor.h"

#include <atomic>
#include <cmath>
#include <cstring>

#include "AppData.h"
#include "LegacyParamIds.h"

// #############################
// STATE PERSISTENCE
// #############################

// Machine-wide user settings.
// Shared PropertiesFile for preferences that belong to the machine, not the
// session/preset (multi-core processing, the default A2 size for new
// blocks, and the machine defaults for the calibration and oversampling
// parameters). Same app-data root as PresetManager (AppData.h).
namespace {

constexpr auto kMultiCoreKey = "multiCore";
constexpr auto kNamSlimSizeDefaultKey = "namSlimSizeDefault";

// Plugin Settings parameters that double as machine-wide defaults (see
// Processor.h, isMachineDefaultParameter). Each is stored under its
// parameter id.
constexpr const char* kMachineDefaultParameterIds[] = {"calibrateInput", "inputCalibrationLevel",
                                                       "osEnabled", "osFactor"};

// Process-wide test switch for the constructor's seeding (see
// disableMachineDefaultParametersForTesting).
std::atomic<bool> machineDefaultParametersEnabled{true};

// Magic prefix for the binary ValueTree state format (see getStateInformation).
constexpr char kStateMagic[] = {'T', '3', 'K', 'B'};

// Bump when the TONE3000State tree changes shape. Readers ignore state from a
// newer schema rather than guessing at it.
// v2 (2026-10-20, optimization-findings Stage 1): model payloads moved out of
// the per-block ModelCache into a root-level ModelLibrary node; block cache
// entries carry a model ref instead of a duplicated copy (the host state used
// to embed ~8 MB per block, ×4 on a dual-mono rig). v1 trees (payloads
// embedded per block) still load: resolveModelRefs passes bare `data` entries
// through untouched.
constexpr int kStateSchemaVersion = 2;

juce::PropertiesFile::Options userSettingsOptions() {
  juce::PropertiesFile::Options options;
  // getDefaultFile() uses applicationName as the filename stem. "preferences"
  // keeps this store distinct from the standalone holder's TONE3000.settings
  // in the same folder: two PropertiesFile instances on one file clobber each
  // other, since each save rewrites the whole file from its in-memory copy.
  options.applicationName = "preferences";
  options.filenameSuffix = ".settings";
  // Only read when folderName is relative; set so getDefaultFile() accepts
  // the options at all on macOS / iOS (it asserts on the legacy default).
  options.osxLibrarySubFolder = "Application Support";
  // The data root as an absolute path (getDefaultFile() takes one verbatim),
  // so the file sits beside the presets and the stash on every platform,
  // including the App Group container on iOS.
  options.folderName = t3k::appdata::root().getFullPathName();
  return options;
}

// Save now and say so when it fails: with an unwritable app-data folder,
// settings silently vanish on every relaunch, and the log's startup snapshot
// ("exists=no" forever) is the only trace (github issue #76). The
// constructor heals the folder (see ensureWritableDir); this keeps the
// write itself honest.
void saveSettingsOrLog(juce::PropertiesFile& settings) {
  if (!settings.saveIfNeeded())
    juce::Logger::writeToLog("[Processor] Couldn't write the settings file: " +
                             settings.getFile().getFullPathName());
}

}  // namespace

juce::File TONE3000Processor::getSettingsFile() {
  return userSettingsOptions().getDefaultFile();
}

juce::PropertiesFile::Options TONE3000Processor::uiPreferencesOptions() {
  // Same folder as the shared settings, own file: the native UI's per-machine
  // preferences get written by the editor on every toggle, and two
  // PropertiesFile instances must never share a file.
  auto options = userSettingsOptions();
  options.applicationName = "ui-preferences";
  return options;
}

bool TONE3000Processor::readPersistedMultiCoreEnabled() {
  return juce::PropertiesFile(userSettingsOptions()).getBoolValue(kMultiCoreKey, true);
}

double TONE3000Processor::readPersistedNamSlimSizeDefault() {
  // 0.0 = lite, the shipped default (see ChainBlock::namSlimSize).
  return juce::jlimit(
      0.0, 1.0,
      juce::PropertiesFile(userSettingsOptions()).getDoubleValue(kNamSlimSizeDefaultKey, 0.0));
}

void TONE3000Processor::setMultiCoreEnabled(bool enabled, bool persist) {
  if (multiCoreEnabled.load() == enabled)
    return;

  // No fade, no lock: the flag only picks serial vs. parallel scheduling for
  // the next callback, and both schedules produce bit-identical audio.
  multiCoreEnabled.store(enabled);
  if (persist) {
    juce::PropertiesFile settings(userSettingsOptions());
    settings.setValue(kMultiCoreKey, enabled);
    saveSettingsOrLog(settings);
  }

  juce::Logger::writeToLog(juce::String("[Processor] Multi-core processing ") +
                           (enabled ? "enabled" : "disabled"));
  bumpChainRevision();
}
void TONE3000Processor::setNamSlimSizeDefault(double slimSize) {
  slimSize = juce::jlimit(0.0, 1.0, slimSize);
  if (namSlimSizeDefault.load() == slimSize)
    return;

  // No fade, no lock: loaded engines are untouched (each block owns its
  // size); this only decides what loadTone stamps on the next new block.
  namSlimSizeDefault.store(slimSize);
  juce::PropertiesFile settings(userSettingsOptions());
  settings.setValue(kNamSlimSizeDefaultKey, slimSize);
  saveSettingsOrLog(settings);

  juce::Logger::writeToLog("[Processor] Default NAM A2 size set to " + juce::String(slimSize));
  bumpChainRevision();
}

bool TONE3000Processor::isMachineDefaultParameter(const juce::String& paramId) {
  for (const auto* id : kMachineDefaultParameterIds)
    if (paramId == id)
      return true;
  return false;
}

void TONE3000Processor::disableMachineDefaultParametersForTesting() {
  machineDefaultParametersEnabled.store(false);
}

void TONE3000Processor::writeMachineDefaultParameter(juce::PropertySet& settings,
                                                     const juce::String& paramId) const {
  auto* p = parameters.getParameter(paramId);
  if (p == nullptr)
    return;
  settings.setValue(paramId, static_cast<double>(p->convertFrom0to1(p->getValue())));
}

void TONE3000Processor::applyMachineDefaultParameters(const juce::PropertySet& settings) {
  juce::String applied;
  for (const auto* id : kMachineDefaultParameterIds) {
    if (!settings.containsKey(id))
      continue;
    auto* p = parameters.getParameter(id);
    if (p == nullptr)
      continue;
    // Out-of-range file values (a hand edit, a future build's wider range)
    // clamp to the parameter's own range through convertTo0to1.
    const auto denormalised = static_cast<float>(settings.getDoubleValue(id));
    p->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, p->convertTo0to1(denormalised)));
    applied << (applied.isEmpty() ? "" : ", ") << id << "=" << settings.getValue(id);
  }
  if (applied.isNotEmpty())
    juce::Logger::writeToLog("[Processor] Machine defaults applied: " + applied);
}

void TONE3000Processor::persistParameterAsMachineDefault(const juce::String& paramId) {
  // Only the Settings-page set: a stray id here would turn a tone parameter
  // into a machine-wide default.
  if (!isMachineDefaultParameter(paramId)) {
    jassertfalse;
    return;
  }
  juce::PropertiesFile settings(userSettingsOptions());
  writeMachineDefaultParameter(settings, paramId);
  saveSettingsOrLog(settings);
}

void TONE3000Processor::seedMachineDefaultParameters() {
  if (!machineDefaultParametersEnabled.load())
    return;
  // Nothing on disk yet: a fresh install runs on the parameter defaults.
  if (!getSettingsFile().existsAsFile())
    return;
  applyMachineDefaultParameters(juce::PropertiesFile(userSettingsOptions()));
}

juce::ValueTree TONE3000Processor::serializeBlockSettings(const ChainBlock& block) {
  juce::ValueTree blockState("ChainBlock");

  blockState.setProperty("id", juce::String(block.id), nullptr);
  blockState.setProperty("type", chainBlockTypeToString(block.type), nullptr);
  blockState.setProperty("enabled", block.enabled, nullptr);
  blockState.setProperty("normalize", block.normalizeEnabled, nullptr);
  blockState.setProperty("slimSize", block.namSlimSize, nullptr);
  blockState.setProperty("irStereo", block.irStereoEnabled, nullptr);
  blockState.setProperty("inputGain", block.inputGainNormalized, nullptr);
  blockState.setProperty("outputGain", block.outputGainNormalized, nullptr);
  blockState.setProperty("mix", block.mixNormalized, nullptr);

  if (block.type != ChainBlockType::INSERT) {
    blockState.setProperty("toneId", block.toneId, nullptr);
    blockState.setProperty("toneJson", block.toneJson, nullptr);
    blockState.setProperty("activeModelId", block.activeModelId, nullptr);
    blockState.appendChild(block.eq.toValueTree(), nullptr);

    if (block.type == ChainBlockType::NAM_AMP) {
      blockState.appendChild(block.ampFilter.toValueTree(), nullptr);
      blockState.appendChild(block.ampToneStack.toValueTree(), nullptr);
      blockState.appendChild(block.ampGraphicEq.toValueTree(), nullptr);
      blockState.appendChild(block.ampPowerTone.toValueTree(), nullptr);
      blockState.appendChild(block.ampEnhancer.toValueTree(), nullptr);
    }

    if (block.type == ChainBlockType::EFFECT) {
      blockState.setProperty("effectKind", effectKindToString(block.effectKind), nullptr);
      blockState.setProperty("delayTimeMs", block.delayTimeMs, nullptr);
      blockState.setProperty("delayFeedback", block.delayFeedback, nullptr);
      blockState.setProperty("delayBpm", block.delayBpm, nullptr);
      blockState.setProperty("delaySubdivision", block.delaySubdivision, nullptr);
      blockState.setProperty("delaySynced", block.delaySynced, nullptr);
      blockState.setProperty("tremoloRateHz", block.tremoloRateHz, nullptr);
      blockState.setProperty("tremoloDepth", block.tremoloDepth, nullptr);
      blockState.setProperty("tremoloTone", block.tremoloTone, nullptr);
      blockState.setProperty("tremoloSpread", block.tremoloSpread, nullptr);
      blockState.setProperty("tremoloWave", block.tremoloWave, nullptr);
      blockState.setProperty("tremoloWaveV2", block.tremoloWave, nullptr);
      blockState.setProperty("ampTremoloStyle", (double)block.ampTremoloStyle, nullptr);
      blockState.setProperty("ampTremoloRateHz", block.ampTremoloRateHz, nullptr);
      blockState.setProperty("ampTremoloDepth", block.ampTremoloDepth, nullptr);
      blockState.setProperty("ampTremoloGainDb", block.ampTremoloGainDb, nullptr);
      blockState.setProperty("waveLevel", block.waveLevel, nullptr);
      blockState.setProperty("waveShape", block.waveShape, nullptr);
      blockState.setProperty("waveMode", (double)block.waveMode, nullptr);
      blockState.setProperty("waveBurstRate", block.waveBurstRate, nullptr);
      blockState.setProperty("waveBurstMs", block.waveBurstMs, nullptr);
      blockState.setProperty("volume", block.volume, nullptr);
      blockState.setProperty("chorusRateHz", block.chorusRateHz, nullptr);
      blockState.setProperty("chorusDepthMs", block.chorusDepthMs, nullptr);
      blockState.setProperty("compRatio", block.compRatio, nullptr);
      blockState.setProperty("compAttackMs", block.compAttackMs, nullptr);
      blockState.setProperty("compReleaseMs", block.compReleaseMs, nullptr);
      blockState.setProperty("compToneDb", block.compToneDb, nullptr);
      blockState.setProperty("compScHpHz", block.compScHpHz, nullptr);
      blockState.setProperty("compThresholdDb", block.compThresholdDb, nullptr);
      blockState.setProperty("compMode", block.compMode, nullptr);
      blockState.setProperty("compType", block.compType, nullptr);
      blockState.setProperty("delayDamping", block.delayDamping, nullptr);
      blockState.setProperty("delaySpread", block.delaySpread, nullptr);
      // The delay mode set (and compMbc) were on the LOAD side but never on the
      // SAVE side: compMode persisted across a restart while delayMode (and the
      // per-mode sigs / the shared Mod / Rate) quietly reset to defaults. This
      // asymmetry was the reported "mode not saved" bug -- every field the load
      // side reads now makes the round trip.
      blockState.setProperty("delayMode", block.delayMode, nullptr);
      blockState.setProperty("delayPing", block.delayPing, nullptr);
      blockState.setProperty("delayHeads", block.delayHeads, nullptr);
      blockState.setProperty("delayChip", block.delayChip, nullptr);
      blockState.setProperty("delayMod", block.delayMod, nullptr);
      blockState.setProperty("delayMmRateHz", block.delayMmRateHz, nullptr);
      blockState.setProperty("delayMagRateHz", block.delayMagRateHz, nullptr);
      blockState.setProperty("delayRateHz", block.delayRateHz, nullptr);
      blockState.setProperty("studioDelayMode", block.studioDelayMode, nullptr);
      blockState.setProperty("studioDelayTimeMs", block.studioDelayTimeMs, nullptr);
      blockState.setProperty("studioDelayFeedback", block.studioDelayFeedback, nullptr);
      blockState.setProperty("studioDelayTone", block.studioDelayTone, nullptr);
      blockState.setProperty("studioDelaySpread", block.studioDelaySpread, nullptr);
      blockState.setProperty("studioDelayMod", block.studioDelayMod, nullptr);
      blockState.setProperty("studioDelayDensity", block.studioDelayDensity, nullptr);
      blockState.setProperty("studioDelayDucking", block.studioDelayDucking, nullptr);
      blockState.setProperty("studioDelayEqLow", block.studioDelayEqLow, nullptr);
      blockState.setProperty("studioDelayDiffSize", block.studioDelayDiffSize, nullptr);
      blockState.setProperty("studioDelayColorDrive", block.studioDelayColorDrive, nullptr);
      blockState.setProperty("studioDelayColorAge", block.studioDelayColorAge, nullptr);
      blockState.setProperty("studioDelayStyle", block.studioDelayStyle, nullptr);
      blockState.setProperty("studioDelayTapA", block.studioDelayTapA, nullptr);
      blockState.setProperty("studioDelayTapB", block.studioDelayTapB, nullptr);
      blockState.setProperty("studioDelayTapC", block.studioDelayTapC, nullptr);
      blockState.setProperty("studioDelayTapD", block.studioDelayTapD, nullptr);
      blockState.setProperty("studioDelayModRate", block.studioDelayModRate, nullptr);
      blockState.setProperty("studioDelayDcBlock", block.studioDelayDcBlock, nullptr);
      blockState.setProperty("studioDelayWidth", block.studioDelayWidth, nullptr);
      blockState.setProperty("studioDelayAir", block.studioDelayAir, nullptr);
      blockState.setProperty("overdriveMode", block.overdriveMode, nullptr);
      blockState.setProperty("overdriveDrive", block.overdriveDrive, nullptr);
      blockState.setProperty("overdriveTone", block.overdriveTone, nullptr);
      blockState.setProperty("overdriveLevel", block.overdriveLevel, nullptr);
      blockState.setProperty("retroReverbMode", block.retroReverbMode, nullptr);
      blockState.setProperty("retroReverbDecay", block.retroReverbDecay, nullptr);
      blockState.setProperty("retroReverbPre", block.retroReverbPre, nullptr);
      blockState.setProperty("retroReverbDiffusion", block.retroReverbDiffusion, nullptr);
      blockState.setProperty("retroReverbCrossover", block.retroReverbCrossover, nullptr);
      blockState.setProperty("retroReverbTreble", block.retroReverbTreble, nullptr);
      blockState.setProperty("retroReverbMid", block.retroReverbMid, nullptr);
      blockState.setProperty("retroReverbBass", block.retroReverbBass, nullptr);
      blockState.setProperty("retroReverbModRate", block.retroReverbModRate, nullptr);
      blockState.setProperty("retroReverbModDepth", block.retroReverbModDepth, nullptr);
      blockState.setProperty("retroReverbDirt", block.retroReverbDirt, nullptr);
      blockState.setProperty("retroReverbWidth", block.retroReverbWidth, nullptr);
      blockState.setProperty("retroReverbAlt", block.retroReverbAlt, nullptr);
      // StudioCompressor (EffectKind::StudioCompressor) -- all stored 0..1 except mode.
      blockState.setProperty("studioCompressorMode", block.studioCompressorMode, nullptr);
      blockState.setProperty("studioCompressorThreshold", block.studioCompressorThreshold, nullptr);
      blockState.setProperty("studioCompressorRatio", block.studioCompressorRatio, nullptr);
      blockState.setProperty("studioCompressorAttack", block.studioCompressorAttack, nullptr);
      blockState.setProperty("studioCompressorRelease", block.studioCompressorRelease, nullptr);
      blockState.setProperty("studioCompressorMakeup", block.studioCompressorMakeup, nullptr);
      blockState.setProperty("studioCompressorMix", block.studioCompressorMix, nullptr);
      blockState.setProperty("studioCompressorKnee", block.studioCompressorKnee, nullptr);
      blockState.setProperty("studioCompressorDrive", block.studioCompressorDrive, nullptr);
      blockState.setProperty("studioCompressorSag", block.studioCompressorSag, nullptr);
      blockState.setProperty("studioCompressorZeroLatency", block.studioCompressorZeroLatency, nullptr);
      blockState.setProperty("studioCompressorScHp", block.studioCompressorScHp, nullptr);
      blockState.setProperty("studioCompressorEqLowFreq", block.studioCompressorEqLowFreq, nullptr);
      blockState.setProperty("studioCompressorEqLowGain", block.studioCompressorEqLowGain, nullptr);
      blockState.setProperty("studioCompressorEqMidFreq", block.studioCompressorEqMidFreq, nullptr);
      blockState.setProperty("studioCompressorEqMidGain", block.studioCompressorEqMidGain, nullptr);
      blockState.setProperty("studioCompressorEqMidQ", block.studioCompressorEqMidQ, nullptr);
      blockState.setProperty("studioCompressorEqHighFreq", block.studioCompressorEqHighFreq, nullptr);
      blockState.setProperty("studioCompressorEqHighGain", block.studioCompressorEqHighGain, nullptr);
      blockState.setProperty("studioCompressorHighQuality", block.studioCompressorHighQuality, nullptr);
      blockState.setProperty("studioCompressorLatencyMode", block.studioCompressorLatencyMode, nullptr);
      // BbdDelay (EffectKind::BbdDelay) -- all stored 0..1 except mode.
      blockState.setProperty("bbdDelayMode", block.bbdDelayMode, nullptr);
      blockState.setProperty("bbdDelayTime", block.bbdDelayTime, nullptr);
      blockState.setProperty("bbdDelayFeedback", block.bbdDelayFeedback, nullptr);
      blockState.setProperty("bbdDelayTone", block.bbdDelayTone, nullptr);
      blockState.setProperty("bbdDelayModRate", block.bbdDelayModRate, nullptr);
      blockState.setProperty("bbdDelayModDepth", block.bbdDelayModDepth, nullptr);
      blockState.setProperty("bbdDelayWidth", block.bbdDelayWidth, nullptr);
      blockState.setProperty("bbdDelayGrain", block.bbdDelayGrain, nullptr);
      blockState.setProperty("bbdDelayDirt", block.bbdDelayDirt, nullptr);
      blockState.setProperty("bbdDelayTime2", block.bbdDelayTime2, nullptr);
      blockState.setProperty("bbdDelayTime3", block.bbdDelayTime3, nullptr);
      blockState.setProperty("bbdDelayLevel2", block.bbdDelayLevel2, nullptr);
      blockState.setProperty("bbdDelayLevel3", block.bbdDelayLevel3, nullptr);
      blockState.setProperty("bbdDelayTap2", block.bbdDelayTap2, nullptr);
      blockState.setProperty("bbdDelayTap3", block.bbdDelayTap3, nullptr);
      blockState.setProperty("bbdDelayTap1", block.bbdDelayTap1, nullptr);
      // TapeEcho (EffectKind::TapeEcho) -- all stored 0..1 except age (0..2).
      blockState.setProperty("tapeEchoHead1", block.tapeEchoHead1, nullptr);
      blockState.setProperty("tapeEchoHead2", block.tapeEchoHead2, nullptr);
      blockState.setProperty("tapeEchoHead3", block.tapeEchoHead3, nullptr);
      blockState.setProperty("tapeEchoRev", block.tapeEchoRev, nullptr);
      blockState.setProperty("tapeEchoRate", block.tapeEchoRate, nullptr);
      blockState.setProperty("tapeEchoIntensity", block.tapeEchoIntensity, nullptr);
      blockState.setProperty("tapeEchoInput", block.tapeEchoInput, nullptr);
      blockState.setProperty("tapeEchoRecord", block.tapeEchoRecord, nullptr);
      blockState.setProperty("tapeEchoAge", block.tapeEchoAge, nullptr);
      blockState.setProperty("tapeEchoNoise", block.tapeEchoNoise, nullptr);
      blockState.setProperty("tapeEchoHum", block.tapeEchoHum, nullptr);
      blockState.setProperty("tapeEchoWow", block.tapeEchoWow, nullptr);
      blockState.setProperty("tapeEchoBass", block.tapeEchoBass, nullptr);
      blockState.setProperty("tapeEchoTreble", block.tapeEchoTreble, nullptr);
      blockState.setProperty("tapeEchoEchoLevel", block.tapeEchoEchoLevel, nullptr);
      blockState.setProperty("tapeEchoReverbLevel", block.tapeEchoReverbLevel, nullptr);
      blockState.setProperty("tapeEchoSpring", block.tapeEchoSpring, nullptr);
      blockState.setProperty("tapeEchoSync", block.tapeEchoSync, nullptr);
      blockState.setProperty("tapeEchoEchoPan", block.tapeEchoEchoPan, nullptr);
      blockState.setProperty("tapeEchoReverbPan", block.tapeEchoReverbPan, nullptr);
      blockState.setProperty("tapeEchoDwell", block.tapeEchoDwell, nullptr);
      blockState.setProperty("tapeEchoSpringSize", block.tapeEchoSpringSize, nullptr);
      blockState.setProperty("tapeEchoSpringDecay", block.tapeEchoSpringDecay, nullptr);
      blockState.setProperty("tapeEchoSpringDark", block.tapeEchoSpringDark, nullptr);
      blockState.setProperty("tapeEchoSpringDiffuse", block.tapeEchoSpringDiffuse, nullptr);
      blockState.setProperty("tapeEchoWidth", block.tapeEchoWidth, nullptr);
blockState.setProperty("tapeEchoDetune", block.tapeEchoDetune, nullptr);
      // TapeEcho mode wave (2026-12): APPEND-ONLY save contract -- the int is
      // never renumbered; missing key defaults to 0 (Standard) on every load.
      blockState.setProperty("tapeEchoMode", block.tapeEchoMode, nullptr);
      // TapeEcho ping-pong (round 2): APPEND-ONLY save contract -- missing
      // key defaults to 0 (off) on every load; PP-off is bit-identical.
      blockState.setProperty("tapeEchoPingPong", block.tapeEchoPingPong, nullptr);
      // Imperator (EffectKind::Imperator): single-channel overdrive. volume
      // stores the audio-taper gain; clipMode/supply are 0..2 selects.
      blockState.setProperty("imperatorDrive", block.imperatorDrive, nullptr);
      blockState.setProperty("imperatorTone", block.imperatorTone, nullptr);
      blockState.setProperty("imperatorPresence", block.imperatorPresence, nullptr);
      blockState.setProperty("imperatorVolume", block.imperatorVolume, nullptr);
      blockState.setProperty("imperatorClipMode", block.imperatorClipMode, nullptr);
      blockState.setProperty("imperatorSupply", block.imperatorSupply, nullptr);
      // Timotheos (EffectKind::Timotheos): transparent overdrive. clip/supply
      // are 0..2 selects; level stores the knob position (engine owns the
      // taper).
      blockState.setProperty("timotheosDrive", block.timotheosDrive, nullptr);
      blockState.setProperty("timotheosBass", block.timotheosBass, nullptr);
      blockState.setProperty("timotheosTone", block.timotheosTone, nullptr);
      blockState.setProperty("timotheosLevel", block.timotheosLevel, nullptr);
      blockState.setProperty("timotheosClip", block.timotheosClip, nullptr);
      blockState.setProperty("timotheosSupply", block.timotheosSupply, nullptr);
      // Echo Boost (EffectKind::EchoBoost): single-JFET clean boost. All
      // params 0..1; mode/trimLink/outputLoad are small-int selects; volume
      // stores the knob position (engine owns the bridged law).
      blockState.setProperty("echoBoostVolume", block.echoBoostVolume, nullptr);
      blockState.setProperty("echoBoostMode", block.echoBoostMode, nullptr);
      blockState.setProperty("echoBoostInputTrim", block.echoBoostInputTrim, nullptr);
      blockState.setProperty("echoBoostOutputTrim", block.echoBoostOutputTrim, nullptr);
      blockState.setProperty("echoBoostTrimLink", block.echoBoostTrimLink, nullptr);
      blockState.setProperty("echoBoostOutputLoad", block.echoBoostOutputLoad, nullptr);
      // StudioChorus (EffectKind::StudioChorus) -- all stored 0..1.
      blockState.setProperty("studioChorusMode", block.studioChorusMode, nullptr);
      blockState.setProperty("studioChorusRate", block.studioChorusRate, nullptr);
      blockState.setProperty("studioChorusDepth", block.studioChorusDepth, nullptr);
      blockState.setProperty("studioChorusOffset", block.studioChorusOffset, nullptr);
      blockState.setProperty("studioChorusWidth", block.studioChorusWidth, nullptr);
      blockState.setProperty("studioChorusColor", block.studioChorusColor, nullptr);
      blockState.setProperty("studioChorusTone", block.studioChorusTone, nullptr);
      blockState.setProperty("studioChorusInput", block.studioChorusInput, nullptr);
      blockState.setProperty("studioChorusOutput", block.studioChorusOutput, nullptr);
      blockState.setProperty("studioChorusPan", block.studioChorusPan, nullptr);
      blockState.setProperty("studioChorusDelay", block.studioChorusDelay, nullptr);
      blockState.setProperty("studioChorusHpf", block.studioChorusHpf, nullptr);
      // UniMod (EffectKind::UniMod) -- all stored 0..1.
      blockState.setProperty("uniModSpeed", block.uniModSpeed, nullptr);
      blockState.setProperty("uniModIntensity", block.uniModIntensity, nullptr);
      blockState.setProperty("uniModSwirl", block.uniModSwirl, nullptr);
      blockState.setProperty("uniModDrive", block.uniModDrive, nullptr);
      blockState.setProperty("uniModMatch", block.uniModMatch, nullptr);
      blockState.setProperty("uniModTone", block.uniModTone, nullptr);
      blockState.setProperty("uniModFeedback", block.uniModFeedback, nullptr);
      blockState.setProperty("uniModSpread", block.uniModSpread, nullptr);
      blockState.setProperty("uniModWidth", block.uniModWidth, nullptr);
      blockState.setProperty("uniModMode", block.uniModMode, nullptr);
      blockState.setProperty("uniModSpeedDiv2", block.uniModSpeedDiv2, nullptr);
      blockState.setProperty("uniModBig", block.uniModBig, nullptr);
blockState.setProperty("juneChorusC1Enable", block.juneChorusC1Enable, nullptr);
blockState.setProperty("juneChorusC2Enable", block.juneChorusC2Enable, nullptr);
blockState.setProperty("juneChorusC1Rate", block.juneChorusC1Rate, nullptr);
blockState.setProperty("juneChorusC2Rate", block.juneChorusC2Rate, nullptr);
blockState.setProperty("juneChorusDepth", block.juneChorusDepth, nullptr);
blockState.setProperty("juneChorusC1Time", block.juneChorusC1Time, nullptr);
blockState.setProperty("juneChorusC2Time", block.juneChorusC2Time, nullptr);
blockState.setProperty("juneChorusC1Tone", block.juneChorusC1Tone, nullptr);
blockState.setProperty("juneChorusC2Tone", block.juneChorusC2Tone, nullptr);
blockState.setProperty("juneChorusFeedback", block.juneChorusFeedback, nullptr);
blockState.setProperty("juneChorusWidth", block.juneChorusWidth, nullptr);
blockState.setProperty("juneChorusC1Level", block.juneChorusC1Level, nullptr);
blockState.setProperty("juneChorusC2Level", block.juneChorusC2Level, nullptr);
blockState.setProperty("juneChorusMode", block.juneChorusMode, nullptr);
      // Vibrato (EffectKind::Vibrato) -- all stored 0..1 (the mode is the int).
      blockState.setProperty("vibratoRate", block.vibratoRate, nullptr);
      blockState.setProperty("vibratoDepth", block.vibratoDepth, nullptr);
      blockState.setProperty("vibratoTime", block.vibratoTime, nullptr);
      blockState.setProperty("vibratoSpread", block.vibratoSpread, nullptr);
      blockState.setProperty("vibratoTone", block.vibratoTone, nullptr);
      blockState.setProperty("vibratoFeedback", block.vibratoFeedback, nullptr);
      blockState.setProperty("vibratoMode", block.vibratoMode, nullptr);
      // Phaser (EffectKind::Phaser) -- all stored 0..1 (the mode is the int).
      blockState.setProperty("phaserRate", block.phaserRate, nullptr);
      blockState.setProperty("phaserDepth", block.phaserDepth, nullptr);
      blockState.setProperty("phaserFeedback", block.phaserFeedback, nullptr);
      blockState.setProperty("phaserTone", block.phaserTone, nullptr);
      blockState.setProperty("phaserMode", block.phaserMode, nullptr);
      // AutoWah (EffectKind::AutoWah) -- all stored 0..1 (mode + direction
      // are the ints).
      blockState.setProperty("autowahSensitivity", block.autoWahSensitivity, nullptr);
      blockState.setProperty("autowahAttack", block.autoWahAttack, nullptr);
      blockState.setProperty("autowahRelease", block.autoWahRelease, nullptr);
      blockState.setProperty("autowahMinFreq", block.autoWahMinFreq, nullptr);
      blockState.setProperty("autowahMaxFreq", block.autoWahMaxFreq, nullptr);
      blockState.setProperty("autowahResonance", block.autoWahResonance, nullptr);
      blockState.setProperty("autowahMode", block.autoWahMode, nullptr);
      blockState.setProperty("autowahDirection", block.autoWahDirection, nullptr);
      // BbdChorus (EffectKind::BbdChorus) -- all 0..1; the engine maps to
      // real units (see BbdChorus::applyParams).
blockState.setProperty("bbdChorusMix", block.bbdChorusMix, nullptr);
blockState.setProperty("bbdChorusDelay", block.bbdChorusDelay, nullptr);
blockState.setProperty("bbdChorusRegen", block.bbdChorusRegen, nullptr);
blockState.setProperty("bbdChorusStages", block.bbdChorusStages, nullptr);
blockState.setProperty("bbdChorusWave", block.bbdChorusWave, nullptr);
blockState.setProperty("bbdChorusSlowRate", block.bbdChorusSlowRate, nullptr);
blockState.setProperty("bbdChorusFastRate", block.bbdChorusFastRate, nullptr);
blockState.setProperty("bbdChorusDepth", block.bbdChorusDepth, nullptr);
blockState.setProperty("bbdChorusDetune", block.bbdChorusDetune, nullptr);
blockState.setProperty("bbdChorusAA", block.bbdChorusAA, nullptr);
blockState.setProperty("bbdChorusLpfFreq", block.bbdChorusLpfFreq, nullptr);
blockState.setProperty("bbdChorusLpfQ", block.bbdChorusLpfQ, nullptr);
blockState.setProperty("bbdChorusWidth", block.bbdChorusWidth, nullptr);
blockState.setProperty("bbdChorusClarity", block.bbdChorusClarity, nullptr);
blockState.setProperty("bbdChorusClean", block.bbdChorusClean, nullptr);
blockState.setProperty("bbdChorusMode", block.bbdChorusMode, nullptr);
      blockState.setProperty("bbdChorusClarityLiveV1", 1, nullptr);  // Clarity-live marker; makes restore's clean->clarity remap a no-op for this save
      // C-1 Chorus (EffectKind::C1Chorus) -- the 6-carrier positional pack
      // (the save contract; ORDER mirrors C1Chorus::Params).
      blockState.setProperty("c1ChorusLevel", block.c1ChorusLevel, nullptr);
      blockState.setProperty("c1ChorusMode", block.c1ChorusMode, nullptr);
      blockState.setProperty("c1ChorusIntensity", block.c1ChorusIntensity, nullptr);
      blockState.setProperty("c1ChorusVibDepth", block.c1ChorusVibDepth, nullptr);
      blockState.setProperty("c1ChorusVibRate", block.c1ChorusVibRate, nullptr);
      blockState.setProperty("c1ChorusStereoSpread", block.c1ChorusStereoSpread, nullptr);
      // Stress-8 (EffectKind::Stress8) -- the 16-carrier positional pack (the
      // save contract; ORDER mirrors Stress8DSP::Params).
      blockState.setProperty("stress8InputGain", block.stress8InputGain, nullptr);
      blockState.setProperty("stress8Threshold", block.stress8Threshold, nullptr);
      blockState.setProperty("stress8Attack", block.stress8Attack, nullptr);
      blockState.setProperty("stress8Release", block.stress8Release, nullptr);
      blockState.setProperty("stress8Ratio", block.stress8Ratio, nullptr);
      blockState.setProperty("stress8DetectorMode", block.stress8DetectorMode, nullptr);
      blockState.setProperty("stress8AudioMode", block.stress8AudioMode, nullptr);
      blockState.setProperty("stress8DynamicsMode", block.stress8DynamicsMode, nullptr);
      blockState.setProperty("stress8Hpf", block.stress8Hpf, nullptr);
      blockState.setProperty("stress8OutputGain", block.stress8OutputGain, nullptr);
      blockState.setProperty("stress8EqLowGain", block.stress8EqLowGain, nullptr);
      blockState.setProperty("stress8EqLowFreq", block.stress8EqLowFreq, nullptr);
      blockState.setProperty("stress8EqMidGain", block.stress8EqMidGain, nullptr);
      blockState.setProperty("stress8EqMidFreq", block.stress8EqMidFreq, nullptr);
      blockState.setProperty("stress8EqMidQ", block.stress8EqMidQ, nullptr);
      blockState.setProperty("stress8EqHighGain", block.stress8EqHighGain, nullptr);
      blockState.setProperty("stress8EqHighFreq", block.stress8EqHighFreq, nullptr);
      blockState.setProperty("stress8InputTrim", block.stress8InputTrim, nullptr);
      blockState.setProperty("stress8StereoLink", block.stress8StereoLink, nullptr);
      // AmpSpring (EffectKind::AmpSpring) -- the 17-carrier positional pack
      // (drive/In, HPF, LPF, preamp type, pre-delay, tension, decay,
      // excitation, width, ducking, mid, presence, volume, model, mix mode,
      // modRate, modDepth), all normalised 0..1 faces except the three int
      // choice axes.
      blockState.setProperty("ampSpringDrive", block.ampSpringDrive, nullptr);
      blockState.setProperty("ampSpringHpf", block.ampSpringHpf, nullptr);
      blockState.setProperty("ampSpringLpf", block.ampSpringLpf, nullptr);
      blockState.setProperty("ampSpringPreampType", block.ampSpringPreampType, nullptr);
      blockState.setProperty("ampSpringPredelay", block.ampSpringPredelay, nullptr);
      blockState.setProperty("ampSpringTension", block.ampSpringTension, nullptr);
      blockState.setProperty("ampSpringDecay", block.ampSpringDecay, nullptr);
      blockState.setProperty("ampSpringExcitation", block.ampSpringExcitation, nullptr);
      blockState.setProperty("ampSpringWidth", block.ampSpringWidth, nullptr);
      blockState.setProperty("ampSpringDucking", block.ampSpringDucking, nullptr);
      blockState.setProperty("ampSpringMid", block.ampSpringMid, nullptr);
      blockState.setProperty("ampSpringPresence", block.ampSpringPresence, nullptr);
      blockState.setProperty("ampSpringVolume", block.ampSpringVolume, nullptr);
      blockState.setProperty("ampSpringModel", block.ampSpringModel, nullptr);
      blockState.setProperty("ampSpringMixMode", block.ampSpringMixMode, nullptr);
      blockState.setProperty("ampSpringModRate", block.ampSpringModRate, nullptr);
      blockState.setProperty("ampSpringModDepth", block.ampSpringModDepth, nullptr);
      // In-law marker (the BbdChorus clarity-live pattern): a save without it
      // carries the OLD unipolar 0..+24 drive face; the load remaps once onto
      // the bipolar -24..+24 In face, and every new save stamps the marker so
      // the remap runs exactly once.
      blockState.setProperty("ampSpringInLawV1", 1, nullptr);
      // EpTape (EffectKind::EpTape) -- the 18-carrier positional pack
      // (delay, sustain, record, volume, bass, treble, varispeed, noise,
      // ducking, age, in, out, mix, mode, preamp type), all normalised 0..1
      // faces except the two int choice axes. ORDER mirrors EpTapeDSP::Params.
      blockState.setProperty("epTapeDelay", block.epTapeDelay, nullptr);
      blockState.setProperty("epTapeSustain", block.epTapeSustain, nullptr);
      blockState.setProperty("epTapeRecord", block.epTapeRecord, nullptr);
      blockState.setProperty("epTapeVolume", block.epTapeVolume, nullptr);
      blockState.setProperty("epTapeBass", block.epTapeBass, nullptr);
      blockState.setProperty("epTapeTreble", block.epTapeTreble, nullptr);
      blockState.setProperty("epTapeVarispeed", block.epTapeVarispeed, nullptr);
      blockState.setProperty("epTapeNoise", block.epTapeNoise, nullptr);
      blockState.setProperty("epTapeDucking", block.epTapeDucking, nullptr);
      blockState.setProperty("epTapeAge", block.epTapeAge, nullptr);
      blockState.setProperty("epTapeInGain", block.epTapeInGain, nullptr);
      blockState.setProperty("epTapeOutGain", block.epTapeOutGain, nullptr);
      blockState.setProperty("epTapeMix", block.epTapeMix, nullptr);
      blockState.setProperty("epTapeMode", block.epTapeMode, nullptr);
      blockState.setProperty("epTapePreampType", block.epTapePreampType, nullptr);
      blockState.setProperty("epTapeMid", block.epTapeMid, nullptr);
      blockState.setProperty("epTapeWow", block.epTapeWow, nullptr);
      blockState.setProperty("epTapeFlutter", block.epTapeFlutter, nullptr);
      blockState.setProperty("epTapeHead1", block.epTapeHead1, nullptr);
      blockState.setProperty("epTapeHead2", block.epTapeHead2, nullptr);
      blockState.setProperty("epTapeHead3", block.epTapeHead3, nullptr);
      // RackDelay (EffectKind::RackDelay) -- the continuous 10..1500 ms time (0..1)
      // plus feedback/drive/HP/Dark/bits.
      blockState.setProperty("rackDelayTime", block.rackDelayTime, nullptr);
      blockState.setProperty("rackDelayLevel1", block.rackDelayLevel1, nullptr);
      blockState.setProperty("rackDelayFeedback", block.rackDelayFeedback, nullptr);
      blockState.setProperty("rackDelayDrive", block.rackDelayDrive, nullptr);
      blockState.setProperty("rackDelayHigh", block.rackDelayHigh, nullptr);
      blockState.setProperty("rackDelayDark", block.rackDelayDark, nullptr);
      blockState.setProperty("rackDelayBits", block.rackDelayBits, nullptr);
      blockState.setProperty("rackDelayWidth", block.rackDelayWidth, nullptr);
      blockState.setProperty("rackDelayTime2", block.rackDelayTime2, nullptr);
      blockState.setProperty("rackDelayLevel2", block.rackDelayLevel2, nullptr);
      blockState.setProperty("rackDelayTap1", block.rackDelayTap1, nullptr);
      blockState.setProperty("rackDelayTap2", block.rackDelayTap2, nullptr);
      blockState.setProperty("rackDelayTime3", block.rackDelayTime3, nullptr);
      blockState.setProperty("rackDelayLevel3", block.rackDelayLevel3, nullptr);
      blockState.setProperty("rackDelayTap3", block.rackDelayTap3, nullptr);
      blockState.setProperty("rackDelayTime2x", block.rackDelayTime2x, nullptr);
      blockState.setProperty("rackDelayRate48", block.rackDelayRate48, nullptr);
      blockState.setProperty("rackDelayModRate", block.rackDelayModRate, nullptr);
      blockState.setProperty("rackDelayModDepth", block.rackDelayModDepth, nullptr);
      blockState.setProperty("rackDelayNoise", block.rackDelayNoise, nullptr);
      blockState.setProperty("rackDelayVint", block.rackDelayVint, nullptr);
      // Mode wave (2026-12): the PP toggle + the mode axis (APPEND-ONLY save
      // contract; a missing key defaults to 0/PP-off on every load path).
      blockState.setProperty("rackDelayPingPong", block.rackDelayPingPong, nullptr);
      blockState.setProperty("rackDelayMode", block.rackDelayMode, nullptr);
      blockState.setProperty("rackReverbMode", block.rackReverbMode, nullptr);
      blockState.setProperty("rackReverbDecay", block.rackReverbDecay, nullptr);
      blockState.setProperty("rackReverbDamp", block.rackReverbDamp, nullptr);
      blockState.setProperty("rackReverbPre", block.rackReverbPre, nullptr);
      blockState.setProperty("rackReverbDiffuse", block.rackReverbDiffuse, nullptr);
      blockState.setProperty("rackReverbEarly", block.rackReverbEarly, nullptr);
      blockState.setProperty("rackReverbLate", block.rackReverbLate, nullptr);
      blockState.setProperty("rackReverbSize", block.rackReverbSize, nullptr);
      blockState.setProperty("rackReverbBits", block.rackReverbBits, nullptr);
      blockState.setProperty("rackReverbNoise", block.rackReverbNoise, nullptr);
      blockState.setProperty("rackReverbDark", block.rackReverbDark, nullptr);
      blockState.setProperty("rackReverbHp", block.rackReverbHp, nullptr);
      blockState.setProperty("rackReverbDrive", block.rackReverbDrive, nullptr);
      blockState.setProperty("rackReverbWidth", block.rackReverbWidth, nullptr);
      blockState.setProperty("rackReverbRate48", block.rackReverbRate48, nullptr);
      blockState.setProperty("rackReverbModRate", block.rackReverbModRate, nullptr);
      blockState.setProperty("rackReverbModDepth", block.rackReverbModDepth, nullptr);
      blockState.setProperty("rackReverbVint", block.rackReverbVint, nullptr);
      // StudioReverb (EffectKind::StudioReverb): the 25-voice selector + the
      // 9 user knobs round-trip. modRate/modDepth are deliberately NOT
      // persisted: the mod is the voice's built-in, and the restore path
      // re-seeds it from the restored mode (studioReverbSeedVoiceMod), so a
      // stale wild value from a pre-voicing save can't survive a load.
      blockState.setProperty("studioReverbMode", block.studioReverbMode, nullptr);
      blockState.setProperty("studioReverbDecay", block.studioReverbDecay, nullptr);
      blockState.setProperty("studioReverbPre", block.studioReverbPre, nullptr);
      blockState.setProperty("studioReverbSize", block.studioReverbSize, nullptr);
      blockState.setProperty("studioReverbDiffusion", block.studioReverbDiffusion, nullptr);
      blockState.setProperty("studioReverbLoCut", block.studioReverbLoCut, nullptr);
      blockState.setProperty("studioReverbHiCut", block.studioReverbHiCut, nullptr);
      blockState.setProperty("studioReverbTone", block.studioReverbTone, nullptr);
      blockState.setProperty("studioReverbWidth", block.studioReverbWidth, nullptr);
      blockState.setProperty("studioReverbDuck", block.studioReverbDuck, nullptr);
      blockState.setProperty("studioReverbSpace", block.studioReverbSpace, nullptr);
      blockState.setProperty("compMbc", block.compMbc, nullptr);
      blockState.setProperty("compClip", block.compClip, nullptr);
      blockState.setProperty("compKnee", block.compKnee, nullptr);
      blockState.setProperty("chorusSpread", block.chorusSpread, nullptr);
      blockState.setProperty("chorusTone", block.chorusTone, nullptr);
      blockState.setProperty("chorusWave", block.chorusWave, nullptr);
      blockState.setProperty("chorusWaveV2", block.chorusWave, nullptr);
      blockState.setProperty("reverbDecayMs", block.reverbDecayMs, nullptr);
      blockState.setProperty("reverbPreMs", block.reverbPreMs, nullptr);
      blockState.setProperty("reverbTone", block.reverbTone, nullptr);
      blockState.setProperty("reverbSize", block.reverbSize, nullptr);
      blockState.setProperty("reverbWidth", block.reverbWidth, nullptr);
      blockState.setProperty("reverbDry", block.reverbDry, nullptr);
      blockState.setProperty("reverbMode", block.reverbMode, nullptr);
      blockState.setProperty("reverbModeOrderV1", 1, nullptr);  // mode-order v2 (Plate 0) marker; makes restore's remap a no-op
      blockState.setProperty("reverbType0", block.reverbType0, nullptr);
      blockState.setProperty("reverbType1", block.reverbType1, nullptr);
      blockState.setProperty("reverbType2", block.reverbType2, nullptr);
      blockState.setProperty("reverbType3", block.reverbType3, nullptr);
      blockState.setProperty("reverbType4", block.reverbType4, nullptr);
      blockState.setProperty("reverbType5", block.reverbType5, nullptr);
      blockState.setProperty("reverbDensity", block.reverbDensity, nullptr);
            blockState.setProperty("reverbMod", block.reverbMod, nullptr);
      blockState.setProperty("reverbSharedMod", block.reverbSharedMod, nullptr);
      blockState.setProperty("reverbWave", block.reverbWave, nullptr);
      blockState.setProperty("reverbSprings", block.reverbSprings, nullptr);
      blockState.setProperty("reverbSag", block.reverbSag, nullptr);
      blockState.setProperty("reverbBright", block.reverbBright, nullptr);
      blockState.setProperty("reverbBloom", block.reverbBloom, nullptr);
      blockState.setProperty("reverbEarly", block.reverbEarly, nullptr);
      blockState.setProperty("reverbAir", block.reverbAir, nullptr);
      blockState.setProperty("reverbVolley", block.reverbVolley, nullptr);
      blockState.setProperty("reverbBass", block.reverbBass, nullptr);
      blockState.setProperty("reverbBuild", block.reverbBuild, nullptr);
      blockState.setProperty("reverbSpace", block.reverbSpace, nullptr);
      blockState.setProperty("reverbLoCut", block.reverbLoCut, nullptr);
      // SpringReverb (EffectKind::SpringReverb) -- all stored 0..1.
      blockState.setProperty("springSize", block.springSize, nullptr);
      blockState.setProperty("springResonance", block.springResonance, nullptr);
      blockState.setProperty("springDamping", block.springDamping, nullptr);
      blockState.setProperty("springCoupling", block.springCoupling, nullptr);
      blockState.setProperty("springSpread", block.springSpread, nullptr);
      blockState.setProperty("springPitch", block.springPitch, nullptr);
      blockState.setProperty("springCoils", block.springCoils, nullptr);
      blockState.setProperty("springStages", block.springStages, nullptr);
      blockState.setProperty("springModRate", block.springModRate, nullptr);
      blockState.setProperty("springModDepth", block.springModDepth, nullptr);
      blockState.setProperty("springWidth", block.springWidth, nullptr);
      blockState.setProperty("springReverbMode", block.springReverbMode, nullptr);
      // OceanReverb (EffectKind::OceanReverb) -- all stored 0..1.
      blockState.setProperty("oceanSize", block.oceanSize, nullptr);
      blockState.setProperty("oceanFeedback", block.oceanFeedback, nullptr);
      blockState.setProperty("oceanDamping", block.oceanDamping, nullptr);
      blockState.setProperty("oceanLoCut", block.oceanLoCut, nullptr);
      blockState.setProperty("oceanPreDiffuse", block.oceanPreDiffuse, nullptr);
      blockState.setProperty("oceanTankDiffuse", block.oceanTankDiffuse, nullptr);
      blockState.setProperty("oceanModRate", block.oceanModRate, nullptr);
      blockState.setProperty("oceanModDepth", block.oceanModDepth, nullptr);
      blockState.setProperty("oceanSpread", block.oceanSpread, nullptr);
      blockState.setProperty("oceanBloom", block.oceanBloom, nullptr);
      blockState.setProperty("oceanReverbMode", block.oceanReverbMode, nullptr);
      // FetCompressor (EffectKind::FetCompressor) -- all stored 0..1.
      blockState.setProperty("fetRatio", block.fetRatio, nullptr);
      blockState.setProperty("fetThreshold", block.fetThreshold, nullptr);
      blockState.setProperty("fetAttack", block.fetAttack, nullptr);
      blockState.setProperty("fetRelease", block.fetRelease, nullptr);
      blockState.setProperty("fetSag", block.fetSag, nullptr);
      blockState.setProperty("fetScHp", block.fetScHp, nullptr);
      blockState.setProperty("fetScLp", block.fetScLp, nullptr);
      blockState.setProperty("fetBody", block.fetBody, nullptr);
      blockState.setProperty("fetMid", block.fetMid, nullptr);
      blockState.setProperty("fetPresence", block.fetPresence, nullptr);
      blockState.setProperty("fetSat", block.fetSat, nullptr);
      // The three-axis contract (APPEND-ONLY: appended after the fet knobs so
      // legacy states keep their key layout; missing keys parse at 0).
      blockState.setProperty("fetDetect", block.fetDetect, nullptr);
      blockState.setProperty("fetMode", block.fetMode, nullptr);
      blockState.setProperty("fetPreset", block.fetPreset, nullptr);
      blockState.setProperty("convGain", block.convGain, nullptr);
      blockState.setProperty("convDry", block.convDry, nullptr);
      blockState.setProperty("convWidth", block.convWidth, nullptr);
      blockState.setProperty("convWidthMono", block.convWidthMono, nullptr);
      blockState.setProperty("convWidthStereo", block.convWidthStereo, nullptr);
      blockState.setProperty("convIrChannels", (double)block.convIrChannels, nullptr);
      blockState.setProperty("convStartS", block.convStartS, nullptr);
      blockState.setProperty("convEndS", block.convEndS, nullptr);
      blockState.setProperty("convPitch", block.convPitch, nullptr);
      blockState.setProperty("convPreMs", block.convPreMs, nullptr);
      blockState.setProperty("convFadeIn", block.convFadeIn, nullptr);
      blockState.setProperty("convFadeOut", block.convFadeOut, nullptr);
      blockState.setProperty("convInCurve", block.convInCurve, nullptr);
      blockState.setProperty("convOutCurve", block.convOutCurve, nullptr);
      blockState.setProperty("convMod", block.convMod, nullptr);
      // E-2 (+time readout): the kernel is referenced by path (bytes stay in
      // the user's IR library, out of state); name/loaded/seconds give the
      // tile the honest kernel state incl. the IR-missing recovery.
      blockState.setProperty("convIrPath", block.convIrPath, nullptr);
      blockState.setProperty("convIrName", block.conv.irName(), nullptr);
      blockState.setProperty("convIrLoaded", block.conv.hasIr(), nullptr);
      blockState.setProperty(
          "convSeconds", block.conv.hasIr() ? block.conv.editedSeconds() : 0.0,
          nullptr);
      blockState.setProperty(
          "convRawSeconds", block.conv.hasIr() ? block.conv.rawSeconds() : 0.0,
          nullptr);
      // Cabinet (EffectKind::Cabinet): same E-2 law — kernels referenced by
      // path, plus the blend/level/per-IR params applyBlockSettings pushes
      // to the engine on restore.
      blockState.setProperty("cabBlend", block.cabBlend, nullptr);
      blockState.setProperty("cabAutoAlign", block.cabAutoAlign, nullptr);
      blockState.setProperty("cabLevelA", block.cabLevelA, nullptr);
      blockState.setProperty("cabLevelB", block.cabLevelB, nullptr);
      blockState.setProperty("cabPanA", block.cabPanA, nullptr);
      blockState.setProperty("cabPanB", block.cabPanB, nullptr);
      blockState.setProperty("cabSmoothA", block.cabSmoothA, nullptr);
      blockState.setProperty("cabSmoothB", block.cabSmoothB, nullptr);
      blockState.setProperty("cabLpA", block.cabLpA, nullptr);
      blockState.setProperty("cabLpB", block.cabLpB, nullptr);
      blockState.setProperty("cabHpA", block.cabHpA, nullptr);
      blockState.setProperty("cabHpB", block.cabHpB, nullptr);
      blockState.setProperty("cabLowA", block.cabLowA, nullptr);
      blockState.setProperty("cabLowB", block.cabLowB, nullptr);
      blockState.setProperty("cabMidA", block.cabMidA, nullptr);
      blockState.setProperty("cabMidB", block.cabMidB, nullptr);
      blockState.setProperty("cabHighA", block.cabHighA, nullptr);
      blockState.setProperty("cabHighB", block.cabHighB, nullptr);
      blockState.setProperty("cabPunchA", block.cabPunchA, nullptr);
      blockState.setProperty("cabPunchB", block.cabPunchB, nullptr);
      blockState.setProperty("cabPhaseTimeA", block.cabPhaseTimeA, nullptr);
      blockState.setProperty("cabPhaseTimeB", block.cabPhaseTimeB, nullptr);
      blockState.setProperty("cabIrPathA", block.cabIrPathA, nullptr);
      blockState.setProperty("cabIrPathB", block.cabIrPathB, nullptr);
      blockState.setProperty("cabIrNameA", block.cab.irName(0), nullptr);
      blockState.setProperty("cabIrNameB", block.cab.irName(1), nullptr);
      blockState.setProperty("cabIrLoadedA", block.cab.hasIr(0), nullptr);
      blockState.setProperty("cabIrLoadedB", block.cab.hasIr(1), nullptr);
      blockState.setProperty(
          "cabSecondsA", block.cab.hasIr(0) ? block.cab.irSeconds(0) : 0.0,
          nullptr);
      blockState.setProperty(
          "cabSecondsB", block.cab.hasIr(1) ? block.cab.irSeconds(1) : 0.0,
          nullptr);
    }
  }

  return blockState;
}

void TONE3000Processor::applyBlockSettings(ChainBlock& block, const juce::ValueTree& blockState) {
  block.enabled = static_cast<bool>(blockState.getProperty("enabled", true));
  block.normalizeEnabled = static_cast<bool>(blockState.getProperty("normalize", true));
  block.irStereoEnabled = static_cast<bool>(blockState.getProperty("irStereo", true));
  block.inputGainNormalized = static_cast<float>(blockState.getProperty("inputGain", 0.5f));
  block.outputGainNormalized = static_cast<float>(blockState.getProperty("outputGain", 0.5f));
  block.mixNormalized = static_cast<float>(blockState.getProperty("mix", 1.0f));

  // States from before per-block sizes restore as lite (0.0). An engine the
  // restore keeps loaded (see reconcileChainFromTree) retiers in place: the
  // NAM container fast-paths an unchanged tier, and every restore path runs
  // under the chain-edit fade, so a real retier splices in silently.
  block.namSlimSize =
      juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("slimSize", 0.0)));
  if (block.namEngine != nullptr)
    block.namEngine->setSlimmableSize(block.namSlimSize);

  if (block.type != ChainBlockType::INSERT) {
    // A missing Eq child restores as flat. The restored bands are then
    // designed for the live chain rate: this is the creation funnel for
    // duplicated, pasted and undo/preset-restored blocks, none of which
    // prepareChain has seen.
    block.eq.restoreFromValueTree(blockState.getChildWithName("Eq"));
    if (block.type == ChainBlockType::NAM_AMP) {
      // Child names must match each module's toValueTree() root (serializeBlockSettings
      // appends them verbatim). They were written "Amp<X>" here while the save side
      // writes "AmpHead<X>", so getChildWithName missed and every restore reset these
      // four modules to defaults (the tone-stack type + EQ position were the visible
      // ones; the input filter, graphic EQ and enhancer were lost too). Only
      // AmpHeadPowerTone already matched.
      block.ampFilter.restoreFromValueTree(blockState.getChildWithName("AmpHeadInputFilter"));
      block.ampToneStack.restoreFromValueTree(blockState.getChildWithName("AmpHeadToneStack"));
      block.ampGraphicEq.restoreFromValueTree(blockState.getChildWithName("AmpHeadGraphicEq"));
      block.ampPowerTone.restoreFromValueTree(blockState.getChildWithName("AmpHeadPowerTone"));
      block.ampEnhancer.restoreFromValueTree(blockState.getChildWithName("AmpHeadEnhancer"));
    }
    if (block.type == ChainBlockType::EFFECT) {
      block.effectKind = effectKindFromString(blockState.getProperty("effectKind").toString());
      block.delayTimeMs = juce::jlimit(Delay::kMinTimeMs, Delay::kMaxTimeMs,
                                      static_cast<double>(blockState.getProperty("delayTimeMs", 250.0)));
      block.delayFeedback = juce::jlimit(Delay::kMinFeedback, Delay::kMaxFeedback,
                                        static_cast<double>(blockState.getProperty("delayFeedback", 0.35)));
      block.delayBpm = juce::jlimit(Delay::kMinBpm, Delay::kMaxBpm,
                                    static_cast<double>(blockState.getProperty("delayBpm", 120.0)));
      block.delaySubdivision =
          juce::jlimit(0, Delay::kNumSubdivisions - 1,
                       static_cast<int>(blockState.getProperty("delaySubdivision", Delay::kDefaultSubdivision)));
      block.delaySynced = static_cast<bool>(blockState.getProperty("delaySynced", false));
      block.tremoloRateHz = juce::jlimit(Tremolo::kMinRateHz, Tremolo::kMaxRateHz,
                                         static_cast<double>(blockState.getProperty("tremoloRateHz", 5.0)));
      block.tremoloDepth = juce::jlimit(Tremolo::kMinDepth, Tremolo::kMaxDepth,
                                        static_cast<double>(blockState.getProperty("tremoloDepth", 0.5)));
      block.tremoloTone = juce::jlimit(-18.0, 18.0,
                                       static_cast<double>(blockState.getProperty("tremoloTone", 0.0)));
      block.tremoloSpread = juce::jlimit(Tremolo::kMinSpread, Tremolo::kMaxSpread,
                                         static_cast<double>(blockState.getProperty("tremoloSpread", 0.0)));
      { // dual-key: 2026-10-05 *V2 key is authoritative when present (5 shapes;
        // legacy key: pre-2026-10-05, where raw 3 was Square -> now 4)
        const double v2 = blockState.getProperty("tremoloWaveV2", -1.0);
        block.tremoloWave =
            (v2 >= 0.0) ? lfoWaveV2FromStore(static_cast<int>(v2))
                        : lfoWaveLegacyFromStore(static_cast<int>(
                              blockState.getProperty("tremoloWave", 0)));
      }
      block.ampTremoloStyle = (int)juce::jlimit(0, AmpTremolo::kNumStyles - 1,
                                                static_cast<int>(blockState.getProperty("ampTremoloStyle", 0)));
      block.ampTremoloRateHz = juce::jlimit(AmpTremolo::kMinRateHz, AmpTremolo::kMaxRateHz,
                                            static_cast<double>(blockState.getProperty("ampTremoloRateHz", 4.0)));
      block.ampTremoloDepth = juce::jlimit(AmpTremolo::kMinDepth, AmpTremolo::kMaxDepth,
                                           static_cast<double>(blockState.getProperty("ampTremoloDepth", 0.5)));
      block.ampTremoloGainDb = juce::jlimit(AmpTremolo::kMinGainDb, AmpTremolo::kMaxGainDb,
                                            static_cast<double>(blockState.getProperty("ampTremoloGainDb", 0.0)));
      block.waveLevel = juce::jlimit(Wave::kMinLevel, Wave::kMaxLevel,
                                     static_cast<double>(blockState.getProperty("waveLevel", 0.25)));
      block.waveShape = static_cast<int>(juce::jlimit(
          Wave::kMinShape, Wave::kMaxShape,
          static_cast<int>(blockState.getProperty("waveShape", 0))));
      block.waveMode = static_cast<int>(juce::jlimit(
          Wave::kMinMode, Wave::kMaxMode,
          static_cast<int>(blockState.getProperty("waveMode", 1))));
      block.waveBurstRate = juce::jlimit(Wave::kMinBurstRate, Wave::kMaxBurstRate,
                                         static_cast<double>(blockState.getProperty("waveBurstRate", 2.0)));
      block.waveBurstMs = juce::jlimit(Wave::kMinBurstMs, Wave::kMaxBurstMs,
                                       static_cast<double>(blockState.getProperty("waveBurstMs", 200.0)));
      block.volume = juce::jlimit(0.0, 1.0,
                                  static_cast<double>(blockState.getProperty("volume", 0.5)));
      block.chorusRateHz = juce::jlimit(Chorus::kMinRateHz, Chorus::kMaxRateHz,
                                        static_cast<double>(blockState.getProperty("chorusRateHz", 0.8)));
      block.chorusDepthMs = juce::jlimit(Chorus::kMinDepthMs, Chorus::kMaxDepthMs,
                                         static_cast<double>(blockState.getProperty("chorusDepthMs", 1.5)));
      block.compRatio = juce::jlimit(Compressor::kMinRatio, Compressor::kMaxRatio,
                                     static_cast<double>(blockState.getProperty("compRatio", 4.0)));
      block.compAttackMs = juce::jlimit(Compressor::kMinAttackMs, Compressor::kMaxAttackMs,
                                        static_cast<double>(blockState.getProperty("compAttackMs", 10.0)));
      block.compReleaseMs = juce::jlimit(Compressor::kMinReleaseMs, Compressor::kMaxReleaseMs,
                                         static_cast<double>(blockState.getProperty("compReleaseMs", 150.0)));
      block.compToneDb = juce::jlimit(Compressor::kMinToneDb, Compressor::kMaxToneDb,
                                      static_cast<double>(blockState.getProperty("compToneDb", 0.0)));
      block.compScHpHz = juce::jlimit(Compressor::kMinScHp, Compressor::kMaxScHp,
                                      static_cast<double>(blockState.getProperty("compScHpHz", 100.0)));
      block.compThresholdDb = juce::jlimit(Compressor::kMinThresholdDb,
                                           Compressor::kMaxThresholdDb,
                                           static_cast<double>(
                                               blockState.getProperty("compThresholdDb", -18.0)));
      block.compMode = juce::jlimit(0, Compressor::kNumModes - 1,
                                    static_cast<int>(blockState.getProperty("compMode", 0)));
      block.compType = static_cast<int>(blockState.getProperty("compType", 0));  // state keeps the selection verbatim; the engine clamps
      block.compMbc = blockState.getProperty("compMbc", false);
      block.compClip = juce::jlimit(Compressor::kMinClip, Compressor::kMaxClip,
                                    static_cast<double>(blockState.getProperty("compClip", 1.0)));
      block.compKnee = juce::jlimit(Compressor::kMinKneeDb, Compressor::kMaxKneeDb,
                                    static_cast<double>(blockState.getProperty("compKnee", 6.0)));
      block.delayMode = juce::jlimit(0, Delay::kNumModes - 1,
                                     static_cast<int>(blockState.getProperty("delayMode", 0)));
      block.delayPing = juce::jlimit(Delay::kMinSig, Delay::kMaxSig,
                                     static_cast<double>(blockState.getProperty("delayPing", 0.0)));
      block.delayHeads = juce::jlimit(Delay::kMinSig, Delay::kMaxSig,
                                      static_cast<double>(blockState.getProperty("delayHeads", 0.0)));
      block.delayChip = juce::jlimit(Delay::kMinSig, Delay::kMaxSig,
                                     static_cast<double>(blockState.getProperty("delayChip", 0.0)));
      block.delayMod = juce::jlimit(Delay::kMinSig, Delay::kMaxSig,
                                    static_cast<double>(blockState.getProperty("delayMod", 0.0)));
      // Audit W2-6: missing-key fallbacks align to the fresh-block law -- the
      // engine constants Delay::kRate*DefaultHz (the ChainBlock rows use the
      // same constants), not the stale 5.0 trio.
      block.delayMmRateHz = juce::jlimit(Delay::kRateMinHz, Delay::kRateMaxHz,
                                     static_cast<double>(blockState.getProperty("delayMmRateHz", (double)Delay::kRateMmDefaultHz)));
      block.delayMagRateHz = juce::jlimit(Delay::kRateMinHz, Delay::kRateMaxHz,
                                     static_cast<double>(blockState.getProperty("delayMagRateHz", (double)Delay::kRateWobbleDefaultHz)));
      block.delayRateHz = juce::jlimit(Delay::kRateMinHz, Delay::kRateMaxHz,
                                       static_cast<double>(blockState.getProperty("delayRateHz", (double)Delay::kRateModDefaultHz)));
      block.delaySpread = juce::jlimit(Delay::kMinSpread, Delay::kMaxSpread,
                                        static_cast<double>(blockState.getProperty("delaySpread", 0.0)));
      block.delayDamping = juce::jlimit(Delay::kMinDamping, Delay::kMaxDamping,
                                        static_cast<double>(
                                            blockState.getProperty("delayDamping", 0.0)));
      block.studioDelayMode = juce::jlimit(0, StudioDelay::kNumModes - 1,
                                           static_cast<int>(blockState.getProperty("studioDelayMode", 0)));
      block.studioDelayTimeMs = juce::jlimit(StudioDelay::kMinTimeMs, StudioDelay::kMaxTimeMs,
                                             static_cast<double>(blockState.getProperty("studioDelayTimeMs", 320.0)));
      block.studioDelayFeedback = juce::jlimit(StudioDelay::kMinFeedback, StudioDelay::kMaxFeedback,
                                               static_cast<double>(blockState.getProperty("studioDelayFeedback", 0.35)));
      block.studioDelayTone = juce::jlimit(0.0, 1.0,
                                           static_cast<double>(blockState.getProperty("studioDelayTone", 0.5)));
      block.studioDelaySpread = juce::jlimit(0.0, 1.0,
                                             static_cast<double>(blockState.getProperty("studioDelaySpread", 0.0)));
      block.studioDelayMod = juce::jlimit(0.0, 1.0,
                                          static_cast<double>(blockState.getProperty("studioDelayMod", 0.0)));
      block.studioDelayDensity = juce::jlimit(0.0, StudioDelay::kMaxDensity,
                                              static_cast<double>(blockState.getProperty("studioDelayDensity", 0.0)));
      block.studioDelayDucking = juce::jlimit(0.0, 1.0,
                                              static_cast<double>(blockState.getProperty("studioDelayDucking", 0.0)));
      block.studioDelayEqLow = juce::jlimit(0.0, 1.0,
                                              static_cast<double>(blockState.getProperty("studioDelayEqLow", 0.0)));
      block.studioDelayDiffSize = juce::jlimit(0.0, 1.0,
                                              static_cast<double>(blockState.getProperty("studioDelayDiffSize", 0.5)));
      block.studioDelayColorDrive = juce::jlimit(0.0, 1.0,
                                              static_cast<double>(blockState.getProperty("studioDelayColorDrive", 0.0)));
      block.studioDelayColorAge = juce::jlimit(0.0, 1.0,
                                              static_cast<double>(blockState.getProperty("studioDelayColorAge", 0.0)));
      block.studioDelayStyle = juce::jlimit(0, StudioDelay::kNumStyles - 1,
                                             (int)blockState.getProperty("studioDelayStyle", 1));
      block.studioDelayTapA = blockState.getProperty("studioDelayTapA", false);
      block.studioDelayTapB = blockState.getProperty("studioDelayTapB", false);
      block.studioDelayTapC = blockState.getProperty("studioDelayTapC", false);
      block.studioDelayTapD = blockState.getProperty("studioDelayTapD", false);
      block.studioDelayModRate = juce::jlimit(0.0, 1.0,
                                              static_cast<double>(blockState.getProperty("studioDelayModRate", 0.5)));
      block.studioDelayDcBlock = static_cast<bool>(blockState.getProperty("studioDelayDcBlock", 1));
      // Width: 0.5 (native) for saves made before the knob existed.
      block.studioDelayWidth = juce::jlimit(0.0, 1.0,
                                            static_cast<double>(blockState.getProperty("studioDelayWidth", 0.5)));
      // Air: old saves carry no studioDelayAir -- the 0.0 default is the
      // bit-identical no-shelf state (the engine's air == 0 guard).
      block.studioDelayAir = juce::jlimit(0.0, 1.0,
                                          static_cast<double>(blockState.getProperty("studioDelayAir", 0.0)));
      block.overdriveMode = juce::jlimit(0, Overdrive::kNumModes - 1, static_cast<int>(blockState.getProperty("overdriveMode", 0)));
      block.overdriveDrive = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("overdriveDrive", 0.5)));
      block.overdriveTone = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("overdriveTone", 0.5)));
      block.overdriveLevel = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("overdriveLevel", 0.5)));
      block.retroReverbMode = juce::jlimit(0, RetroReverb::kNumModes - 1, static_cast<int>(blockState.getProperty("retroReverbMode", 0)));
      block.retroReverbDecay = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("retroReverbDecay", 0.5)));
      block.retroReverbPre = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("retroReverbPre", 0.2)));
      block.retroReverbDiffusion = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("retroReverbDiffusion", 0.15)));
      block.retroReverbCrossover = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("retroReverbCrossover", 0.5)));
      block.retroReverbTreble = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("retroReverbTreble", 0.5)));
      block.retroReverbMid = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("retroReverbMid", 0.5)));
      block.retroReverbBass = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("retroReverbBass", 0.5)));
      block.retroReverbModRate = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("retroReverbModRate", 0.25)));
      block.retroReverbModDepth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("retroReverbModDepth", 0.4)));
      block.retroReverbDirt = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("retroReverbDirt", 0.0)));
      // Width: 0.5 (unity) for saves made before the knob existed.
      block.retroReverbWidth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("retroReverbWidth", 0.5)));
      // Alt: 0 (off) for saves made before the toggle existed -- the
      // missing-key default IS the fresh-insert NSDMI state.
      block.retroReverbAlt = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("retroReverbAlt", 0.0)));
      // StudioCompressor (all 0..1 except mode).
      block.studioCompressorMode = juce::jlimit(0, StudioCompressor::kNumModes - 1, static_cast<int>(blockState.getProperty("studioCompressorMode", 0)));
      block.studioCompressorThreshold = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorThreshold", 0.5)));
      // House rule: parse defaults == chain defaults == engine defaults
      // (ChainBlock.h, ProcessorChain.cpp). The OPTO factory default for
      // ratio/attack/release is the RIGHT end (1.0) = original opto behaviour;
      // threshold stays 0.5.
      block.studioCompressorRatio = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorRatio", 1.0)));
      block.studioCompressorAttack = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorAttack", 1.0)));
      block.studioCompressorRelease = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorRelease", 1.0)));
      block.studioCompressorMakeup = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorMakeup", 0.5)));
      block.studioCompressorMix = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorMix", 1.0)));
      block.studioCompressorKnee = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorKnee", 0.0)));
      block.studioCompressorDrive = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorDrive", 0.0)));
      block.studioCompressorSag = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorSag", 0.0)));
      block.studioCompressorZeroLatency =
          static_cast<double>(blockState.getProperty("studioCompressorZeroLatency", 1.0)) > 0.5 ? 1.0 : 0.0;
      block.studioCompressorScHp = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorScHp", 0.0)));
      block.studioCompressorEqLowFreq = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorEqLowFreq", 0.465)));
      block.studioCompressorEqLowGain = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorEqLowGain", 0.5)));
      block.studioCompressorEqMidFreq = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorEqMidFreq", 0.5)));
      block.studioCompressorEqMidGain = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorEqMidGain", 0.5)));
      block.studioCompressorEqMidQ = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorEqMidQ", 0.143)));
      block.studioCompressorEqHighFreq = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorEqHighFreq", 0.667)));
      block.studioCompressorEqHighGain = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioCompressorEqHighGain", 0.5)));
      // LEGACY 0/1 toggle: superseded by studioCompressorLatencyMode; still
      // saved and loaded so old states round-trip, never read (no-op).
      block.studioCompressorHighQuality =
          static_cast<double>(blockState.getProperty("studioCompressorHighQuality", 0.0)) > 0.5 ? 1.0 : 0.0;
      // Three-way latency mode (0 = None, 1 = Stan (default), 2 = HQ). Older
      // states carry no property, and any value outside the three states is
      // unknown: both fall back to Stan (the tolerant parse the cycle's
      // local-only param wants).
      {
        const double latencyMode =
            static_cast<double>(blockState.getProperty("studioCompressorLatencyMode", 1.0));
        block.studioCompressorLatencyMode =
            std::isfinite(latencyMode) && latencyMode >= 0.0 && latencyMode <= 2.0 ? latencyMode : 1.0;
      }
      // BbdDelay (all 0..1 except mode). Load fallbacks == the factory
      // defaults (house rule: engine-defaults == chain-defaults == ChainState
      // parse defaults): Time 270 ms = 0.135 @ ms(t)=t*2000, Fb 30%,
      // Grain 0% (clean-digital default), Dirt 0%.
      block.bbdDelayMode = juce::jlimit(0, BbdDelay::kNumModes - 1, static_cast<int>(blockState.getProperty("bbdDelayMode", 0)));
      block.bbdDelayTime = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayTime", 0.135)));
      block.bbdDelayFeedback = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayFeedback", 0.3)));
      block.bbdDelayTone = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayTone", 0.5)));
      block.bbdDelayModRate = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayModRate", 0.5)));
      block.bbdDelayModDepth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayModDepth", 0.5)));
      block.bbdDelayWidth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayWidth", 0.5)));
      block.bbdDelayGrain = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayGrain", 0.0)));
      block.bbdDelayDirt = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayDirt", 0.0)));
      block.bbdDelayTime2 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayTime2", 0.2)));
      block.bbdDelayTime3 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayTime3", 0.3)));
      block.bbdDelayLevel2 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayLevel2", 1.0)));
      block.bbdDelayLevel3 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayLevel3", 1.0)));
      block.bbdDelayTap2 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayTap2", 0.0)));
      block.bbdDelayTap3 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayTap3", 0.0)));
      block.bbdDelayTap1 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdDelayTap1", 1.0)));
      // TapeEcho (all 0..1 except age 0..2).
      block.tapeEchoHead1 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoHead1", 1.0)));
      block.tapeEchoHead2 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoHead2", 0.0)));
      block.tapeEchoHead3 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoHead3", 0.0)));
      block.tapeEchoRev = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoRev", 0.0)));
      block.tapeEchoRate = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoRate", 0.5)));
      block.tapeEchoIntensity = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoIntensity", 0.3)));
      block.tapeEchoInput = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoInput", 0.8)));
      block.tapeEchoRecord = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoRecord", 1.0)));
      block.tapeEchoAge = juce::jlimit(0.0, 2.0, static_cast<double>(blockState.getProperty("tapeEchoAge", 0.0)));
      block.tapeEchoNoise = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoNoise", 0.0)));
      block.tapeEchoHum = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoHum", 0.0)));
      block.tapeEchoWow = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoWow", 0.25)));
      block.tapeEchoBass = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoBass", 0.5)));
      block.tapeEchoTreble = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoTreble", 0.5)));
      block.tapeEchoEchoLevel = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoEchoLevel", 0.7)));
      block.tapeEchoReverbLevel = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoReverbLevel", 0.5)));
      block.tapeEchoSpring = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoSpring", 1.0)));
      block.tapeEchoSync = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoSync", 0.0)));
      block.tapeEchoEchoPan = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoEchoPan", 0.5)));
      block.tapeEchoReverbPan = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoReverbPan", 0.5)));
      block.tapeEchoDwell = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoDwell", 0.7)));
      block.tapeEchoSpringSize = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoSpringSize", 0.8)));
      block.tapeEchoSpringDecay = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoSpringDecay", 0.8)));
      block.tapeEchoSpringDark = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoSpringDark", 0.65)));
      block.tapeEchoSpringDiffuse = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoSpringDiffuse", 0.60)));
      block.tapeEchoWidth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoWidth", 0.5)));
      block.tapeEchoDetune = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoDetune", 0.5)));
      // Back-compat: pre-mode-wave saves carry no property -> mode 0
      // (Standard, the bit-identical original law). The mode clamps to the
      // enum range on EVERY load path (the APPEND-ONLY save contract).
      block.tapeEchoMode = juce::jlimit(0, TapeEcho::kNumModes - 1, static_cast<int>(blockState.getProperty("tapeEchoMode", 0)));
      // Back-compat: pre-PP saves carry no property -> 0 (off). Clamped on
      // EVERY load path (the append-only save contract).
      block.tapeEchoPingPong = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("tapeEchoPingPong", 0.0)));
      // Imperator (all 0..1; clipMode/supply 0..2 selects; volume is the
      // stored audio-taper gain, NOT a knob position).
      block.imperatorDrive = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("imperatorDrive", 0.5)));
      block.imperatorTone = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("imperatorTone", 0.5)));
      block.imperatorPresence = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("imperatorPresence", 0.0)));
      block.imperatorVolume = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("imperatorVolume", 0.126)));
      block.imperatorClipMode = juce::jlimit(0, Imperator::kNumClipModes - 1, static_cast<int>(blockState.getProperty("imperatorClipMode", 1)));
      block.imperatorSupply = juce::jlimit(0, Imperator::kNumSupplies - 1, static_cast<int>(blockState.getProperty("imperatorSupply", 0)));
      // Timotheos (all 0..1; clip/supply 0..2 selects; level is the knob
      // position).
      block.timotheosDrive = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("timotheosDrive", 0.40)));
      block.timotheosBass = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("timotheosBass", 0.55)));
      block.timotheosTone = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("timotheosTone", 0.45)));
      block.timotheosLevel = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("timotheosLevel", 0.65)));
      block.timotheosClip = juce::jlimit(0, Timotheos::kNumClipModes - 1, static_cast<int>(blockState.getProperty("timotheosClip", 1)));
      block.timotheosSupply = juce::jlimit(0, Timotheos::kNumSupplies - 1, static_cast<int>(blockState.getProperty("timotheosSupply", 0)));
      // Echo Boost (all 0..1; mode/outputLoad 0..2 selects; volume is the
      // knob position, NOT a taper gain).
      block.echoBoostVolume = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("echoBoostVolume", 0.5)));
      block.echoBoostMode = juce::jlimit(0, EchoBoost::kNumToneModes - 1, static_cast<int>(blockState.getProperty("echoBoostMode", 2)));
      block.echoBoostInputTrim = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("echoBoostInputTrim", 0.5)));
      block.echoBoostOutputTrim = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("echoBoostOutputTrim", 0.5)));
      block.echoBoostTrimLink = static_cast<double>(blockState.getProperty("echoBoostTrimLink", 0)) >= 0.5 ? 1.0 : 0.0;
      block.echoBoostOutputLoad = juce::jlimit(0, EchoBoost::kNumLoads - 1, static_cast<int>(blockState.getProperty("echoBoostOutputLoad", 0)));
      // StudioChorus (all 0..1).
      block.studioChorusMode = juce::jlimit(0, StudioChorus::kNumModes - 1, static_cast<int>(blockState.getProperty("studioChorusMode", 0)));
      block.studioChorusRate = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioChorusRate", 0.30)));
      block.studioChorusDepth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioChorusDepth", 0.5)));
      block.studioChorusOffset = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioChorusOffset", 0.5)));
      block.studioChorusWidth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioChorusWidth", 0.70)));
      block.studioChorusColor = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioChorusColor", 0.5)));
      block.studioChorusTone = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioChorusTone", 0.5)));
      block.studioChorusInput = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioChorusInput", 0.5)));
      block.studioChorusOutput = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioChorusOutput", 0.5)));
      block.studioChorusPan = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioChorusPan", 0.5)));
      block.studioChorusDelay = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioChorusDelay", 0.50)));
      block.studioChorusHpf = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioChorusHpf", 0.0)));
      // UniMod (all 0..1; mode clamped to the engine's mode count).
      block.uniModSpeed = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("uniModSpeed", 0.5)));
      block.uniModIntensity = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("uniModIntensity", 0.65)));
      block.uniModSwirl = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("uniModSwirl", 0.25)));
      block.uniModDrive = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("uniModDrive", 0.5)));
      block.uniModMatch = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("uniModMatch", 0.5)));
      block.uniModTone = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("uniModTone", 0.5)));
      block.uniModFeedback = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("uniModFeedback", 0.0)));
      block.uniModSpread = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("uniModSpread", 0.5)));
      block.uniModWidth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("uniModWidth", 0.5)));
      block.uniModMode = juce::jlimit(0, UniMod::kNumModes - 1, static_cast<int>(blockState.getProperty("uniModMode", 0)));
      block.uniModSpeedDiv2 = static_cast<int>(blockState.getProperty("uniModSpeedDiv2", 0)) >= 0.5 ? 1 : 0;
      block.uniModBig = static_cast<int>(blockState.getProperty("uniModBig", 0)) >= 0.5 ? 1 : 0;
      // JuneChorus (all 0..1; the rates are a straight-Hz face).
      block.juneChorusC1Enable = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("juneChorusC1Enable", 1.0)));
      block.juneChorusC2Enable = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("juneChorusC2Enable", 0.0)));
      block.juneChorusC1Rate = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("juneChorusC1Rate", 0.5)));
      block.juneChorusC2Rate = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("juneChorusC2Rate", 0.83)));
      block.juneChorusDepth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("juneChorusDepth", 0.5)));
      block.juneChorusC1Time = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("juneChorusC1Time", 0.35)));
      block.juneChorusC2Time = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("juneChorusC2Time", 0.35)));
      block.juneChorusC1Tone = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("juneChorusC1Tone", 0.87)));
      block.juneChorusC2Tone = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("juneChorusC2Tone", 0.87)));
      block.juneChorusFeedback = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("juneChorusFeedback", 0.0)));
      block.juneChorusWidth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("juneChorusWidth", 0.5)));
      block.juneChorusC1Level = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("juneChorusC1Level", 0.5)));
      block.juneChorusC2Level = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("juneChorusC2Level", 0.5)));
      // The mode axis (the save contract): clamp to the enum range with a
      // factory-0 fallback (the bbdDelayMode load pattern).
      block.juneChorusMode = juce::jlimit(0, JuneChorus::kNumModes - 1, static_cast<int>(blockState.getProperty("juneChorusMode", 0)));
      // Vibrato (all 0..1; the engine maps to real units -- see ChainBlock.h).
      block.vibratoRate = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("vibratoRate", 0.5)));
      block.vibratoDepth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("vibratoDepth", 0.5)));
      block.vibratoTime = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("vibratoTime", 0.4)));
      block.vibratoSpread = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("vibratoSpread", 0.0)));
      block.vibratoTone = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("vibratoTone", 0.5)));
      block.vibratoFeedback = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("vibratoFeedback", 0.0)));
      // The mode axis (the save contract): clamp to the enum range with a
      // factory-0 fallback (the juneChorusMode load pattern).
      block.vibratoMode = juce::jlimit(0, Vibrato::kNumModes - 1, static_cast<int>(blockState.getProperty("vibratoMode", 0)));
      // Phaser (all 0..1; the engine maps to real units -- see ChainBlock.h).
      block.phaserRate = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("phaserRate", 0.5)));
      block.phaserDepth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("phaserDepth", 0.55)));
      block.phaserFeedback = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("phaserFeedback", 0.5)));
      block.phaserTone = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("phaserTone", 0.6)));
      // The mode axis (the save contract): clamp to the enum range with a
      // factory-0 fallback (the vibratoMode load pattern).
      block.phaserMode = juce::jlimit(0, Phaser::kNumModes - 1, static_cast<int>(blockState.getProperty("phaserMode", 0)));
      // AutoWah (all 0..1; the engine maps to real units -- see ChainBlock.h).
      block.autoWahSensitivity = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("autowahSensitivity", 0.60)));
      block.autoWahAttack = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("autowahAttack", 0.5)));
      block.autoWahRelease = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("autowahRelease", 0.4621316888892222)));
      block.autoWahMinFreq = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("autowahMinFreq", 0.4259687322722811)));
      block.autoWahMaxFreq = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("autowahMaxFreq", 0.6431664947275296)));
      block.autoWahResonance = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("autowahResonance", 0.7560699358096267)));
      // The mode + direction axes (the save contract): clamp to the enum
      // ranges with factory-0 fallbacks (the phaserMode load pattern).
      block.autoWahMode = juce::jlimit(0, AutoWah::kNumModes - 1, static_cast<int>(blockState.getProperty("autowahMode", 2)));  // fallback = the Quack default (2026-12-15 ruling)
      block.autoWahDirection = juce::jlimit(0, AutoWah::kNumDirections - 1, static_cast<int>(blockState.getProperty("autowahDirection", 0)));
      // BbdChorus (all 0..1; the engine maps to real units).
      block.bbdChorusMix = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdChorusMix", 0.5)));
      block.bbdChorusDelay = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdChorusDelay", 0.12)));
      block.bbdChorusRegen = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdChorusRegen", 0.08)));
      block.bbdChorusStages = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdChorusStages", 0.25)));
      block.bbdChorusWave = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdChorusWave", 0.0)));
      block.bbdChorusSlowRate = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdChorusSlowRate", 0.35)));
      block.bbdChorusFastRate = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdChorusFastRate", 0.3)));
      block.bbdChorusDepth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdChorusDepth", 0.5)));
      block.bbdChorusDetune = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdChorusDetune", 0.0)));
      block.bbdChorusAA = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdChorusAA", 0.4)));
      block.bbdChorusLpfFreq = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdChorusLpfFreq", 0.4)));
      block.bbdChorusLpfQ = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdChorusLpfQ", 0.65)));
      block.bbdChorusWidth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdChorusWidth", 0.5)));
      block.bbdChorusClarity = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("bbdChorusClarity", 0.0)));
      block.bbdChorusClean = (static_cast<double>(blockState.getProperty("bbdChorusClean", 1.0)) > 0.5) ? 1.0 : 0.0;
      // The mode axis (the save contract): clamp to the enum range with a
      // factory-0 fallback (the juneChorusMode load pattern).
      block.bbdChorusMode = juce::jlimit(0, BbdChorus::kNumModes - 1,
                                         static_cast<int>(blockState.getProperty("bbdChorusMode", 0)));
      {
        // Clarity-live migration (2026-12-04): the Clean toggle used to force
        // Clarity to 100% (a 6 kHz wet LPF) regardless of the knob. BbdChorus
        // now keeps Clarity live under Clean, so a preset saved before this
        // change with clean=1 and clarity<1 would suddenly render brighter.
        // Pre-marker saves with Clean on stamp clarity=1 so they keep the
        // sound they were saved with; saves carry the bbdChorusClarityLiveV1
        // marker so the remap runs exactly once (same pattern as the reverb
        // mode-order migration below).
        if (!blockState.hasProperty("bbdChorusClarityLiveV1") &&
            block.bbdChorusClean > 0.5)
          block.bbdChorusClarity = 1.0;
      }
      // C-1 Chorus (EffectKind::C1Chorus): the 6-carrier load (the save
      // contract; missing key -> factory default = backward compat).
      block.c1ChorusLevel = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("c1ChorusLevel", 0.5)));
      block.c1ChorusMode = juce::jlimit(0, C1Chorus::kNumModes - 1, static_cast<int>(blockState.getProperty("c1ChorusMode", 0)));
      block.c1ChorusIntensity = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("c1ChorusIntensity", 0.5)));
      block.c1ChorusVibDepth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("c1ChorusVibDepth", 0.5)));
      block.c1ChorusVibRate = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("c1ChorusVibRate", 0.5)));
      block.c1ChorusStereoSpread = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("c1ChorusStereoSpread", 1.0)));
      // Stress-8 (EffectKind::Stress8): the 17-carrier load (the save contract;
      // missing key -> factory default = backward compat). The load fallbacks
      // carry the 2026-12 input redesign's defaults (trim 0 dB centre, drive
      // +14 dB).
      block.stress8InputGain = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8InputGain", stress8::kS8GainDefaultFace)));
      block.stress8Threshold = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8Threshold", 0.55)));
      block.stress8Attack = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8Attack", 0.5)));
      block.stress8Release = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8Release", 0.5)));
      block.stress8Ratio = juce::jlimit(0, Stress8DSP::kNumRatios - 1, static_cast<int>(blockState.getProperty("stress8Ratio", 0)));
      block.stress8DetectorMode = juce::jlimit(0, Stress8DSP::kNumDetectorModes - 1, static_cast<int>(blockState.getProperty("stress8DetectorMode", 0)));
      block.stress8AudioMode = juce::jlimit(0, Stress8DSP::kNumAudioModes - 1, static_cast<int>(blockState.getProperty("stress8AudioMode", 0)));
      block.stress8DynamicsMode = juce::jlimit(0, Stress8DSP::kNumDynamicsModes - 1, static_cast<int>(blockState.getProperty("stress8DynamicsMode", 0)));
      block.stress8Hpf = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8Hpf", 0.0)));
      block.stress8OutputGain = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8OutputGain", 0.5)));
      block.stress8EqLowGain = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8EqLowGain", 0.5)));
      block.stress8EqLowFreq = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8EqLowFreq", 0.465)));
      block.stress8EqMidGain = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8EqMidGain", 0.5)));
      block.stress8EqMidFreq = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8EqMidFreq", 0.5)));
      block.stress8EqMidQ = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8EqMidQ", 0.143)));
      block.stress8EqHighGain = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8EqHighGain", 0.5)));
      block.stress8EqHighFreq = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8EqHighFreq", 0.667)));
      // LEGACY carrier: the engine always links; the field loads for state
      // completeness only.
      block.stress8StereoLink = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8StereoLink", 1.0)));
      // The input trim (append-only carrier): a pre-redesign save carries no
      // key -> it loads at the 0 dB centre face.
      block.stress8InputTrim = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("stress8InputTrim", stress8::kS8InputTrimDefaultFace)));
      // AmpSpring (EffectKind::AmpSpring): the 17-carrier pack; a save from
      // before the kind existed carries no keys -> every carrier loads at the
      // CURRENT factory default (house rule: match ChainBlock.h +
      // AmpSpringDSP.h -- the quiet/unity operating point).
      // In-law migration (the BbdChorus clarity-live marker pattern): a save
      // without ampSpringInLawV1 carries the OLD unipolar 0..+24 drive face;
      // remap affinely onto the bipolar -24..+24 In face (f' = 0.5 + f/2
      // preserves every saved setting's dB -- the old clean default 0.0 lands
      // on the new centre 0.5 = 0 dB). New saves stamp the marker.
      {
        const bool hasDriveIn = blockState.hasProperty("ampSpringDrive");
        double inFace = hasDriveIn
            ? juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("ampSpringDrive", ampspring::kASDriveDefaultFace)))
            : ampspring::kASDriveDefaultFace;
        if (hasDriveIn && !blockState.hasProperty("ampSpringInLawV1"))
          inFace = juce::jlimit(0.0, 1.0, 0.5 + inFace * 0.5);
        block.ampSpringDrive = inFace;
      }
      block.ampSpringHpf = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("ampSpringHpf", 0.0)));
      block.ampSpringLpf = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("ampSpringLpf", 1.0)));
      block.ampSpringPreampType = juce::jlimit(0, AmpSpringDSP::kNumPreampTypes - 1, static_cast<int>(blockState.getProperty("ampSpringPreampType", ampspring::kASPreampTypeDefault)));
      block.ampSpringPredelay = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("ampSpringPredelay", 0.0)));
      block.ampSpringTension = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("ampSpringTension", 0.5)));
      block.ampSpringDecay = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("ampSpringDecay", 0.5)));
      block.ampSpringExcitation = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("ampSpringExcitation", 0.35)));
      block.ampSpringWidth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("ampSpringWidth", 1.0)));
      block.ampSpringDucking = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("ampSpringDucking", 0.0)));
      // Back-compat: pre-Mid saves carry no ampSpringMid property -> the
      // centre (0 dB) neutral face loads, so an old project's sound is
      // unchanged (the bell at 0 dB is the RBJ peaking's exact passthrough).
      block.ampSpringMid = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("ampSpringMid", 0.5)));
      block.ampSpringPresence = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("ampSpringPresence", 0.0)));
      block.ampSpringVolume = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("ampSpringVolume", 0.5)));
      block.ampSpringModel = juce::jlimit(0, AmpSpringDSP::kNumModels - 1, static_cast<int>(blockState.getProperty("ampSpringModel", ampspring::kASModelDefault)));
      block.ampSpringMixMode = juce::jlimit(0, AmpSpringDSP::kNumMixModes - 1, static_cast<int>(blockState.getProperty("ampSpringMixMode", 1)));
      // Back-compat: pre-mod saves carry no ampSpringModRate/Depth property
      // -> both load 0 (the mod OFF: frozen LFO, no travel), so an old
      // project's sound is unchanged (the factory sound IS the mod-off sound).
      block.ampSpringModRate = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("ampSpringModRate", 0.0)));
      block.ampSpringModDepth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("ampSpringModDepth", 0.0)));
      // EpTape (EffectKind::EpTape): the 18-carrier pack; a save from before
      // the kind existed carries no keys -> every carrier loads at the
      // CURRENT factory default (house rule: match ChainBlock.h +
      // EpTapeDSP.h -- the quiet/unity operating point).
      block.epTapeDelay = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeDelay", eptape::kEpDelayDefaultFace)));
      block.epTapeSustain = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeSustain", eptape::kEpSustainDefaultFace)));
      block.epTapeRecord = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeRecord", eptape::kEpRecordDefaultFace)));
      block.epTapeVolume = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeVolume", eptape::kEpVolumeDefaultFace)));
      block.epTapeBass = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeBass", eptape::kEpBassDefaultFace)));
      block.epTapeTreble = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeTreble", eptape::kEpTrebleDefaultFace)));
      block.epTapeVarispeed = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeVarispeed", eptape::kEpVarispeedDefaultFace)));
      block.epTapeNoise = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeNoise", eptape::kEpNoiseDefaultFace)));
      block.epTapeDucking = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeDucking", eptape::kEpDuckingDefaultFace)));
      block.epTapeAge = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeAge", eptape::kEpAgeDefaultFace)));
      block.epTapeInGain = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeInGain", eptape::kEpInDefaultFace)));
      block.epTapeOutGain = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeOutGain", eptape::kEpOutDefaultFace)));
      block.epTapeMix = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeMix", eptape::kEpMixDefaultFace)));
      block.epTapeMode = juce::jlimit(0, EpTapeDSP::kNumModes - 1, static_cast<int>(blockState.getProperty("epTapeMode", eptape::kEpModeDefault)));
      block.epTapePreampType = juce::jlimit(0, EpTapeDSP::kNumPreampTypes - 1, static_cast<int>(blockState.getProperty("epTapePreampType", eptape::kEpPreampTypeDefault)));
      // Back-compat: pre-8+8 saves carry no mid/wow/flutter property -> all
      // three load at the CURRENT factory faces (mid centre-flat, wow 100 %,
      // flutter 25 %), so an old project loads at the documented factory state.
      block.epTapeMid = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeMid", eptape::kEpMidDefaultFace)));
      block.epTapeWow = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeWow", eptape::kEpWowDefaultFace)));
      block.epTapeFlutter = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("epTapeFlutter", eptape::kEpFlutterDefaultFace)));
      // Back-compat: pre-head saves carry no head keys -> the routing loads at
      // the CURRENT factory law (H1 on, H2/H3 off -- the TapeEcho default), so
      // an old project loads as the documented single-head factory state.
      block.epTapeHead1 = static_cast<double>(blockState.getProperty("epTapeHead1", eptape::kEpHead1Default));
      block.epTapeHead2 = static_cast<double>(blockState.getProperty("epTapeHead2", eptape::kEpHead2Default));
      block.epTapeHead3 = static_cast<double>(blockState.getProperty("epTapeHead3", eptape::kEpHead3Default));
      // RackDelay (EffectKind::RackDelay): the continuous 10..1500 ms time
      // (0..1) plus feedback/drive/HP/Dark/bits. The load fallbacks carry the
      // CURRENT factory defaults (house rule: match ChainBlock.h + RackDelay.h;
      // vint = 1 + its latch set 24k/12-bit/80 Hz).
      block.rackDelayTime = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayTime", 260.0 / 1490.0)));
      // Back-compat: pre-level1 saves carry no property -> level1 loads 1.0
      // (100%), so 1.0f * r1 == r1 keeps an old chain bit-identical.
      block.rackDelayLevel1 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayLevel1", 1.0)));
      block.rackDelayFeedback = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayFeedback", 0.30)));
      block.rackDelayDrive = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayDrive", 0.0)));
      block.rackDelayHigh = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayHigh", 1.0 / 3.0)));
      block.rackDelayDark = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayDark", 0.7)));
      block.rackDelayBits = juce::jlimit(0.0, 3.0, static_cast<double>(blockState.getProperty("rackDelayBits", 1.0)));
      block.rackDelayWidth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayWidth", 0.5)));
      // The 2nd-tap fields default when a pre-second-tap save is loaded
      // (getProperty's default arg covers the missing key): time2 = 513 ms
      // (the current factory default), level2 = 1.0 (100%). T2 is OFF by
      // default, so an old chain is sonically unchanged (the tap is gated).
      block.rackDelayTime2 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayTime2", 503.0 / 1490.0)));
      block.rackDelayLevel2 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayLevel2", 1.0)));
      // Back-compat: chains saved before the Tap 1/Tap 2 buttons existed
      // carry no property at all -- tap1 loads ON (1) and tap2 loads OFF
      // (0): level2 defaults to 0 too, so an old chain is sonically
      // unchanged.
      block.rackDelayTap1 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayTap1", 1.0)));
      block.rackDelayTap2 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayTap2", 0.0)));
      // Back-compat: pre-third-tap saves carry no property -> time3 = 743 ms
      // (the current factory default), level3 = 1.0, tap3 OFF (0): T3 gated,
      // so an old chain is bit-identical.
      block.rackDelayTime3 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayTime3", 733.0 / 1490.0)));
      block.rackDelayLevel3 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayLevel3", 1.0)));
      block.rackDelayTap3 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayTap3", 0.0)));
      // Back-compat: pre-2x/24k-48k/mod saves carry no property -> 2x OFF,
      // 24 kHz (the vint latch set), modRate 0.05 Hz, modDepth 0.05.
      block.rackDelayTime2x = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayTime2x", 0.0)));
      block.rackDelayRate48 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayRate48", 0.0)));
      block.rackDelayModRate = juce::jlimit(0.01, 1.0, static_cast<double>(blockState.getProperty("rackDelayModRate", 0.05)));
      block.rackDelayModDepth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayModDepth", 0.05)));
      // Back-compat: pre-noise saves carry no property -> noise 0 (OFF -- the
      // dither path generates nothing).
      block.rackDelayNoise = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayNoise", 0.0)));
      // Back-compat: pre-Vint saves carry no property -> vint loads ON (1 =
      // the factory default) together with its latch set (24k/12-bit/80 Hz).
      block.rackDelayVint = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayVint", 1.0)));
      // Back-compat: pre-mode-wave saves carry no property -> mode 0
      // (Standard, the bit-identical original law) + PP off. The mode clamps
      // to the enum range on EVERY load path (the APPEND-ONLY save contract).
      block.rackDelayMode = juce::jlimit(0, RackDelay::kNumModes - 1, static_cast<int>(blockState.getProperty("rackDelayMode", 0)));
      block.rackDelayPingPong = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackDelayPingPong", 0.0)));
      block.rackReverbMode = juce::jlimit(0, RackReverb::kNumModes - 1, static_cast<int>(blockState.getProperty("rackReverbMode", 5)));
      // RackReverb (EffectKind::RackReverb): the 6-preset mode + the 7
      // continuous fields (defaults = the mode-5 Hall preset values) + the
      // character controls (bit-identity defaults).
      block.rackReverbDecay = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbDecay", 0.7571)));
      block.rackReverbDamp = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbDamp", 0.5)));
      block.rackReverbPre = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbPre", 0.3125)));
      block.rackReverbDiffuse = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbDiffuse", 0.55)));
      block.rackReverbEarly = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbEarly", 0.22)));
      block.rackReverbLate = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbLate", 0.2)));
      block.rackReverbSize = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbSize", 0.3714)));
      // Back-compat: chains saved before the continuous controls existed carry
      // no property -> the defaults keep them at stock Hall.
      block.rackReverbBits = juce::jlimit(0.0, 3.0, static_cast<double>(blockState.getProperty("rackReverbBits", 3.0)));
      block.rackReverbNoise = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbNoise", 0.0)));
      block.rackReverbDark = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbDark", 0.16667)));
      block.rackReverbHp = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbHp", 0.15)));
      block.rackReverbDrive = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbDrive", 0.0)));
      block.rackReverbWidth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbWidth", 0.5)));
      block.rackReverbRate48 = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbRate48", 1.0)));
      block.rackReverbModRate = juce::jlimit(0.01, 1.0, static_cast<double>(blockState.getProperty("rackReverbModRate", 0.05)));
      block.rackReverbModDepth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbModDepth", 0.0)));
      // Back-compat: pre-Vint saves carry no property -> vint loads OFF (0 =
      // hi-fi), so a chain saved before the latch exists reads the hi-fi default.
      block.rackReverbVint = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("rackReverbVint", 0.0)));
      // Wave D: freeze is transient (never persisted -- no property is saved)
      // and a restore always lands LIVE regardless of the block's pre-restore
      // hold state (RackReverb::setParamsFromState forces the same law).
      block.rackReverbFreeze = 0.0;
      // StudioReverb (EffectKind::StudioReverb): the 25-voice selector + the
      // 9 user knobs (same round trip as the save side; a state from before
      // the voice knobs persisted restores at their defaults). modRate/
      // modDepth are re-seeded from the restored mode below, not read here.
      block.studioReverbMode = juce::jlimit(0, StudioReverb::kNumModes - 1, static_cast<int>(blockState.getProperty("studioReverbMode", 0)));
      block.studioReverbDecay = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioReverbDecay", 0.5)));
      block.studioReverbPre = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioReverbPre", 0.2)));
      block.studioReverbSize = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioReverbSize", 0.5)));
      block.studioReverbDiffusion = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioReverbDiffusion", 0.5)));
      block.studioReverbLoCut = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioReverbLoCut", 0.0)));
      block.studioReverbHiCut = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioReverbHiCut", 1.0)));
      block.studioReverbTone = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioReverbTone", 0.5)));
      block.studioReverbWidth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioReverbWidth", 0.5)));
      block.studioReverbDuck = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("studioReverbDuck", 0.0)));
      // Pre-selector dev-build saves now land on Normal (1.0) per the W2-6 mirror law.
      // Audit W2-6: align to the fresh-block law (ChainBlock row studioReverbSpace
      // = 1.0 Normal; the ChainState parse fallback and struct default agree).
      block.studioReverbSpace = juce::jlimit(0.0, 2.0, static_cast<double>(blockState.getProperty("studioReverbSpace", 1.0)));
      // SpringReverb (all 0..1, clamped to the engine's kMinParam..kMaxParam).
      block.springSize = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, static_cast<double>(blockState.getProperty("springSize", 0.5)));
      block.springResonance = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, static_cast<double>(blockState.getProperty("springResonance", 0.65)));
      block.springDamping = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, static_cast<double>(blockState.getProperty("springDamping", 0.4)));
      block.springCoupling = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, static_cast<double>(blockState.getProperty("springCoupling", 0.2)));
      block.springSpread = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, static_cast<double>(blockState.getProperty("springSpread", 0.2)));
      block.springPitch = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, static_cast<double>(blockState.getProperty("springPitch", 0.5)));
      block.springCoils = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, static_cast<double>(blockState.getProperty("springCoils", 0.167)));
      block.springStages = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, static_cast<double>(blockState.getProperty("springStages", 0.12)));
      block.springModRate = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, static_cast<double>(blockState.getProperty("springModRate", 0.0)));
      block.springModDepth = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, static_cast<double>(blockState.getProperty("springModDepth", 0.4)));
      block.springWidth = juce::jlimit(SpringReverb::kMinParam, SpringReverb::kMaxParam, static_cast<double>(blockState.getProperty("springWidth", 0.5)));
      block.springReverbMode = juce::jlimit(0, SpringReverb::kNumModes - 1, static_cast<int>(blockState.getProperty("springReverbMode", 0)));
      // OceanReverb (all 0..1, clamped to the engine's kMinParam..kMaxParam).
      block.oceanSize = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, static_cast<double>(blockState.getProperty("oceanSize", 0.5)));
      block.oceanFeedback = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, static_cast<double>(blockState.getProperty("oceanFeedback", 0.58)));
      block.oceanDamping = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, static_cast<double>(blockState.getProperty("oceanDamping", 0.3)));
      block.oceanLoCut = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, static_cast<double>(blockState.getProperty("oceanLoCut", 0.1)));
      block.oceanPreDiffuse = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, static_cast<double>(blockState.getProperty("oceanPreDiffuse", 0.65)));
      block.oceanTankDiffuse = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, static_cast<double>(blockState.getProperty("oceanTankDiffuse", 0.53)));
      block.oceanModRate = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, static_cast<double>(blockState.getProperty("oceanModRate", 0.48)));
      block.oceanModDepth = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, static_cast<double>(blockState.getProperty("oceanModDepth", 0.08)));
      block.oceanSpread = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, static_cast<double>(blockState.getProperty("oceanSpread", 0.5)));
      block.oceanBloom = juce::jlimit(OceanReverb::kMinParam, OceanReverb::kMaxParam, static_cast<double>(blockState.getProperty("oceanBloom", 0.5)));
      block.oceanReverbMode = juce::jlimit(0, OceanReverb::kNumModes - 1, static_cast<int>(blockState.getProperty("oceanReverbMode", 0)));
      // FetCompressor (all 0..1, clamped to the engine's kMinParam..kMaxParam).
      block.fetRatio = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, static_cast<double>(blockState.getProperty("fetRatio", 0.2)));
      block.fetThreshold = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, static_cast<double>(blockState.getProperty("fetThreshold", 4.0 / 9.0)));
      block.fetAttack = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, static_cast<double>(blockState.getProperty("fetAttack", 4.0 / 6.0)));
      block.fetRelease = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, static_cast<double>(blockState.getProperty("fetRelease", 3.0 / 6.0)));
      { // dual-key: 2026-12-06 fetTimeWarp -> fetSag rename (naming-only;
        // legacy key: pre-rename host projects / preset ChainSnapshots).
        const double sagStored = static_cast<double>(
            blockState.getProperty("fetSag", blockState.getProperty("fetTimeWarp", 0.0)));
        block.fetSag = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, sagStored);
      }
      block.fetScHp = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, static_cast<double>(blockState.getProperty("fetScHp", 0.393)));
      block.fetScLp = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, static_cast<double>(blockState.getProperty("fetScLp", 1.0)));
      block.fetBody = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, static_cast<double>(blockState.getProperty("fetBody", 0.5)));
      block.fetMid = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, static_cast<double>(blockState.getProperty("fetMid", 0.5)));
      block.fetPresence = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, static_cast<double>(blockState.getProperty("fetPresence", 0.5)));
      block.fetSat = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, static_cast<double>(blockState.getProperty("fetSat", 0.5)));
      // The three-axis contract: clamped, default 0 (Classic / Linked /
      // Studio) -- a state saved before the axes existed parses at the
      // defaults.
      block.fetDetect = juce::jlimit(FetCompressor::kMinParam, FetCompressor::kMaxParam, static_cast<double>(blockState.getProperty("fetDetect", 0.0)));
      block.fetMode = juce::jlimit(0, FetCompressor::kNumCircuitModes - 1, static_cast<int>(blockState.getProperty("fetMode", 0)));
      block.fetPreset = juce::jlimit(0, FetCompressor::kNumPresets - 1, static_cast<int>(blockState.getProperty("fetPreset", 0)));
      block.chorusSpread = juce::jlimit(Chorus::kMinSpread, Chorus::kMaxSpread,
                                        static_cast<double>(
                                            blockState.getProperty("chorusSpread", 1.0)));
      block.chorusTone = juce::jlimit(Chorus::kMinTone, Chorus::kMaxTone,
                                        std::max(static_cast<double>(blockState.getProperty("chorusTone", 0.5)),
                                                 static_cast<double>(blockState.getProperty("chorusToneDb", 0.5))));
      { // dual-key: 2026-10-05 *V2 key is authoritative when present (5 shapes;
        // legacy key: pre-2026-10-05, where raw 3 was Square -> now 4)
        const double v2 = blockState.getProperty("chorusWaveV2", -1.0);
        block.chorusWave =
            (v2 >= 0.0) ? lfoWaveV2FromStore(static_cast<int>(v2))
                        : lfoWaveLegacyFromStore(
                              static_cast<int>(blockState.getProperty("chorusWave", 0)));
      }
      block.reverbDecayMs = juce::jlimit(Reverb::kMinDecayMs, Reverb::kMaxDecayMs,
                                         static_cast<double>(
                                             blockState.getProperty("reverbDecayMs", 1200.0)));
      block.reverbPreMs = juce::jlimit(Reverb::kMinPreMs, Reverb::kMaxPreMs,
                                       static_cast<double>(
                                           blockState.getProperty("reverbPreMs", 0.0)));
      block.reverbTone = juce::jlimit(Reverb::kMinTone, Reverb::kMaxTone,
                                      static_cast<double>(
                                          blockState.getProperty("reverbTone", 0.4)));
      block.reverbSize = juce::jlimit(Reverb::kMinSize, Reverb::kMaxSize,
                                      static_cast<double>(
                                          blockState.getProperty("reverbSize", 0.6)));
      block.reverbWidth = juce::jlimit(Reverb::kMinWidth, Reverb::kMaxWidth,
                                     static_cast<double>(
                                         blockState.getProperty("reverbWidth", 1.0)));
      block.reverbDry = juce::jlimit(0.0, 1.0, static_cast<double>(
                                         blockState.getProperty("reverbDry", 0.5)));
      {
        // Mode-order migration (2026-10-13): the reverb mode order was
        // reordered to Plate(0), Spring(1), Room(2), Chamber(3), Hall(4),
        // Digital(5). Presets saved under the old order (Digital 0, Spring 1,
        // Plate 2, Room 3, Chamber 4, Hall 5) remap 0->5, 1->1, 2->0, 3->2,
        // 4->3, 5->4; v2 saves carry the reverbModeOrderV1 marker so the
        // remap runs exactly once (a re-saved preset is already in v2 order).
        int raw = static_cast<int>(blockState.getProperty("reverbMode", 0));
        if (!blockState.hasProperty("reverbModeOrderV1"))
          raw = (raw == 0) ? 5 : (raw == 2) ? 0 : (raw == 3) ? 2 : (raw == 4) ? 3 : (raw == 5) ? 4 : raw;
        block.reverbMode = juce::jlimit(0, Reverb::kNumModes - 1, raw);
      }
      block.reverbType0 = static_cast<int>(blockState.getProperty("reverbType0", 0));  // state keeps the selection verbatim; the engine clamps
      block.reverbType1 = static_cast<int>(blockState.getProperty("reverbType1", 0));  // state keeps the selection verbatim; the engine clamps
      block.reverbType2 = static_cast<int>(blockState.getProperty("reverbType2", 0));  // state keeps the selection verbatim; the engine clamps
      block.reverbType3 = static_cast<int>(blockState.getProperty("reverbType3", 0));  // state keeps the selection verbatim; the engine clamps
      block.reverbType4 = static_cast<int>(blockState.getProperty("reverbType4", 0));  // state keeps the selection verbatim; the engine clamps
      block.reverbType5 = static_cast<int>(blockState.getProperty("reverbType5", 0));  // state keeps the selection verbatim; the engine clamps
      block.reverbDensity = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("reverbDensity", 0.0)));
      block.reverbMod = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("reverbMod", 0.0)));
      block.reverbSharedMod = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("reverbSharedMod", 0.0)));
      block.reverbWave = static_cast<int>(juce::jlimit(0, Reverb::kNumWaves - 1, static_cast<int>(blockState.getProperty("reverbWave", 0))));
      block.reverbSprings = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("reverbSprings", 0.4)));
      block.reverbSag = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("reverbSag", 0.4)));
      block.reverbBright = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("reverbBright", 0.5)));
      block.reverbBloom = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("reverbBloom", 0.5)));
      block.reverbEarly = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("reverbEarly", 0.5)));
      block.reverbAir = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("reverbAir", 0.3)));
      block.reverbVolley = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("reverbVolley", 0.4)));
      block.reverbBass = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("reverbBass", 0.6)));
      block.reverbBuild = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("reverbBuild", 0.6)));
      block.reverbSpace = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("reverbSpace", 0.7)));
      block.reverbLoCut = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("reverbLoCut", 0.0)));
      {
        // Dry/wet split migration: presets saved before the "Dry" knob became
        // a DRY-path gain stored their "Dry" value in convGain (the WET level).
        // Carry that value onto the new convDry and reset the wet level to
        // unity so a loaded preset keeps its dry level and doesn't keep an
        // accidental wet boost.
        double cg = static_cast<double>(blockState.getProperty("convGain", 0.5));
        double cd = 0.5;
        if (blockState.hasProperty("convDry"))
          cd = static_cast<double>(blockState.getProperty("convDry", 0.5));
        else {
          cd = cg;    // old value was the dry knob
          cg = 0.5;   // wet side reset to unity
        }
        block.convGain = juce::jlimit(0.0, 1.0, cg);
        block.convDry  = juce::jlimit(0.0, 1.0, cd);
      }
      block.convWidth = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("convWidth", 0.5)));
      block.convWidthMono = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("convWidthMono", 0.0)));
      block.convWidthStereo = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("convWidthStereo", 0.5)));
      block.convIrChannels = (int)static_cast<double>(blockState.getProperty("convIrChannels", 0));
      block.convStartS = juce::jlimit(0.0, ConvolutionReverb::kMaxIrSeconds, static_cast<double>(blockState.getProperty("convStartS", 0.0)));
      block.convEndS = juce::jlimit(0.0, ConvolutionReverb::kMaxIrSeconds, static_cast<double>(blockState.getProperty("convEndS", 0.0)));
      block.convPitch = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("convPitch", 0.5)));
      block.convPreMs = juce::jlimit(0.0, ConvolutionReverb::kMaxPreMs, static_cast<double>(blockState.getProperty("convPreMs", 0.0)));
      block.convFadeIn = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("convFadeIn", 0.0)));
      block.convFadeOut = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("convFadeOut", 0.0)));
      block.convInCurve = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("convInCurve", 0.5)));
      block.convOutCurve = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("convOutCurve", 0.5)));
      block.convMod = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("convMod", 0.0)));
      // E-2: the persisted IR reference (identity + path). Engine bytes are
      // restored separately via restoreConvIrsLocked at the restore site.
      block.convIrPath =
          blockState.getProperty("convIrPath", juce::String()).toString();
      // Cabinet (EffectKind::Cabinet): params + the two persisted IR paths.
      // Kernel bytes re-hydrate via restoreConvIrsLocked (which reads the
      // stored cabPhaseTimeA/B when baking each slot); continuous params push to
      // the engine now so a cabinet block is live before the IR lands.
      // Audit W2-6: align to the fresh-block law (ChainBlock cabBlend = 0.5 --
      // the 50/50 blend default; the old 0.0 fallback predated it).
      block.cabBlend = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabBlend", 0.5)));
      block.cabAutoAlign = static_cast<bool>(blockState.getProperty("cabAutoAlign", true));
      block.cabLevelA = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabLevelA", 0.5)));
      block.cabLevelB = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabLevelB", 0.5)));
      block.cabPanA = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabPanA", 0.5)));
      block.cabPanB = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabPanB", 0.5)));
      block.cabSmoothA = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabSmoothA", 1.0)));
      block.cabSmoothB = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabSmoothB", 1.0)));
      block.cabLpA = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabLpA", 1.0)));
      block.cabLpB = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabLpB", 1.0)));
      block.cabHpA = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabHpA", 0.0)));
      block.cabHpB = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabHpB", 0.0)));
      block.cabLowA = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabLowA", 0.5)));
      block.cabLowB = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabLowB", 0.5)));
      block.cabMidA = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabMidA", 0.5)));
      block.cabMidB = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabMidB", 0.5)));
      block.cabHighA = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabHighA", 0.5)));
      block.cabHighB = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabHighB", 0.5)));
      block.cabPunchA = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabPunchA", 0.0)));
      block.cabPunchB = juce::jlimit(0.0, 1.0, static_cast<double>(blockState.getProperty("cabPunchB", 0.0)));
      block.cabPhaseTimeA = juce::jlimit(0.0, 3.0, static_cast<double>(blockState.getProperty("cabPhaseTimeA", 0)));
      block.cabPhaseTimeB = juce::jlimit(0.0, 3.0, static_cast<double>(blockState.getProperty("cabPhaseTimeB", 0)));
      block.cabIrPathA =
          blockState.getProperty("cabIrPathA", juce::String()).toString();
      block.cabIrPathB =
          blockState.getProperty("cabIrPathB", juce::String()).toString();
      block.cab.setBlend(block.cabBlend);
      block.cab.setSlotParams(0, block.cabPanA, block.cabSmoothA, block.cabLpA,
                              block.cabHpA, block.cabLowA, block.cabMidA,
                              block.cabHighA, block.cabPunchA);
      block.cab.setSlotParams(1, block.cabPanB, block.cabSmoothB, block.cabLpB,
                              block.cabHpB, block.cabLowB, block.cabMidB,
                              block.cabHighB, block.cabPunchB);
      block.cab.setAutoAlign(block.cabAutoAlign);
      block.delay.setParams(block.delayParams());
      block.studioDelay.setParams(block.studioDelayParams());
      block.overdrive.setParams(block.overdriveParams());
      block.retroReverb.setParams(block.retroReverbParams());
      block.studioCompressor.setParams(block.studioCompressorParams());
      // BbdDelay: NON-LATCHING restore of the mode wave (the TapeEcho
      // precedent): setParamsFromState pre-syncs the mode latch edge so a
      // restored Chip/Grit/... state does NOT re-fire its entry seed over the
      // saved values.
      block.bbdDelay.setParamsFromState(block.bbdDelayParams());
      // TapeEcho: NON-LATCHING restore of the mode wave (the RackDelay
      // precedent below): setParamsFromState pre-syncs the mode latch edge so
      // a restored Warped/Dirty/... state does NOT re-fire its entry seed
      // over the saved values (loading a saved Chrome state adopts its entry
      // values verbatim). setParams would fire the seed on every restore.
      block.tapeEcho.setParamsFromState(block.tapeEchoParams());
      block.imperator.setParams(block.imperatorParams());
      block.timotheos.setParams(block.timotheosParams());
      block.echoBoost.setParams(block.echoBoostParams());
      // UniMod: NON-LATCHING restore of the mode wave (the JuneChorus
      // precedent above): setParamsFromState pre-syncs the mode latch edge so
      // a restored Swirl/Ensemble/... state does NOT fire the live mode edge
      // dynamics over the saved values (prepare() re-snaps the layer ramps to
      // the restored mode's endpoints right after).
      block.uniMod.setParamsFromState(block.uniModParams());
      // JuneChorus: NON-LATCHING restore of the mode wave (the bbdDelay
      // precedent above): setParamsFromState pre-syncs the mode latch edge so
      // a restored Ensemble/Warm/... state does NOT fire the live mode edge
      // dynamics over the saved values (the zero-seed wave has no seeds to
      // re-fire, but the latch must still be clean before audio resumes).
      block.juneChorus.setParamsFromState(block.juneChorusParams());
      // Vibrato: NON-LATCHING restore of the mode wave (the JuneChorus
      // precedent): setParamsFromState pre-syncs the mode latch edge so a
      // restored Tape/Modern/Random state does NOT fire the live mode edge
      // dynamics over the saved values -- the saved numbers win and the
      // mode-gated state stays clean from the first sample.
      block.vibrato.setParamsFromState(block.vibratoParams());
      // Phaser: NON-LATCHING restore (the Vibrato/JuneChorus precedent):
      // setParamsFromState pre-syncs the mode latch edge so a restored
      // Deep/Modern/Drift state does NOT fire the live mode edge dynamics over
      // the saved values -- the saved numbers win and the engagement ramps +
      // smoothed controls snap to their targets (no glide on load).
      block.phaser.setParamsFromState(block.phaserParams());
      // AutoWah: NON-LATCHING restore (the Vibrato/JuneChorus precedent):
      // setParamsFromState pre-syncs the mode latch edge so a restored
      // Quack/Swell/... state does NOT fire the live mode edge dynamics over
      // the saved values -- the saved numbers win and the engagement ramps +
      // smoothed controls snap to their targets (no glide on load).
      block.autowah.setParamsFromState(block.autowahParams());
      // BbdChorus: NON-LATCHING restore of the mode wave (the JuneChorus
      // precedent above): setParamsFromState pre-syncs the mode latch edge so
      // a restored Ensemble/Warm/... state does NOT fire the live mode edge
      // dynamics over the saved values (the zero-seed wave has no seeds to
      // re-fire, but the latch must still be clean before audio resumes).
      block.bbdChorus.setParamsFromState(block.bbdChorusParams());
      // C-1 Chorus: NON-LATCHING restore of the mode wave (the BbdChorus
      // precedent above): setParamsFromState pre-syncs the mode latch edge so
      // a restored Vibrato state does NOT fire the live mode edge dynamics
      // over the saved values (the two modes share one signal path, but the
      // latch must still be clean before audio resumes).
      block.c1Chorus.setParamsFromState(block.c1ChorusParams());
      // Stress-8: no mode latch (ratio / detector / audio are plain choice
      // axes), so the plain setParams() is the whole restore -- the engine
      // clamps + re-derives every coefficient from the restored faces.
      block.stress8.setParams(block.stress8Params());
      // AmpSpring: no mode latch (the preamp type / model / mix mode are
      // plain choice axes), so the plain setParams() is the whole restore --
      // the engine clamps + re-derives every coefficient from the restored
      // faces.
      block.ampSpring.setParams(block.ampSpringParams());
      // EpTape: no mode latch (the mode / preamp type are plain choice axes;
      // the engine re-inits its transport kernels on a mode-transition edge
      // inside setParams), so the plain setParams() is the whole restore --
      // the engine clamps + re-derives every coefficient from the restored
      // faces.
      block.eptape.setParams(block.epTapeParams());
      // RackDelay: NON-LATCHING restore of the mode wave (the RackReverb
      // precedent above): setParamsFromState pre-syncs the mode latch edge so
      // the Smooth entry preset does NOT re-fire over a saved state (loading
      // a saved Smooth state adopts its fidelity values verbatim). The Vint
      // latch itself keeps its existing behaviour on every path, this one
      // included.
      block.rackDelay.setParamsFromState(block.rackDelayParams());
      // RackReverb: NON-LATCHING restore (audit B6). The bulk setParams() into
      // a fresh engine re-fired the Vint latch and the mode drive latch on the
      // saved values, clobbering legal post-latch free knobs (vint = 1 with
      // bits moved to 2.0 -> engine ran 24k/12-bit while the UI showed the
      // saved state; mode != 5 with user drive -> drive forced to the mode
      // preset). setParamsFromState adopts the saved state and syncs the latch
      // edges WITHOUT re-seeding.
      block.rackReverb.setParamsFromState(block.rackReverbParams());
      if (block.effectKind == EffectKind::StudioReverb)
        // The mod is the voice's built-in: re-seed it from the restored mode
        // (not from the state) so a stale wild value from a pre-voicing save
        // can't survive a load.
        block.studioReverbSeedVoiceMod();
      block.studioReverb.setParams(block.studioReverbParams());
      block.chorus.setParams({block.chorusRateHz, block.chorusDepthMs, block.chorusSpread,
                              block.chorusTone, block.chorusWave});
      block.tremolo.setParams({block.tremoloRateHz, block.tremoloDepth, block.tremoloSpread,
                               0.5 + block.tremoloTone * (1.0 / 36.0),  // dB -> 0..1 (mirror live path)
                               block.tremoloWave});
      block.ampTremolo.setParams(block.ampTremoloParams());
      block.compressor.setParams({block.compMode, block.compRatio, block.compAttackMs,
                                  block.compReleaseMs, block.compToneDb, block.compScHpHz,
                                  block.compThresholdDb, block.compMbc,
                                  block.compClip, block.compKnee, block.compType});
      block.reverb.setParams(block.reverbParams());
      block.springReverb.setParams(block.springReverbParams());
      block.oceanReverb.setParams(block.oceanReverbParams());
      block.pushFetCompressor();
      block.wave.setParams({block.waveLevel, block.waveShape, block.waveMode, block.waveBurstRate, block.waveBurstMs});
      {
        const double db = Volume::kMinDb + block.volume * (Volume::kMaxDb - Volume::kMinDb);
        block.vol.setParams({db});
      }
    }
    // Size the rate-dependent engines (EQ/spectrum + built-in effects) for the
    // live chain rate: none of these restore funnels has seen prepareChain.
    prepareBlockForChainRate(block);
    // Push the persisted per-slot Levels through the engine AFTER the
    // re-prepare above: cab.prepare() re-seeds the gain smoothers from the
    // engine's Level mirrors, and the mirrors were seeded from these same
    // block fields on the live path — so a preset load keeps the user's
    // per-slot levels instead of snapping to unity.
    block.cab.setSlotLevel(0, block.cabLevelA);
    block.cab.setSlotLevel(1, block.cabLevelB);
  }
}

void TONE3000Processor::serializeChainToTree(
    const std::vector<std::unique_ptr<ChainBlock>>& blocks, juce::ValueTree& chainState,
    bool includeModelData) const {
  for (const auto& live : blocks) {
    // An auditioned tone is not part of the chain: its position stores what
    // it stands in for.
    const ChainBlock* block = committedBlock(*live);
    if (block == nullptr)
      continue;
    juce::ValueTree blockState = serializeBlockSettings(*block);

    if (includeModelData && block->type != ChainBlockType::INSERT) {
      juce::ValueTree cacheState("ModelCache");
      for (const auto& [modelId, modelData] : block->modelCache) {
        // Only models the block's tone still references are persisted: the
        // active model (what the project needs to reopen offline) and, for
        // local tones, the rest of their stored model list. Auditioned
        // catalog models accumulate in the in-memory cache (switchModel
        // collapses toneJson to the active model but never evicts the old
        // bytes); persisting them would write 50-224 MB states nothing can
        // ever read again, which hosts then multiply across autosaves and
        // backups (issue #127).
        if (!block->referencesModel(modelId))
          continue;

        juce::ValueTree cachedModel("CachedModel");
        cachedModel.setProperty("modelId", modelId, nullptr);

        // Raw bytes in a binary var. The ValueTree binary stream writes these
        // verbatim, which matters because this can run with chainMutex held
        // (~8 MB per heavy rig).
        cachedModel.setProperty(
            "data", juce::var(juce::MemoryBlock(modelData.data(), modelData.size())), nullptr);

        cacheState.appendChild(cachedModel, nullptr);
      }
      blockState.appendChild(cacheState, nullptr);

      // A local folder's artwork rides along the same way. Reading it is a
      // use, so the stash GC's liveness stamp is refreshed too.
      const juce::File artwork = localArtworkFile(block->toneVar["local_image"].toString());
      juce::MemoryBlock jpeg;
      if (artwork.loadFileAsData(jpeg)) {
        artwork.setLastModificationTime(juce::Time::getCurrentTime());
        juce::ValueTree artworkState("LocalImage");
        artworkState.setProperty("data", jpeg, nullptr);
        blockState.appendChild(artworkState, nullptr);
      }
    }

    chainState.appendChild(blockState, nullptr);
  }
}

void TONE3000Processor::getStateInformation(juce::MemoryBlock& destData) {
  juce::ValueTree state("TONE3000State");
  state.setProperty("schemaVersion", kStateSchemaVersion, nullptr);

  state.appendChild(parameters.copyState(), nullptr);

  // Session-only settings. Presets deliberately don't carry these: input
  // mode is I/O routing, editor scale is a workstation preference, and the
  // MIDI map describes the user's rig, not the tone. (Per-block NAM A2
  // sizes ride the chain snapshot below, with presets and undo.)
  state.setProperty("inputMode", inputModeToString(getInputMode()), nullptr);
  state.setProperty("editorScale", editorScale.load(), nullptr);
  state.setProperty("editorStretch", editorStretch.load(), nullptr);
  state.setProperty("editorExtraHeight", editorExtraHeight.load(), nullptr);
  state.appendChild(midiMapper.toValueTree(), nullptr);

  {
    juce::ScopedLock lock(chainMutex);
    state.setProperty("activePresetId", activePresetId, nullptr);
    state.setProperty("activePresetName", activePresetName, nullptr);
    // The same ChainSnapshot tree that undo and presets use, with the
    // referenced models' bytes embedded so the project reopens offline
    // (see serializeChainToTree for what qualifies).
    state.appendChild(captureChainSnapshot(true), nullptr);
  }

  // Magic + format-flag-prefixed binary ValueTree stream. The flag selects
  // the payload encoding: 1 = gzip (8-byte LE original size + gzip stream),
  // 0 = raw tree bytes. A blob whose 5th byte is neither flag is a legacy
  // save (no flag) and is parsed from offset 4 — the original Base64-in-XML
  // path burned 100+ ms per host save on a heavy rig, which is why the
  // payload is binary; the gzip layer exists so a 32 MB tree doesn't cost
  // 32 MB of project file.
  {
    // (MemoryBlock& overload, not the void*+size overload: &rawBlock would
    // match (void*, size_t=0) — a 0-byte fixed buffer that swallows every
    // write silently.)
    juce::MemoryBlock rawBlock, gzBlock;
    juce::MemoryOutputStream rawOut(rawBlock, false);
    state.writeToStream(rawOut);

    juce::MemoryOutputStream gzOut(gzBlock, false);
    {
      juce::GZIPCompressorOutputStream gz(gzOut, -1);
      gz.write(rawOut.getData(), rawOut.getDataSize());
    }

    juce::MemoryOutputStream out(destData, false);
    out.write(kStateMagic, sizeof(kStateMagic));
    if (gzOut.getDataSize() < rawOut.getDataSize()) {
      out.writeByte(1);
      {
        // original (uncompressed) size, little-endian — the readers parse
        // byte 5 as the LSB; a MSB-first write made the field read back as
        // a ~2e17-byte allocation → bad_alloc on restore.
        for (int i = 0; i < 8; ++i)
          out.writeByte(static_cast<uint8_t>((rawOut.getDataSize() >> (8 * i)) & 0xff));
      }
      out.write(gzOut.getData(), gzOut.getDataSize());
    } else {
      out.writeByte(0);
      out.write(rawOut.getData(), rawOut.getDataSize());
    }
  }
  DBG("Plugin state saved successfully");
}

void TONE3000Processor::setStateInformation(const void* data, int sizeInBytes) {
  // The blob is a magic + format flag + payload (see getStateInformation);
  // the payload is decompressed here, before the tree is parsed, so a
  // corrupt compression stream lands on the same "Failed to parse" path as
  // a corrupt tree.
  juce::MemoryBlock raw;
  if (sizeInBytes > static_cast<int>(sizeof(kStateMagic)) &&
      std::memcmp(data, kStateMagic, sizeof(kStateMagic)) == 0) {
    const auto* p = static_cast<const uint8_t*>(data);
    const size_t total = static_cast<size_t>(sizeInBytes);
    switch (p[4]) {
      case 0:  // raw tree bytes
        raw = juce::MemoryBlock(p + 5, total - 5);
        break;
      case 1: {  // 8-byte LE original size + gzip stream
        if (total < 5 + 8 + 2)  // too small for the header + a gzip header
          break;
        int64_t rawSize = 0;
        for (int i = 0; i < 8; ++i)
          rawSize |= static_cast<int64_t>(p[5 + i]) << (8 * i);
        // rawSize is only an exact bound on an intact stream; a truncated
        // blob decompresses short and the getSize() check below clears it.
        juce::MemoryInputStream in(p + 13, total - 13, false);
        // zlibFormat: GZIPCompressorOutputStream emits a zlib-wrapped
        // deflate stream (0x78 0x9c header), not a gzip-wrapped one
        // (0x1f 0x8b) — gzipping with gzipFormat reads 0 bytes from it.
        juce::GZIPDecompressorInputStream gz(&in, false,
                                            juce::GZIPDecompressorInputStream::zlibFormat,
                                            rawSize);
        // Size the output to the recorded original size: a nullptr-backed
        // stream matches the (void*, size_t=0) overload — a 0-byte fixed
        // buffer that swallows every decompressed byte, and the size check
        // below then rejects a perfectly good save. A self-allocating stream
        // sized to rawSize grows exactly as needed without the reallocation
        // churn (and the bad_alloc risk) of starting at 256 bytes.
        juce::MemoryOutputStream out(rawSize > 0 ? rawSize : 256);
        out.writeFromInputStream(gz, -1);
        raw = out.getMemoryBlock();
        if (rawSize >= 0 && raw.getSize() != static_cast<size_t>(rawSize))
          raw = juce::MemoryBlock();
        break;
      }
      default:  // legacy blob: no flag, the tree starts at offset 4
        raw = juce::MemoryBlock(p + 4, total - 4);
        break;
    }
  }

  juce::ValueTree state;
  if (raw.getSize() > 0)
    state = juce::ValueTree::readFromData(static_cast<const char*>(raw.getData()), raw.getSize());

  if (!state.isValid()) {
    juce::Logger::writeToLog("[Restore] Failed to parse plugin state (" +
                             juce::String(sizeInBytes) + " bytes)");
    return;
  }

  if (static_cast<int>(state.getProperty("schemaVersion", 1)) > kStateSchemaVersion) {
    juce::Logger::writeToLog("[Restore] State schema is newer than this build; ignoring");
    return;
  }

  const juce::ValueTree snapshot = state.getChildWithName("ChainSnapshot");
  juce::Logger::writeToLog(
      "[Restore] Restoring state (" + juce::String(sizeInBytes) + " bytes, " +
      juce::String(snapshot.getChildWithName("ChainBlocks").getNumChildren()) + " left / " +
      juce::String(snapshot.getChildWithName("RightChainBlocks").getNumChildren()) +
      " right blocks)");

  // Parameter ids an older build wrote are renamed in place before anything
  // reads them (the tree is this call's own copy); the next save writes the
  // current ids.
  juce::ValueTree parameterState = state.getChildWithName("PARAMETERS");
  juce::ValueTree midiState = state.getChildWithName("MidiMappings");
  if (const int renamed = t3k::legacy_ids::migrateParamIds(parameterState, "id") +
                          t3k::legacy_ids::migrateParamIds(midiState, "targetId");
      renamed > 0)
    juce::Logger::writeToLog("[Restore] Renamed " + juce::String(renamed) + " legacy parameter ids");

  if (parameterState.isValid()) {
    parameters.replaceState(parameterState);
    DBG("Parameters restored from state");
  }

  inputMode.store(static_cast<int>(
      inputModeFromString(state.getProperty("inputMode").toString())));

  // Older projects have no editorScale; keep the 1x default. The editor
  // clamps to its supported range when it reads this.
  editorScale.store(static_cast<double>(state.getProperty("editorScale", 1.0)));
  // Older projects were aspect-locked: no stretch.
  editorStretch.store(static_cast<int>(state.getProperty("editorStretch", 0)));
  // Default matches the UI's default-visible hint bar (see Processor.h).
  editorExtraHeight.store(static_cast<int>(state.getProperty("editorExtraHeight", 36)));

  // A missing child clears the map; a project without mappings must not
  // inherit the previous session's.
  midiMapper.restoreFromValueTree(midiState);

  // A project load is a reconciling restore: matching blocks keep their
  // loaded engines, everything else decodes its embedded model bytes and
  // loads in the background. No synchronous model prepare under the chain
  // lock.
  //
  // Hosts can re-set state mid-playback (DAW preset browsers), so mute-splice
  // the restore like any structural edit. The mute is held until the restored
  // chain's models settle (deferred release below); the first audible buffers
  // are the finished rig gliding in, never the raw dry input of still-loading
  // blocks.
  supersedeStagedPreset();
  ChainEditFade editFade(*this);

  Lane retired;  // destroyed after the lock; see restoreChainSnapshot
  {
    juce::ScopedLock lock(chainMutex);

    retired = restoreChainSnapshot(snapshot);
    // E-2: re-hydrate convolver engines from their persisted IR paths (the
    // state carries the reference, not the bytes). No-op without one.
    restoreConvIrsLocked();  // updates latency, bumps revision

    pendingAddSide = ChainSide::Left;
    activePresetId = state.getProperty("activePresetId").toString();
    activePresetName = state.getProperty("activePresetName").toString();
    // A project/state load replaces the whole session; undoing across it
    // would resurrect chains the user never saw in this session.
    chainHistory.clear();
  }

  editFade.releaseWhenChainLoadsSettle();

  // Tell the host the whole parameter set may have moved. CLAP requires an
  // explicit CLAP_PARAM_RESCAN_VALUES after a state load (clap-juce-extensions
  // maps programChanged to exactly that); VST3/AU hosts drive their own state
  // restores and treat this as a harmless values refresh.
  //
  // Not in the AU wrapper. Its only caller is the host's own restore
  // (RestoreState), during which JUCE holds back every AU event; this one
  // would go out anyway, as ClassInfo and PresentPreset property changes
  // from inside the host's ClassInfo set. Logic can crash handling those
  // while a project is still loading (issue #278).
  if (wrapperType != wrapperType_AudioUnit)
    updateHostDisplay(ChangeDetails{}.withProgramChanged(true));

  DBG("Plugin state restored successfully");
}
