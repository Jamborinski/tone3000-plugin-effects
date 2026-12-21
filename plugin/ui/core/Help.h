// Hint-bar copy (port of helpText.ts). Every control
// publishes a one-line hint while hovered; all wording lives here so it stays
// consistent. Desktop copy is authored once and re-worded for touch devices
// in a single pass (`Right-click` -> `Touch and hold`, `click` -> `tap`).
#pragma once

#include <functional>

#include <juce_core/juce_core.h>

namespace t3k::ui::help {

enum class Key {
  // NOTE (help::Key persistence watch item): these values are COMPILE-TIME
  // IN-MEMORY indices only -- they select copy at runtime and are NEVER
  // serialized (no save file, preset, or preferences file stores a Key int;
  // verified by audit). Inserting a key here shifts every later value, which
  // is safe precisely because nothing persists them -- never add a Key int
  // to any persisted format.
  // Faceplate: gains (the inputMode* rows are the input-mode menu's entries)
  inputLevel, inputMode, inputModeSum, inputModeStereo, inputModeDualMono, inputModeLeft,
  inputModeRight, outputLevel, outputBalance, autoBalance,
  // Faceplate: gate, pitch shift, tone stack, stereo image (spread / align)
  gate, gatePower, gateRelease, gateHold, gateRange,
  pitch, pitchPower, pitchStep, pitchTonality, pitchWindow, pitchMix,
  toneBass, toneMiddle, toneTreble, tonePower,
  spreadOffset, spreadWobble, spreadWobblePower, spreadCrossover, spreadCrossoverPower,
  spreadDiffuse, spreadPre, spreadAdvert, spreadPower, imageCorrelation, spreadMonoOutput, spreadDualMono,
  alignOffset, alignWobble, alignWobblePower, alignCrossover, alignCrossoverPower,
  alignDiffuse, alignAdvert, alignPower, autoAlign,
  // Top bar
  tuner, undo, redo, settings, account, monoMode, stereoMode,
  // Presets
  presetPrev, presetNext, presetBrowse, presetSave, presetNew, presetRename, presetDelete,
  presetReorder, presetDrag, presetPcToggle, presetPc,
  // Tone browser
  browserSearch, browserSearchProfile, browserMoreFilters, browserFewerFilters, browserVerified, browserProfile, browserGear,
  browserSort, browserFormat, browserTags, browserMakes, browserCreators, browserCalibrated,
  browserClearFilter, browserProfileLocked, browserCalibratedIr, browserBackToTrending,
  browserAudio, browserAudioRemove, browserAudioRetry, browserAudioChoose,
  browserAudition, browserAuditionStop,
  // Sign-in screen
  signInBack, signInCopyLink, signInPhone, signInNewCode, signInRetry, signInDismiss,
  // Chain gallery
  addTile, closeToneBrowser, copyBlock, pasteBlock,
  // Node view (small block grid + parameter strip, views/nodeview)
  nodeViewToggle, nodeView, nodeEmptySlot, node, nodePower, nodeRemove, nodeMode,
  addEffectDelay, addEffectChorus, addEffectTremolo, addEffectCompressor,
  addEffectReverb, addEffectSpringReverb, addEffectOceanReverb, addEffectConvolution, addEffectNamAmp, addEffectWaveGen, effectWaveGen, waveLevel, waveShape, waveMode, waveBurstRate, waveBurstMs, addEffectVolume, effectVolume, volume, effectConvolution, convGain, convDry, convWidth, convStartS, convEndS, convPitch,
  convPre, convFadeIn, convFadeOut, convInCurve, convOutCurve, convMod, convIrLoad, addEffectCabinet, effectCabinet, cabBlend, cabLevelA, cabLevelB, cabPanA, cabPanB, cabSmoothA, cabSmoothB, cabLpA, cabLpB, cabHpA, cabHpB, cabLowA, cabLowB, cabMidA, cabMidB, cabHighA, cabHighB, cabPunchA, cabPunchB, cabPhaseTimeA, cabPhaseTimeB, cabAutoAlign, effectReverb, reverbDecay, reverbPre, reverbTone, reverbSize, reverbWidth, reverbDwell, reverbType, reverbMode, reverbDensity, reverbMod, reverbSprings, reverbSag, reverbBright, reverbBloom, reverbEarly, reverbAir, reverbVolley, reverbBass, reverbBuild, reverbSpace, reverbDry, reverbSharedMod, reverbLoCut, reverbShape, effectDelay,
  // Ocean Reverb (the FDN wash): dedicated copy — the generic effect* keys read as chorus/delay/plate
  oceanSize, oceanFeedback, oceanDamping, oceanLoCut, oceanPreDiffuse, oceanTankDiffuse, oceanModRate, oceanModDepth, oceanSpread, oceanBloom,
  // Spring Reverb (multi-coil mechanical spring): dedicated copy — the generic effect* keys read as chorus/delay/IR
  springSize, springResonance, springDamping, springCoupling, springSpread, springPitch,
  springCoils, springStages, springModRate, springModDepth, springWidth,
  // FET Compressor (FET feedback comp): dedicated copy — the generic
  // effect*/comp* keys read as the VCA/Opto compressor and misdescribe the
  // ratio-tied threshold, the detented 7-position times, and the SC EQ face.
  fetRatio, fetThreshold, fetBody, fetMid, fetPresence, fetSat, fetAttack, fetRelease, fetSag, fetScHp, fetScLp, fetDetect, fetMode, fetPreset,
  addEffectFetCompressor, effectFetCompressor,
  effectChorus, effectTremolo, effectCompressor, effectMix, effectTime, effectFeedback, effectRate, effectDepth, effectInput, effectOutput,
  effectDamping, delaySpread, effectSpread, delayMode, delayPing, delayHeads, delayChip, delayMod, delayRate, effectTone, effectWave, effectBpm, effectSubdivision, studioDelayTone, studioDelayMod, studioDelayModRate, studioDelayDensity, studioDelayDucking, studioDelayEqLow, studioDelayDiffSize, studioDelayColorDrive, studioDelayColorAge, studioDelayStyle, studioDelayTapA, studioDelayTapB, studioDelayTapC, studioDelayTapD, studioDelaySpread, studioDelayWidth, studioDelayAir, addEffectBbdDelay, effectBbdDelay, bbdDelayTone, bbdDelayModRate, bbdDelayModDepth, bbdDelayWidth, bbdDelayGrain, bbdDelayDirt, bbdDelayMode, bbdDelayTime2, bbdDelayTime3, bbdDelayLevel2, bbdDelayLevel3, bbdDelayTap2, bbdDelayTap3, bbdDelayTap1, addEffectTapeEcho, effectTapeEcho, tapeEchoHead1, tapeEchoHead2, tapeEchoHead3, tapeEchoRev, tapeEchoRate, tapeEchoIntensity, tapeEchoInput, tapeEchoAge, tapeEchoNoise, tapeEchoWow, tapeEchoBass, tapeEchoTreble, tapeEchoEchoLevel, tapeEchoReverbLevel, tapeEchoSpring, tapeEchoSync, tapeEchoEchoPan, tapeEchoReverbPan, tapeEchoDwell, tapeEchoSpringSize, tapeEchoSpringDecay, tapeEchoSpringDark, tapeEchoSpringDiffuse, tapeEchoWidth, tapeEchoDetune, tapeEchoMode, tapeEchoPingPong, addEffectJuneChorus, effectJuneChorus, juneChorusMode, juneChorusC1Enable, juneChorusC2Enable, juneChorusC1Rate, juneChorusC2Rate, juneChorusC1Level, juneChorusC2Level, juneChorusDepth, juneChorusC1Time, juneChorusC2Time, juneChorusC1Tone, juneChorusC2Tone, juneChorusFeedback, juneChorusWidth, addEffectBbdChorus, effectBbdChorus, bbdChorusMix, bbdChorusDelay, bbdChorusRegen, bbdChorusStages, bbdChorusWave, bbdChorusSlowRate, bbdChorusFastRate, bbdChorusDepth, bbdChorusDetune, bbdChorusAA, bbdChorusLpfFreq, bbdChorusLpfQ, bbdChorusWidth, bbdChorusClarity, bbdChorusClean, addEffectRackDelay, effectRackDelay, rackDelayTime, rackDelayFeedback, rackDelayDrive, rackDelayHigh, rackDelayDark, rackDelayBits, rackDelayWidth, rackDelayTime2, rackDelayLevel1, rackDelayLevel2, rackDelayTap1, rackDelayTap2, rackDelayTime3, rackDelayLevel3, rackDelayTap3, rackDelayTime2x, rackDelayRate48, rackDelayModRate, rackDelayModDepth, rackDelayNoise, rackDelayVint, rackDelayMode, rackDelayPingPong, addEffectOverdrive, effectOverdrive, overdriveDrive, overdriveTone, overdriveLevel, addEffectImperator, effectImperator, imperatorDrive, imperatorTone, imperatorPresence, imperatorVolume, imperatorClipMode, imperatorSupply, addEffectTimotheos, effectTimotheos, timotheosDrive, timotheosBass, timotheosTone, timotheosLevel, timotheosClip, timotheosSupply, addEffectEchoBoost, effectEchoBoost, echoBoostVolume, echoBoostMode, echoBoostInputTrim, echoBoostOutputTrim, echoBoostTrimLink, echoBoostOutputLoad, addEffectRetroReverb, effectRetroReverb, retroReverbMode, retroReverbDecay, retroReverbPre, retroReverbDiffusion, retroReverbCrossover, retroReverbTreble, retroReverbMid, retroReverbBass, retroReverbModRate, retroReverbModDepth, retroReverbDirt,
    retroReverbWidth, retroReverbAlt, addEffectRackReverb, effectRackReverb, rackReverbMode, rackReverbDecay, rackReverbDamp, rackReverbPre, rackReverbDiffuse, rackReverbEarly, rackReverbLate, rackReverbSize, rackReverbBits, rackReverbNoise, rackReverbDark, rackReverbHp, rackReverbDrive, rackReverbWidth, rackReverbRate48, rackReverbModRate, rackReverbModDepth, rackReverbVint, addEffectStudioCompressor, effectStudioCompressor, studioCompressorThreshold, studioCompressorRatio, studioCompressorAttack, studioCompressorRelease, studioCompressorMakeup, studioCompressorMix, studioCompressorKnee, studioCompressorDrive, studioCompressorSag, studioCompressorZeroLatency, studioCompressorScHp, studioCompressorEqLowFreq, studioCompressorEqLowGain, studioCompressorEqMidFreq, studioCompressorEqMidGain, studioCompressorEqMidQ, studioCompressorEqHighFreq, studioCompressorEqHighGain, studioCompressorHighQuality, studioCompressorLatencyMode, addEffectStudioReverb, effectStudioReverb, studioReverbMode, studioReverbDecay, studioReverbPre, studioReverbSize, studioReverbDiffusion, studioReverbLoCut, studioReverbHiCut, studioReverbTone, studioReverbWidth, studioReverbModRate, studioReverbModDepth, studioReverbDuck, studioReverbSpace, tremoloRate, tremoloDepth, tremoloTone, tremoloLfo, tremoloSpread, compRatio, compAttack, compRelease, compTone, compScHp, compMode, compThreshold, compMakeup, compIn, compMbc, compClip, compKnee, compType,
  loadFileTile, loadFolderTile, blockPower,
  // NAM Amp strip knobs (views/nodeview: the amp control chain on a tone)
  ampVoice, ampModel, ampPre, ampEq100, ampEq300, ampEq1k,
  ampLC, ampHC, ampDepth, ampPres, ampToneBass, ampToneMid, ampToneTreb,
  retryLoad, swapTone, removeBlock, panLeft, panRight, panLink, monoSum, panMonoSum, soloLeft,
  soloRight, invertLeft, invertRight, swapChains, routingGap, branchJunction, mergeJunction,
  branchHere, mergeHere, mergedSum, panMerged, alignDeckMerged,
  // Block card
  blockIn, blockOut, blockOutIr, blockMix, blockNormalize, blockNormalizeOverridden, blockSize,
  irStereo, irMonoUser, irMonoFile, irMonoNamAfter, irMonoStereoChains, irMonoDualMono, irMonoOutput,
  irMonoSpread,
  blockSizeChip, blockCalibrated, blockUncalibrated, eqToggle, toneInfo, toneInfoLogin, viewOnT3k,
  favoriteTone, unfavoriteTone, eqSlidersView, eqCurveView, eqReset, eqPre, eqPower, shareTone,
  modelSelectSignedOut, backToChain,
  // EQ editor
  eqFader, eqFaderPass, eqDot, eqFreqChip, eqGainChip, eqQChip,
  // Meters
  clipDot,
  // The hint bar itself
  cpuLoad, hideHints,
  // Add-tile menu: the category headers (Utility/Delays/Reverb/Modulation/
  // Dynamics/Drive/Amp) that group the 19 effect kinds into submenus.
  addEffectsCatUtility, addEffectsCatDelays, addEffectsCatReverb,
  addEffectsCatModulation, addEffectsCatDynamics, addEffectsCatDrive,
  addEffectsCatAmp,
  // Studio Chorus (the 10-knob studio chorus engine)
  addEffectStudioChorus, effectStudioChorus, studioChorusMode, studioChorusRate, studioChorusDepth, studioChorusOffset, studioChorusWidth, studioChorusColor, studioChorusTone, studioChorusInput, studioChorusOutput, studioChorusDelay, studioChorusHpf, studioChorusPan,
  // Uni-Mod (the optical phase-modulation swirl)
  addEffectUniMod, effectUniMod, uniModMode, uniModSpeedDiv2, uniModBig, uniModSpeed, uniModIntensity, uniModSwirl, uniModDrive, uniModMatch, uniModTone, uniModFeedback, uniModSpread, uniModWidth,
  // Vibrato (the dedicated pitch-vibrato block -- NOT the Uni-Mod's internal
  // Vibrato mode: this is the standalone vibrato effect).
  addEffectVibrato, effectVibrato, vibratoMode, vibratoRate, vibratoDepth, vibratoTime, vibratoSpread, vibratoTone, vibratoFeedback,
  // Phaser (the dedicated phase-shifter block -- a sibling of the modulation
  // family: a swept allpass ladder, NOT any other effect's internal phase).
  addEffectPhaser, effectPhaser, phaserMode, phaserRate, phaserDepth, phaserFeedback, phaserTone,
  // Auto Wah (the dedicated envelope filter -- a swept bandpass/lowpass whose
  // cutoff rides the input envelope; NOT any other effect's internal filter).
  addEffectAutoWah, effectAutoWah, autowahMode, autowahDirection, autowahSensitivity,
  autowahAttack, autowahRelease, autowahMinFreq, autowahMaxFreq, autowahResonance,
  // C-1 Chorus (the classic 512-stage BBD chorus ensemble; Chorus/Vibrato
  // mode wave + the Stereo Spread toggle). Block Mix rides effectMix (the
  // standard block-level blend, not a c1 key).
  addEffectC1Chorus, effectC1Chorus, c1ChorusLevel, c1ChorusIntensity,
  c1ChorusVibDepth, c1ChorusVibRate, c1ChorusStereoSpread,
  // Stress-8 (the stereo compressor). Block Mix rides effectMix like every
  // other block, so there is no stress8Mix key of its own. The COLOR and
  // DYNAMICS axes ride the header's two-axis mode selector (no keys of their
  // own); the stereo Link control left the product (the engine links by
  // default), so its key is gone too.
  addEffectStress8, effectStress8, stress8InputGain, stress8InputTrim, stress8Threshold, stress8Attack,
  stress8Release, stress8OutputGain, stress8Ratio, stress8DetectorMode, stress8Hpf,
  stress8EqLowGain, stress8EqLowFreq, stress8EqMidGain, stress8EqMidFreq,
  stress8EqMidQ, stress8EqHighGain, stress8EqHighFreq,
  // Amp Spring (the stereo spring reverb). Block Mix rides effectMix like
  // every other block, so there is no ampSpringMix key of its own. The TANK
  // (six spring-tank characters) and MIX (Pre / Verb / Duck) axes ride
  // the header's two-axis mode selector (no keys of their own).
  addEffectAmpSpring, effectAmpSpring, ampSpringDrive, ampSpringHpf, ampSpringLpf,
  ampSpringPreampType, ampSpringPredelay, ampSpringTension, ampSpringDecay,
  ampSpringExcitation, ampSpringWidth, ampSpringDucking, ampSpringMid,
  ampSpringPresence, ampSpringVolume, ampSpringModRate, ampSpringModDepth,
  // EP Tape (the stereo tape echo). Block Mix rides effectMix like every
  // other block; the engine's internal mix + output trim carry dedicated
  // keys (epTapeMix / epTapeOutGain) because the engine's wet leg and the
  // block blend are separate machinery. The MODE (Echo / Off /
  // SoundOnSound) + PREAMP (Early / Late) axes ride the header selector +
  // the node strip's family menu; the ERASE momentary carries epTapeErase.
  addEffectEpTape, effectEpTape, epTapeInGain, epTapeDelay, epTapeSustain,
  epTapeRecord, epTapeVolume, epTapeBass, epTapeMid, epTapeWow,
  epTapeFlutter, epTapeTreble, epTapeVarispeed, epTapeNoise, epTapeDucking,
  epTapeAge, epTapeOutGain, epTapeMix, epTapeMode, epTapePreampType,
  epTapeErase, epTapeHead1, epTapeHead2, epTapeHead3,
};

// The (touch-reworded when applicable) copy for a key.
const juce::String& text(Key key);

// Gallery tile: leads with the tone's own name.
juce::String toneTile(const juce::String& title);
// Curve-type selector buttons in the EQ editor.
juce::String bandType(const juce::String& label);

// A control's name from its hint, for screen readers: the lead before the
// first ": " ("Undo: step back..." -> "Undo"), or the whole hint without one.
juce::String lead(const juce::String& hint);

// A hint as a screen reader's help: without a lead that repeats the
// control's name ("Undo: revert last chain edit." after "Undo" becomes
// "Revert last chain edit."), so the name is not spoken twice. The hint bar
// keeps the full hint.
// Desktop "Right-click: advanced." also names Shift+F10, the keyboard way.
juce::String spokenHelp(const juce::String& name, const juce::String& hint);

// Speak a status change that only paints somewhere else (a toast, a banner,
// results landing) through the platform's screen reader, if one is running.
// Interrupts nothing: it queues after whatever is being read.
void announce(const juce::String& text);

// Also hand every announcement to `observer` (nullptr stops). For the UI
// self-tests, which check what would be spoken; the product never sets it.
void observeAnnouncements(std::function<void(const juce::String&)> observer);

}  // namespace t3k::ui::help
