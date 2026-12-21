#include "NodeModel.h"

#include "core/AddMenuCategories.h"
#include "core/AudioIcon.h"

namespace t3k::ui::nodeview {

namespace {
// Per-kind colour coding per the user's 8-category table (m02397):
//   Red = Amps/Preamps/Cabs, Orange = Distortion (pedal tones),
//   Yellow = Volume & Pan / Wah, Green = Delay,
//   Blue = Modulation (chorus/tremolo/flanger/phaser/rotary),
//   Pink = Filter/Pitch/Synth, Cyan = EQ & Dynamics (compressor),
//   Purple = Reverb (all subtypes including convolution),
//   White = Looper / Utilities (wave).
// Toned for this repo's dark surfaces; local constants, not theme tokens.
const Kind kKindDelay = {juce::Colour(62, 207, 142), nodeKindGlyph("delay"), "Delay"};
// Studio Delay is a delay block (reuses the delay icon) in a lighter teal so it
// reads as its own node distinct from the plain Delay.
const Kind kKindStudioDelay = {juce::Colour(100, 220, 180), nodeKindGlyph("studioDelay"), "Studio Delay"};
const Kind kKindBbdDelay = {juce::Colour(62, 207, 142), nodeKindGlyph("bbdDelay"), "BBD Delay"};
// Tape Echo: the delay family colour (like BBD Delay) with its own glyph.
const Kind kKindTapeEcho = {juce::Colour(62, 207, 142), nodeKindGlyph("tapeEcho"), "Tape Echo"};
// EP Tape: the delay family green (like Tape Echo) with its own tape-reel
// faceplate glyph.
const Kind kKindEpTape = {juce::Colour(62, 207, 142), nodeKindGlyph("eptape"), "EP Tape"};
// Studio Chorus: the modulation family colour (like Chorus) with its own glyph.
const Kind kKindStudioChorus = {juce::Colour(88, 144, 235), nodeKindGlyph("studioChorus"), "Studio Chorus"};
// June Chorus: the modulation family colour (like Chorus) with its own glyph.
const Kind kKindJuneChorus = {juce::Colour(88, 144, 235), nodeKindGlyph("juneChorus"), "June Chorus"};
// Uni-Mod: a sibling blue of the modulation family (between the Chorus and
// Tremolo blues) with the console/pedal-face opto modulator glyph.
const Kind kKindUniMod = {juce::Colour(102, 152, 240), nodeKindGlyph("uniMod"), "Uni-Mod"};
// Vibrato: the dedicated pitch-vibrato block -- a sibling blue of the
// modulation family (between the Chorus and Uni-Mod blues) with its own
// sine-wave glyph.
const Kind kKindVibrato = {juce::Colour(96, 148, 238), nodeKindGlyph("vibrato"), "Vibrato"};
// Phaser: the dedicated phase-shifter block -- the CONTRACTED modulation
// blue (96,148,238, the same value as the Vibrato blue; the OLD distinct
// 104,150,240 was re-cut to the contract -- reviewer P2-2, cosmetic only;
// no test pins the node colour) with its own zigzag glyph.
const Kind kKindPhaser = {juce::Colour(96, 148, 238), nodeKindGlyph("phaser"), "Phaser"};
// Auto Wah: the reserved Yellow/Wah family (the user's 8-category table --
// Yellow = Volume & Pan / Wah). A wah-gold DISTINCT from the Volume yellow
// (220,200,60) and from the Echo Boost warm gold (235,196,80): a deeper,
// more amber gold so the three never read as one node family.
const Kind kKindAutoWah = {juce::Colour(240, 178, 46), nodeKindGlyph("autowah"), "Auto Wah"};
// BBD Chorus: the modulation family blue -- the SAME border colour as June
// Chorus (kKindJuneChorus.colour, referenced so the two can never drift),
// with its own glyph. The user's 2026-12 call overrode the former distinct
// teal/cyan (46,196,182): the BBD node must read as June's sibling, not a
// separate colour family.
const Kind kKindBbdChorus = {kKindJuneChorus.colour, nodeKindGlyph("bbdChorus"), "BBD Chorus"};
// C-1 Chorus: the modulation family blue -- the SAME border colour as June
// Chorus (kKindJuneChorus.colour, referenced so the chorus siblings can never
// drift), with its own detuned-ensemble glyph.
const Kind kKindC1Chorus = {kKindJuneChorus.colour, nodeKindGlyph("c1Chorus"), "C-1 Chorus"};
// Rack Delay: the 80s studio rack delay. The delay family's teal (same as
// delay/bbdDelay/tapeEcho); the dedicated kRackDelay rack-slab art tells it
// apart.
const Kind kKindRackDelay = {juce::Colour(62, 207, 142), nodeKindGlyph("rackDelay"), "Rack Delay"};
// Overdrive: an orange drive node (same border as the NAM pedal captures) with
// the stompbox pedal-face art (kOverdrive/kOverdriveNode via audioNodeIconFor).
const Kind kKindOverdrive = {juce::Colour(240, 130, 50), nodeKindGlyph("overdrive"), "Overdrive"};
const Kind kKindImperator = {juce::Colour(250, 140, 40), nodeKindGlyph("imperator"), "Imperator"};
// Timotheos: a transparent overdrive node (amber drive family, distinct from
// the Overdrive/Imperator oranges) with the same pedal-face art.
const Kind kKindTimotheos = {juce::Colour(228, 165, 60), nodeKindGlyph("timotheos"), "Timotheos"};
// Echo Boost: a clean-boost node (warm gold, distinct from the orange drive
// family) with the same pedal-face art -- it is a boost/color block, not a
// second delay.
const Kind kKindEchoBoost = {juce::Colour(235, 196, 80), nodeKindGlyph("echoBoost"), "Echo Boost"};
// Retro Reverb: a warm purple-violet node (darker than the main Reverb) with the
// reverb node art (kReverbNode) — it is a reverb, just a 22-mode vintage-verb engine.
const Kind kKindRetroReverb = {juce::Colour(150, 70, 180), nodeKindGlyph("retroreverb"), "Retro Rev"};
// Rack Reverb: the reverb family colour (like the spring/ocean/studio reverbs
// sharing the reverb colour with their own icons) with the reverb node art --
// it is a reverb, just a 5-preset 80s rack engine (24 kHz core, 12-bit quant).
const Kind kKindRackReverb = {juce::Colour(180, 100, 220), nodeKindGlyph("rackreverb"), "Rack Rev"};
// Studio Compressor: the compressor family colour (cyan = dynamics) with the
// generic compressor node art -- like the FET comp sharing the family colour
// with its own icon. It is a compressor, just an 8-character studio engine.
const Kind kKindStudioCompressor = {juce::Colour(64, 224, 208), nodeKindGlyph("studioCompressor"), "Studio Comp"};
// Stress-8: the compressor family colour (cyan = dynamics, shared with the
// studio / FET comps) with the generic compressor node art -- it is a
// compressor, just a stereo engine with a driven input, detector-shape and
// audio-character axes.
const Kind kKindStress8 = {juce::Colour(64, 224, 208), nodeKindGlyph("stress8"), "Stress-8"};
// Studio Reverb: the reverb family colour (like the spring/ocean reverbs
// sharing the reverb colour with their own icons) with the plain reverb node
// art -- it is a reverb, just a 25-voice modelled studio engine.
const Kind kKindStudioReverb = {juce::Colour(180, 100, 220), nodeKindGlyph("studioreverb"), "Studio Reverb"};
const Kind kKindChorus = {juce::Colour(88, 144, 235), nodeKindGlyph("chorus"), "Chorus"};
const Kind kKindTremolo = {juce::Colour(116, 160, 245), nodeKindGlyph("tremolo"), "Trem"};
// Amp Tremolo: the modulation family colour with the tremolo node art -- it
// is a tremolo, just an amp-style one with three circuit flavors.
const Kind kKindAmpTremolo = {juce::Colour(116, 160, 245), nodeKindGlyph("ampTremolo"), "Amp Trem"};
const Kind kKindCompressor = {juce::Colour(64, 224, 208), nodeKindGlyph("compressor"), "Comp"};
// FET Compressor: the compressor family colour (cyan = dynamics) with the
// dedicated FET-gate art -- like the spring/ocean reverbs sharing the reverb
// colour with their own icons.
const Kind kKindFetCompressor = {juce::Colour(64, 224, 208), nodeKindGlyph("fetCompressor"), "FET Comp"};
const Kind kKindReverb = {juce::Colour(180, 100, 220), nodeKindGlyph("reverb"), "Rev"};
const Kind kKindSpringReverb = {juce::Colour(180, 100, 220), nodeKindGlyph("springReverb"), "Spring Reverb"};
// Amp Spring: the reverb family colour (like the spring/ocean reverbs sharing
// the reverb colour with their own icons) with the spring-in-a-tank faceplate
// glyph -- it is a reverb, just a driven-preamp stereo spring-tank engine with
// a tank-model and a mix-mode axis.
const Kind kKindAmpSpring = {juce::Colour(180, 100, 220), nodeKindGlyph("ampspring"), "Vintage Spring"};
const Kind kKindOceanReverb = {juce::Colour(180, 100, 220), nodeKindGlyph("oceanReverb"), "Ocean Reverb"};
const Kind kKindConvolution = {juce::Colour(180, 100, 220), nodeKindGlyph("convolution"), "Conv Rev"};
const Kind kKindCabinet = {juce::Colour(150, 120, 90), nodeKindGlyph("cabinet"), "Cabinet"};  // reuses the conv icon (no dedicated node art)
const Kind kKindWave = {juce::Colour(200, 200, 210), nodeKindGlyph("wave"), "Wave"};
const Kind kKindVolume = {juce::Colour(220, 200, 60), nodeKindGlyph("volume"), "Vol"};
const Kind kKindTone = {juce::Colour(220, 80, 70), custom_icons::kFxTone, "Tone"};
const Kind kKindNamAmp = {juce::Colour(240, 130, 50), custom_icons::kFxTone, "NAM Amp"};
}  // namespace

const Kind& Model::kind(const juce::String& effectKind) {
  if (effectKind == "delay") return kKindDelay;
  if (effectKind == "studioDelay") return kKindStudioDelay;
  if (effectKind == "bbdDelay") return kKindBbdDelay;
  if (effectKind == "tapeEcho") return kKindTapeEcho;
  if (effectKind == "eptape") return kKindEpTape;
  if (effectKind == "studioChorus") return kKindStudioChorus;
  if (effectKind == "juneChorus") return kKindJuneChorus;
  if (effectKind == "uniMod") return kKindUniMod;
  if (effectKind == "vibrato") return kKindVibrato;
  if (effectKind == "phaser") return kKindPhaser;
  if (effectKind == "autowah") return kKindAutoWah;
  if (effectKind == "bbdChorus") return kKindBbdChorus;
  if (effectKind == "c1Chorus") return kKindC1Chorus;
  if (effectKind == "rackDelay") return kKindRackDelay;
  if (effectKind == "overdrive") return kKindOverdrive;
  if (effectKind == "imperator") return kKindImperator;
  if (effectKind == "timotheos") return kKindTimotheos;
  if (effectKind == "echoBoost") return kKindEchoBoost;
  if (effectKind == "retroreverb") return kKindRetroReverb;
  if (effectKind == "rackreverb") return kKindRackReverb;
  if (effectKind == "studioCompressor") return kKindStudioCompressor;
  if (effectKind == "stress8") return kKindStress8;
  if (effectKind == "studioreverb") return kKindStudioReverb;
  if (effectKind == "chorus") return kKindChorus;
  if (effectKind == "tremolo") return kKindTremolo;
  if (effectKind == "ampTremolo") return kKindAmpTremolo;
  if (effectKind == "compressor") return kKindCompressor;
  if (effectKind == "fetCompressor") return kKindFetCompressor;
  if (effectKind == "reverb") return kKindReverb;
  if (effectKind == "springReverb") return kKindSpringReverb;
  if (effectKind == "ampspring") return kKindAmpSpring;
  if (effectKind == "oceanReverb") return kKindOceanReverb;
  if (effectKind == "convolution") return kKindConvolution;
  if (effectKind == "cabinet") return kKindCabinet;
  if (effectKind == "wave") return kKindWave;
  if (effectKind == "volume") return kKindVolume;
  if (effectKind == "namamp") return kKindNamAmp;
  return kKindTone;
}

std::vector<juce::String> Model::paletteKinds() {
  // The shared 7-category table's flat form (core/AddMenuCategories.h) — the
  // same kinds both add menus offer, in category order.
  return t3k::ui::allEffectKinds();
}

const char* Model::paletteLabel(const juce::String& effectKind) {
  return kind(effectKind).label;
}

const ChainItem* Model::blockAt(int index) const {
  if (index < 0) return nullptr;
  const auto& lane = laneOf(*state);
  if (index >= (int)lane.size()) return nullptr;
  return &lane[static_cast<size_t>(index)];
}

int Model::indexOf(const std::string& blockId) const {
  const auto& lane = laneOf(*state);
  for (size_t i = 0; i < lane.size(); ++i)
    if (lane[i].blockId == blockId) return (int)i;
  return -1;
}

std::vector<std::string> Model::orderWith(const std::string& blockId, int targetSlot) const {
  // Splice: take the FULL left-lane id list (inserts included — the reorder
  // backend takes a permutation of the lane, "successfully reordered chain
  // blocks (including insert block)"), move `blockId` to `targetSlot`
  // (clamped), keep every other item's relative order.
  const auto& lane = laneOf(*state);
  std::vector<std::string> ids;
  ids.reserve(lane.size());
  int from = -1;
  for (size_t i = 0; i < lane.size(); ++i) {
    ids.push_back(lane[i].blockId);
    if (lane[i].blockId == blockId) from = (int)i;
  }
  if (from < 0) return ids;  // not in the lane: leave the order untouched
  ids.erase(ids.begin() + from);
  int to = targetSlot;
  if (to < 0) to = 0;
  if (to > (int)ids.size()) to = (int)ids.size();
  ids.insert(ids.begin() + to, blockId);
  return ids;
}

}  // namespace t3k::ui::nodeview
