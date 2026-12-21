// Effect-kind + subtype -> approved two-tone artwork (AudioIcons.h).
// Subtype ints come from ChainBlock; their code-side names are authoritative
// (Delay.h kNumModes names, Compressor.h modeName, Reverb.h modeName).
#pragma once

#include <ChainBlock.h>

#include "AudioIcons.h"
#include "CustomIcons.h"

namespace t3k::ui {

// The per-mode overdrive pedal-circuit icon. The 12 pedals map to the three
// drive-type circuits by character: the high-gain distortions (808/9-Scream,
// One/BAT/XXL/M-Distortion) -> kDistortion, the fuzzes (F/M-Fuzz) -> kFuzz,
// and the clean/silicon drives (B/O/S-Drive, T-Boost) -> kOverdrive (the
// default stompbox). Large (full-render) + *Node (in-chain) variants.
inline const char* overdriveIconFor(int mode) {
  switch (mode) {
    case 0: case 1: case 5: case 6: case 7: case 8:
      return audio_icons::kDistortion;
    case 9: case 10:
      return audio_icons::kFuzz;
    default:
      return audio_icons::kOverdrive;
  }
}
inline const char* overdriveNodeIconFor(int mode) {
  switch (mode) {
    case 0: case 1: case 5: case 6: case 7: case 8:
      return audio_icons::kDistortionNode;
    case 9: case 10:
      return audio_icons::kFuzzNode;
    default:
      return audio_icons::kOverdriveNode;
  }
}

// By block type: the non-effect faces. nullptr = no two-tone artwork (the
// caller falls back to its single-tone glyph).
inline const char* audioIconFor(ChainBlockType type) {
  if (type == ChainBlockType::NAM) return audio_icons::kAmp;
  if (type == ChainBlockType::IR) return audio_icons::kIrSpeaker;
  return nullptr;  // INSERT: none; EFFECT: use the EffectKind overload.
}

// By EffectKind + the subtype ints (ChainBlock's axis). Chorus/tremolo carry
// no subtype int, so they resolve to the family artwork until a mode field
// exists. Wave stays single-tone (kFxWave) by returning nullptr.
inline const char* audioIconFor(EffectKind kind, int delayMode, int compMode, int reverbMode) {
  if (kind == EffectKind::Delay) {
    // Delay.h: 0 Digital, 1 Tape, 2 BBD, 3 Mod, 4 Magnetic, 5 MemGuy.
    // Tape = the two-reel machine (tape-delay artwork); BBD = the
    // chip-driven stomp (kAnalogDelay art); MemGuy = the Memory-Man-style
    // stomp (kBbd, the DMM look the user approved for it).
    if (delayMode == 1) return audio_icons::kTapeDelay;
    if (delayMode == 2) return audio_icons::kAnalogDelay;  // BBD: the chip-driven stomp
    if (delayMode == 3) return audio_icons::kModDelay;
    if (delayMode == 4) return audio_icons::kMagEcho;
    if (delayMode == 5) return audio_icons::kBbd;  // MemGuy: Memory-Man stomp
    return audio_icons::kDigitalDelay;
  }
  if (kind == EffectKind::Compressor) {
    // Compressor.h modeName: 1 Tube,2 Opto,3 FET,4 Vari-Mu, else VCA
    if (compMode == 1) return audio_icons::kTubeCompressor;
    if (compMode == 2) return audio_icons::kOptoCompressor;
    if (compMode == 3) return audio_icons::kFetCompressor;
    if (compMode == 4) return audio_icons::kVariMuCompressor;
    return audio_icons::kVcaCompressor;
  }
  if (kind == EffectKind::Reverb) {
    // Reverb.h modeName: 0 Plate,1 Spring,2 Room,3 Chamber,4 Hall,5 Digital
    if (reverbMode == 1) return audio_icons::kReverb;
    if (reverbMode == 2) return audio_icons::kRoomReverb;
    if (reverbMode == 3) return audio_icons::kChamberReverb;
    if (reverbMode == 4) return audio_icons::kHallReverb;
    if (reverbMode == 5) return audio_icons::kDigitalReverb;
    return audio_icons::kPlateReverb;
  }
  if (kind == EffectKind::Chorus) return audio_icons::kChorus;
  if (kind == EffectKind::Tremolo) return audio_icons::kTremolo;
  if (kind == EffectKind::AmpTremolo) return custom_icons::kFxAmpTremolo;  // dedicated amp-cab + pulse-bars art (same glyph on every surface, like springReverb/oceanReverb)
  if (kind == EffectKind::Convolution) return audio_icons::kConvolution;
  if (kind == EffectKind::Cabinet) return audio_icons::kCabinet;  // dedicated cabinet (speaker-cone) art
  if (kind == EffectKind::Volume) return audio_icons::kVolume;
  if (kind == EffectKind::Overdrive) return audio_icons::kOverdrive;  // stompbox pedal-face art
  if (kind == EffectKind::Imperator) return custom_icons::kFxImperatorPedal;  // dedicated Imperator pedal-face art
  if (kind == EffectKind::Timotheos) return custom_icons::kFXTimotheosPedal;  // dedicated Timotheos pedal-face art
  if (kind == EffectKind::EchoBoost) return custom_icons::kFxEchoBoostPedal;  // dedicated Echo Boost pedal-face art
  if (kind == EffectKind::RetroReverb) return audio_icons::kDigitalReverb;  // vintage-verb digital reverb
  if (kind == EffectKind::RackReverb) return audio_icons::kRackReverb;  // the dedicated 80s studio-rack reverb art
  if (kind == EffectKind::StudioReverb) return audio_icons::kReverb;  // the plain reverb art (no dedicated studio icon yet)
  if (kind == EffectKind::SpringReverb) return custom_icons::kFxSpringReverb;  // dedicated spring-coil art
  if (kind == EffectKind::AmpSpring) return custom_icons::kFxAmpSpring;  // dedicated spring-in-a-tank faceplate art (same glyph on every surface, like springReverb/oceanReverb)
  if (kind == EffectKind::OceanReverb) return custom_icons::kFxOceanReverb;  // dedicated ocean-wave art
  if (kind == EffectKind::FetCompressor) return audio_icons::kFetCompressor;  // the FET-compressor art (same as the COMP's FET mode)
  if (kind == EffectKind::StudioCompressor) return audio_icons::kCompressor;  // the generic compressor art (no dedicated studio icon yet)
  if (kind == EffectKind::Stress8) return audio_icons::kStress8;  // the dedicated hardware-faceplate compressor art (2026-12 testing wave)
  if (kind == EffectKind::BbdDelay) return audio_icons::kBbd;  // the analog bucket-brigade delay stomp
  if (kind == EffectKind::TapeEcho) return audio_icons::kSeDelayNode;  // the SE-style tape-echo delay art
  if (kind == EffectKind::EpTape) return custom_icons::kFxEpTape;  // dedicated tape-echo faceplate art (same glyph on every surface, like springReverb/oceanReverb)
  if (kind == EffectKind::StudioChorus) return audio_icons::kCeChorus;  // the dedicated ce-chorus art
  if (kind == EffectKind::JuneChorus) return audio_icons::kJuneChorus;  // the two-voice crossing-waves art
  if (kind == EffectKind::C1Chorus) return audio_icons::kC1Chorus;  // the de-branded chorus-pedal panel art
  if (kind == EffectKind::UniMod) return audio_icons::kUniMod;  // the console/pedal-face opto modulator art
  if (kind == EffectKind::Vibrato) return audio_icons::kVibrato;  // the sine-wave vibrato art
  if (kind == EffectKind::Phaser) return audio_icons::kPhaser;  // the phase-shifter zigzag art
  if (kind == EffectKind::AutoWah) return audio_icons::kAutowah;  // the envelope-filter sweep art
  if (kind == EffectKind::RackDelay) return audio_icons::kRackDelay;  // the dedicated 80s studio-rack delay art
  return nullptr;
}

// By effectKind string (ChainItem's axis) + the same subtype ints.
inline const char* audioIconFor(const juce::String& effectKind, int delayMode, int compMode,
                                int reverbMode) {
  return audioIconFor(effectKindFromString(effectKind), delayMode, compMode, reverbMode);
}

// ChainBlock convenience: pulls the subtype ints off the block.
inline const char* audioIconFor(const ChainBlock& block) {
  if (block.effectKind == EffectKind::Overdrive)
    return overdriveIconFor(block.overdriveMode);  // per-pedal circuit icon
  return audioIconFor(block.effectKind, block.delayMode, block.compMode, block.reverbMode);
}

// Node-view (low-detail) variant of the same lookup: the *Node bodies from
// AudioIcons.h for the ~30px strip cells. Same mode maps as audioIconFor.
inline const char* audioNodeIconFor(EffectKind kind, int delayMode, int compMode,
                                    int reverbMode) {
  if (kind == EffectKind::Delay) {
    if (delayMode == 1) return audio_icons::kTapeDelayNode;
    if (delayMode == 2) return audio_icons::kAnalogDelayNode;  // BBD: the chip-driven stomp
    if (delayMode == 3) return audio_icons::kModDelayNode;
    if (delayMode == 4) return audio_icons::kMagEchoNode;
    if (delayMode == 5) return audio_icons::kBbdNode;  // MemGuy: Memory-Man stomp
    return audio_icons::kDigitalDelayNode;
  }
  if (kind == EffectKind::Compressor) {
    if (compMode == 1) return audio_icons::kTubeCompressorNode;
    if (compMode == 2) return audio_icons::kOptoCompressorNode;
    if (compMode == 3) return audio_icons::kFetCompressorNode;
    if (compMode == 4) return audio_icons::kVariMuCompressorNode;
    return audio_icons::kVcaCompressorNode;
  }
  if (kind == EffectKind::Reverb) {
    if (reverbMode == 1) return audio_icons::kReverbNode;
    if (reverbMode == 2) return audio_icons::kRoomReverbNode;
    if (reverbMode == 3) return audio_icons::kChamberReverbNode;
    if (reverbMode == 4) return audio_icons::kHallReverbNode;
    if (reverbMode == 5) return audio_icons::kDigitalReverbNode;
    return audio_icons::kPlateReverbNode;
  }
  if (kind == EffectKind::Chorus) return audio_icons::kChorusNode;
  if (kind == EffectKind::JuneChorus) return audio_icons::kJuneChorusNode;  // the two-voice crossing-waves node art
  if (kind == EffectKind::BbdChorus) return audio_icons::kBbdChorusNode;  // the BBD chorus pedal (2x2 knobs + footswitch plate)
  if (kind == EffectKind::C1Chorus) return audio_icons::kC1ChorusNode;  // the de-branded chorus-pedal node art
  if (kind == EffectKind::StudioChorus) return audio_icons::kCeChorusNode;  // the dedicated ce-chorus node art
  if (kind == EffectKind::UniMod) return audio_icons::kUniModNode;  // the console/pedal-face opto modulator node art
  if (kind == EffectKind::Vibrato) return audio_icons::kVibratoNode;  // the sine-wave vibrato node art
  if (kind == EffectKind::Phaser) return audio_icons::kPhaserNode;  // the phase-shifter zigzag node art
  if (kind == EffectKind::AutoWah) return audio_icons::kAutowahNode;  // the envelope-filter node art
  if (kind == EffectKind::Tremolo) return audio_icons::kTremoloNode;
  if (kind == EffectKind::AmpTremolo) return custom_icons::kFxAmpTremolo;  // dedicated amp-tremolo art (same glyph as the tile/gallery, like the pedal faces)
  if (kind == EffectKind::Convolution) return audio_icons::kConvolutionNode;
  if (kind == EffectKind::Cabinet) return audio_icons::kCabinetNode;  // dedicated cabinet node art
  if (kind == EffectKind::Volume) return audio_icons::kVolumeNode;
  if (kind == EffectKind::Overdrive) return audio_icons::kOverdriveNode;  // stompbox pedal-face node art
  if (kind == EffectKind::Imperator) return custom_icons::kFxImperatorPedal;  // dedicated Imperator pedal art (same face as the tile/gallery, like springReverb/oceanReverb)
  if (kind == EffectKind::Timotheos) return custom_icons::kFXTimotheosPedal;  // dedicated Timotheos pedal art (same face as the tile/gallery)
  if (kind == EffectKind::EchoBoost) return custom_icons::kFxEchoBoostPedal;  // dedicated Echo Boost pedal art (boost/color block, same face as the tile/gallery)
  if (kind == EffectKind::RetroReverb) return audio_icons::kDigitalReverbNode;  // vintage-verb digital reverb
  if (kind == EffectKind::RackReverb) return audio_icons::kRackReverbNode;  // the dedicated 80s studio-rack reverb node art
  if (kind == EffectKind::StudioReverb) return audio_icons::kReverbNode;  // the plain reverb node art (no dedicated studio icon yet)
  if (kind == EffectKind::BbdDelay) return audio_icons::kBbdNode;  // the analog bucket-brigade delay node
  if (kind == EffectKind::RackDelay) return audio_icons::kRackDelayNode;  // the dedicated 80s studio-rack delay node
  if (kind == EffectKind::StudioCompressor) return audio_icons::kCompressorNode;  // the generic compressor node art (no dedicated studio icon yet)
  if (kind == EffectKind::Stress8) return audio_icons::kStress8Node;  // the dedicated Stress-8 faceplate node art
  return nullptr;
}

inline const char* audioNodeIconFor(const juce::String& effectKind, int delayMode,
                                    int compMode, int reverbMode) {
  return audioNodeIconFor(effectKindFromString(effectKind), delayMode, compMode, reverbMode);
}

inline const char* audioNodeIconFor(const ChainBlock& block) {
  if (block.effectKind == EffectKind::Overdrive)
    return overdriveNodeIconFor(block.overdriveMode);  // per-pedal circuit icon
  return audioNodeIconFor(block.effectKind, block.delayMode, block.compMode, block.reverbMode);
}

// The single-tone FALLBACK glyph a node cell draws when the kind (or its
// mode) has no two-tone *Node art. NodeModel's kind table uses these as its
// `icon` field, so nodes and menus share ONE kind->artwork source.
inline const char* nodeKindGlyph(const char* kind) {
  if (kind == "delay") return custom_icons::kFxDelay;
  if (kind == "tapeEcho") return audio_icons::kSeDelayNode;
  if (kind == "eptape") return custom_icons::kFxEpTape;  // dedicated tape-echo faceplate glyph
  if (kind == "studioChorus") return audio_icons::kCeChorusNode;  // the dedicated ce-chorus node art
  if (kind == "rackDelay") return audio_icons::kRackDelayNode;
  if (kind == "studioDelay") return audio_icons::kDelayNode;
  if (kind == "bbdDelay") return audio_icons::kBbdNode;
  if (kind == "overdrive") return custom_icons::kFxOverdrive;
  if (kind == "imperator") return custom_icons::kFxImperatorPedal;  // dedicated Imperator pedal-face glyph
  if (kind == "timotheos") return custom_icons::kFXTimotheosPedal;  // dedicated Timotheos pedal-face glyph
  if (kind == "echoBoost") return custom_icons::kFxEchoBoostPedal;  // dedicated Echo Boost pedal-face glyph
  if (kind == "retroreverb") return audio_icons::kReverbNode;
  if (kind == "rackreverb") return audio_icons::kRackReverbNode;
  if (kind == "studioCompressor") return audio_icons::kCompressorNode;
  if (kind == "stress8") return audio_icons::kStress8Node;  // the dedicated Stress-8 faceplate node art
  if (kind == "studioreverb") return audio_icons::kReverbNode;
  if (kind == "chorus") return custom_icons::kFxChorus;
  if (kind == "juneChorus") return audio_icons::kJuneChorusNode;  // the two-voice crossing-waves node art
  if (kind == "uniMod") return audio_icons::kUniModNode;  // the console/pedal-face opto modulator node art
  if (kind == "vibrato") return audio_icons::kVibratoNode;  // the sine-wave vibrato node art
  if (kind == "phaser") return audio_icons::kPhaserNode;  // the phase-shifter zigzag node art
  if (kind == "autowah") return audio_icons::kAutowahNode;  // the envelope-filter node art
  if (kind == "bbdChorus") return audio_icons::kBbdChorusNode;  // the BBD chorus pedal (2x2 knobs + footswitch plate)
  if (kind == "c1Chorus") return audio_icons::kC1ChorusNode;  // the de-branded chorus-pedal node art
  if (kind == "tremolo") return custom_icons::kFXTremolo;
  if (kind == "ampTremolo") return custom_icons::kFxAmpTremolo;  // dedicated amp-tremolo glyph (cab + pulse bars)
  if (kind == "compressor") return custom_icons::kFxCompressor;
  if (kind == "fetCompressor") return audio_icons::kFetCompressorNode;
  if (kind == "reverb") return custom_icons::kFxReverb;
  if (kind == "springReverb") return custom_icons::kFxSpringReverb;
  if (kind == "ampspring") return custom_icons::kFxAmpSpring;  // dedicated spring-in-a-tank faceplate glyph
  if (kind == "oceanReverb") return custom_icons::kFxOceanReverb;
  if (kind == "convolution") return custom_icons::kFxConv;
  if (kind == "cabinet") return custom_icons::kFxConv;
  if (kind == "wave") return custom_icons::kFxWave;
  if (kind == "volume") return custom_icons::kFxVolume;
  return custom_icons::kFxTone;  // NAM amp / tone: the tone glyph
}

// The artwork a NODE SQUARE draws for a fresh block of `kind` (default mode
// 0): the low-detail *Node art where the kind has it, else its single-tone
// glyph. The add menus (gallery + node view) render their leaf rows through
// this, so a menu row and the node it creates always show the SAME icon.
inline const char* nodeKindIcon(const char* kind) {
  if (kind == "namamp") return audio_icons::kAmpNode;  // the NAM cell's amp face
  if (kind == "overdrive") return overdriveNodeIconFor(0);  // the pedal's default circuit
  if (const char* svg = audioNodeIconFor(kind, 0, 0, 0)) return svg;
  return nodeKindGlyph(kind);
}

}  // namespace t3k::ui
