#include "EffectTile.h"
#include "KernelPlot.h"

#include <algorithm>
#include <limits>

#include "core/AudioIcon.h"
#include "core/Fonts.h"
#include "core/Help.h"
#include "core/Icons.h"
#include "core/Paint.h"
#include "core/Theme.h"
#include "GalleryGeometry.h"
#include "EffectParams.h"
#include "Compressor.h"
#include "Reverb.h"

namespace t3k::ui {

namespace {

// A labelled, help-tipped secondary knob (BlockCard builds In / Out / Mix the
// same way).
// Tight (stereo) tiles use a smaller knob face so two rows fit under the
// single header line.
inline constexpr int kCompactKnobFace = 32;

// EP Tape's ERASE momentary is HIDDEN (the 2026-12 UI tweak wave): the engine's
// erase() + the epTapeErase action arm stay -- flip this to true (and restore
// the tile header slot) to bring the button back.
inline constexpr bool kEpTapeShowErase = false;

// Studio ReVerb's space-mode names (0 = Tight, 1 = Normal, 2 = Lush).
juce::String studioReverbSpaceName(double v) {
  const int s = juce::jlimit(0, 2, (int)std::round(v));
  return s == 0 ? "Tight" : (s == 2 ? "Lush" : "Normal");
}
// Per-mode tooltip for the space selector: one short line summarizing the
// mode the button is currently set to (the house hover tooltip is the
// component's help text).
juce::String studioReverbSpaceTooltip(double v) {
  const int s = juce::jlimit(0, 2, (int)std::round(v));
  if (s == 0)
    return "Tight: the smallest guitar space - decay to 10 s, pre-delay to 60 ms, mix capped at 80%.";
  if (s == 2)
    return "Lush: the full-size studio space - 0.2-30 s decay, 0-250 ms pre-delay, mix uncapped.";
  return "Normal: the guitar-sized space - decay to 12 s, pre-delay to 80 ms, mix capped at 85%.";
}

// Echo Boost header row (the y=44 band): the Tone strip reads Dark | Mid |
// Brt left-to-right while the engine stores Bright=0 / Mid=1 / Dark=2
// (EchoBoost.h kNumToneModes) -- the tile translates UI-SIDE so the stored
// values (and saved projects) are untouched. Style reads Vint | Mod | Hifi =
// the 68k / 1M / none output loads (EchoBoost.h kNumLoads), stored 0/1/2
// directly (a pure relabel).
constexpr int kEchoBoostToneStored[3] = {2, 1, 0};   // strip cell -> stored
constexpr int kEchoBoostStyleStored[3] = {0, 1, 2};  // strip cell -> stored
// The Link trim-link toggle is HIDDEN for now (spec spc-1796674140746-79150):
// echoBoostTrimLink stays registered in the model/engine and defaults OFF,
// but neither the gallery tile nor the node view renders the control. Flip to
// true (and match NodeView.cpp's flag) to restore the Link toggle in both.
constexpr bool kEchoBoostShowLink = false;
// stored -> strip cell (the Tone table is its own inverse: {2,1,0}).
constexpr int kEchoBoostToneCellOfStored[3] = {2, 1, 0};
inline int echoBoostToneCell(double stored) {
  return kEchoBoostToneCellOfStored[juce::jlimit(0, 2, (int)std::lround(stored))];
}
inline int echoBoostStyleCell(double stored) {
  return juce::jlimit(0, 2, (int)std::lround(stored));
}

// Timotheos header row (same y=44 band): the Clip strip reads Open | Soft |
// Hard left-to-right while the engine stores Hard=0 / Open=1 (default) /
// Soft=2 (Timotheos.h kNumClipModes) -- the tile translates UI-SIDE through
// these tables so the stored values (and saved projects) are untouched.
// The Supply strip reads 9V | 12V | 18V = the output-rail supply select,
// stored 0/1/2 directly (identity, like the imperator Supply strip).
constexpr int kTimotheosClipStored[3] = {1, 2, 0};        // strip cell -> stored
constexpr int kTimotheosClipCellOfStored[3] = {2, 0, 1};  // stored -> strip cell
inline int timotheosClipCell(double stored) {
  return kTimotheosClipCellOfStored[juce::jlimit(0, 2, (int)std::lround(stored))];
}

// The imperator/timotheos face notches its label type on BOTH tile sizes (see
// knob()'s tightLabels): its 4-col row is the tightest label row on the
// gallery faces, and the notch covers the whole face (the Mix/In/Out trio as
// well as the four pots) so one face never mixes type sizes.
constexpr bool driveTightLabels(const juce::String& kind) {
  return kind == "imperator" || kind == "timotheos";
}

// ---- Adaptive label fit (the crowded-row defect, 2026-12-09) ----
// A 6-col face on the 224-px tile gives every column 36 px, and 14-px labels
// like "Makeup" or "Low EQ" are wider than the pitch between their columns'
// centres -- adjacent labels intersect (the Studio Comp tile's "AtkMakeupRel"
// / "Low EQ Knee Hi EQ" rows). The static tightLabels notch cannot cover
// every crowded face, so after layout each ROW of visible knobs is measured
// with the real font: while any adjacent pair's labels would come closer
// than kLabelFitMinGap, the whole row's type steps down one px (to a floor);
// a row that already clears keeps its declared size EXACTLY (the fit override
// is 0 = off), so rows with room -- and every approved golden -- render
// pixel-identical.
constexpr float kLabelFitFloor = 10.0f;   // smallest stepped-down label size
constexpr float kLabelFitMinGap = 2.0f;   // required clearance between labels
constexpr float kLabelFitStep = 1.0f;     // px per step down

void fitRowLabels(std::vector<Knob*>& row) {
  if (row.size() < 2) return;
  std::sort(row.begin(), row.end(), [](const Knob* a, const Knob* b) {
    return a->getX() < b->getX();
  });
  float base = 0.0f;
  for (Knob* k : row) base = std::max(base, k->baseLabelSize());
  auto worstGap = [&](float px) {
    const juce::Font f = Fonts::sans(px);
    float worst = std::numeric_limits<float>::max();
    for (size_t i = 0; i + 1 < row.size(); ++i) {
      const float wa = juce::GlyphArrangement::getStringWidth(f, row[i]->knobLabel());
      const float wb = juce::GlyphArrangement::getStringWidth(f, row[i + 1]->knobLabel());
      // Labels centre on their columns; they clear when the gap between the
      // two advance boxes reaches kLabelFitMinGap. Column centre = x + w/2.
      const float pitch = (row[i + 1]->getX() + row[i + 1]->getWidth() / 2.0f)
                        - (row[i]->getX() + row[i]->getWidth() / 2.0f);
      worst = std::min(worst, pitch - (wa + wb) / 2.0f);
    }
    return worst;
  };
  float chosen = kLabelFitFloor;
  for (float px = base; px >= kLabelFitFloor; px -= kLabelFitStep) {
    if (worstGap(px) >= kLabelFitMinGap) {
      chosen = px;
      break;
    }
  }
  for (Knob* k : row)
    // 0 clears the override: an unhurt row renders at its declared size,
    // byte-for-byte what it rendered before the fit existed.
    k->setLabelFit(chosen < k->baseLabelSize() ? chosen : 0.0f);
}

Knob::Options knob(const juce::String& label, const KnobScale& scale, float defaultValue,
                   help::Key help, int faceSize = theme::kKnobSizeSecondary,
                   bool tightLabels = false) {
  Knob::Options o;
  o.label = label;
  o.size = faceSize;
  o.thumb = Knob::Thumb::secondary;
  o.scale = &scale;
  o.defaultValue = defaultValue;
  o.help = help;
  o.labelOnTop = true;
  // One notch smaller type on the tight tile: at 14-px "Shape"/"Width" touch
  // in 38-px columns (verified in build 095503); at 12-px both clear. Mono
  // tiles (36-px face) keep the 14-px default. tightLabels forces the same
  // notch on a 36-px face: the driveFace 4-col row's 8-char "Presence" (59 px
  // at 14) reaches 1.4 px from the 224-px tile's right edge at the col-3
  // centre 193; at 12-px (51 px) it clears by 5.7 px.
  if (faceSize != theme::kKnobSizeSecondary || tightLabels) o.labelSize = 12.0f;
  return o;
}

juce::String compactModeName(int compMode) {
  static const char* names[5] = {"VCA", "TUB", "OP", "VM", "FET"};  // VCA / Tube / Opto / Vari-Mu / FET (compact)
  return names[juce::jlimit(0, 4, compMode)];
}

// The compressor's per-mode TYPE faces (a sub-model within a mode, mirrored
// from the reverb type axis; Compressor::numTypes owns the count, today 1 per
// mode). Type 0 = that mode's own engine (VCA/OPT/TUB/VMU/FET). A second type
// is a new row per mode (id + blurb + engine branch + count bump).
static const char* compactCompTypeName(int m, int t) {
  // ENGINE-index order (0=VCA 1=Tube 2=Opto 3=FET 4=Vari-Mu) -- NOT the mode
  // cycler's display order, which puts Vari-Mu before FET.
  static const char* self[Compressor::kNumModes] = {"VCA", "TUB", "OPT", "FET", "VMU"};
  (void)t;  // one self-type per mode today
  return self[juce::jlimit(0, Compressor::kNumModes - 1, m)];
}
static const char* compTypeBlurb(int m, int t) {
  (void)t;
  static const char* b[Compressor::kNumModes] = {
      "general-purpose VCA -- smooth RMS soft-knee compression",
      "Tube-STA -- warm tube detector, the output-stage saturation",
      "Opto -- two-stage optical cells, ratio-dependent slow attack",
      "FET -- four-amp sum, fast transient grab + stage coloration",
      "Vari-Mu -- release-position ladder, feedback detection, odd-only crunch"};
  return b[juce::jlimit(0, Compressor::kNumModes - 1, m)];
}
// The block's remembered type for the compressor (a single per-block field,
// the compMode precedent).
static int compTypeOf(const ChainItem& b) {
  return b.compType;
}

// The delay's five modes, compressed for the compact-tile cycle button.
juce::String compactDelayModeName(int m) {
  static const char* names[6] = {"DIG", "TAPE", "BBD", "MOD", "MAG", "MEM"};
  return names[juce::jlimit(0, 5, m)];
}

// The delay mode's signature param key (the block field carries the value).
const char* delaySigParam(int m) {
  static const char* p[6] = {"delayPing", "delayHeads", "delayChip", "delayRateHz",
                             "delayMagRateHz", "delayMmRateHz"};
  return p[juce::jlimit(0, 5, m)];
}

// The signature knob's per-mode face: label, held value scale, help key.
// PING/CHIP are continuous 0..100% amounts stored 0..1 (fraction01 --
// the tile writes the scale's STORAGE value, knobToStored(scale, v), into the
// 0..1 param; a percent() storage mapping would blow it past the clamp).
// HEADS is the engine's own 4-detent map
// (Delay::headsFromNormalized): they store the
// normalised 0..1 fraction (toStored = identity) but DISPLAY the head count /
// semitones, so the two mappings differ -- that is exactly what the storage/
// display split in KnobScale exists for.
// The Mod-mode slot is now the unique RATE (Hz), not the shared Mod knob
// (depth): delayRateHz is a REAL-unit Hz store (the delayTimeMs/chorusRateHz
// class -- scales::modRateHz's display domain IS its stored domain, so the
// toStored/fromStored identity is correct and a resync reads it back through
// fromDisplay, the round-trip the snap-back split exists for).
const char* delaySigLabel(int m) {
  static const char* names[6] = {"Ping", "Heads", "Chip", "Rate", "Wobble", "Rate"};
  return names[juce::jlimit(0, 5, m)];
}
const KnobScale* delaySigScaleForMode(int m) {
  switch (juce::jlimit(0, 5, m)) {
    case 1:
      return &scales::delayHeads();
    case 3:
      return &scales::modRateHz();  // Mod: real-Hz log face (default 5 Hz)
    case 4:
      return &scales::modRateHz();  // Magnetic: WOBBLE-rate law (slow = wow, fast = flutter)
    case 5:
      return &scales::modRateHz();  // MemGuy: RATE law (chorus<->vibrato)
    default:
      return &scales::fraction01();  // Ping / Chip: continuous 0..100%
  }
}
help::Key delaySigHelp(int m) {
  static const help::Key keys[6] = {help::Key::delayPing, help::Key::delayHeads,
                                    help::Key::delayChip, help::Key::delayRate,
                                    help::Key::delayRate, help::Key::delayRate};
  return keys[juce::jlimit(0, 5, m)];
}

// ---- Reverb mode sig slots: (mode, localSlot 0=Sig A/1=B) -> param/scale/
// label/help. Plate Bright/Bloom, Spring Springs/Sag, Room Early/Air,
// Chamber Volley/Bass, Hall Build/Space, Digital Density/Mod. All stored 0..1;
// Springs is the single stepped (1..6) sig. (plugin/docs/reverb-modes.md.)
// The bodies now live in EffectParams.cpp (shared with the node strip —
// EffectParams.h); EffectTile keeps using them from there.
static juce::String compactReverbModeName(int m) {
  static const char* n[6] = {"DAT", "SPR", "RM", "CHM", "HALL", "DIG"};
  return n[juce::jlimit(0, 5, m)];
}
// ---- Reverb TYPE faces (a sub-model within a mode; Reverb::numTypes owns
// the count, today 1 per mode). Type 0 = the mode's MODELED character --
// the blurb describes that tonal identity in words ONLY (never the modeled
// product name). A second type = a new row per mode (id + blurb + engine
// branch + count bump; the plate pass is the reference implementation).
static const char* compactReverbTypeName(int m, int t) {
  // The mode's TYPE face is the subtype's own short name. Mode 5 (DIG) owns
  // six character subtypes (DIG/SPR/PLT/SML/CHM/HAL); the other modes each
  // carry their own single self-type (same name as the mode today).
  static const char* digTypes[6] = {"DIG", "SPR", "PLT", "SML", "CHM", "HAL"};
  if (m == 5) return digTypes[juce::jlimit(0, 5, t)];
  static const char* self[Reverb::kNumModes] = {"DAT", "SPR", "SML", "CHM", "HAL", "DIG"};
  return self[juce::jlimit(0, Reverb::kNumModes - 1, m)];
}
static const char* reverbTypeBlurb(int m, int t) {
  static const char* b[Reverb::kNumModes] = {
      "dense flat-plate body -- deep low-mid sustain, bright early slap, huge smooth tail",
      "single-can spring tank -- crisp metallic boing, high bite, long shimmer tail",
      "small room -- fast early set, short decay, drier than it looks",
      "open stone chamber -- tight body, long bright tail, LF blooming off",
      "concert hall -- slow to build, long and wide, low end hangs"};
  static const char* digBlurb[6] = {
      "clean comb field -- flat to the top, dense, even repeats (digital)",
      "single-can spring tank -- crisp metallic boing, high bite, long shimmer tail",
      "dense flat-plate body -- deep low-mid sustain, bright early slap, huge smooth tail",
      "small room -- fast early set, short decay, drier than it looks",
      "open stone chamber -- tight body, long bright tail, LF blooming off",
      "concert hall -- slow to build, long and wide, low end hangs"};
  if (m == 5) return digBlurb[juce::jlimit(0, 5, t)];
  return b[juce::jlimit(0, Reverb::kNumModes - 1, m)];
}
// The block's remembered type for a mode (per-mode field, the sig pattern).
static int reverbTypeOf(const ChainItem& b, int m) {
  switch (juce::jlimit(0, Reverb::kNumModes - 1, m)) {
    case 0: return b.reverbType0;
    case 1: return b.reverbType1;
    case 2: return b.reverbType2;
    case 3: return b.reverbType3;
    case 4: return b.reverbType4;
    default: return b.reverbType5;
  }
}

}  // namespace

EffectTile::~EffectTile() = default;

EffectTile::EffectTile(Services& services, const ChainItem& block, int size)
    : GalleryTile(services, block.blockId, size),
      block_(block),
      delaySynced_(block.effectKind == "delay" && block.delaySynced),
      numParams_(block.effectKind == "compressor" ? 7
                 : (block.effectKind == "convolution"
                    ? ((size <= gallery::kStereoTileSize) ? 5 : 9)
                    : (block.effectKind == "reverb"
                       ? ((size <= gallery::kStereoTileSize) ? 5 : 7) // 2026-10-17 PLT face v2: 7 base params (A,B,C,D,E,H,F incl. LoCut; Space off the face, engine-pinned) + 2 sig slots (Air/Early, bound via reverbSigParam)
                       : ((block.effectKind == "fetCompressor")
                          ? (size <= gallery::kStereoTileSize ? 5 : 10) // compact: Ratio/Thresh/Attack/Release/Body; full 7-col face wires the first ten (Sag/Sat ride the node strip only)
                          : ((block.effectKind == "studioCompressor")
                             ? (size <= gallery::kStereoTileSize ? 3 : 9) // full 6-col face: Thr/Ratio/Atk/Makeup/Rel row 1, LoGain/Knee/HiGain/Drive row 2 (the 224px tile has 9 effect cells; SC HP + the 4 remaining EQ knobs ride the node strip)
                             : ((block.effectKind == "studioDelay" ||
                           block.effectKind == "springReverb" ||
                           block.effectKind == "oceanReverb" ||
                           block.effectKind == "bbdDelay" ||
                           block.effectKind == "tapeEcho")
                          ? (size <= gallery::kStereoTileSize ? 5 : 10)
                             : (block.effectKind == "studioChorus")
                          ? (size <= gallery::kStereoTileSize ? 5 : 10) // 10-knob face: Rate/Depth/Offset/Width/Color/Tone/Input/Output/Delay/HPF; Pan rides the node strip (the tapeEcho pan pattern)
                             : (block.effectKind == "uniMod")
                          ? (size <= gallery::kStereoTileSize ? 5 : 9) // 9-knob face: Speed/Intensity/Swirl/Drive/Match/Tone/Feedback/Spread/Width; Mode + Div 2 are header toggles
                             : (block.effectKind == "vibrato")
                          ? (size <= gallery::kStereoTileSize ? 5 : 6) // 6-knob face: Rate/Depth/Time/Spread/Tone/Feedback; Mode rides the node strip's mode line + family menu (no gallery toggle in v1)
                             : (block.effectKind == "phaser")
                          ? 4 // 4-knob face: Rate/Depth/Feedback/Tone; Mode rides the node strip's mode line + family menu (the vibrato pattern -- no gallery toggle in v1)
                             : (block.effectKind == "autowah")
                          ? 6 // 6-knob face: Sens/Attack/Release/Min/Max/Res; Mode + Direction ride the node strip (mode line + header toggle -- no gallery toggles in v1)
                             : (block.effectKind == "c1Chorus")
                          ? 5 // 5-knob face: Gain/Intensity/Vib Depth/Vib Rate/Stereo Spread (continuous). The strip carries the same five as knobs 3-7 plus the trio (c1ChorusStripSpecs -- the tapA Spread toggle is gone)
                             : (block.effectKind == "juneChorus")
                          ? (size <= gallery::kStereoTileSize ? 5 : 11) // 7x2 face: 11 knobs (M1Rate/M2Rate/M1Time/M2Time/M1Tone/M2Tone/M1lvl/M2lvl/Depth/Fb/Width) + the M1/M2 toggles in the header band (the tapeEcho pattern). Width = the house M/S side-gain on the 2ch WET (0=mono, 0.5=stock, 1=extended; see JuneChorus.h).
                             : (block.effectKind == "bbdChorus")
                          ? (size <= gallery::kStereoTileSize ? 5 : 11) // 7x2 face: 11 knobs (Delay/Fast/Slow/Depth/Detune/LpfFreq/Regen/AA/Stages/LpfQ/Wave); Mix is the block mix knob (juneChorus pattern, no toggles)
                             : (block.effectKind == "imperator")
                          ? 4 // 4-knob face: Drive/Tone/Presence/Volume. Clip + Supply ride the header as CycleToggle strips (echoBoost pattern); excluded from paramsFor.
                             : (block.effectKind == "timotheos")
                          ? 4 // 4-knob face: Drive/Bass/Tone/Level. Clip + Supply ride the header as CycleToggle strips (echoBoost pattern); excluded from paramsFor.
                             : (block.effectKind == "ampTremolo")
                          ? 3 // 3-knob face: Rate/Depth/Gain ride paramsFor; Style moved to the node strip's mode line + menu (the bbdChorus pattern -- it has no gallery-side mode control either).
                             : (block.effectKind == "echoBoost")
                          ? 3 // Face: Volume / In Trim / Out Trim. Tone + Style ride the header as CycleToggle strips and Link as a 0/1 toggle button (the wiring below, the tapeTog* pattern); all three are excluded from paramsFor and live on the FULL tile only.
                             : (block.effectKind == "delay" ||
                             block.effectKind == "chorus" ||
                             block.effectKind == "tremolo" ||
                             block.effectKind == "overdrive" ? 5
                             : (block.effectKind == "cabinet"
                             ? ((size <= gallery::kStereoTileSize) ? 3 : 6)
                             : (block.effectKind == "wave" ? 2  // face = Output|Shape only (user m08349); the Burst params (Mode/Rate/Len) are node-strip-only -- paramsFor still lists all five for the strip, the studioCompressor strip-only pattern. numParams_=5 here (the 2026-11-21 Burst wave) made the tile add+wire knobC/D/E that resized()'s wave early-out never places -> stray (0,0) knobs over the power icon
                                : (block.effectKind == "volume" ? 1 : (block.effectKind == "stress8" ? ((size <= gallery::kStereoTileSize) ? 3 : 11) : (block.effectKind == "ampspring" ? ((size <= gallery::kStereoTileSize) ? 3 : 14) : (block.effectKind == "eptape" ? ((size <= gallery::kStereoTileSize) ? 3 : 14) : 3))))))))))))),
      compact_(size <= gallery::kStereoTileSize),
      // Echo Boost header strips: 10-px mono / 1-px pad so the [Tone][Style]
      // ([Link] when kEchoBoostShowLink) row fits the 224-px tile's y=44 band
      // (see resized()). The cell
      // labels are the single source of truth -- the a11y names read them back
      // through CycleToggle::labels().
      toneToggle_({"Dark", "Mid", "Brt"}, 10.0f, 1),
      styleToggle_({"Vint", "Mod", "Hifi"}, 10.0f, 1),
      // Imperator + Timotheos header strips: same 10-px mono / 1-px pad
      // metrics. The labels are the single source of truth -- the a11y names
      // read them back through CycleToggle::labels(). The Timotheos Clip
      // strip's display order swaps over the engine's Hard=0/Open=1/Soft=2
      // storage UI-side (kTimotheosClipStored); everything else is identity.
      clipToggle_({"Open", "Soft", "Hard"}, 10.0f, 1),
      supplyToggle_({"9V", "12V", "18V"}, 10.0f, 1),
      mix_(knob("Mix", scales::percent(), 1.0f, help::Key::effectMix,
                (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary,
                driveTightLabels(block_.effectKind))),
      input_(knob("In", scales::gainDb(), 0.5f, help::Key::effectInput,
                  (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary,
                  driveTightLabels(block_.effectKind))),
      output_(knob("Out", scales::gainDb(), 0.5f, help::Key::effectOutput,
                   (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary,
                   driveTightLabels(block_.effectKind))),
      knobA_(knob("P", scales::percent(), 0.5f, help::Key::effectMix,
                  (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary,
                  driveTightLabels(block_.effectKind))),
      knobB_(knob("P", scales::percent(), 0.5f, help::Key::effectMix,
                  (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary,
                  driveTightLabels(block_.effectKind))),
      knobC_(knob("P", scales::percent(), 0.5f, help::Key::effectMix,
                  (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary,
                  driveTightLabels(block_.effectKind))),
      knobD_(knob("P", scales::percent(), 0.5f, help::Key::effectMix,
                  (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary,
                  driveTightLabels(block_.effectKind))),
      knobE_(knob("P", scales::percent(), 0.5f, help::Key::effectMix,
                  (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary)),
      knobF_(knob("P", scales::percent(), 0.5f, help::Key::effectMix,
                  (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary)),
      knobG_(knob("P", scales::percent(), 0.5f, help::Key::effectMix,
                  (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary)),
      knobH_(knob("P", scales::percent(), 0.5f, help::Key::effectMix,
                  (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary)),
      knobI_(knob("P", scales::percent(), 0.5f, help::Key::effectMix,
                  (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary)),
      knobJ_(knob("P", scales::percent(), 0.5f, help::Key::effectMix,
                  (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary)),
      // Amp Spring 8x2 face row 2's last two slots (ModRate / ModDepth).
      knobK_(knob("P", scales::percent(), 0.5f, help::Key::effectMix,
                  (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary)),
      knobL_(knob("P", scales::percent(), 0.5f, help::Key::effectMix,
                  (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary)),
      power_(Icon::Power, ChromeIconButton::Tone::power, help::Key::blockPower),
      remove_(Icon::Trash2, ChromeIconButton::Tone::plain, help::Key::removeBlock),
      // Delay only (built here like the P placeholders; the delay branch
      // wires it and syncDelayMode swaps in the current mode's identity):
      sigKnob_(knob("Sig", scales::fraction01(), 0.0f, help::Key::delayPing,
                    (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary)),
      // Delay only: the SHARED Mod knob (delayMod) -- a modulation on the
      // repeat path in EVERY mode (each mode's own law, Delay::modWobbleHz/Ms).
      // Neutral 0 = a straight tap (bit-identical read); in Mod mode (3) it
      // IS the mode's signature control.
      modKnob_(knob("Mod", scales::fraction01(), 0.0f, help::Key::delayMod,
                    (compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary)) {
  // Conv tile: the shared In knob reads as "Dwell" on this block, on the
  // +-18 dB conv window (stored law stays 0..1, 0.5 = 0 dB, like everywhere).
  if (block_.effectKind == "convolution") {
    input_.setLabel("Dwell");
    input_.setScale(&scales::convDwell());
    input_.setHelp(help::Key::reverbDwell);
  }
  mix_.onChange = [this](float v) {
    this->services().chain.setBlockParam(blockId(), "mix", (double)v);
  };
  input_.onChange = [this](float v) {
    // Every block's "In" knob is a plain input/drive gain (the compressor's
    // threshold now has its own Thresh param knob).
    this->services().chain.setBlockParam(blockId(), "inputGain", (double)v);
  };
  output_.onChange = [this](float v) {
    this->services().chain.setBlockParam(blockId(), "outputGain", (double)v);
  };

  // Face param knobs: scale/label/help/onChange wiring lives in
  // wireEffectKnobs() so the syncKnobs resync can re-run it (the
  // studioCompressor's mode-aware scales must re-point on a mode change).
  wireEffectKnobs();
  // Legacy scaleA_/paramA_ & friends (assigned-only; nothing re-reads them):
  // keep them in sync from the same param list.
  const std::vector<EffectParams> ps = paramsFor(block_, compact_);
  // Volume has 1 param, wave 2 — the A/B/C slots are only meaningful for the
  // 3+ param faces, so guard the reads (scaleA_/paramA_ & friends are
  // assigned-only legacy; nothing re-reads them).
  const bool hasA = ps.size() > 0, hasB = ps.size() > 1, hasC = ps.size() > 2;
  scaleA_ = hasA ? ps[0].scale : nullptr;
  scaleB_ = hasB ? ps[1].scale : nullptr;
  scaleC_ = hasC ? ps[2].scale : nullptr;
  scaleD_ = (numParams_ >= 4 && ps.size() > 3) ? ps[3].scale : nullptr;
  scaleE_ = (numParams_ >= 5 && ps.size() > 4) ? ps[4].scale : nullptr;
  paramA_ = hasA ? ps[0].param : juce::String();
  paramB_ = hasB ? ps[1].param : juce::String();
  paramC_ = hasC ? ps[2].param : juce::String();
  paramD_ = (ps.size() > 3) ? ps[3].param : juce::String();
  paramE_ = (ps.size() > 4) ? ps[4].param : juce::String();

  // Wave/Volume faces: NO Mix/In/Out trio (user m08349) — the mix plumbing
  // stays internal (both kinds default to 100% mix). Face = paramsFor knobs
  // only (wave: Output + Shape, volume: Volume), so the trio knobs are
  // built and sync'd but never added.
  const bool noTrioFace =
      (block_.effectKind == "wave" || block_.effectKind == "volume");
  // Stress-8 (2026-12 input redesign): the generic In rail stays OFF the
  // face -- the effect carries its OWN Input (trim) + Gain (drive) knobs, so
  // the block-level In would be a confusing second input (the user's ask).
  // The generic Out rail STAYS: it is the block-level overall output trim,
  // distinct from the effect's Makeup knob (the user's "missing Out as an
  // overall volume" call). Mix stays too: it is the wet/dry blend, not a
  // gain stage. Amp Spring follows the same law: its In knob IS the input
  // stage (the renamed bipolar input gain; there is no separate block-level
  // input trim in the engine), so the In rail is suppressed; Out + Mix stay
  // (the Out is the block-level trim, distinct from the effect's Volume knob).
  // EP Tape follows the same law: its In knob IS the record stage's input
  // trim, so the block-level In would be a second input; Out + Mix stay (the
  // Out is the block-level trim; the 2026-12 tweak wave removed the engine's
  // own Out Trim + Int Mix knobs -- the engine pins its mix fully wet and the
  // block Mix owns the blend).
  const bool noInRail =
      (block_.effectKind == "stress8" || block_.effectKind == "ampspring" ||
       block_.effectKind == "eptape");
  if (!noTrioFace) {
    addAndMakeVisible(mix_);
    if (!noInRail) {
      // 2026-10-17 PLT face v2: Dwell/In re-shown in row 2 col 1 (always visible now).
      addAndMakeVisible(input_);
    }
    addAndMakeVisible(output_);
  }
  // The add-order slot map (mirrors wireEffectKnobs' knobAt): param i lives
  // in slot i, i>=5 riding sig/mod/F/G/H (reverb's full-tile 5/6 swap to
  // H/F included).
  Knob* ctorKnobs[5] = {&knobA_, &knobB_, &knobC_, &knobD_, &knobE_};
  auto knobAt = [=](int i) -> Knob* {
    if (block_.effectKind == "reverb" && !compact_ && i == 5)
      return &knobH_;  // Mod (row 1, right end)
    if (block_.effectKind == "reverb" && !compact_ && i == 6)
      return &knobF_;  // LoCut
    return i < 5 ? ctorKnobs[i] : (i == 5 ? &sigKnob_ : (i == 6 ? &modKnob_
                        : (i == 7 ? &knobF_ : (i == 8 ? &knobG_ : (i == 9 ? &knobH_ : (i == 10 ? &knobI_ : (i == 11 ? &knobJ_ : (i == 12 ? &knobK_ : &knobL_))))))));
  };
  for (int i = 0; i < numParams_ && i < (int)ps.size(); ++i)
    addAndMakeVisible(*knobAt(i));  // comp row 2: SC + PUNCH ride sigKnob_/modKnob_
  // Waveform strip (Phase C): full conv tiles only. Refreshed on every
  // tile re-sync (the chain resync lands here after any rebuild/load).
  if (block_.effectKind == "convolution" && !compact_) {
    addAndMakeVisible(convPlot_);
    pullConvPreview();
  }

  // Two-IR cabinet: one preview strip per slot (full tiles only). Refreshed
  // on every tile re-sync, like the conv strip.
  if (block_.effectKind == "cabinet" && !compact_) {
    addAndMakeVisible(cabPlotA_);
    addAndMakeVisible(cabPlotB_);
    pullCabinetPreview();
  }

  // Power + remove chrome (declared but previously never shown / wired).
  addAndMakeVisible(power_);
  addAndMakeVisible(remove_);
  power_.setOn(enabled_);
  power_.onClick = [this] {
    enabled_ = !enabled_;
    this->services().chain.setBlockParam(blockId(), "enabled", enabled_);
    power_.setOn(enabled_);
    repaint();
  };
  remove_.onClick = [this] { this->services().chain.removeBlock(blockId()); };

  if (block_.effectKind == "compressor") {
    // The compressor's "In" knob is a plain input/drive gain; its "Out" knob is
    // the make-up gain. The threshold is its own Thresh param knob (slot 3 =
    // knobD_), whose Alt-click reset lands on the current mode's default.
    double defDb = -32.0;
    if (Compressor::defaultThresholdForMode(block_.compMode, defDb))
      knobE_.setDefaultValue((float)scales::compThreshold().fromDisplay(defDb));  // Thresh is knob E
    output_.setHelp(help::Key::compMakeup);
    input_.setHelp(help::Key::compIn);
    // Item id == mode + 1 (the handler reads getSelectedId() - 1; the engine
    // enum is 0=VCA 1=Tube 2=Opto 3=FET 4=Vari-Mu). Display order matches
    // the compact cycle button's order; the ids must follow the engine order.
    modeCombo_.addItem("VCA", 1);
    modeCombo_.addItem("Tube", 2);
    modeCombo_.addItem("Opto", 3);
    modeCombo_.addItem("Vari-Mu", 5);
    modeCombo_.addItem("FET", 4);
    modeCombo_.setSelectedId(juce::jlimit(0, 4, block_.compMode) + 1,
                             juce::dontSendNotification);
    modeCombo_.onChange = [this] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m < 0) return;
      this->enterMode(m);
    };
    modeCombo_.setHelpText(help::text(help::Key::compMode));
    addAndMakeVisible(modeCombo_);
    // Tight tiles: the header row has room for a short cycle button, not the
    // combo's own row. Keep the combo constructed (and authoritative on mono
    // tiles) but hidden here.
    modeCombo_.setVisible(!compact_);

    // PUNCH: the parallel-blend toggle (the compressor's icon slot is this button).
    mbcToggle_.setButtonText(compact_ ? "PCH" : "PUNCH");
    mbcToggle_.setClickingTogglesState(true);
    mbcToggle_.setToggleState(block_.compMbc, juce::dontSendNotification);
    mbcToggle_.setHelpText(help::text(help::Key::compMbc));
    mbcToggle_.onClick = [this] {
      block_.compMbc = mbcToggle_.getToggleState();
      this->services().chain.setBlockParam(blockId(), "compMbc",
                                           block_.compMbc ? 1.0 : 0.0);
    };
    addAndMakeVisible(mbcToggle_);
    syncCompSig(block_.compMode);  // slot right of SC: KNEE (VCA) / CLIP (rest)

    // The per-mode TYPE cycler, BOTH views: right of the mode cycler on the
    // compact tile; right of the mode SELECTOR on the full tile. It cycles
    // the mode's sub-models (Compressor::numTypes; 1 per mode today -- the
    // face is the scaffolding for the mode's other, differently-built types).
    const int ct0 = compTypeOf(block_);
    typeCycle_.setButtonText(compactCompTypeName(block_.compMode, ct0));
    typeCycle_.setHelpText(
        help::text(help::Key::compType) + " -- " + compTypeBlurb(block_.compMode, ct0) +
        " -- click to choose " + compactModeName(block_.compMode) + " type");
    typeCycle_.onClick = [this] {
      const int m = this->block_.compMode;
      const int cur = compTypeOf(this->block_);
      const int n = Compressor::numTypes(m);
      juce::PopupMenu menu;
      for (int i = 0; i < n; ++i)
        menu.addItem(i + 1, juce::String(compactCompTypeName(m, i)) +
                                juce::String(juce::CharPointer_UTF8(" \u2014 ")) + compTypeBlurb(m, i),
                     true, (i == cur));
      menu.showMenuAsync(
          juce::PopupMenu::Options().withTargetComponent(typeCycle_),
          [this] (int choice) {
            if (choice > 0)
              this->enterCompType(choice - 1);
          });
    };
    // Compact tile: hidden. The compact header has no free slot (28..62 is the
    // mode cycler, 65..95 the PCH toggle -- reverb's type cycler fits at 66
    // because reverb has no PCH), and with one self-type per mode the cycler
    // is a one-entry no-op until a mode gains a second type. Full tile only.
    typeCycle_.setVisible(!compact_);
    addAndMakeVisible(typeCycle_);

    if (compact_) {
      // Character mode as a cycle button: click steps to the next mode (and
      // its default timing/threshold), left to right: VCA -> STA -> Opto -> VM
      // -> FET -> VCA.
      modeCycle_.setButtonText(compactModeName(block_.compMode));
      modeCycle_.setHelpText(
          help::text(help::Key::compMode) + " -- click to switch to the next mode");
      modeCycle_.onClick = [this] { this->enterMode((this->block_.compMode + 1) % 5); };
      addAndMakeVisible(modeCycle_);
    }
  }

  if (block_.effectKind == "delay") {
    syncToggle_.setButtonText(compact_ ? "SNC" : "Sync");
    syncToggle_.setClickingTogglesState(true);
    syncToggle_.setToggleState(delaySynced_, juce::dontSendNotification);
    syncToggle_.onClick = [this] {
      delaySynced_ = syncToggle_.getToggleState();
      this->services().chain.setBlockParam(blockId(), "delaySynced",
                                           delaySynced_ ? 1.0 : 0.0);
      this->applySync();
    };
    addAndMakeVisible(syncToggle_);
    updateSyncLabel();
    // Five-character mode set (the Compressor pattern; design in
    // research/delay-modes.md): the mode combo + the mode's ONE
    // signature control live in the free y=44 row of the full tile.
    for (int m = 0; m < Delay::kNumModes; ++m)
      modeCombo_.addItem(Delay::modeName(m), m + 1);
    modeCombo_.setSelectedId(juce::jlimit(0, Delay::kNumModes - 1, block_.delayMode) + 1,
                             juce::dontSendNotification);
    modeCombo_.onChange = [this] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) this->enterDelayMode(m);
    };
    modeCombo_.setHelpText(help::text(help::Key::delayMode));
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(!compact_);

    // The mode's UNIQUE signature control: one KNOB. PING/CHIP are continuous
    // 0..100%, HEADS steps 1/2/3/4, RISE steps +0/+3/+7/+12; each mode's
    // value persists per param (delayPing/delayHeads/delayChip/delayMmRateHz),
    // only the slot swaps. Alt-click resets to the mode's starting point
    // (enterDelayMode sets the default). syncDelayMode below lands the
    // label/scale/steps/value on the current mode.
    sigScale_ = delaySigScaleForMode(block_.delayMode);
    sigKnob_.onChange = [this](float v) {
      const auto* sc = this->sigScale_ ? this->sigScale_ : delaySigScaleForMode(this->block_.delayMode);
      const double real = knobToStored(*sc, (double)v);
      this->services().chain.setBlockParam(blockId(), delaySigParam(this->block_.delayMode), real);
    };
    addAndMakeVisible(sigKnob_);

    // The SHARED Mod knob (delayMod): a modulation on the repeat path in
    // EVERY mode -- Digital/Mod the classic 5 Hz vibrato, Tape a slow flutter
    // drift, BBD a deep spacey wobble, MemGuy a mid-sweep chorus/vibrato waver
    // warble (Delay::modWobbleHz/Ms). 0 = a straight tap (bit-identical to
    // the pre-wobble read in every mode). In Mod mode (3) it IS the signature
    // control, so the unique sig knob hides there.
    modKnob_.onChange = [this](float v) {
      const double real = knobToStored(scales::fraction01(), (double)v);
      this->services().chain.setBlockParam(blockId(), "delayMod", real);
      this->block_.delayMod = real;
    };
    addAndMakeVisible(modKnob_);

    // Width (knobE_) hides on the compact (4x2) delay; the sig slot fills its
    // place there (the unique -- or the Mod knob, which is the sig in Mod
    // mode).
    knobE_.setVisible(!compact_);
    syncDelayMode();

    if (compact_) {
      // Header cycle button (the compressor precedent). The signature
      // control lives on the full tile's slot; the compact affordance
      // is a documented open item (research/delay-modes.md).
      modeCycle_.setButtonText(compactDelayModeName(block_.delayMode));
      modeCycle_.setHelpText(help::text(help::Key::delayMode) +
                             " -- click to switch to the next mode");
      modeCycle_.onClick = [this] {
        this->enterDelayMode((this->block_.delayMode + 1) % Delay::kNumModes);
      };
      addAndMakeVisible(modeCycle_);
    }
  }

  if (block_.effectKind == "studioDelay") {
    // 20 modelled delay characters (the reference-style mode set). The mode
    // combo drives studioDelayMode; density/ducking/modRate persist in state
    // (round-trip) and are not on this face yet.
    for (int m = 0; m < StudioDelay::kNumModes; ++m)
      modeCombo_.addItem(juce::String("Mode: ") + StudioDelay::modeName(m), m + 1);
    modeCombo_.setSelectedId(
        juce::jlimit(0, StudioDelay::kNumModes - 1, block_.studioDelayMode) + 1,
        juce::dontSendNotification);
    modeCombo_.onChange = [this] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) {
        this->services().chain.setBlockParam(blockId(), "studioDelayMode", (double)m);
        this->block_.studioDelayMode = m;
      }
    };
    modeCombo_.setHelpText("Studio Delay mode (20 modelled delay characters)");
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(!compact_);
    if (compact_) {
      modeCycle_.setButtonText(juce::String("Mode: ") + StudioDelay::modeName(juce::jlimit(
          0, StudioDelay::kNumModes - 1, block_.studioDelayMode)));
      modeCycle_.onClick = [this] {
        const int nm = (this->block_.studioDelayMode + 1) % StudioDelay::kNumModes;
        this->services().chain.setBlockParam(blockId(), "studioDelayMode", (double)nm);
        this->block_.studioDelayMode = nm;
        modeCycle_.setButtonText(juce::String("Mode: ") + StudioDelay::modeName(nm));
      };
      addAndMakeVisible(modeCycle_);
    }
  }

  if (block_.effectKind == "overdrive") {
    // 12-pedal drive multimeter (see Overdrive.h). The mode combo drives
    // overdriveMode; Drive/Tone/Level are the three knobs (the strip face).
    for (int m = 0; m < Overdrive::kNumModes; ++m)
      modeCombo_.addItem(juce::String("Pedal: ") + Overdrive::modeName(m), m + 1);
    modeCombo_.setSelectedId(
        juce::jlimit(0, Overdrive::kNumModes - 1, block_.overdriveMode) + 1,
        juce::dontSendNotification);
    modeCombo_.onChange = [this] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) {
        this->services().chain.setBlockParam(blockId(), "overdriveMode", (double)m);
        this->block_.overdriveMode = m;
      }
    };
    modeCombo_.setHelpText("Overdrive pedal (9 overdrive / fuzz / boosters)");
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(!compact_);
    if (compact_) {
      modeCycle_.setButtonText(juce::String("Pedal: ") + Overdrive::modeName(juce::jlimit(
          0, Overdrive::kNumModes - 1, block_.overdriveMode)));
      modeCycle_.onClick = [this] {
        const int nm = (this->block_.overdriveMode + 1) % Overdrive::kNumModes;
        this->services().chain.setBlockParam(blockId(), "overdriveMode", (double)nm);
        this->block_.overdriveMode = nm;
        modeCycle_.setButtonText(juce::String("Pedal: ") + Overdrive::modeName(nm));
      };
      addAndMakeVisible(modeCycle_);
    }
  }

  if (block_.effectKind == "tapeEcho") {
    // Three-head tape delay + spring (see TapeEcho.h). Five 0/1 toggle
    // buttons: H1/H2/H3 add each read head to the playback sum, REV gates
    // the spring return, Sync gates tempo sync. (The spring tank is pinned
    // to Tape -- no Spr button.) Same pattern as
    // mbcToggle_/syncToggle_ (setClickingTogglesState + setBlockParam).
    // Rate/Intensity/Input/Bass/Treble/Echo/Rev/Wow/Age are the face knobs;
    // Noise/Dwell/E Pan/R Pan ride the strip. (Rec/Hum are pinned to
    // fixed defaults -- record on, 60 Hz hum -- no UI.)
    juce::TextButton* btns[5] = {&tapeTogH1_, &tapeTogH2_, &tapeTogH3_,
                                 &tapeTogRev_, &tapeTogSync_};
    const char* labelsFull[5] = {"H1", "H2", "H3", "REV", "Sync"};
    const char* labelsCompact[5] = {"H1", "H2", "H3", "RV", "SY"};
    const char* const* labels = compact_ ? labelsCompact : labelsFull;
    const char* params[5] = {"tapeEchoHead1", "tapeEchoHead2",
                             "tapeEchoHead3", "tapeEchoRev", "tapeEchoSync"};
    const help::Key keys[5] = {help::Key::tapeEchoHead1, help::Key::tapeEchoHead2,
                               help::Key::tapeEchoHead3, help::Key::tapeEchoRev,
                               help::Key::tapeEchoSync};
    auto getVal = [this](int i) {
      switch (i) {
        case 0: return this->block_.tapeEchoHead1;
        case 1: return this->block_.tapeEchoHead2;
        case 2: return this->block_.tapeEchoHead3;
        case 3: return this->block_.tapeEchoRev;
        default: return this->block_.tapeEchoSync;
      }
    };
    auto setVal = [this](int i, double v) {
      switch (i) {
        case 0: this->block_.tapeEchoHead1 = v; break;
        case 1: this->block_.tapeEchoHead2 = v; break;
        case 2: this->block_.tapeEchoHead3 = v; break;
        case 3: this->block_.tapeEchoRev = v; break;
        default: this->block_.tapeEchoSync = v; break;
      }
    };
    for (int i = 0; i < 5; ++i) {
      btns[i]->setButtonText(labels[i]);
      btns[i]->setClickingTogglesState(true);
      btns[i]->setToggleState(getVal(i) >= 0.5, juce::dontSendNotification);
      btns[i]->setHelpText(help::text(keys[i]));
      const std::string param = params[i];
      btns[i]->onClick = [this, param, i, btn = btns[i], sv = setVal] {
        const double v = btn->getToggleState() ? 1.0 : 0.0;
        sv(i, v);
        this->services().chain.setBlockParam(blockId(), param, v);
      };
      addAndMakeVisible(*btns[i]);
    }
  }

  if (block_.effectKind == "juneChorus") {
    // Dual-voice studio chorus (see JuneChorus.h). Two 0/1 toggle buttons:
    // M1/M2 gate the two triangle-LFO chorus voices (the Rate 1/Rate 2 knobs
    // ride the face via paramsFor). Same pattern as mbcToggle_/syncToggle_
    // (setClickingTogglesState + setBlockParam).
    juce::TextButton* btns[2] = {&juneTogC1_, &juneTogC2_};
    const char* const labels[2] = {"M1", "M2"};
    const char* params[2] = {"juneChorusC1Enable", "juneChorusC2Enable"};
    const help::Key keys[2] = {help::Key::juneChorusC1Enable,
                               help::Key::juneChorusC2Enable};
    auto getVal = [this](int i) {
      return i == 0 ? this->block_.juneChorusC1Enable
                    : this->block_.juneChorusC2Enable;
    };
    auto setVal = [this](int i, double v) {
      if (i == 0)
        this->block_.juneChorusC1Enable = v;
      else
        this->block_.juneChorusC2Enable = v;
    };
    for (int i = 0; i < 2; ++i) {
      btns[i]->setButtonText(labels[i]);
      btns[i]->setClickingTogglesState(true);
      btns[i]->setToggleState(getVal(i) >= 0.5, juce::dontSendNotification);
      btns[i]->setHelpText(help::text(keys[i]));
      const std::string param = params[i];
      btns[i]->onClick = [this, param, i, btn = btns[i], sv = setVal] {
        const double v = btn->getToggleState() ? 1.0 : 0.0;
        sv(i, v);
        this->services().chain.setBlockParam(blockId(), param, v);
      };
      addAndMakeVisible(*btns[i]);
    }
  }

  if (block_.effectKind == "bbdChorus") {
    // BBD Chorus: the Clean gain-stage toggle (same 0/1 pattern as juneTogC1_).
    // Attenuate into the grain stage (S&H + shaper, level-dependent) + make up after.
    bbdTogClean_.setButtonText("Clean");
    bbdTogClean_.setClickingTogglesState(true);
    bbdTogClean_.setToggleState(block_.bbdChorusClean >= 0.5, juce::dontSendNotification);
    bbdTogClean_.setHelpText(help::text(help::Key::bbdChorusClean));
    bbdTogClean_.onClick = [this] {
      const double v = bbdTogClean_.getToggleState() ? 1.0 : 0.0;
      this->block_.bbdChorusClean = v;
      this->services().chain.setBlockParam(blockId(), "bbdChorusClean", v);
    };
    addAndMakeVisible(bbdTogClean_);
  }

  if (block_.effectKind == "echoBoost") {
    // The three header controls: Tone and Style are CycleToggle cycle strips
    // (a tap ANYWHERE on the strip advances to the next mode, the selected
    // label rides white on the shared track). The Link 0/1 toggle (the
    // bbdTogClean_ pattern) stays wired here but is HIDDEN while
    // kEchoBoostShowLink is false. They ride the y=44 band on the FULL tile
    // only; the compact face keeps just the Volume / In Trim / Out Trim knobs
    // (the paramsFor exclusion). The Tone strip's Dark|Mid|Brt order swaps
    // the engine's Bright=0/Mid=1/Dark=2 storage UI-side (kEchoBoostToneStored),
    // so saved projects keep sounding identical; Style maps Vint/Mod/Hifi ->
    // 68k/1M/none directly (kEchoBoostStyleStored).
    toneToggle_.setHelpText(help::text(help::Key::echoBoostMode));
    toneToggle_.onCycle = [this](int cell) {
      this->block_.echoBoostMode = (double)kEchoBoostToneStored[cell];
      this->services().chain.setBlockParam(blockId(), "echoBoostMode",
                                           this->block_.echoBoostMode);
      this->updateEchoBoostA11y();
    };
    addAndMakeVisible(toneToggle_);
    toneToggle_.setVisible(!compact_);

    styleToggle_.setHelpText(help::text(help::Key::echoBoostOutputLoad));
    styleToggle_.onCycle = [this](int cell) {
      this->block_.echoBoostOutputLoad = (double)kEchoBoostStyleStored[cell];
      this->services().chain.setBlockParam(blockId(), "echoBoostOutputLoad",
                                           this->block_.echoBoostOutputLoad);
      this->updateEchoBoostA11y();
    };
    addAndMakeVisible(styleToggle_);
    styleToggle_.setVisible(!compact_);

    linkTog_.setButtonText("Link");
    linkTog_.setClickingTogglesState(true);
    linkTog_.setToggleState(block_.echoBoostTrimLink >= 0.5, juce::dontSendNotification);
    linkTog_.setHelpText(help::text(help::Key::echoBoostTrimLink));
    linkTog_.onClick = [this] {
      const double v = linkTog_.getToggleState() ? 1.0 : 0.0;
      this->block_.echoBoostTrimLink = v;
      this->services().chain.setBlockParam(blockId(), "echoBoostTrimLink", v);
    };
    if (kEchoBoostShowLink) {
      addAndMakeVisible(linkTog_);
      linkTog_.setVisible(!compact_);
    }
    updateEchoBoostA11y();
  }

  if (block_.effectKind == "imperator" || block_.effectKind == "timotheos") {
    // The two header selects: Clip and Supply are CycleToggle cycle strips
    // (a tap ANYWHERE on the strip advances to the next cell, the selected
    // label rides brand-yellow on the shared track). They ride the y=44 band
    // on the FULL tile only; the compact face keeps just the four pot knobs
    // (the paramsFor exclusion). The Timotheos Clip strip's Open|Soft|Hard
    // order swaps the engine's Hard=0/Open=1/Soft=2 storage UI-side
    // (kTimotheosClipStored), so saved projects keep sounding identical; the
    // imperator Clip (0/1/2 = Open/Soft/Hard) and both Supply strips are
    // identity (cell == stored).
    const bool timo = block_.effectKind == "timotheos";
    clipToggle_.setHelpText(
        help::text(timo ? help::Key::timotheosClip : help::Key::imperatorClipMode));
    clipToggle_.onCycle = [this, timo](int cell) {
      if (timo) {
        this->block_.timotheosClip = (double)kTimotheosClipStored[cell];
        this->services().chain.setBlockParam(blockId(), "timotheosClip",
                                             this->block_.timotheosClip);
      } else {
        this->block_.imperatorClipMode = (double)cell;
        this->services().chain.setBlockParam(blockId(), "imperatorClipMode",
                                             this->block_.imperatorClipMode);
      }
      this->updateClipSupplyA11y();
    };
    addAndMakeVisible(clipToggle_);
    clipToggle_.setVisible(!compact_);

    supplyToggle_.setHelpText(
        help::text(timo ? help::Key::timotheosSupply : help::Key::imperatorSupply));
    supplyToggle_.onCycle = [this, timo](int cell) {
      if (timo) {
        this->block_.timotheosSupply = (double)cell;
        this->services().chain.setBlockParam(blockId(), "timotheosSupply",
                                             this->block_.timotheosSupply);
      } else {
        this->block_.imperatorSupply = (double)cell;
        this->services().chain.setBlockParam(blockId(), "imperatorSupply",
                                             this->block_.imperatorSupply);
      }
      this->updateClipSupplyA11y();
    };
    addAndMakeVisible(supplyToggle_);
    supplyToggle_.setVisible(!compact_);
    updateClipSupplyA11y();
  }

  if (block_.effectKind == "retroreverb") {
    // 6-program modelled retro reverb (see RetroReverb.h). The mode combo
    // drives retroReverbMode; the two rows of knobs (Decay/Pre/Diffuse/XOver/
    // Treble/Mid/Bass/ModRate/ModDepth/Damp) are the strip face.
    for (int m = 0; m < RetroReverb::kNumModes; ++m)
      modeCombo_.addItem(juce::String("Mode: ") + RetroReverb::modeName(m), m + 1);
    modeCombo_.setSelectedId(
        juce::jlimit(0, RetroReverb::kNumModes - 1, block_.retroReverbMode) + 1,
        juce::dontSendNotification);
    modeCombo_.onChange = [this] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) {
        this->services().chain.setBlockParam(blockId(), "retroReverbMode", (double)m);
        this->block_.retroReverbMode = m;
      }
    };
    modeCombo_.setHelpText("Retro Reverb program (28 modelled programs)");
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(!compact_);
    if (compact_) {
      modeCycle_.setButtonText(juce::String("Mode: ") + RetroReverb::modeName(juce::jlimit(
          0, RetroReverb::kNumModes - 1, block_.retroReverbMode)));
      modeCycle_.onClick = [this] {
        const int nm = (this->block_.retroReverbMode + 1) % RetroReverb::kNumModes;
        this->services().chain.setBlockParam(blockId(), "retroReverbMode", (double)nm);
        this->block_.retroReverbMode = nm;
        modeCycle_.setButtonText(juce::String("Mode: ") + RetroReverb::modeName(nm));
      };
      addAndMakeVisible(modeCycle_);
    }
  }

  if (block_.effectKind == "rackreverb") {
    // 80s studio-rack reverb (see RackReverb.h). The mode combo (header-left)
    // is a PRESET LOADER: picking a preset pushes its 7 re-seed values into
    // the continuous knobs (decay/damp/pre/diffuse/early/late/size) so the
    // knob positions reflect the loaded preset; the character knobs (bits/
    // noise/dark/hp/drive/width/mod) adjust on top. The help text follows the
    // newly selected mode's blurb.
    static const char* rrBlurbs[RackReverb::kNumModes] = {
        "small dry room -- discrete early reflections (image taps), 4 comb lines, tight tail",
        "dense metallic plate -- 12 short flat-damped combs, heavy diffusion, no early gap",
        "medium stone room — 10 comb lines, 2 allpass lines, the classic '80s base algorithm",
        "huge stone space -- 10 combs + 64-line FDN diffusion, smooth massive tail",
        "non-linear space wash -- 12 combs, modulated taps + detuning shimmer tail",
        "concert hall — 10 comb lines, lush wide modulated tank tail",
        "80s digital spring -- cross-coupled coil tank, metallic boing, long shimmer tail",
        "short bright plate -- 12-comb body + figure-eight tank color, modal ripple",
        "Warm plate -- 12 short flat-damped combs, null-tuned low-mid fill + 8k lift",
        "M7-tuned dense chamber — 5 combs + 64-line FDN + tank, low-mid filled, 48 kHz/24-bit at hi-fi (Vint off)",
        "M7-tuned concert hall — modulated figure-eight tank, low-mid filled, 48 kHz/24-bit at hi-fi (Vint off)",
        "lush plate -- figure-eight tank tuned to a real 140 plate, long dark living tail",
        "vast stone -- 10 combs + 64-line FDN, long diffuse tail",
        "dark wash -- 12 combs + detuning shimmer, short and deep",
        "measured metal -- real spring coil IR, long boing tail",
        "dry dressing room -- image taps + 10 combs, short and tight",
        "rich warm plate -- 10-comb body + figure-eight tank, full low-mid warmth",
        "deep dark hall -- 10 combs + 64-line FDN + figure-eight tank, long diffuse tail, warm low-mid",
        "big bright hall -- 10 combs + 64-line FDN + figure-eight tank, long expansive tail, warm low-mid",
        "mid-size hall -- 10 combs + 64-line FDN + figure-eight tank, moderate tail, warm low-mid",
        "140 plate hybrid -- 12-comb plate body + figure-eight tank color, 3k PEQ + 6k sparkle, long metallic tail"};
    auto pushPreset = [this](int m) {
      const auto p9 = RackReverb::presetForMode(m);
      this->services().chain.setBlockParam(blockId(), "rackReverbDecay", p9.decay);
      this->services().chain.setBlockParam(blockId(), "rackReverbDamp", p9.damp);
      this->services().chain.setBlockParam(blockId(), "rackReverbPre", p9.pre);
      this->services().chain.setBlockParam(blockId(), "rackReverbDiffuse", p9.diffuse);
      this->services().chain.setBlockParam(blockId(), "rackReverbEarly", p9.early);
      this->services().chain.setBlockParam(blockId(), "rackReverbLate", p9.late);
      this->services().chain.setBlockParam(blockId(), "rackReverbSize", p9.size);
      this->services().chain.setBlockParam(blockId(), "rackReverbDark", p9.dark);
      this->services().chain.setBlockParam(blockId(), "rackReverbHp", p9.hp);
      this->block_.rackReverbDecay = p9.decay;
      this->block_.rackReverbDamp = p9.damp;
      this->block_.rackReverbPre = p9.pre;
      this->block_.rackReverbDiffuse = p9.diffuse;
      this->block_.rackReverbEarly = p9.early;
      this->block_.rackReverbLate = p9.late;
      this->block_.rackReverbSize = p9.size;
      this->block_.rackReverbDark = p9.dark;
      this->block_.rackReverbHp = p9.hp;
    };
    for (int m = 0; m < RackReverb::kNumModes; ++m)
      modeCombo_.addItem(juce::String("Mode: ") + RackReverb::modeName(m), m + 1);
    modeCombo_.setSelectedId(
        juce::jlimit(0, RackReverb::kNumModes - 1, block_.rackReverbMode) + 1,
        juce::dontSendNotification);
    modeCombo_.onChange = [this, pushPreset] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) {
        this->services().chain.setBlockParam(blockId(), "rackReverbMode", (double)m);
        this->block_.rackReverbMode = m;
        pushPreset(m);
        modeCombo_.setHelpText(juce::String(RackReverb::modeName(m)) +
            juce::String(juce::CharPointer_UTF8(" \xe2\x80\x94 ")) + rrBlurbs[m]);
      }
    };
    modeCombo_.setHelpText(help::text(help::Key::rackReverbMode));
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(!compact_);
    if (compact_) {
      modeCycle_.setButtonText(juce::String("Mode: ") + RackReverb::modeName(juce::jlimit(
          0, RackReverb::kNumModes - 1, block_.rackReverbMode)));
      modeCycle_.setHelpText(juce::CharPointer_UTF8("Rack ReVerb mode (Room/Plate/Modal Plate/Chamber/Hall/Cathedral/Ambience/Spring — 21 modes)"));
      modeCycle_.onClick = [this, pushPreset] {
        const int nm = (this->block_.rackReverbMode + 1) % RackReverb::kNumModes;
        this->services().chain.setBlockParam(blockId(), "rackReverbMode", (double)nm);
        this->block_.rackReverbMode = nm;
        pushPreset(nm);
        modeCycle_.setButtonText(juce::String("Mode: ") + RackReverb::modeName(nm));
        modeCycle_.setHelpText(juce::String(RackReverb::modeName(nm)) +
            juce::String(juce::CharPointer_UTF8(" \xe2\x80\x94 ")) + rrBlurbs[nm]);
      };
      addAndMakeVisible(modeCycle_);
    }
  }

  if (block_.effectKind == "studioCompressor") {
    // 8-character studio compressor (see StudioCompressor.h). The mode combo
    // drives studioCompressorMode; the rows of knobs (Thr/Ratio/Atk/Rel/
    // Makeup/Knee/Drive) are the strip face. The internal Mix knob is gone
    // (redundant with the block-level Mix; engine mix hardwired to 100%).
    for (int m = 0; m < StudioCompressor::kNumModes; ++m)
      modeCombo_.addItem(juce::String("Mode: ") + StudioCompressor::modeName(m), m + 1);
    modeCombo_.setSelectedId(
        juce::jlimit(0, StudioCompressor::kNumModes - 1, block_.studioCompressorMode) + 1,
        juce::dontSendNotification);
    // Mode picks are preset LOADERS (the sibling pattern: RackReverb /
    // StudioChorus): a mode change pushes that mode's factory voicing so the
    // mode-aware knob faces reflect the loaded preset (ProcessorChain's mode
    // handler re-seeds the engine defaults; the UI push lands after it).
    auto pushPreset = [this](int m) {
      const auto p = StudioCompressor::presetForMode(m);
      this->services().chain.setBlockParam(blockId(), "studioCompressorThreshold", p.threshold);
      this->services().chain.setBlockParam(blockId(), "studioCompressorRatio", p.ratio);
      this->services().chain.setBlockParam(blockId(), "studioCompressorAttack", p.attack);
      this->services().chain.setBlockParam(blockId(), "studioCompressorRelease", p.release);
      this->services().chain.setBlockParam(blockId(), "studioCompressorMakeup", p.makeup);
      this->services().chain.setBlockParam(blockId(), "studioCompressorKnee", p.knee);
      this->services().chain.setBlockParam(blockId(), "studioCompressorDrive", p.drive);
      this->block_.studioCompressorThreshold = p.threshold;
      this->block_.studioCompressorRatio = p.ratio;
      this->block_.studioCompressorAttack = p.attack;
      this->block_.studioCompressorRelease = p.release;
      this->block_.studioCompressorMakeup = p.makeup;
      this->block_.studioCompressorKnee = p.knee;
      this->block_.studioCompressorDrive = p.drive;
    };
    modeCombo_.onChange = [this, pushPreset] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) {
        this->services().chain.setBlockParam(blockId(), "studioCompressorMode", (double)m);
        this->block_.studioCompressorMode = m;
        pushPreset(m);
      }
    };
    modeCombo_.setHelpText("Studio Compressor character (8 modelled characters)");
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(!compact_);
    // The GR meter rides the y=44 header band left of the mode selector
    // (full tiles only): the engine's gain reduction, shipped as the block
    // payload's "gr" through the MeterStore poll (ProcessorChain's
    // getMeterLevels -> MeterStore::blockGrId).
    grMeter_ = std::make_unique<GrMeter>(this->services().meters,
                                         MeterStore::blockGrId(block_.blockId));
    addAndMakeVisible(*grMeter_);
    grMeter_->setVisible(!compact_);
    if (compact_) {
      modeCycle_.setButtonText(juce::String("Mode: ") + StudioCompressor::modeName(juce::jlimit(
          0, StudioCompressor::kNumModes - 1, block_.studioCompressorMode)));
      modeCycle_.onClick = [this, pushPreset] {
        const int nm = (this->block_.studioCompressorMode + 1) % StudioCompressor::kNumModes;
        this->services().chain.setBlockParam(blockId(), "studioCompressorMode", (double)nm);
        this->block_.studioCompressorMode = nm;
        pushPreset(nm);
        modeCycle_.setButtonText(juce::String("Mode: ") + StudioCompressor::modeName(nm));
      };
      addAndMakeVisible(modeCycle_);
    }
  }

  if (block_.effectKind == "fetCompressor") {
    // FET feedback compressor (see FetCompressor.h). Three-axis contract: the
    // mode combo drives fetMode (the CIRCUIT axis -- INDEPENDENT of the Detect
    // knob and the preset button: a mode pick pushes NO params), the preset
    // button (the typeCycle_ precedent, full tiles only) loads the six factory
    // Preset11 rows, and Detect rides the face as the 10th param knob (the
    // paramsFor entry). The GR meter rides the y=44 header band left of the
    // mode combo.
    for (int m = 0; m < FetCompressor::kNumCircuitModes; ++m)
      modeCombo_.addItem(juce::String(FetCompressor::circuitModeName(m)), m + 1);
    modeCombo_.setSelectedId(
        juce::jlimit(0, FetCompressor::kNumCircuitModes - 1, block_.fetMode) + 1,
        juce::dontSendNotification);
    modeCombo_.onChange = [this] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) {
        this->services().chain.setBlockParam(blockId(), "fetMode", (double)m);
        this->block_.fetMode = m;
      }
    };
    modeCombo_.setHelpText(help::text(help::Key::fetMode));
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(!compact_);
    // Preset push: RATIO FIRST (a ratio detent change re-bases the threshold),
    // THRESHOLD SECOND (so the preset's threshold survives the re-base), then
    // the rest -- the same order as the node strip's preset menu, mirrored
    // into the local copy like studioCompressor's pushPreset.
    auto pushPreset = [this](int p) {
      const auto pr = FetCompressor::presetForMode(p);
      this->services().chain.setBlockParam(blockId(), "fetPreset", (double)p);
      this->services().chain.setBlockParam(blockId(), "fetRatio", pr.ratio);
      this->services().chain.setBlockParam(blockId(), "fetThreshold", pr.threshold);
      this->services().chain.setBlockParam(blockId(), "fetAttack", pr.attack);
      this->services().chain.setBlockParam(blockId(), "fetRelease", pr.release);
      this->services().chain.setBlockParam(blockId(), "fetSag", pr.sag);
      this->services().chain.setBlockParam(blockId(), "fetScHp", pr.scHp);
      this->services().chain.setBlockParam(blockId(), "fetScLp", pr.scLp);
      this->services().chain.setBlockParam(blockId(), "fetBody", pr.body);
      this->services().chain.setBlockParam(blockId(), "fetMid", pr.mid);
      this->services().chain.setBlockParam(blockId(), "fetPresence", pr.presence);
      this->services().chain.setBlockParam(blockId(), "fetSat", pr.sat);
      this->block_.fetPreset = p;
      this->block_.fetRatio = pr.ratio;
      this->block_.fetThreshold = pr.threshold;
      this->block_.fetAttack = pr.attack;
      this->block_.fetRelease = pr.release;
      this->block_.fetSag = pr.sag;
      this->block_.fetScHp = pr.scHp;
      this->block_.fetScLp = pr.scLp;
      this->block_.fetBody = pr.body;
      this->block_.fetMid = pr.mid;
      this->block_.fetPresence = pr.presence;
      this->block_.fetSat = pr.sat;
    };
    typeCycle_.setButtonText(juce::String(FetCompressor::presetName(
        juce::jlimit(0, FetCompressor::kNumPresets - 1, block_.fetPreset))));
    typeCycle_.setHelpText(help::text(help::Key::fetPreset) + " -- click to choose");
    typeCycle_.onClick = [this, pushPreset] {
      juce::PopupMenu menu;
      const int cur = juce::jlimit(0, FetCompressor::kNumPresets - 1,
                                   this->block_.fetPreset);
      for (int p = 0; p < FetCompressor::kNumPresets; ++p)
        menu.addItem(p + 1,
                     juce::String(FetCompressor::presetName(p)) +
                         juce::String(juce::CharPointer_UTF8(" \u2014 ")) +
                         FetCompressor::presetBlurb(p),
                     true, p == cur);
      menu.showMenuAsync(
          juce::PopupMenu::Options().withTargetComponent(typeCycle_),
          [this, pushPreset](int choice) {
            if (choice > 0) {
              pushPreset(choice - 1);
              typeCycle_.setButtonText(juce::String(
                  FetCompressor::presetName(choice - 1)));
            }
          });
    };
    typeCycle_.setVisible(!compact_);
    addAndMakeVisible(typeCycle_);
    grMeter_ = std::make_unique<GrMeter>(this->services().meters,
                                         MeterStore::blockGrId(block_.blockId));
    addAndMakeVisible(*grMeter_);
    grMeter_->setVisible(!compact_);
    if (compact_) {
      // Compact tile: the circuit mode cycles at the icon slot (the fet icon
      // is excluded in compact -- see the header paint condition); the preset
      // button is full-tile only.
      modeCycle_.setButtonText(juce::String(FetCompressor::circuitModeName(
          juce::jlimit(0, FetCompressor::kNumCircuitModes - 1, block_.fetMode))));
      modeCycle_.setHelpText(help::text(help::Key::fetMode) +
                             " -- click to switch to the next mode");
      modeCycle_.onClick = [this] {
        const int nm = (this->block_.fetMode + 1) % FetCompressor::kNumCircuitModes;
        this->services().chain.setBlockParam(blockId(), "fetMode", (double)nm);
        this->block_.fetMode = nm;
        modeCycle_.setButtonText(juce::String(FetCompressor::circuitModeName(nm)));
      };
      addAndMakeVisible(modeCycle_);
    }
  }

  if (block_.effectKind == "stress8" && !compact_) {
    // Stress-8's header carries TWO mode axes: the COLOR combo (the
    // Clean / Dist 2 / Dist 3 / Grit / Transformer / Class A list -- the
    // studioCompressor combo pattern) and the DYNAMICS popup (Feed / FET /
    // Program / Lift / AtMod -- the gain-computer law; dynPopup_). The GR
    // meter takes the band's free left side (the studioCompressor split --
    // the engine's gain reduction rides the block payload's "gr" through the
    // MeterStore poll). Full tiles only, like the siblings.
    for (int m = 0; m < Stress8DSP::kNumAudioModes; ++m)
      modeCombo_.addItem(juce::String(stress8::s8AudioModeName(m)), m + 1);
    modeCombo_.setSelectedId(
        juce::jlimit(0, Stress8DSP::kNumAudioModes - 1, block_.stress8AudioMode) + 1,
        juce::dontSendNotification);
    modeCombo_.onChange = [this] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) {
        this->services().chain.setBlockParam(blockId(), "stress8AudioMode", (double)m);
        this->block_.stress8AudioMode = m;
      }
    };
    modeCombo_.setHelpText("Stress-8 COLOR axis (Clean / Dist 2 / Dist 3 / Grit / Transformer / Class A)");
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(true);
    dynPopup_.setButtonText(juce::String(stress8::s8DynamicsModeName(
        juce::jlimit(0, Stress8DSP::kNumDynamicsModes - 1, block_.stress8DynamicsMode))));
    dynPopup_.setClickingTogglesState(false);
    dynPopup_.setHelpText("Stress-8 DYNAMICS axis (Feed / FET / Program / Lift / AtMod)");
    dynPopup_.onClick = [this] {
      juce::PopupMenu menu;
      for (int d = 0; d < Stress8DSP::kNumDynamicsModes; ++d)
        menu.addItem(d + 1, juce::String(stress8::s8DynamicsModeName(d)),
                     true, block_.stress8DynamicsMode == d);
      menu.showMenuAsync(
          juce::PopupMenu::Options().withTargetComponent(&dynPopup_),
          [this](int result) {
            if (result <= 0) return;
            const int d = result - 1;
            this->services().chain.setBlockParam(blockId(), "stress8DynamicsMode", (double)d);
            block_.stress8DynamicsMode = d;
            dynPopup_.setButtonText(juce::String(stress8::s8DynamicsModeName(d)));
          });
    };
    addAndMakeVisible(dynPopup_);
    dynPopup_.setVisible(true);
    grMeter_ = std::make_unique<GrMeter>(this->services().meters,
                                         MeterStore::blockGrId(block_.blockId));
    addAndMakeVisible(*grMeter_);
    grMeter_->setVisible(true);
  }

  if (block_.effectKind == "ampspring" && !compact_) {
    // Amp Spring's header carries THREE mode axes: the TANK combo (the Zing /
    // Drone / Clank / Bark / Glint / Tick / Tink / Surf spring-tank list --
    // the stress8 COLOR combo pattern), the MIX popup (Pre / Verb / Duck --
    // the wet-path topology; dynPopup_) and the PREAMP voice button (Clean /
    // Tube / FET / Germ / HiFi in display order -- preAmpBtn_, the stress8
    // dynPopup_ precedent with a ContextMenu instead of a PopupMenu; the
    // param is excluded from paramsFor, so the button + the node strip's
    // Preamp column are its only controls). No GR meter: a spring reverb has
    // no gain reduction to show. Full tiles only, like the siblings (the
    // compact face rides the node strip's mode menus).
    for (int m = 0; m < AmpSpringDSP::kNumModels; ++m)
      modeCombo_.addItem(juce::String(ampspring::asModelName(m)), m + 1);
    modeCombo_.setSelectedId(
        juce::jlimit(0, AmpSpringDSP::kNumModels - 1, block_.ampSpringModel) + 1,
        juce::dontSendNotification);
    modeCombo_.onChange = [this] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) {
        this->services().chain.setBlockParam(blockId(), "ampSpringModel", (double)m);
        this->block_.ampSpringModel = m;
      }
    };
    modeCombo_.setHelpText("Vintage Spring TANK axis (Zing / Drone / Clank / Bark / Glint / Tick / Tink / Surf)");
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(true);
    dynPopup_.setButtonText(juce::String(ampspring::asMixModeName(
        juce::jlimit(0, AmpSpringDSP::kNumMixModes - 1, block_.ampSpringMixMode))));
    dynPopup_.setClickingTogglesState(false);
    dynPopup_.setHelpText("Vintage Spring MIX axis (Pre / Verb / Duck)");
    dynPopup_.onClick = [this] {
      juce::PopupMenu menu;
      for (int d = 0; d < AmpSpringDSP::kNumMixModes; ++d)
        menu.addItem(d + 1, juce::String(ampspring::asMixModeName(d)),
                     true, block_.ampSpringMixMode == d);
      menu.showMenuAsync(
          juce::PopupMenu::Options().withTargetComponent(&dynPopup_),
          [this](int result) {
            if (result <= 0) return;
            const int d = result - 1;
            this->services().chain.setBlockParam(blockId(), "ampSpringMixMode", (double)d);
            block_.ampSpringMixMode = d;
            dynPopup_.setButtonText(juce::String(ampspring::asMixModeName(d)));
          });
    };
    addAndMakeVisible(dynPopup_);
    dynPopup_.setVisible(true);
    // The PREAMP voice button: labelled with the CURRENT voice (no prefix),
    // opens the single-column PREAMP menu (display order + per-entry
    // helptext -- the SAME strings the node strip's column carries). The a11y
    // name is "Preamp: <value>" (setTitle; JUCE's ButtonAccessibilityHandler
    // prefers the title over the button text).
    preAmpBtn_.setClickingTogglesState(false);
    preAmpBtn_.setHelpText(help::text(help::Key::ampSpringPreampType));
    preAmpBtn_.onClick = [this] { openPreAmpMenu(); };
    addAndMakeVisible(preAmpBtn_);
    preAmpBtn_.setVisible(true);
    syncPreAmpBtn();
  }

  if (block_.effectKind == "eptape" && !compact_) {
    // EP Tape's header carries the TWO mode axes (the ERASE momentary is
    // HIDDEN -- kEpTapeShowErase): the MODE combo (Echo / Preamp + the 6
    // appended character voicings -- the stress8 COLOR combo pattern; the
    // engine's SoundOnSound slot stays hidden from the UI and the persisted
    // mode ints never move), the PREAMP popup (the 9 record-stage characters
    // -- the dynPopup_ precedent). Full tiles only, like the siblings (the
    // compact face rides the node strip's mode menus).
    for (int m = 0; m < EpTapeDSP::kNumModes; ++m) {
      if (m == 2) continue;  // SoundOnSound: hidden from the UI selector (the engine slot stays)
      modeCombo_.addItem(scales::epTapeModeDisplayName(m), m + 1);
    }
    // A legacy project saved in SoundOnSound has no matching combo item: the
    // combo shows no selection (the engine keeps rendering the saved topology;
    // the strip's mode line reports the stored mode honestly). Every other
    // mode (including the appended character voicings 3-9) has an item.
    if (block_.epTapeMode != 2)
      modeCombo_.setSelectedId(block_.epTapeMode + 1,
                               juce::dontSendNotification);
    modeCombo_.onChange = [this] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) {
        this->services().chain.setBlockParam(blockId(), "epTapeMode", (double)m);
        this->block_.epTapeMode = m;
      }
    };
    modeCombo_.setHelpText("EP Tape MODE axis (Echo / Preamp / Studio / Vintage / Worn / Slap / Dub / Cosmic / Punch)");
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(true);
    dynPopup_.setButtonText(juce::String(eptape::epPreampTypeName(
        juce::jlimit(0, EpTapeDSP::kNumPreampTypes - 1, block_.epTapePreampType))));
    dynPopup_.setClickingTogglesState(false);
    dynPopup_.setHelpText("EP Tape PREAMP axis (Early / Late / FET / Tube / Clean / Grit / Modern / Fat / Air)");
    dynPopup_.onClick = [this] {
      juce::PopupMenu menu;
      for (int d = 0; d < EpTapeDSP::kNumPreampTypes; ++d)
        menu.addItem(d + 1, juce::String(eptape::epPreampTypeName(d)),
                     true, block_.epTapePreampType == d);
      menu.showMenuAsync(
          juce::PopupMenu::Options().withTargetComponent(&dynPopup_),
          [this](int result) {
            if (result <= 0) return;
            const int d = result - 1;
            this->services().chain.setBlockParam(blockId(), "epTapePreampType", (double)d);
            block_.epTapePreampType = d;
            dynPopup_.setButtonText(juce::String(eptape::epPreampTypeName(d)));
          });
    };
    addAndMakeVisible(dynPopup_);
    dynPopup_.setVisible(true);
    epEraseBtn_.setClickingTogglesState(false);
    epEraseBtn_.setButtonText("Erase");
    epEraseBtn_.setHelpText(help::text(help::Key::epTapeErase));
    epEraseBtn_.onClick = [this] {
      // Momentary ACTION (not a param): the value is ignored -- the arm
      // zero-fills the tape rings + the sound-on-sound loop.
      this->services().chain.setBlockParam(blockId(), "epTapeErase", 1.0);
    };
    // The ERASE button is HIDDEN (the 2026-12 UI tweak wave): the wiring +
    // the engine's erase() arm stay -- kEpTapeShowErase restores it.
    if constexpr (kEpTapeShowErase) {
      addAndMakeVisible(epEraseBtn_);
      epEraseBtn_.setVisible(true);
    }
    // The tape-head indicator animates while this full tile lives (the
    // 30 Hz tick advances tapePhase_; timerCallback repaints the band).
    startTimerHz(30);
  }

  if (block_.effectKind == "studioreverb") {
    // 25-voice modelled studio reverb (see StudioReverb.h). The mode combo
    // drives studioReverbMode; the two rows of knobs (Decay/Pre/Size/
    // Diffuse/LoCut/HiCut/Tone/Width/ModRate/ModDepth/Duck) are the strip face.
    // Display order via StudioReverb::kModeDisplayOrder (display-only: Reverse
    // Swell sits directly below Reverse Taps); the item id stays the true mode
    // index + 1, so onChange (id-1) and setSelectedId round-trip the stored int.
    for (int slot = 0; slot < StudioReverb::kNumModes; ++slot) {
      const int m = StudioReverb::modeForDisplaySlot(slot);
      modeCombo_.addItem(juce::String("Mode: ") + StudioReverb::modeName(m), m + 1);
    }
    modeCombo_.setSelectedId(
        juce::jlimit(0, StudioReverb::kNumModes - 1, block_.studioReverbMode) + 1,
        juce::dontSendNotification);
    modeCombo_.onChange = [this] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) {
        this->services().chain.setBlockParam(blockId(), "studioReverbMode", (double)m);
        this->block_.studioReverbMode = m;
      }
    };
    modeCombo_.setHelpText("Studio Reverb voice (25 modelled voices)");
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(!compact_);
    // Tight/Normal/Lush: the space-size selector beside the mode selector.
    // 0 = Tight (guitar-sized: decay <= 10 s, pre <= 60 ms, damped
    // wet/size/diffusion), 1 = Normal (decay <= 12 s, pre <= 80 ms),
    // 2 = Lush (the full-size space, the block's original voicing).
    // Click cycles Tight > Normal > Lush.
    spaceToggle_.setClickingTogglesState(false);
    spaceToggle_.setButtonText(studioReverbSpaceName(block_.studioReverbSpace));
    spaceToggle_.setToggleState(std::round(block_.studioReverbSpace) == 2.0,
                                juce::dontSendNotification);
    spaceToggle_.setHelpText(studioReverbSpaceTooltip(block_.studioReverbSpace));
    spaceToggle_.onClick = [this] {
      const int cur =
          juce::jlimit(0, 2, (int)std::round(block_.studioReverbSpace));
      block_.studioReverbSpace = (double)((cur + 1) % 3);
      spaceToggle_.setButtonText(studioReverbSpaceName(block_.studioReverbSpace));
      spaceToggle_.setHelpText(studioReverbSpaceTooltip(block_.studioReverbSpace));
      this->services().chain.setBlockParam(blockId(), "studioReverbSpace",
                                           block_.studioReverbSpace);
    };
    addAndMakeVisible(spaceToggle_);
    spaceToggle_.setVisible(!compact_);
    if (compact_) {
      modeCycle_.setButtonText(juce::String("Mode: ") + StudioReverb::modeName(juce::jlimit(
          0, StudioReverb::kNumModes - 1, block_.studioReverbMode)));
      modeCycle_.onClick = [this] {
        const int nm = (this->block_.studioReverbMode + 1) % StudioReverb::kNumModes;
        this->services().chain.setBlockParam(blockId(), "studioReverbMode", (double)nm);
        this->block_.studioReverbMode = nm;
        modeCycle_.setButtonText(juce::String("Mode: ") + StudioReverb::modeName(nm));
      };
      addAndMakeVisible(modeCycle_);
    }
  }

  if (block_.effectKind == "studioChorus") {
    // Studio chorus (see StudioChorus.h). The mode combo (header-left) is a
    // PRESET LOADER: picking a character pushes its 9 param values into the
    // continuous knobs (Rate/Depth/Offset/Width/Color/Tone/Input/Output/Pan).
    auto pushPreset = [this](int m) {
      const auto p9 = StudioChorus::presetForMode(m);
      this->services().chain.setBlockParam(blockId(), "studioChorusRate", p9.studioChorusRate);
      this->services().chain.setBlockParam(blockId(), "studioChorusDepth", p9.studioChorusDepth);
      this->services().chain.setBlockParam(blockId(), "studioChorusOffset", p9.studioChorusOffset);
      this->services().chain.setBlockParam(blockId(), "studioChorusWidth", p9.studioChorusWidth);
      this->services().chain.setBlockParam(blockId(), "studioChorusColor", p9.studioChorusColor);
      this->services().chain.setBlockParam(blockId(), "studioChorusTone", p9.studioChorusTone);
      this->services().chain.setBlockParam(blockId(), "studioChorusInput", p9.studioChorusInput);
      this->services().chain.setBlockParam(blockId(), "studioChorusOutput", p9.studioChorusOutput);
      this->services().chain.setBlockParam(blockId(), "studioChorusDelay", p9.studioChorusDelay);
      this->services().chain.setBlockParam(blockId(), "studioChorusHpf", p9.studioChorusHpf);
      this->services().chain.setBlockParam(blockId(), "studioChorusPan", p9.studioChorusPan);
      this->block_.studioChorusRate = p9.studioChorusRate;
      this->block_.studioChorusDepth = p9.studioChorusDepth;
      this->block_.studioChorusOffset = p9.studioChorusOffset;
      this->block_.studioChorusWidth = p9.studioChorusWidth;
      this->block_.studioChorusColor = p9.studioChorusColor;
      this->block_.studioChorusTone = p9.studioChorusTone;
      this->block_.studioChorusInput = p9.studioChorusInput;
      this->block_.studioChorusOutput = p9.studioChorusOutput;
      this->block_.studioChorusDelay = p9.studioChorusDelay;
      this->block_.studioChorusHpf = p9.studioChorusHpf;
      this->block_.studioChorusPan = p9.studioChorusPan;
    };
    for (int m = 0; m < StudioChorus::kNumModes; ++m)
      modeCombo_.addItem(juce::String("Mode: ") + StudioChorus::modeName(m), m + 1);
    modeCombo_.setSelectedId(
        juce::jlimit(0, StudioChorus::kNumModes - 1, block_.studioChorusMode) + 1,
        juce::dontSendNotification);
    modeCombo_.onChange = [this, pushPreset] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) {
        this->services().chain.setBlockParam(blockId(), "studioChorusMode", (double)m);
        this->block_.studioChorusMode = m;
        pushPreset(m);
      }
    };
    modeCombo_.setHelpText(help::text(help::Key::studioChorusMode));
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(!compact_);
    if (compact_) {
      modeCycle_.setButtonText(juce::String("Mode: ") + StudioChorus::modeName(juce::jlimit(
          0, StudioChorus::kNumModes - 1, block_.studioChorusMode)));
      modeCycle_.onClick = [this, pushPreset] {
        const int nm = (this->block_.studioChorusMode + 1) % StudioChorus::kNumModes;
        this->services().chain.setBlockParam(blockId(), "studioChorusMode", (double)nm);
        this->block_.studioChorusMode = nm;
        pushPreset(nm);
        modeCycle_.setButtonText(juce::String("Mode: ") + StudioChorus::modeName(nm));
      };
      addAndMakeVisible(modeCycle_);
    }
  }

  if (block_.effectKind == "uniMod") {
    // Uni-Mod (see UniMod.h). The mode combo (header-right) lists all
    // UniMod::kNumModes modes (the 2026-12-15 mode wave: the old plain
    // Chorus/Vibrato 2-state selector became the 8-mode axis). UniMod's
    // presetForMode differs ONLY in the mode field, so there is no preset
    // push (unlike studioChorus).
    // Div 2 halves the lamp LFO rate (same 0/1 toggle pattern as juneTogC1_).
    for (int m = 0; m < UniMod::kNumModes; ++m)
      modeCombo_.addItem(juce::String("Mode: ") + UniMod::modeName(m), m + 1);
    modeCombo_.setSelectedId(
        juce::jlimit(0, UniMod::kNumModes - 1, block_.uniModMode) + 1,
        juce::dontSendNotification);
    modeCombo_.onChange = [this] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) {
        this->services().chain.setBlockParam(blockId(), "uniModMode", (double)m);
        this->block_.uniModMode = m;
      }
    };
    modeCombo_.setHelpText(help::text(help::Key::uniModMode));
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(!compact_);
    if (compact_) {
      modeCycle_.setButtonText(juce::String("Mode: ") + UniMod::modeName(juce::jlimit(
          0, UniMod::kNumModes - 1, block_.uniModMode)));
      modeCycle_.onClick = [this] {
        const int nm = (this->block_.uniModMode + 1) % UniMod::kNumModes;
        this->services().chain.setBlockParam(blockId(), "uniModMode", (double)nm);
        this->block_.uniModMode = nm;
        modeCycle_.setButtonText(juce::String("Mode: ") + UniMod::modeName(nm));
      };
      addAndMakeVisible(modeCycle_);
    }
    uniDiv2Tog_.setButtonText("Div 2");
    uniDiv2Tog_.setClickingTogglesState(true);
    uniDiv2Tog_.setToggleState(block_.uniModSpeedDiv2 >= 1, juce::dontSendNotification);
    uniDiv2Tog_.setHelpText(help::text(help::Key::uniModSpeedDiv2));
    uniDiv2Tog_.onClick = [this] {
      const double v = uniDiv2Tog_.getToggleState() ? 1.0 : 0.0;
      this->block_.uniModSpeedDiv2 = v >= 0.5 ? 1 : 0;
      this->services().chain.setBlockParam(blockId(), "uniModSpeedDiv2", v);
    };
    addAndMakeVisible(uniDiv2Tog_);
    uniBigTog_.setButtonText("Fat");
    uniBigTog_.setClickingTogglesState(true);
    uniBigTog_.setToggleState(block_.uniModBig >= 1, juce::dontSendNotification);
    uniBigTog_.setHelpText(help::text(help::Key::uniModBig));
    uniBigTog_.onClick = [this] {
      const double v = uniBigTog_.getToggleState() ? 1.0 : 0.0;
      this->block_.uniModBig = v >= 0.5 ? 1 : 0;
      this->services().chain.setBlockParam(blockId(), "uniModBig", v);
    };
    addAndMakeVisible(uniBigTog_);
  }

  if (block_.effectKind == "springReverb") {
    // 4-mode spring reverb (see SpringReverb.h). The mode combo drives
    // springReverbMode; the knobs (Size/Resonance/Damp/Couple/Spread/Pitch/
    // Coils/Stages/ModRate/ModDepth/Width) are the strip face.
    for (int m = 0; m < SpringReverb::kNumModes; ++m)
      modeCombo_.addItem(juce::String("Spring: ") + SpringReverb::modeName(m), m + 1);
    modeCombo_.setSelectedId(
        juce::jlimit(0, SpringReverb::kNumModes - 1, block_.springReverbMode) + 1,
        juce::dontSendNotification);
    modeCombo_.onChange = [this] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) {
        this->services().chain.setBlockParam(blockId(), "springReverbMode", (double)m);
        this->block_.springReverbMode = m;
      }
    };
    modeCombo_.setHelpText(
        "Spring Reverb mode (Standard / Tape / Classic / Lush)");
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(!compact_);
    if (compact_) {
      modeCycle_.setButtonText(juce::String("Spring: ") + SpringReverb::modeName(juce::jlimit(
          0, SpringReverb::kNumModes - 1, block_.springReverbMode)));
      modeCycle_.onClick = [this] {
        const int nm = (this->block_.springReverbMode + 1) % SpringReverb::kNumModes;
        this->services().chain.setBlockParam(blockId(), "springReverbMode", (double)nm);
        this->block_.springReverbMode = nm;
        modeCycle_.setButtonText(juce::String("Spring: ") + SpringReverb::modeName(nm));
      };
      addAndMakeVisible(modeCycle_);
    }
  }

  if (block_.effectKind == "oceanReverb") {
    // 6-mode ocean reverb (see OceanReverb.h). The mode combo drives
    // oceanReverbMode; the knobs (Mix/Size/Feedback/Damp/LoCut/PreDiff/
    // TankDiff/In/ModRate/ModDepth/Spread/Bloom) are the strip face.
    for (int m = 0; m < OceanReverb::kNumModes; ++m)
      modeCombo_.addItem(juce::String("Ocean: ") + OceanReverb::modeName(m), m + 1);
    modeCombo_.setSelectedId(
        juce::jlimit(0, OceanReverb::kNumModes - 1, block_.oceanReverbMode) + 1,
        juce::dontSendNotification);
    modeCombo_.onChange = [this] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) {
        this->services().chain.setBlockParam(blockId(), "oceanReverbMode", (double)m);
        this->block_.oceanReverbMode = m;
      }
    };
    {
      // Build the name list from the single modeName() table (no second
      // hardcoded copy to drift on a rename).
      juce::String names;
      for (int m = 0; m < OceanReverb::kNumModes; ++m) {
        if (m > 0)
          names += " / ";
        names += OceanReverb::modeName(m);
      }
      modeCombo_.setHelpText("Ocean Reverb mode (" + names + ")");
    }
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(!compact_);
    if (compact_) {
      modeCycle_.setButtonText(juce::String("Ocean: ") + OceanReverb::modeName(juce::jlimit(
          0, OceanReverb::kNumModes - 1, block_.oceanReverbMode)));
      modeCycle_.onClick = [this] {
        const int nm = (this->block_.oceanReverbMode + 1) % OceanReverb::kNumModes;
        this->services().chain.setBlockParam(blockId(), "oceanReverbMode", (double)nm);
        this->block_.oceanReverbMode = nm;
        modeCycle_.setButtonText(juce::String("Ocean: ") + OceanReverb::modeName(nm));
      };
      addAndMakeVisible(modeCycle_);
    }
  }

  if (block_.effectKind == "reverb") {
    // Reverb-only: surface the shared "In" (inputGain) knob as "Dwell" -- a
    // product-copy choice for this block. Only the label + tooltip change here
    // (Delay/Chorus/Compressor keep their "In" / input-level copy).
    input_.setLabel("Dwell");
    input_.setHelp(help::Key::reverbDwell);

    // Six-character mode set (the compressor/delay pattern; design in
    // plugin/docs/reverb-modes.md). Full tile: the mode combo + the mode's TWO
    // signature knobs (Sig A right of Pre in row 1, Sig B right of Width in
    // row 2). Compact: a mode-cycle button; Sig A stays (right of Decay),
    // Sig B + Pre hide.
    for (int m = 0; m < Reverb::kNumModes; ++m)
      modeCombo_.addItem(juce::String(Reverb::modeName(m).data()), m + 1);
    modeCombo_.setSelectedId(juce::jlimit(0, Reverb::kNumModes - 1, block_.reverbMode) + 1,
                             juce::dontSendNotification);
    modeCombo_.onChange = [this] {
      const int m = modeCombo_.getSelectedId() - 1;
      if (m >= 0) this->enterReverbMode(m);
    };
    modeCombo_.setHelpText(help::text(help::Key::reverbMode));
    addAndMakeVisible(modeCombo_);
    modeCombo_.setVisible(!compact_);

    // Sig A (sigKnob_) -- the mode's primary character. Mode-aware so the
    // write lands on the live mode's Sig A (density/springs/bright/...).
    sigKnob_.onChange = [this](float v) {
      const int ch = Reverb::typeLawMode(this->block_.reverbMode, reverbTypeOf(this->block_, this->block_.reverbMode));
      const auto* sc = reverbSigScaleForMode(ch, 0);
      const double real = knobToStored(*sc, (double)v);
      this->services().chain.setBlockParam(blockId(), reverbSigParam(ch, 0), real);
    };
    addAndMakeVisible(sigKnob_);

    // Sig B (modKnob_) -- the mode's secondary character (full tile only).
    modKnob_.onChange = [this](float v) {
      const int ch = Reverb::typeLawMode(this->block_.reverbMode, reverbTypeOf(this->block_, this->block_.reverbMode));
      const auto* sc = reverbSigScaleForMode(ch, 1);
      const double real = knobToStored(*sc, (double)v);
      this->services().chain.setBlockParam(blockId(), reverbSigParam(ch, 1), real);
    };
    addAndMakeVisible(modKnob_);

    syncReverbMode();

    // The per-mode TYPE cycler, BOTH views: right of the mode cycler on the
    // compact tile; right of the mode SELECTOR on the full tile. It cycles the
    // mode's sub-models (Reverb::numTypes; 1 per mode today -- the face is
    // the scaffolding for the mode's other, differently-built types).
    const int tm0 = block_.reverbMode;
    const int tt0 = reverbTypeOf(block_, tm0);
    typeCycle_.setButtonText(compactReverbTypeName(tm0, tt0));
    typeCycle_.setHelpText(help::text(help::Key::reverbType) + " -- " +
                           reverbTypeBlurb(tm0, tt0) +
                           " -- click to choose " +
                           juce::String(Reverb::modeName(tm0).data()) + " type");
    typeCycle_.onClick = [this] {
      const int m = this->block_.reverbMode;
      const int cur = reverbTypeOf(this->block_, m);
      const int n = Reverb::numTypes(m);
      juce::PopupMenu menu;
      for (int i = 0; i < n; ++i)
        menu.addItem(i + 1, juce::String(compactReverbTypeName(m, i)) + " - " + reverbTypeBlurb(m, i),
                     true, (i == cur));
      menu.showMenuAsync(
          juce::PopupMenu::Options().withTargetComponent(typeCycle_),
          [this, m] (int choice) {
            if (choice > 0)
              this->enterReverbType(m, choice - 1);
          });
    };
    addAndMakeVisible(typeCycle_);

    if (compact_) {
      modeCycle_.setButtonText(compactReverbModeName(block_.reverbMode));
      modeCycle_.setHelpText(help::text(help::Key::reverbMode) +
                             " -- click to switch to the next mode");
      modeCycle_.onClick = [this] {
        this->enterReverbMode((this->block_.reverbMode + 1) % Reverb::kNumModes);
      };
      addAndMakeVisible(modeCycle_);
    }
  }

  // Convolution only: the IR picker + the loaded kernel's readout. Our own
  // control set (not the tone-tile load menu) -- installing a kernel onto an
  // effect block is a different act from swapping a model tone, so a plain
  // FileChooser here, wired to the block's loadConvIr, and a live name/length
  // readout. The five knobs (Gain/Width/Start/End/Length) come from knobs().
  if (block_.effectKind == "cabinet") {
    // Two-IR cabinet: one Load/Change-IR button + readout per slot (A/B). The
    // knobs (Blend / Gain A / Gain B / Inv A / Inv B) come from knobs().
    for (int slot = 0; slot < 2; ++slot) {
      auto& btn = (slot == 0) ? cabIrButtonA_ : cabIrButtonB_;
      auto& lbl = (slot == 0) ? cabIrLabelA_ : cabIrLabelB_;
      const juce::String name = (slot == 0) ? block_.cabIrNameA : block_.cabIrNameB;
      btn.setButtonText(name.isNotEmpty() ? "Change IR" : "Load IR");
      btn.setHelpText(help::text(help::Key::convIrLoad));
      const int captured = slot;
      btn.onClick = [this, captured] { this->enterCabinetIrFile(captured); };
      addAndMakeVisible(btn);
      lbl.setFont(Fonts::sans(11));
      lbl.setColour(juce::Label::textColourId, theme::kGray);
      addAndMakeVisible(lbl);
    }
    cabExportButton_.setButtonText("Export");
    cabExportButton_.setHelpText(juce::String(juce::CharPointer_UTF8(
        "Export the blended cabinet IRs as a single 24-bit WAV at the higher "
        "loaded IR's sample rate; the save dialog's filename is editable")));
    cabExportButton_.onClick = [this] { this->enterCabinetExport(); };
    addAndMakeVisible(cabExportButton_);
    updateCabinetIrLabels();
  }
  if (block_.effectKind == "convolution") {
    convIrButton_.setButtonText(block_.convIrName.isNotEmpty() ? "Change IR" : "Load IR");
    convIrButton_.setHelpText(help::text(help::Key::convIrLoad));
    convIrButton_.onClick = [this] { this->enterConvIrFile(); };
    addAndMakeVisible(convIrButton_);

    convIrLabel_.setFont(Fonts::sans(11));
    convIrLabel_.setColour(juce::Label::textColourId, theme::kGray);
    addAndMakeVisible(convIrLabel_);

    // E-2: the engine's real length gets its own line under the filename
    // (the NEVO plates are mis-labelled — a "5.0 s" file is ~10 s).
    convIrSeconds_.setFont(Fonts::sans(10));
    convIrSeconds_.setColour(juce::Label::textColourId, theme::kGray);
    addAndMakeVisible(convIrSeconds_);
    updateConvIrLabel();

    if (!compact_) {
      // Export bakes the linear stages (trim, stretch, fades, Pre, Gain,
      // Width) to a bare-RIFF WAV (default 24-bit / 48 kHz); Mod + the wet
      // clip are nonlinear, stay live, and are deliberately not flagged.
      convExportButton_.setButtonText("Export");
      convExportButton_.setHelpText(juce::String(juce::CharPointer_UTF8(
          "Export the baked kernel as WAV (default 24-bit / 48 kHz); the "
          "save dialog's filename is editable")));
      convExportButton_.onClick = [this] { this->enterConvExport(); };
      addAndMakeVisible(convExportButton_);

      // Curve bands (right-click / long-press F In / F Out): one-knob
      // popovers for the fade-curve params. The anchor knob is armed
      // (brand-yellow label) while its band is open (gate-deck pattern).
      curveInBand_ =
          std::make_unique<ConvCurveBand>("InCrv", scales::convFade(),
                                          help::Key::convInCurve);
      curveOutBand_ =
          std::make_unique<ConvCurveBand>("OutCrv", scales::convFade(),
                                          help::Key::convOutCurve);
      curveInBand_->knob().onChange = [this](float v) {
        this->services().chain.setBlockParam(
            this->blockId(), "convInCurve",
            knobToStored(scales::convFade(), (double)v));
      };
      curveOutBand_->knob().onChange = [this](float v) {
        this->services().chain.setBlockParam(
            this->blockId(), "convOutCurve",
            knobToStored(scales::convFade(), (double)v));
      };
      curveInBand_->onDismiss = [this] { knobF_.setArmed(false); };
      curveOutBand_->onDismiss = [this] { knobG_.setArmed(false); };
      // Resync the band knobs from the current block (open() re-reads).
      curveInBand_->knob().setValue(
          (float)knobFromStored(scales::convFade(), block_.convInCurve));
      curveOutBand_->knob().setValue(
          (float)knobFromStored(scales::convFade(), block_.convOutCurve));
      // Touch: long-press the anchor knob opens the band (same as the gate).
      knobF_.onLongPress = [this] { this->openConvCurveBand(&knobF_); };
      knobG_.onLongPress = [this] { this->openConvCurveBand(&knobG_); };
    }
  }

  const bool isDelay = block_.effectKind == "delay";
  const bool isStudioDelay = block_.effectKind == "studioDelay";
  const bool isTrem = block_.effectKind == "tremolo";
  const bool isAmpTrem = block_.effectKind == "ampTremolo";
  const bool isComp = block_.effectKind == "compressor";
  const bool isReverb = block_.effectKind == "reverb";
  const bool isConv = block_.effectKind == "convolution";
  const bool isWave = block_.effectKind == "wave";
  const bool isVol = block_.effectKind == "volume";
  const bool isOverdrive = block_.effectKind == "overdrive";
  const bool isImperator = block_.effectKind == "imperator";
  const bool isTimotheos = block_.effectKind == "timotheos";
  const bool isEchoBoost = block_.effectKind == "echoBoost";
  const bool isRetroReverb = block_.effectKind == "retroreverb";
  const bool isRackDelay = block_.effectKind == "rackDelay";
  const bool isRackReverb = block_.effectKind == "rackreverb";
  const bool isStudioCompressor = block_.effectKind == "studioCompressor";
  const bool isStudioReverb = block_.effectKind == "studioreverb";
  const bool isSpringReverb = block_.effectKind == "springReverb";
  const bool isOceanReverb = block_.effectKind == "oceanReverb";
  const bool isFetCompressor = block_.effectKind == "fetCompressor";
  const bool isStress8 = block_.effectKind == "stress8";
  const bool isAmpSpring = block_.effectKind == "ampspring";
  const bool isEpTape = block_.effectKind == "eptape";
  const bool isBbdDelay = block_.effectKind == "bbdDelay";
  const bool isTapeEcho = block_.effectKind == "tapeEcho";
  const bool isStudioChorus = block_.effectKind == "studioChorus";
  const bool isJuneChorus = block_.effectKind == "juneChorus";
  const bool isBbdChorus = block_.effectKind == "bbdChorus";
  const bool isC1Chorus = block_.effectKind == "c1Chorus";
  const bool isUniMod = block_.effectKind == "uniMod";
  const bool isAutoWah = block_.effectKind == "autowah";
  setTitle(isDelay ? "Delay"
           : isStudioDelay ? "Studio Delay"
           : isBbdDelay ? "BBD Delay"
           : isTapeEcho ? "Tape Echo"
           : isStudioChorus ? "Studio Chorus"
           : isJuneChorus ? "June Chorus"
           : isBbdChorus ? "BBD Chorus"
           : isUniMod ? "Uni-Mod"
           : isAutoWah ? "Auto Wah"
           : isOverdrive ? "Overdrive"
           : isImperator ? "Imperator"
           : isTimotheos ? "Timotheos"
           : isEchoBoost ? "Echo Boost"
           : isRetroReverb ? "Retro Reverb"
           : isRackDelay ? "Rack Delay"
           : isRackReverb ? "Rack Reverb"
           : isStudioCompressor ? "Studio Compressor"
           : isStudioReverb ? "Studio Reverb"
           : isSpringReverb ? "Spring Reverb"
           : isOceanReverb ? "Ocean Reverb"
           : isFetCompressor ? "FET Compressor"
           : isStress8 ? "Stress-8"
           : isAmpSpring ? "Vintage Spring"
           : isEpTape ? "EP Tape"
           : isAmpTrem ? "Amp Tremolo"
           : isTrem ? "Tremolo" : (isComp ? "Compressor" : (isReverb ? "Reverb" : (isConv ? "Convolver" : (isWave ? "Wave" : (isVol ? "Volume" : "Chorus"))))));
  setHelpText(help::text(isDelay ? help::Key::effectDelay
                  : isStudioDelay ? help::Key::effectDelay
                  : isBbdDelay ? help::Key::effectBbdDelay
                  : isJuneChorus ? help::Key::effectJuneChorus
                  : isBbdChorus ? help::Key::effectBbdChorus
                  : isC1Chorus ? help::Key::effectC1Chorus
                  : isStudioChorus ? help::Key::effectStudioChorus
                  : isUniMod ? help::Key::effectUniMod
                  : isOverdrive ? help::Key::effectOverdrive
                  : isImperator ? help::Key::effectImperator
                  : isTimotheos ? help::Key::effectTimotheos
                  : isEchoBoost ? help::Key::effectEchoBoost
                  : isRetroReverb ? help::Key::effectRetroReverb
                  : isRackDelay ? help::Key::effectRackDelay
                  : isRackReverb ? help::Key::effectRackReverb
                  : isStudioCompressor ? help::Key::effectStudioCompressor
                  : isStudioReverb ? help::Key::effectStudioReverb
                  : isFetCompressor ? help::Key::effectFetCompressor
                  : isStress8 ? help::Key::effectStress8
                  : isAmpSpring ? help::Key::effectAmpSpring
                  : isEpTape ? help::Key::effectEpTape
                  : (isTrem || isAmpTrem) ? help::Key::effectTremolo
                  : isComp ? help::Key::effectCompressor
                  : isReverb ? help::Key::effectReverb
                  : isConv ? help::Key::effectConvolution
                  : isWave ? help::Key::effectWaveGen
                  : isVol ? help::Key::effectVolume
                           : help::Key::effectChorus));

  syncKnobs();
  applySync();
  resized();  // the base set the size before these children existed
}

void EffectTile::setBlock(const ChainItem& block) {
  block_ = block;
  enabled_ = block.params.enabled;
  power_.setOn(enabled_);
  if (block_.effectKind == "compressor")
    mbcToggle_.setToggleState(block_.compMbc, juce::dontSendNotification);
  if (block_.effectKind == "tapeEcho") {
    // Resync the five head/spring/routing toggle buttons from the block.
    tapeTogH1_.setToggleState(block_.tapeEchoHead1 >= 0.5, juce::dontSendNotification);
    tapeTogH2_.setToggleState(block_.tapeEchoHead2 >= 0.5, juce::dontSendNotification);
    tapeTogH3_.setToggleState(block_.tapeEchoHead3 >= 0.5, juce::dontSendNotification);
    tapeTogRev_.setToggleState(block_.tapeEchoRev >= 0.5, juce::dontSendNotification);
    tapeTogSync_.setToggleState(block_.tapeEchoSync >= 0.5, juce::dontSendNotification);
  }
  if (block_.effectKind == "juneChorus") {
    // Resync the two voice-enable toggle buttons from the block.
    juneTogC1_.setToggleState(block_.juneChorusC1Enable >= 0.5, juce::dontSendNotification);
    juneTogC2_.setToggleState(block_.juneChorusC2Enable >= 0.5, juce::dontSendNotification);
  }
  if (block_.effectKind == "bbdChorus") {
    // Resync the Clean gain-stage toggle from the block.
    bbdTogClean_.setToggleState(block_.bbdChorusClean >= 0.5, juce::dontSendNotification);
  }
  if (block_.effectKind == "stress8") {
    // Resync BOTH header mode axes from the block (the node strip's mode
    // menu can change them under the tile).
    modeCombo_.setSelectedId(
        juce::jlimit(0, Stress8DSP::kNumAudioModes - 1, block_.stress8AudioMode) + 1,
        juce::dontSendNotification);
    dynPopup_.setButtonText(juce::String(stress8::s8DynamicsModeName(
        juce::jlimit(0, Stress8DSP::kNumDynamicsModes - 1, block_.stress8DynamicsMode))));
  }
  if (block_.effectKind == "ampspring") {
    // Resync ALL THREE header controls from the block (the node strip's mode
    // menu can change them under the tile): the TANK combo, the MIX popup
    // and the PREAMP voice button.
    modeCombo_.setSelectedId(
        juce::jlimit(0, AmpSpringDSP::kNumModels - 1, block_.ampSpringModel) + 1,
        juce::dontSendNotification);
    dynPopup_.setButtonText(juce::String(ampspring::asMixModeName(
        juce::jlimit(0, AmpSpringDSP::kNumMixModes - 1, block_.ampSpringMixMode))));
    syncPreAmpBtn();
  }
  if (block_.effectKind == "eptape") {
    // Resync BOTH header mode axes from the block (the node strip's mode
    // menu can change them under the tile): the MODE combo + the PREAMP
    // popup. The ERASE momentary carries no state to resync.
    modeCombo_.setSelectedId(
        juce::jlimit(0, EpTapeDSP::kNumModes - 1, block_.epTapeMode) + 1,
        juce::dontSendNotification);
    dynPopup_.setButtonText(juce::String(eptape::epPreampTypeName(
        juce::jlimit(0, EpTapeDSP::kNumPreampTypes - 1, block_.epTapePreampType))));
  }
  if (block_.effectKind == "echoBoost") {
    // Resync the two cycle strips + the Link toggle from the block.
    toneToggle_.setSelected(echoBoostToneCell(block_.echoBoostMode));
    styleToggle_.setSelected(echoBoostStyleCell(block_.echoBoostOutputLoad));
    linkTog_.setToggleState(block_.echoBoostTrimLink >= 0.5, juce::dontSendNotification);
    updateEchoBoostA11y();
  }
  if (block_.effectKind == "imperator" || block_.effectKind == "timotheos") {
    // Resync the two cycle strips from the block. The Timotheos Clip cell
    // comes through the swap table (stored Hard=0/Open=1/Soft=2 -> display
    // Open/Soft/Hard); everything else is identity.
    if (block_.effectKind == "timotheos") {
      clipToggle_.setSelected(timotheosClipCell(block_.timotheosClip));
      supplyToggle_.setSelected(
          juce::jlimit(0, 2, (int)std::lround(block_.timotheosSupply)));
    } else {
      clipToggle_.setSelected(
          juce::jlimit(0, 2, (int)std::lround(block_.imperatorClipMode)));
      supplyToggle_.setSelected(
          juce::jlimit(0, 2, (int)std::lround(block_.imperatorSupply)));
    }
    updateClipSupplyA11y();
  }
  if (block_.effectKind == "uniMod") {
    // Resync the mode combo/cycler + the Div 2 toggle from the block.
    modeCombo_.setSelectedId(
        juce::jlimit(0, UniMod::kNumModes - 1, block_.uniModMode) + 1,
        juce::dontSendNotification);
    modeCycle_.setButtonText(juce::String("Mode: ") + UniMod::modeName(juce::jlimit(
        0, UniMod::kNumModes - 1, block_.uniModMode)));
    uniDiv2Tog_.setToggleState(block_.uniModSpeedDiv2 >= 1, juce::dontSendNotification);
    uniBigTog_.setToggleState(block_.uniModBig >= 1, juce::dontSendNotification);
  }
  if (block_.effectKind == "oceanReverb") {
    // Resync the mode combo/cycler from the block (the node strip can change
    // the mode under the tile; the uniMod pattern).
    modeCombo_.setSelectedId(
        juce::jlimit(0, OceanReverb::kNumModes - 1, block_.oceanReverbMode) + 1,
        juce::dontSendNotification);
    if (compact_)
      modeCycle_.setButtonText(juce::String("Ocean: ") + OceanReverb::modeName(juce::jlimit(
          0, OceanReverb::kNumModes - 1, block_.oceanReverbMode)));
  }
  if (block_.effectKind == "fetCompressor") {
    // Resync the mode combo/cycler + the preset button from the block (the
    // node strip can change either axis under the tile; the oceanReverb
    // pattern).
    modeCombo_.setSelectedId(
        juce::jlimit(0, FetCompressor::kNumCircuitModes - 1, block_.fetMode) + 1,
        juce::dontSendNotification);
    typeCycle_.setButtonText(juce::String(FetCompressor::presetName(
        juce::jlimit(0, FetCompressor::kNumPresets - 1, block_.fetPreset))));
    if (compact_)
      modeCycle_.setButtonText(juce::String(FetCompressor::circuitModeName(
          juce::jlimit(0, FetCompressor::kNumCircuitModes - 1, block_.fetMode))));
  }
  if (block_.effectKind == "studioreverb") {
    spaceToggle_.setToggleState(std::round(block_.studioReverbSpace) == 2.0,
                                juce::dontSendNotification);
    spaceToggle_.setButtonText(studioReverbSpaceName(block_.studioReverbSpace));
    spaceToggle_.setHelpText(studioReverbSpaceTooltip(block_.studioReverbSpace));
  }
  if (block_.effectKind == "convolution") {
    updateConvIrLabel();  // pick up the loaded-kernel name / button caption
    // A re-hydrated IR (E-2: state carries path+length but never bytes) only
    // re-appears in the preview/strip if we pull it here — otherwise the
    // waveform goes stale until the user loads the file in the UI again.
    if (!compact_) {
      pullConvPreview();
      // Curve-band knobs mirror the stored params; refresh so an external
      // edit (other view / preset / strip) lands in the bands too.
      curveInBand_->knob().setValue(
          (float)knobFromStored(scales::convFade(), block_.convInCurve));
      curveOutBand_->knob().setValue(
          (float)knobFromStored(scales::convFade(), block_.convOutCurve));
    }
  }
  if (block_.effectKind == "cabinet") {
    // Pick up the loaded-IR name / button caption per slot + refresh the two
    // preview strips (a re-hydrated IR only re-appears if we pull it here,
    // same as the conv's E-2 stale-waveform rule).
    updateCabinetIrLabels();
    if (!compact_)
      pullCabinetPreview();
  }
  syncKnobs();
  applySync();
  updateSyncLabel();
  repaint();
}

// Echo Boost header strips: the screen-reader name rides the (invisible) button
// text -- "Tone: Dark", "Style: Vint" -- refreshed whenever the stored value or
// the highlight moves (Clickable::accessibleName falls back to getButtonText()).
void EffectTile::updateEchoBoostA11y() {
  const int toneCell = echoBoostToneCell(block_.echoBoostMode);
  const int styleCell = echoBoostStyleCell(block_.echoBoostOutputLoad);
  toneToggle_.setButtonText(
      juce::String("Tone: ") +
      toneToggle_.labels()[static_cast<size_t>(toneCell)]);
  styleToggle_.setButtonText(
      juce::String("Style: ") +
      styleToggle_.labels()[static_cast<size_t>(styleCell)]);
}

// Imperator + Timotheos header strips: same screen-reader pattern as
// updateEchoBoostA11y -- "Clip: Open", "Supply: 9V" from the stored values
// (the Timotheos Clip cell through the kTimotheosClipCellOfStored swap).
void EffectTile::updateClipSupplyA11y() {
  const bool timo = block_.effectKind == "timotheos";
  const int clipCell =
      timo ? timotheosClipCell(block_.timotheosClip)
           : juce::jlimit(0, 2, (int)std::lround(block_.imperatorClipMode));
  const int supplyCell = timo
                             ? juce::jlimit(0, 2, (int)std::lround(block_.timotheosSupply))
                             : juce::jlimit(0, 2, (int)std::lround(block_.imperatorSupply));
  clipToggle_.setButtonText(
      juce::String("Clip: ") +
      clipToggle_.labels()[static_cast<size_t>(clipCell)]);
  supplyToggle_.setButtonText(
      juce::String("Supply: ") +
      supplyToggle_.labels()[static_cast<size_t>(supplyCell)]);
}

// Amp Spring header button: relabel from the stored voice + the screen-reader
// name ("Preamp: Clean" at the factory default). The stored int is the save
// contract; the button shows the voice's own name (the display order lives in
// the menu, kASPreampDisplayOrder).
void EffectTile::syncPreAmpBtn() {
  const int stored = juce::jlimit(0, AmpSpringDSP::kNumPreampTypes - 1,
                                  block_.ampSpringPreampType);
  const juce::String name(ampspring::asPreampTypeName(stored));
  preAmpBtn_.setButtonText(name);
  preAmpBtn_.setTitle("Preamp: " + name);
}

// The PREAMP menu: one muted-header column, the five voices in display order
// (Clean / Tube / FET / Germ / HiFi) with per-entry helptext -- the SAME
// strings the node strip's Preamp column carries (ampspring::asPreampTypeBlurb,
// the single spelling). Selecting a row stores the voice's int; the display
// order never moves a stored int.
void EffectTile::openPreAmpMenu() {
  if (auto* old = preAmpMenu_.release()) {
    old->close();
    juce::MessageManager::callAsync([old] { delete old; });
  }
  ContextMenu::Column col;
  col.header = "PREAMP";
  for (int cell = 0; cell < AmpSpringDSP::kNumPreampTypes; ++cell) {
    const int stored = ampspring::asPreampTypeStoredFromCell(cell);
    ContextMenu::Item it;
    it.label = juce::String(ampspring::asPreampTypeName(stored));
    it.help = help::Key::ampSpringPreampType;
    it.helpText = juce::String(
        juce::CharPointer_UTF8(ampspring::asPreampTypeBlurb(stored)));
    it.onSelect = [this, stored] {
      this->block_.ampSpringPreampType = stored;
      this->services().chain.setBlockParam(blockId(), "ampSpringPreampType",
                                           (double)stored);
      this->syncPreAmpBtn();
    };
    col.items.push_back(std::move(it));
  }
  preAmpMenu_ = std::make_unique<ContextMenu>(
      std::vector<ContextMenu::Column>{std::move(col)});
  preAmpMenu_->openAtPoint(*this, preAmpBtn_.getBounds().getBottomLeft());
}

void EffectTile::pullConvPreview() {
  if (block_.effectKind != "convolution") return;
  const juce::var v = services().chain.convPreview(blockId());
  auto* obj = v.getDynamicObject();
  const float fi = (float)block_.convFadeIn, fo = (float)block_.convFadeOut;
  const double ei = KernelPlot::fadeExponent(block_.convInCurve);
  const double eo = KernelPlot::fadeExponent(block_.convOutCurve);
  if (obj == nullptr) {
    convPlot_.clearEnvelope();
    convPlot_.setFades(fi, fo, ei, eo);
    return;
  }
  // NOTE: const locals keep the array pointers (into these vars) alive.
  const juce::var lVar = obj->getProperty("envL");
  const juce::var rVar = obj->getProperty("envR");
  std::vector<float> L, R;
  if (auto* a = lVar.getArray())
    for (int i = 0; i < a->size(); ++i)
      L.push_back((float)a->getReference(i));
  if (auto* a = rVar.getArray())
    for (int i = 0; i < a->size(); ++i)
      R.push_back((float)a->getReference(i));
  const double sr = std::max(1.0, (double)obj->getProperty("sampleRate"));
  convPlot_.setEnvelope(L, R, (double)obj->getProperty("length") / sr);
  convPlot_.setFades(fi, fo, ei, eo);
}

void EffectTile::pullCabinetPreview() {
  if (block_.effectKind != "cabinet") return;
  const juce::var v = services().chain.cabinetPreview(blockId());
  auto* obj = v.getDynamicObject();
  if (obj == nullptr) {
    cabPlotA_.clearEnvelope();
    cabPlotB_.clearEnvelope();
    return;
  }
  // One strip per slot; a slot with no IR clears to empty. The loaded IRs
  // have no conv-style fades, so setEnvelope draws the raw envelope (the
  // plot's default fadeIn_/fadeOut_ are 0.0).
  auto feed = [obj](KernelPlot& plot, const juce::String& tag) {
    const juce::Identifier loadedId("loaded" + tag);
    if (!obj->hasProperty(loadedId) || !obj->getProperty(loadedId)) {
      plot.clearEnvelope();
      return;
    }
    const juce::var lVar = obj->getProperty(juce::Identifier("envL" + tag));
    const juce::var rVar = obj->getProperty(juce::Identifier("envR" + tag));
    std::vector<float> L, R;
    if (auto* a = lVar.getArray())
      for (int i = 0; i < a->size(); ++i)
        L.push_back((float)a->getReference(i));
    if (auto* a = rVar.getArray())
      for (int i = 0; i < a->size(); ++i)
        R.push_back((float)a->getReference(i));
    const double sr =
        std::max(1.0, (double)obj->getProperty(juce::Identifier("sampleRate" + tag)));
    plot.setEnvelope(L, R,
                     (double)obj->getProperty(juce::Identifier("length" + tag)) / sr);
  };
  feed(cabPlotA_, "A");
  feed(cabPlotB_, "B");
}

void EffectTile::open() {}  // built-in effects have no detail view

std::vector<ContextMenu::Item> EffectTile::menuItems() {
  std::vector<ContextMenu::Item> items{
      {"Power", Icon::Power, help::Key::blockPower, [this] { togglePower(); }},
      {"Remove", Icon::Trash2, help::Key::removeBlock,
       [this] { this->services().chain.removeBlock(blockId()); }},
  };
  return items;
}

void EffectTile::togglePower() {
  enabled_ = !enabled_;
  power_.setOn(enabled_);
  this->services().chain.setBlockParam(blockId(), "enabled", enabled_);
  repaint();
}

void EffectTile::wireEffectKnobs() {
  Knob* knobs[5] = {&knobA_, &knobB_, &knobC_, &knobD_, &knobE_};
  const std::vector<EffectParams> ps = paramsFor(block_, compact_);
  auto knobAt = [=](int i) -> Knob* {
    // Reverb full tile: index 5 = shared Mod -> knobH_ (row 1, 6-col even
    // layout), index 6 = Dry -> knobF_ (row 2) -- NOT sigKnob_/modKnob_,
    // which carry the per-mode Sig A/B (wired in resized(), not the param list).
    if (block_.effectKind == "reverb" && !compact_ && i == 5)
      return &knobH_;  // Mod (row 1, right end)
    if (block_.effectKind == "reverb" && !compact_ && i == 6)
      return &knobF_;  // LoCut
    // studioCompressor full tile: the default map binds ps[0..8] to
    // A,B,C,D,E,sig,mod,F,G -- the face's 9 effect cells. The ps list's last
    // 6 (SC HP, Lo Freq, Mid Freq, Med EQ, Mid Q, Hi Freq) are deliberately
    // node-strip-only: the 224px tile has no third knob row, so the strip's
    // 2x9 grid is their home (supervisor decision, 2026-11-28).
    return i < 5 ? knobs[i] : (i == 5 ? &sigKnob_ : (i == 6 ? &modKnob_
                    : (i == 7 ? &knobF_ : (i == 8 ? &knobG_ : (i == 9 ? &knobH_ : (i == 10 ? &knobI_ : (i == 11 ? &knobJ_ : (i == 12 ? &knobK_ : &knobL_))))))));
  };
  for (int i = 0; i < numParams_ && i < (int)ps.size(); ++i) {
    Knob* k = knobAt(i);
    k->setScale(ps[i].scale);
    k->setSteps(ps[i].scale->steps);  // detent-click for stepped scales (Ratio/LFO/Div/PUNCH)
    k->setLabel(ps[i].label);
    k->setHelp(ps[i].help);
    k->setValue((float)knobFromStored(*ps[i].scale, ps[i].raw));
    k->onChange = [this, sc = ps[i].scale, param = ps[i].param](float v) {
      const double real = knobToStored(*sc, (double)v);
      this->services().chain.setBlockParam(blockId(), param, real);
      if (param == "delayBpm") {
        this->block_.delayBpm = real;
        this->updateSyncLabel();
      }
      if (param == "delaySubdivision")
        this->block_.delaySubdivision = (int)real;
    };
  }
  // (Wave 4: the syncStudioDelayDuck() grey-out call is GONE -- Duck is a
  // global knob now; StudioDelay.cpp useDuck_ excludes only Trance Gate 19.)
}

void EffectTile::syncKnobs() {

  mix_.setValue((float)block_.params.mix);
  // Every block's In knob is a plain (normalized) drive gain; the compressor's
  // threshold is a Thresh param knob, synced by the generic loop below.
  input_.setValue((float)block_.params.inputGain);
  output_.setValue((float)block_.params.outputGain);
  Knob* slots[14] = {&knobA_, &knobB_, &knobC_, &knobD_, &knobE_,
                    &sigKnob_, &modKnob_, &knobF_, &knobG_, &knobH_, &knobI_,
                    &knobJ_, &knobK_, &knobL_};
  // Slot order mirrors the constructor's knobAt: param i lives in slot i,
  // with i>=5 riding sig/mod/F/G/H/I (the compact conv's Dry/Width land there,
  // not in knobD_/E -- keep the two passes agreeing).
  // Re-wire the face knobs (scale pointer, detents, label, help, onChange)
  // on EVERY resync: the studioCompressor's Thr/Ratio/Atk/Rel scales are
  // mode-aware (scales::scThreshold(mode) & co.), so a mode change must
  // re-point them here or the readout stays in the OLD mode's domain (and
  // the onChange lambda converts writes through the stale scale).
  wireEffectKnobs();
  const std::vector<EffectParams> ps = paramsFor(block_, compact_);
  for (int i = 0; i < numParams_ && i < (int)ps.size() && i < 14; ++i) {
    // 2026-10-17 PLT face v2 (full tile): i=5 Mod->knobH_, i=6 LoCut->knobF_
    // (Space off the face); sig slots Air/Early bound separately via reverbSigParam.
    Knob* k = slots[i];
    if (block_.effectKind == "reverb" && !compact_) {
      if (i == 5) k = &knobH_;      // Mod
      else if (i == 6) k = &knobF_; // LoCut
    }
    k->setValue((float)knobFromStored(*ps[i].scale, ps[i].raw));
  }
  if (block_.effectKind == "compressor") {
    modeCombo_.setSelectedId(juce::jlimit(0, 4, block_.compMode) + 1,
                             juce::dontSendNotification);
    if (compact_)
      modeCycle_.setButtonText(compactModeName(block_.compMode));
    // Vari-Mu: the release dial travels the vari-mu release ladder
    // (0.04 -> 25 s, see Compressor::recalc) -- speak the readout in true
    // seconds and say so in the label. Other modes keep the literal ms scale.
    const bool isVariMu = (block_.compMode == 4);
    knobC_.setScale(isVariMu ? &scales::compReleaseVariMu() : &scales::compRelease());
    knobC_.setLabel(isVariMu ? "Rel VM" : "Rel");
  }
  if (block_.effectKind == "delay")
    syncDelayMode();
  if (block_.effectKind == "overdrive") {
    // No-tone models (OD-1, the heavy distort, the fuzz, T-Boost): grey out the
    // Tone knob (knobB_), the same setEnabled + setAlpha pattern the Delay sync
    // uses for its non-applicable knobs. The engine already runs them as unity.
    // The fuzz is now mode 10; the big-fuzz mode (mode 9) keeps its tone. The
    // Treble Boost (mode 11) Drive knob sets the boost amount (not greyed out).
    const int m = juce::jlimit(0, Overdrive::kNumModes - 1, block_.overdriveMode);
    const bool noTone = (m == 3 || m == 7 || m == 10 || m == 11);
    knobB_.setEnabled(!noTone);
    knobB_.setAlpha(noTone ? 0.35f : 1.0f);
  }
  if (block_.effectKind == "c1Chorus") {
    // Mode-inactive grey-out (spec spc-1797562658291), the overdrive no-tone
    // precedent just above; the 2026-12 eight-mode wave extends the law to
    // the FAMILIES via C1Chorus::isVibratoFamily (the one spelling the engine
    // reads): the Chorus family leaves the Vibrato dials inert; the Vibrato
    // family supersedes Intensity (the vibRate/vibDepth pair drives
    // rate+depth) and mutes the dry, which makes Stereo Spread behaviorally
    // inert (keepWet = 1 - spread*gate, C1Chorus.cpp). Face order: 0 Gain,
    // 1 Intensity, 2 Vib Depth, 3 Vib Rate, 4 Spread. Runs on every resync,
    // so a mode-menu pick from the node strip dims the tile live (GalleryLane
    // re-syncs the tile on every chain revision).
    const int m = juce::jlimit(0, C1Chorus::kNumModes - 1, block_.c1ChorusMode);
    const bool vib = C1Chorus::isVibratoFamily(m);
    Knob* face[5] = {&knobA_, &knobB_, &knobC_, &knobD_, &knobE_};
    const bool dim[5] = {false, vib, !vib, !vib, vib};
    for (int i = 0; i < 5; ++i) {
      face[i]->setEnabled(!dim[i]);
      face[i]->setAlpha(dim[i] ? 0.35f : 1.0f);
    }
  }
  // A resync can relabel knobs (Vari-Mu's "Rel VM", the delay/reverb mode
  // swaps); re-run the adaptive row fit so a longer label cannot crowd a row
  // until the next resize lands.
  fitLabelRows();
}

void EffectTile::enterMode(int m) {
  if (m < 0 || m > 4) return;
  // Selecting a mode lands you on that type's characteristic attack/release
  // AND threshold as a starting point; dial from there. Update the model, push
  // it to the chain, then refresh the knobs to match.
  double atk = 0.0, rel = 0.0;
  if (Compressor::defaultTimingForMode(m, atk, rel)) {
    block_.compAttackMs = atk;
    block_.compReleaseMs = rel;
    services().chain.setBlockParam(blockId(), "compAttackMs", atk);
    services().chain.setBlockParam(blockId(), "compReleaseMs", rel);
  }
  double thr = 0.0;
  if (Compressor::defaultThresholdForMode(m, thr)) {
    block_.compThresholdDb = thr;
    services().chain.setBlockParam(blockId(), "compThresholdDb", thr);
    knobE_.setDefaultValue((float)scales::compThreshold().fromDisplay(thr));  // Thresh is knob E
  }
  services().chain.setBlockParam(blockId(), "compMode", (double)m);
  block_.compMode = m;
  // Land the character control at its NOON (the mode's unedited sound):
  // KNEE -> 6 dB (VCA), CLIP -> 100% (modes 1-4). Then rebind the slot
  // (scale/label/help/default) to the mode's knob.
  double clip = 1.0, knee = 6.0;
  if (Compressor::defaultClipForMode(m, clip)) {
    block_.compClip = clip;
    services().chain.setBlockParam(blockId(), "compClip", clip);
  }
  if (Compressor::defaultKneeForMode(m, knee)) {
    block_.compKnee = knee;
    services().chain.setBlockParam(blockId(), "compKnee", knee);
  }
  syncCompSig(m);
  syncCompTypeButton(m);
  syncKnobs();
}

void EffectTile::syncCompTypeButton(int m) {
  const int t = compTypeOf(block_);
  typeCycle_.setButtonText(compactCompTypeName(m, t));
  typeCycle_.setHelpText(
      help::text(help::Key::compType) + " -- " + compTypeBlurb(m, t) +
      " -- click to choose " + compactModeName(m) + " type");
}

void EffectTile::enterCompType(int type) {
  if (block_.effectKind != "compressor") return;
  const int m = block_.compMode;
  type = juce::jlimit(0, Compressor::numTypes(m) - 1, type);
  if (type == compTypeOf(block_)) return;
  block_.compType = type;  // state keeps the selection verbatim; the engine clamps
  services().chain.setBlockParam(blockId(), "compType", (double)type);
  syncCompTypeButton(m);
}

void EffectTile::enterDelayMode(int m) {
  if (m < 0 || m >= Delay::kNumModes) return;
  // Selecting a mode lands you on that signature control's starting
  // point (scaffold: neutral for all modes; each mode's ticket owns its
  // characteristic defaults), the same convention as enterMode's
  // per-mode A/R/threshold. The mode + sig are pushed to the chain; the
  // other sig fields keep their values (the slot just swaps, state
  // persists).
  const double sig = Delay::defaultSignatureForMode(m);
  const double realSig = (m == 3)    ? block_.delayRateHz
                        : (m == 4)   ? block_.delayMagRateHz
                        : (m == 5)   ? block_.delayMmRateHz
                                    : sig;
  switch (m) {
    case 0: block_.delayPing = sig; break;
    case 1: block_.delayHeads = sig; break;
    case 2: block_.delayChip = sig; break;
    case 3: block_.delayRateHz = Delay::kRateModDefaultHz; break;           // Mod RATE (1.5 Hz)
    case 4: block_.delayMagRateHz = Delay::kRateWobbleDefaultHz; break;     // Magnetic WOBBLE (1.0 Hz)
    case 5: block_.delayMmRateHz = Delay::kRateMmDefaultHz; break;          // MemGuy RATE (0.8 Hz)
  }
  services().chain.setBlockParam(blockId(), delaySigParam(m), realSig);
  // The shared Mod knob persists with the block like Time/Fb -- so entry
  // must NOT clobber the Mod the user set for the other modes (frequently
  // zero). Each mode remembers the Mod value that was live while it last
  // was, and reentry restores it; the 35% landing point still applies on
  // the very first entry to Mod mode, and alt-click always snaps to it.
  if (m != block_.delayMode) {
    const double cur = block_.delayMod;
    modByMode_[block_.delayMode] = cur;
    modByModeHas_[block_.delayMode] = true;
    const double next = modByModeHas_[m] ? modByMode_[m] : (m >= 3 ? sig : cur);
    if (next != cur) {
      block_.delayMod = next;
      services().chain.setBlockParam(blockId(), "delayMod", next);
    }
  }
  // Rate is a plain setting: entry never touches it, so the user's 2 Hz is
  // what comes back when they switch back.
  block_.delayMode = m;
  services().chain.setBlockParam(blockId(), "delayMode", (double)m);
  syncDelayMode();
  // Alt-click reset lands on the mode's starting point, on whichever knob
  // carries it (both dials in Mod mode, the unique sig knob elsewhere);
  // syncDelayMode just swapped sigScale_ to this mode's scale.
  if (m >= 3) {  // rate-law modes: Mod (3) / Magnetic (4) / MemGuy (5)
    modKnob_.setDefaultValue((float)knobFromStored(scales::fraction01(), sig));
    sigKnob_.setDefaultValue((float)knobFromStored(scales::modRateHz(),
                                (m == 4) ? Delay::kRateWobbleDefaultHz
                                 : (m == 5) ? Delay::kRateMmDefaultHz
                                              : Delay::kRateModDefaultHz));
  } else {
    sigKnob_.setDefaultValue((float)knobFromStored(*sigScale_, sig));
  }
}

void EffectTile::syncDelayMode() {
  if (block_.effectKind != "delay") return;
  const int m = juce::jlimit(0, Delay::kNumModes - 1, block_.delayMode);
  modeCombo_.setSelectedId(m + 1, juce::dontSendNotification);
  if (compact_)
    modeCycle_.setButtonText(compactDelayModeName(m));
  // Shared Mod knob (all modes): value from the shared delayMod field.
  modKnob_.setValue((float)knobFromStored(scales::fraction01(), block_.delayMod));
  // Every mode has a UNIQUE sig now (Mod mode's is the RATE -- delayRateHz,
  // real Hz), so the sig knob is always labelled/scaled/value-sync'd; the
  // compact tile simply PARKS it for Mod mode (below), where the shared Mod
  // keeps the slot -- the compact non-Mod tiles are unchanged.
  const double raw = (m == 0) ? block_.delayPing
    : (m == 1) ? block_.delayHeads
    : (m == 2) ? block_.delayChip
    : (m == 3) ? block_.delayRateHz
    : (m == 4) ? block_.delayMagRateHz
    : block_.delayMmRateHz;
  const auto* sc = delaySigScaleForMode(m);  // %/1..4; Mod/Mag/MemGuy: real Hz
  sigScale_ = sc;
  sigKnob_.setScale(sc);
  sigKnob_.setSteps(sc->steps);  // HEADS/RISE detent-click; %/Hz continuous
  sigKnob_.setLabel(delaySigLabel(m));
  sigKnob_.setHelp(delaySigHelp(m));
  sigKnob_.setValue((float)knobFromStored(*sc, raw));
  // Visibility: the full tile shows BOTH Mod-mode dials (Mod depth + Rate).
  // The compact Mod tile keeps its standing rule -- the shared Mod (depth,
  // the mode's master: 0 turns the wobble off) holds the slot and Rate
  // parks behind it; the other compact modes show their unique, as before.
  sigKnob_.setVisible(compact_ ? (m != 3) : true);
  modKnob_.setVisible(!compact_ || (m == 3));
  resized();  // the full-tile sig slot is filled for every mode now
}

void EffectTile::syncCompSig(int m) {
  if (block_.effectKind != "compressor") return;
  const bool vca = (m == 0);
  // The slot right of SC (modKnob_) is this mode's character: the VCA's
  // soft-knee width (dB), or the harmonic colouring depth (%) for modes 1-4.
  // Both sit at NOON = the mode's unedited default sound.
  const auto* sc = vca ? &scales::compKnee() : &scales::compClip();
  const double raw = vca ? block_.compKnee : block_.compClip;
  const char* param = vca ? "compKnee" : "compClip";
  modKnob_.setScale(sc);
  modKnob_.setSteps(sc->steps);
  modKnob_.setLabel(vca ? "KNEE" : "CLIP");
  modKnob_.setHelp(vca ? help::Key::compKnee : help::Key::compClip);
  modKnob_.setDefaultValue((float)knobFromStored(*sc, vca ? 6.0 : 1.0));
  modKnob_.setValue((float)knobFromStored(*sc, raw));
  modKnob_.onChange = [this, sc, param, vca](float v) {
    const double real = knobToStored(*sc, (double)v);
    const double lo = vca ? Compressor::kMinKneeDb : Compressor::kMinClip;
    const double hi = vca ? Compressor::kMaxKneeDb : Compressor::kMaxClip;
    const double clamped = juce::jlimit(lo, hi, real);
    if (param == "compKnee") this->block_.compKnee = clamped;
    else this->block_.compClip = clamped;
    this->services().chain.setBlockParam(blockId(), param, clamped);
  };
  modKnob_.setVisible(true);
}

void EffectTile::enterReverbMode(int m) {
  if (m < 0 || m >= Reverb::kNumModes) return;
  // Selecting a mode lands you on that mode's shared dials + its two
  // signatures as a starting point (the compressor enterMode contract), then
  // dial from there. Push the mode + the five dials + this mode's sigs to the
  // chain; the other modes' sigs keep their values (distinct, untouched
  // fields).
  double decay = 0.0, pre = 0.0, tone = 0.0, size = 0.0, width = 0.0;
  Reverb::defaultDialsForMode(m, decay, pre, tone, size, width);
  block_.reverbDecayMs = decay;  services().chain.setBlockParam(blockId(), "reverbDecayMs", decay);
  block_.reverbPreMs = pre;      services().chain.setBlockParam(blockId(), "reverbPreMs", pre);
  block_.reverbTone = tone;      services().chain.setBlockParam(blockId(), "reverbTone", tone);
  block_.reverbSize = size;      services().chain.setBlockParam(blockId(), "reverbSize", size);
  block_.reverbWidth = width;    services().chain.setBlockParam(blockId(), "reverbWidth", width);

  const double sigA = Reverb::defaultSigForMode(m, 0);  // 0 for Digital (the anchor)
  const double sigB = Reverb::defaultSigForMode(m, 1);
  services().chain.setBlockParam(blockId(), reverbSigParam(m, 0), sigA);
  services().chain.setBlockParam(blockId(), reverbSigParam(m, 1), sigB);
  block_.reverbMode = m;
  services().chain.setBlockParam(blockId(), "reverbMode", (double)m);
  syncReverbMode();

  // Alt-click lands on the mode's starting point: the five shared dials + both
  // signatures. syncReverbMode just set sigKnob_/modKnob_ to the mode's scale.
  knobA_.setDefaultValue((float)knobFromStored(scales::reverbDecay(), decay));
  knobB_.setDefaultValue((float)knobFromStored(scales::reverbPre(), pre));
  knobC_.setDefaultValue((float)knobFromStored(scales::reverbTone(), tone));
  knobD_.setDefaultValue((float)knobFromStored(scales::reverbSize(), size));
  knobE_.setDefaultValue((float)knobFromStored(scales::reverbWidth(), width));
  sigKnob_.setDefaultValue((float)knobFromStored(*reverbSigScaleForMode(m, 0), sigA));
  modKnob_.setDefaultValue((float)knobFromStored(*reverbSigScaleForMode(m, 1), sigB));
}

void EffectTile::syncReverbTypeButton(int m) {
  if (block_.effectKind != "reverb") return;
  m = juce::jlimit(0, Reverb::kNumModes - 1, m);
  const int t = reverbTypeOf(block_, m);
  typeCycle_.setButtonText(compactReverbTypeName(m, t));
  typeCycle_.setHelpText(help::text(help::Key::reverbType) + " -- " +
                         reverbTypeBlurb(m, t) + " -- click to choose " +
                         juce::String(Reverb::modeName(m).data()) + " type");
}

void EffectTile::enterReverbType(int mode, int type) {
  if (block_.effectKind != "reverb") return;
  const int m = juce::jlimit(0, Reverb::kNumModes - 1, mode);
  const int n = Reverb::numTypes(m);
  type = ((type % n) + n) % n;  // wrap within the mode's type set

  // A type is a SUB-MODEL, not a preset: the dials stay as the user left
  // them unless the type defines its own characteristic starting points
  // (defaultDialsForType -> true; none do in the scaffold).
  double decay = 0.0, pre = 0.0, tone = 0.0, size = 0.0, width = 0.0;
  if (Reverb::defaultDialsForType(m, type, decay, pre, tone, size, width)) {
    block_.reverbDecayMs = decay;  services().chain.setBlockParam(blockId(), "reverbDecayMs", decay);
    block_.reverbPreMs = pre;      services().chain.setBlockParam(blockId(), "reverbPreMs", pre);
    block_.reverbTone = tone;      services().chain.setBlockParam(blockId(), "reverbTone", tone);
    block_.reverbSize = size;      services().chain.setBlockParam(blockId(), "reverbSize", size);
    block_.reverbWidth = width;    services().chain.setBlockParam(blockId(), "reverbWidth", width);
    knobA_.setDefaultValue((float)knobFromStored(scales::reverbDecay(), decay));
    knobB_.setDefaultValue((float)knobFromStored(scales::reverbPre(), pre));
    knobC_.setDefaultValue((float)knobFromStored(scales::reverbTone(), tone));
    knobD_.setDefaultValue((float)knobFromStored(scales::reverbSize(), size));
    knobE_.setDefaultValue((float)knobFromStored(scales::reverbWidth(), width));

    // Land the CHARACTER's sig pair: 50 % for the mapped character's
    // non-DIG pair; the DIG-own Density/Mod pair is always cleared (so the
    // engine only routes through the selected character's law branch).
    const int lawChar = Reverb::typeLawMode(m, type);
    for (int chm = 0; chm < Reverb::kNumModes; ++chm) {
      // DIG-own (chm==5): always 0 (Mod off / Density off), regardless.
      if (chm == 5) {
        services().chain.setBlockParam(blockId(), reverbSigParam(5, 0), 0.0);
        services().chain.setBlockParam(blockId(), reverbSigParam(5, 1), 0.0);
        continue;
      }
      // Non-DIG characters: 50 % if this is the active character, else 0.
      const double v = (chm == lawChar) ? 0.5 : 0.0;
      services().chain.setBlockParam(blockId(), reverbSigParam(chm, 0), v);
      services().chain.setBlockParam(blockId(), reverbSigParam(chm, 1), v);
    }
    if (lawChar < 5) {  // non-DIG character: set the knob default values for alt-click
      const auto* sca = reverbSigScaleForMode(lawChar, 0);
      const auto* sb  = reverbSigScaleForMode(lawChar, 1);
      sigKnob_.setDefaultValue((float)knobFromStored(*sca, 0.5));
      modKnob_.setDefaultValue((float)knobFromStored(*sb, 0.5));
    }
  }

  // Remember the choice PER MODE (its own field, the sig-family pattern).
  switch (m) {
    case 0: block_.reverbType0 = type; break;
    case 1: block_.reverbType1 = type; break;
    case 2: block_.reverbType2 = type; break;
    case 3: block_.reverbType3 = type; break;
    case 4: block_.reverbType4 = type; break;
    default: block_.reverbType5 = type; break;
  }
  services().chain.setBlockParam(blockId(), ("reverbType" + juce::String(m)), (double)type);
  // Re-sync the sig knobs to the ACTIVE CHARACTER (mode 5's type arms a
  // different character's pair; other modes have the same label/scale).
  const int lawChar = Reverb::typeLawMode(m, type);
  const char* lblA = reverbSigLabel(lawChar, 0);
  const char* lblB = reverbSigLabel(lawChar, 1);
  const auto* sca = reverbSigScaleForMode(lawChar, 0);
  const auto* sb  = reverbSigScaleForMode(lawChar, 1);
  sigKnob_.setScale(sca);  sigKnob_.setLabel(lblA); sigKnob_.setHelp(reverbSigHelp(lawChar, 0));
  sigKnob_.setValue((float)knobFromStored(*sca, reverbSigRaw(block_, lawChar, 0)));
  modKnob_.setScale(sb);   modKnob_.setLabel(lblB); modKnob_.setHelp(reverbSigHelp(lawChar, 1));
  modKnob_.setValue((float)knobFromStored(*sb, reverbSigRaw(block_, lawChar, 1)));
  syncReverbTypeButton(m);
}

void EffectTile::syncReverbMode() {
  if (block_.effectKind != "reverb") return;
  const int m = juce::jlimit(0, Reverb::kNumModes - 1, block_.reverbMode);
  modeCombo_.setSelectedId(m + 1, juce::dontSendNotification);
  if (compact_)
    modeCycle_.setButtonText(compactReverbModeName(m));
  syncReverbTypeButton(m);  // the type face remembers its own per-mode choice (both views)

  // Sig A (sigKnob_, slot 0) + Sig B (modKnob_, slot 1) -- scale/label/steps/
  // value follow the ACTIVE CHARACTER (for mode 5 the type's law mode; all
  // other modes are their own character).
  const int lawChar = Reverb::typeLawMode(m, reverbTypeOf(block_, m));
  const char* lblA = reverbSigLabel(lawChar, 0);
  const auto* sca = reverbSigScaleForMode(lawChar, 0);
  sigKnob_.setScale(sca);
  sigKnob_.setSteps(sca->steps);
  sigKnob_.setLabel(lblA);
  sigKnob_.setHelp(reverbSigHelp(lawChar, 0));
  sigKnob_.setValue((float)knobFromStored(*sca, reverbSigRaw(block_, lawChar, 0)));
  const char* lblB = reverbSigLabel(lawChar, 1);
  const auto* sb = reverbSigScaleForMode(lawChar, 1);
  modKnob_.setScale(sb);
  modKnob_.setSteps(sb->steps);
  modKnob_.setLabel(lblB);
  modKnob_.setHelp(reverbSigHelp(lawChar, 1));
  modKnob_.setValue((float)knobFromStored(*sb, reverbSigRaw(block_, lawChar, 1)));

  syncKnobs();  // refresh the shared dials (Decay/Pre/Tone/Size/Width, + Dry on the full tile)

  // Per-mode contextual label: Spring's Size reads as the spring's "Length".
  knobD_.setLabel(lawChar == 1 ? "Length" : "Size");

  // Visibility: Sig A is always shown (the full-tile row-1 slot / the compact
  // right-of-Decay slot); Sig B + Pre are full-tile only.
  sigKnob_.setVisible(true);
  modKnob_.setVisible(!compact_);
  knobB_.setVisible(!compact_);  // Pre: full row 1, hidden compact
  resized();
}

void EffectTile::enterConvIrFile() {
  if (block_.effectKind != "convolution")
    return;
  // Re-entry guard: one picker at a time (a request while a dialog is up is
  // resolved as cancelled), exactly like LocalFiles. launchAsync is the only
  // launch in this JUCE build (no showOkDialog), so the chooser is a member
  // outliving the callback and a WeakReference guards it against us vanishing.
  if (convIrChooser_ != nullptr)
    return;
  // Mono / stereo / quad wav (the quad law folds the rear pair on load);
  // aiff too - both decode through the house basic-formats reader.
  convIrChooser_ = std::make_unique<juce::FileChooser>("Load IR", juce::File{},
                                                       juce::String("*.wav;*.wave;*.aiff;*.aif"));
  const auto target = blockId();
  juce::WeakReference<EffectTile> self(this);
  convIrChooser_->launchAsync(juce::FileBrowserComponent::openMode |
                                  juce::FileBrowserComponent::canSelectFiles,
                              [self, target](const juce::FileChooser& chooser) {
                                if (self == nullptr)
                                  return;
                                // Release the chooser once its callback unwinds (it is the caller).
                                juce::MessageManager::callAsync([self] {
                                  if (self != nullptr)
                                    self->convIrChooser_.reset();
                                });
                                const auto results = chooser.getResults();
                                if (results.isEmpty())
                                  return;
                                const juce::var res =
                                    self->services().chain.loadConvIr(target, results.getReference(0));
                                const juce::String error = res["error"].toString();
                                if (error.isNotEmpty()) {
                                  self->services().toast.show(error);
                                  return;
                                }
                                const juce::String name = res["irName"].toString();
                                self->services().toast.show(
                                    name.isEmpty() ? juce::String("IR loaded") : name + juce::String(" loaded"));
                                // A load resyncs the chain (it bumps the revision); pull the
                                // readout forward so the tile shows the kernel at once.
                                self->updateConvIrLabel();
                              });
}

void EffectTile::updateConvIrLabel() {
  if (block_.effectKind != "convolution")
    return;
  const bool hasName = block_.convIrName.isNotEmpty();
  const juce::String secondsText = (block_.convSeconds > 0.0005)
      ? juce::String(block_.convSeconds, 2) + juce::String(" s")
      : juce::String();
  // The IR's type (mono/stereo) appears next to the length readout so the
  // Width knob's meaning is unambiguous (mono IR: width SPREADS the output
  // via a Haas pair; stereo IR: width FOLDS the M/S spread).
  const juce::String irTypeText =
      (block_.convIrChannels == 1)
          ? juce::String(" Mono")
      : (block_.convIrChannels == 2)
          ? juce::String(" Stereo")
          : juce::String();
  if (block_.convIrLoaded && hasName) {
    // E-2 + length readout. Full tile: the length gets its OWN line under the
    // filename (the file's label is not the truth — a "5.0 s" NEVO plate
    // renders ~10 s, so the engine's real seconds carry it). Compact tile:
    // no height for a second line — append "· N.NN s mono" to the name line.
    const juce::String metaText = secondsText + irTypeText;
    if (compact_ && metaText.isNotEmpty())
      convIrLabel_.setText(block_.convIrName +
                               juce::String(juce::CharPointer_UTF8 (" \u00B7 ")) + metaText,
                           juce::dontSendNotification);
    else
      convIrLabel_.setText(block_.convIrName, juce::dontSendNotification);
    const juce::String secondsLine = secondsText + irTypeText;
    convIrSeconds_.setText(secondsLine, juce::dontSendNotification);
    convIrSeconds_.setVisible(!compact_ && metaText.isNotEmpty());
    convIrButton_.setButtonText("Change IR");
  } else if (hasName) {
    // E-2: identity persisted but engine not hydrated (file missing on this
    // machine) — the Load-IR button re-hydrates. No length (engine empty).
    // NOTE: the em-dash goes in via CharPointer_UTF8 — in this JUCE fork
    // String(const char*) decodes byte-per-char (ASCII/Latin-1), so a plain
    // \u2014 literal renders as "â□□" (the E-1 mojibake users saw).
    convIrLabel_.setText(juce::String(juce::CharPointer_UTF8 ("IR FILE MISSING \u2014 ")) + block_.convIrName,
                         juce::dontSendNotification);
    convIrSeconds_.setVisible(false);
    convIrButton_.setButtonText("Load IR");
  } else {
    convIrLabel_.setText("No IR loaded", juce::dontSendNotification);
    convIrSeconds_.setVisible(false);
    convIrButton_.setButtonText("Load IR");
  }
  convIrButton_.setHelpText(help::text(help::Key::convIrLoad));
}

void EffectTile::enterCabinetIrFile(int slot) {
  if (block_.effectKind != "cabinet")
    return;
  const bool isA = (slot == 0);
  // Re-entry guard per slot (a request while that dialog is up is resolved as
  // cancelled), exactly like the conv IR picker. The chooser is a member
  // outliving the async callback; a WeakReference guards against us vanishing.
  auto& chooser = isA ? cabIrChooserA_ : cabIrChooserB_;
  if (chooser != nullptr)
    return;
  // Mono / stereo / quad wav (the quad law folds the rear pair on load);
  // aiff too - both decode through the house basic-formats reader.
  chooser = std::make_unique<juce::FileChooser>("Load IR",
                                                juce::File{},
                                                juce::String("*.wav;*.wave;*.aiff;*.aif"));
  const auto target = blockId();
  juce::WeakReference<EffectTile> self(this);
  chooser->launchAsync(juce::FileBrowserComponent::openMode |
                           juce::FileBrowserComponent::canSelectFiles,
                       [self, target, slot](const juce::FileChooser& c) {
                         if (self == nullptr)
                           return;
                         juce::MessageManager::callAsync([self, slot] {
                           if (self != nullptr)
                             (slot == 0 ? self->cabIrChooserA_ : self->cabIrChooserB_)
                                 .reset();
                         });
                         const auto results = c.getResults();
                         if (results.isEmpty())
                           return;
                         const juce::var res = self->services().chain.loadCabinetIr(
                             target, slot, results.getReference(0));
                         const juce::String error = res["error"].toString();
                         if (error.isNotEmpty()) {
                           self->services().toast.show(error);
                           return;
                         }
                         const juce::String name = res["irName"].toString();
                         self->services().toast.show(name.isEmpty()
                                                         ? juce::String("IR loaded")
                                                         : name + juce::String(" loaded"));
                         self->updateCabinetIrLabels();
                       });
}

void EffectTile::enterCabinetExport() {
  if (block_.effectKind != "cabinet")
    return;
  // Re-entry guard (a request while the save dialog is up is cancelled),
  // exactly like the conv Export picker. The chooser is a member outliving the
  // async callback; a WeakReference guards against us vanishing.
  if (cabExportChooser_ != nullptr)
    return;
  cabExportChooser_ = std::make_unique<juce::FileChooser>("Export IR",
                                                          juce::File{},
                                                          juce::String("*.wav"));
  const auto target = blockId();
  juce::WeakReference<EffectTile> self(this);
  cabExportChooser_->launchAsync(
      juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
      [self, target](const juce::FileChooser& c) {
        if (self == nullptr)
          return;
        juce::MessageManager::callAsync([self] {
          if (self != nullptr)
            self->cabExportChooser_.reset();
        });
        const auto results = c.getResults();
        if (results.isEmpty())
          return;
        const juce::var res = self->services().chain.exportCabinetIr(
            target, results.getReference(0), 24, 0.0);
        const juce::String error = res["error"].toString();
        if (error.isNotEmpty()) {
          self->services().toast.show(error);
          return;
        }
        const juce::String path = res["path"].toString();
        self->services().toast.show(path.isEmpty()
                                        ? juce::String("IR exported")
                                        : juce::String("IR exported"));
      });
}

void EffectTile::updateCabinetIrLabels() {
  if (block_.effectKind != "cabinet")
    return;
  for (int slot = 0; slot < 2; ++slot) {
    auto& btn = (slot == 0) ? cabIrButtonA_ : cabIrButtonB_;
    auto& lbl = (slot == 0) ? cabIrLabelA_ : cabIrLabelB_;
    const juce::String name = (slot == 0) ? block_.cabIrNameA : block_.cabIrNameB;
    const bool loaded = (slot == 0) ? block_.cabIrLoadedA : block_.cabIrLoadedB;
    const double secs = (slot == 0) ? block_.cabSecondsA : block_.cabSecondsB;
    const juce::String secondsText = (secs > 0.0005)
        ? juce::String(secs, 2) + juce::String(" s")
        : juce::String();
    if (loaded && name.isNotEmpty()) {
      const juce::String meta =
          (compact_ && secondsText.isNotEmpty())
              ? juce::String(juce::CharPointer_UTF8 (" \u00B7 ")) + secondsText
              : juce::String();
      lbl.setText(name + meta, juce::dontSendNotification);
      btn.setButtonText("Change IR");
    } else if (name.isNotEmpty()) {
      // Identity persisted but engine not hydrated (file missing on this
      // machine) - the Load-IR button re-hydrates.
      lbl.setText(juce::String(juce::CharPointer_UTF8 ("IR FILE MISSING \u2014 ")) + name,
                  juce::dontSendNotification);
      btn.setButtonText("Load IR");
    } else {
      lbl.setText("No IR loaded", juce::dontSendNotification);
      btn.setButtonText("Load IR");
    }
    btn.setHelpText(help::text(help::Key::convIrLoad));
  }
}

void EffectTile::openConvCurveBand(Knob* anchor) {
  if (block_.effectKind != "convolution" || compact_ || anchor == nullptr)
    return;
  auto* host = findParentComponentOfClass<OverlayHost>();
  if (host == nullptr)
    return;
  ConvCurveBand* band = (anchor == &knobF_) ? curveInBand_.get()
                                            : curveOutBand_.get();
  if (band == nullptr)
    return;
  // Close the other band (only one at a time) and resync this one's knob.
  closeConvCurveBands();
  const double stored = (anchor == &knobF_) ? block_.convInCurve
                                            : block_.convOutCurve;
  band->knob().setValue((float)knobFromStored(scales::convFade(), stored));
  knobF_.setArmed(anchor == &knobF_);
  knobG_.setArmed(anchor == &knobG_);
  band->open(*anchor, Popover::Align::left, 6, 0, Popover::Placement::above);
}

void EffectTile::closeConvCurveBands() {
  if (curveInBand_ != nullptr && curveInBand_->isOpen())
    curveInBand_->dismiss();
  if (curveOutBand_ != nullptr && curveOutBand_->isOpen())
    curveOutBand_->dismiss();
}

void EffectTile::secondaryPressImpl(const juce::MouseEvent& e) {
  if (block_.effectKind != "convolution" || compact_)
    return;
  if (e.eventComponent == &knobF_)
    openConvCurveBand(&knobF_);
  else if (e.eventComponent == &knobG_)
    openConvCurveBand(&knobG_);
}

void EffectTile::secondaryPress(const juce::MouseEvent& e) {
  secondaryPressImpl(e);
}

void EffectTile::mouseDown(const juce::MouseEvent& e) {
  // Conv full tile: a secondary press on F In / F Out opens the curve band
  // (the knob forwarded it up here via SecondaryPressTarget). Any other
  // secondary press falls through to the tile's action menu.
  if (isSecondaryPress(e) && block_.effectKind == "convolution" && !compact_
      && (e.eventComponent == &knobF_ || e.eventComponent == &knobG_)) {
    secondaryPressImpl(e);
    return;
  }
  GalleryTile::mouseDown(e);
}

void EffectTile::enterConvExport() {
  if (block_.effectKind != "convolution")
    return;
  if (convExporting_)
    return;
  if (!block_.convIrLoaded) {
    services().toast.show("No IR loaded in this block");
    return;
  }
  if (convExportChooser_ != nullptr)
    return;
  // Default name: <irBase>_t3k_<rate>k<bit>  -- the user edits it in the
  // save dialog (launchAsync saveMode: the field is typed, not fixed).
  const juce::String base =
      block_.convIrName.isNotEmpty()
          ? juce::File(block_.convIrName).getFileNameWithoutExtension()
          : juce::String("conv_ir");
  const juce::String defName =
      base + "_exported" + juce::File::getSeparatorString() + "untitled.wav";
  convExporting_ = true;
  convExportChooser_ =
      std::make_unique<juce::FileChooser>("Export IR", juce::File{}, "*.wav");
  const auto target = blockId();
  juce::WeakReference<EffectTile> self(this);
  convExportChooser_->launchAsync(
      juce::FileBrowserComponent::saveMode |
          juce::FileBrowserComponent::canSelectFiles,
      [self, target, defName](const juce::FileChooser& chooser) {
        if (self == nullptr)
          return;
        juce::MessageManager::callAsync([self] {
          if (self != nullptr) {
            self->convExportChooser_.reset();
            self->convExporting_ = false;
          }
        });
        const juce::File dest0 = chooser.getResult();
        if (dest0 == juce::File())  // cancelled
          return;
        // Match the source IR's bit depth + sample rate (the backend reads the
        // captured depth + the IR's own rate); the chosen path's extension
        // decides the format (WAV is the only writer we ship for this).
        const juce::var res =
            self->services().chain.exportConvIr(target, dest0, 0, 0.0);
        const juce::String error = res["error"].toString();
        if (error.isNotEmpty()) {
          self->services().toast.show("Export failed: " + error);
          return;
        }
        self->services().toast.show("IR exported");
      });
}

void EffectTile::applySync() {
  if (block_.effectKind != "delay")
    return;
  const bool synced = delaySynced_;
  // Time knob active when NOT synced; BPM + Div active when synced.
  knobA_.setEnabled(!synced);
  knobA_.setAlpha(synced ? 0.35f : 1.0f);
  knobB_.setEnabled(synced);
  knobB_.setAlpha(synced ? 1.0f : 0.35f);
  knobC_.setEnabled(synced);
  knobC_.setAlpha(synced ? 1.0f : 0.35f);
}

void EffectTile::updateSyncLabel() {
  if (block_.effectKind != "delay")
    return;
  syncToggle_.setButtonText(compact_ ? "SNC" : "Sync");
}

// The adaptive row fit (see fitRowLabels above): group the tile's VISIBLE
// knob children into rows by their bounds Y and fit each row's label type.
// Called at the end of resized() and after a resync relabels, so a label
// swap that crowds a row re-fits on the next layout.
void EffectTile::fitLabelRows() {
  // Only after the first resized(): before that the knobs still carry their
  // ctor-default 36px bounds at (0,0) (a construction-time syncKnobs can call
  // in here) -- grouping those would "fit" a phantom row.
  if (!laidOut_) return;
  std::vector<Knob*> knobs;
  for (int i = 0; i < getNumChildComponents(); ++i)
    if (auto* k = dynamic_cast<Knob*>(getChildComponent(i)))
      if (k->isVisible() && k->getWidth() > 0 && !k->knobLabel().isEmpty()
          // Skip knobs resized() never placed: they keep their ctor origin
          // (0,0). Defensive now -- the wave tile's Mode/Rate/Len (which
          // paramsFor lists but the wave face does not lay out) are gated out
          // by numParams_=2, so no kind should reach here unplaced. Every real
          // face knob sits at x>=4, y>=row1Y (>=30), so (0,0) means
          // "constructed, not placed" -- fitting it would churn a row that was
          // never on the face.
          && (k->getX() != 0 || k->getY() != 0))
        knobs.push_back(k);
  std::sort(knobs.begin(), knobs.end(), [](const Knob* a, const Knob* b) {
    return a->getY() != b->getY() ? a->getY() < b->getY() : a->getX() < b->getX();
  });
  for (size_t i = 0; i < knobs.size();) {
    std::vector<Knob*> row;
    size_t j = i;
    while (j < knobs.size() && knobs[j]->getY() == knobs[i]->getY())
      row.push_back(knobs[j++]);
    fitRowLabels(row);
    i = j;
  }
}

void EffectTile::resized() {
  // Real column bounds exist for the face knobs from this point on: the
  // first resized() sets laidOut_ before any of the setBounds below land, so
  // a fitLabelRows() inside resized() (and any syncKnobs re-entry) measures
  // laid-out columns, not the ctor-default (0,0) 36px placeholders.
  laidOut_ = true;
  const int W = getWidth();
  const int chrome = theme::kIconBoxSize;
  power_.setBounds(4, 4, chrome, chrome);
  remove_.setBounds(W - 4 - chrome, 4, chrome, chrome);

  const bool delay = block_.effectKind == "delay";
  const bool compressor = block_.effectKind == "compressor";
  const bool retroReverb = block_.effectKind == "retroreverb";
  const bool retroReverbFull = retroReverb && !compact_;
  const bool studioCompressor = block_.effectKind == "studioCompressor";
  const bool studioCompressorFull = studioCompressor && !compact_;
  const bool stress8 = (block_.effectKind == "stress8");
  const bool stress8Full = stress8 && !compact_;
  const bool ampSpring = (block_.effectKind == "ampspring");
  const bool ampSpringFull = ampSpring && !compact_;
  const bool epTapeFull = (block_.effectKind == "eptape") && !compact_;
  const bool studioReverb = block_.effectKind == "studioreverb";
  const bool studioReverbFull = studioReverb && !compact_;
  const bool juneChorusFull = (block_.effectKind == "juneChorus") && !compact_;
  const bool bbdChorusFull = (block_.effectKind == "bbdChorus") && !compact_;
  if (delay)
    syncToggle_.setBounds(28, 4, compact_ ? 30 : 36, 20);
  if (block_.effectKind == "reverb" && !compact_) {
    // The type cycler sits RIGHT OF THE mode selector (the user's call):
    // both share the y=44 band, combo slides left to make room.
    modeCombo_.setBounds(W - 14 - 44 - 8 - 120, 44, 120, 26);
    typeCycle_.setBounds(W - 14 - 44, 44, 44, 26);
  } else if (compressor && !compact_) {
    // The type cycler sits RIGHT OF THE mode selector (the user's call, same
    // as reverb): both share the y=44 band, combo slides left to make room.
    modeCombo_.setBounds(W - 14 - 44 - 8 - 120, 44, 120, 26);
    typeCycle_.setBounds(W - 14 - 44, 44, 44, 26);
  } else if (retroReverb && !compact_) {
    // Single-column program selector (6 programs, like the other effects).
    modeCombo_.setBounds(W - 14 - 120, 44, 120, 26);
  } else if (studioCompressor && !compact_) {
    // Single-column character selector (8 characters, like the other effects).
    modeCombo_.setBounds(W - 14 - 120, 44, 120, 26);
    // The GR meter takes the band's free left side (up to the combo's gap).
    if (grMeter_ != nullptr)
      grMeter_->setBounds(4, 44, W - 14 - 120 - 10 - 4, 26);
  } else if (block_.effectKind == "fetCompressor" && !compact_) {
    // Three-axis face: the circuit-mode combo takes the y=44 band's right slot
    // (the studioCompressor split) and the GR meter shrinks to its left; the
    // preset button rides the y=4 header band right of the icon (the tile's
    // free band -- the title shifts past it, see the titleX0 fet branch).
    modeCombo_.setBounds(W - 14 - 120, 44, 120, 26);
    if (grMeter_ != nullptr)
      grMeter_->setBounds(4, 44, W - 14 - 120 - 10 - 4, 26);
    typeCycle_.setBounds(66, 4, 44, 20);
  } else if (stress8Full) {
    // The two header mode axes: the COLOR combo (6 names) on the right, the
    // DYNAMICS popup (5 names) to its left (the studioReverb spaceToggle_
    // precedent); the GR meter takes the band's free left side.
    modeCombo_.setBounds(W - 14 - 96, 44, 96, 26);
    dynPopup_.setBounds(W - 14 - 96 - 6 - 60, 44, 60, 26);
    if (grMeter_ != nullptr)
      grMeter_->setBounds(4, 44, W - 14 - 96 - 6 - 60 - 10 - 4, 26);
  } else if (ampSpringFull) {
    // The three header controls, left to right: the PREAMP voice button at
    // x=3 (the y=44 band convention; 52 px -- the longest display names are
    // "Clean"/"Germ" at the house button metrics), then the MIX popup (3
    // names; the longest is "Verb") and the TANK combo (6 tank names)
    // right-anchored as before (the stress8 two-axis precedent). 3 + 52 + 4
    // + 59 + 4 + 88 = 210 = W - 14. NO GR meter: a spring reverb has no
    // gain reduction to show.
    preAmpBtn_.setBounds(3, 44, 52, 26);
    modeCombo_.setBounds(W - 14 - 88, 44, 88, 26);
    dynPopup_.setBounds(W - 14 - 88 - 4 - 59, 44, 59, 26);
  } else if (epTapeFull) {
    // The ERASE momentary at x=3, the PREAMP popup to its right (52 px --
    // the longest name is "Late"/"Early" at the house button metrics), the
    // MODE combo right-anchored (96 px -- "SoundOnSound" is the longest of
    // the three; the stress8 two-axis precedent). 3 + 44 + 4 + 52 = 103 <=
    // W - 14 - 96 = 114: no overlap at the 224-px tile.
    epEraseBtn_.setBounds(3, 44, 44, 26);
    dynPopup_.setBounds(W - 14 - 96 - 4 - 52, 44, 52, 26);
    modeCombo_.setBounds(W - 14 - 96, 44, 96, 26);
  } else if (studioReverb && !compact_) {
    // Single-column voice selector (25 voices, like the other effects) + the
    // Normal/Ambient space-size toggle sitting to its LEFT (beside the mode
    // selector, the user's call).
    modeCombo_.setBounds(W - 14 - 120, 44, 120, 26);
    spaceToggle_.setBounds(W - 14 - 120 - 8 - 78, 44, 78, 26);
  } else if (delay && !compact_)
    modeCombo_.setBounds(W - 14 - 120, 44, 120, 26);
  else if ((block_.effectKind == "studioChorus") && !compact_)
    modeCombo_.setBounds(W - 14 - 120, 44, 120, 26);
  else if ((block_.effectKind == "studioDelay") && !compact_)
    modeCombo_.setBounds(W - 14 - 120, 44, 120, 26);  // 20-char selector, the studioChorus y=44 band (the face's grid borrows its 7-col law; row 1 starts at y=92)
  else if ((block_.effectKind == "uniMod") && !compact_)
    modeCombo_.setBounds(W - 14 - 120, 44, 120, 26);
  else if ((block_.effectKind == "oceanReverb") && !compact_)
    modeCombo_.setBounds(W - 14 - 120, 44, 120, 26);  // 4-mode selector, the studioDelay y=44 band (the ocean face's row 1 starts at y=92)
  if (block_.effectKind == "tapeEcho") {
    // Five H1/H2/H3/REV/Sync toggles where the mode selector was: the y=44
    // band on the full tile, the header icon slot on the compact tile. One
    // row of 5 in both: 224 px -> 26-px pitch / 25-px cells (5*26=130 fits
    // from x=3); 160 px -> 16-px cells from x=28 (5*16=80 fits; 2-char
    // compact labels, the tile's established abbreviated-toggle pattern).
    juce::TextButton* togs[5] = {&tapeTogH1_, &tapeTogH2_, &tapeTogH3_,
                                 &tapeTogRev_, &tapeTogSync_};
    for (int i = 0; i < 5; ++i) {
      if (compact_)
        togs[i]->setBounds(28 + i * 16, 4, 16, 20);
      else
        togs[i]->setBounds(3 + i * 26, 44, 25, 26);
    }
  }
  if (block_.effectKind == "juneChorus") {
    // Two M1/M2 voice-enable toggles where the mode selector was: the same
    // slots as the tape-echo row (full: y=44 25-px cells from x=3; compact:
    // 16-px header cells from x=28).
    juce::TextButton* togs[2] = {&juneTogC1_, &juneTogC2_};
    for (int i = 0; i < 2; ++i) {
      if (compact_)
        togs[i]->setBounds(28 + i * 16, 4, 16, 20);
      else
        togs[i]->setBounds(3 + i * 26, 44, 25, 26);
    }
  }
  if (block_.effectKind == "bbdChorus") {
    // The Clean gain-stage toggle where the mode selector was: the same slot
    // pattern as the June M1 (full: y=44 25-px cell from x=3; compact: 16-px
    // header cell from x=28).
    if (compact_)
      bbdTogClean_.setBounds(28, 4, 16, 20);
    else
      bbdTogClean_.setBounds(3, 44, 25, 26);
  }
  if (block_.effectKind == "echoBoost" && !compact_) {
    // The Tone | Style cycle strips where the mode selector was (the
    // tapeEcho/juneChorus y=44 band), left to right: the strips are
    // uniform-cell width (preferredWidth at 10-px mono / 1-px pad: 3 x 26 px
    // each -- the widest label sets every cell), 4 px apart. Left-aligned at
    // x=3 per the band's existing convention: the 2 strips end at 163 px,
    // inside the 218-px band. With kEchoBoostShowLink false (hidden for now)
    // the 46-px Link toggle gets no bounds; when the flag returns, it resumes
    // at tx after the Style strip (213 px total, still inside the band). The
    // compact tile hides both strips (the ctor's setVisible(!compact_)) and
    // keeps the 3-knob face.
    int tx = 3;
    toneToggle_.setBounds(tx, 44, toneToggle_.preferredWidth(), 26);
    tx += toneToggle_.preferredWidth() + 4;
    styleToggle_.setBounds(tx, 44, styleToggle_.preferredWidth(), 26);
    tx += styleToggle_.preferredWidth() + 4;
    if (kEchoBoostShowLink)
      linkTog_.setBounds(tx, 44, 46, 26);
  }
  if ((block_.effectKind == "imperator" || block_.effectKind == "timotheos") && !compact_) {
    // The Clip | Supply cycle strips where the mode selector was (the
    // echoBoost y=44 band), left to right at x=3: uniform-cell width
    // (preferredWidth at 10-px mono / 1-px pad). The Clip cells carry the
    // widest labels (Open/Soft/Hard -> 3 x 26 px = 78); the Supply cells
    // carry 9V/12V/18V -> 3 x 20 px = 60 (12V/18V set the cell). 3 + 78 + 4
    // + 60 = 145 px, inside the 218-px band. The compact tile hides both
    // strips (the ctor's setVisible(!compact_)); the node-view strip carries
    // the selects there.
    int tx = 3;
    clipToggle_.setBounds(tx, 44, clipToggle_.preferredWidth(), 26);
    tx += clipToggle_.preferredWidth() + 4;
    supplyToggle_.setBounds(tx, 44, supplyToggle_.preferredWidth(), 26);
  }
  if (block_.effectKind == "uniMod") {
    // The Div 2 toggle where the mode selector was (the june/bbd slot), and
    // on the compact tile the mode cycler takes the icon slot with Div 2
    // right of it (the compressor-compact 28/64 pattern).
    if (compact_) {
      modeCycle_.setBounds(28, 4, 34, 20);
      uniDiv2Tog_.setBounds(64, 4, 24, 20);
      // Fat right of Div 2 (the header's free 88..136 band; remove_ starts at
      // 136). 40 px rather than the 30-px cell pattern: "Fat" at the house
      // font ellipsizes to "..." in a 30-px button -- the LAF wraps
      // multi-word labels ("Div 2" -> two lines) but a single word has
      // nowhere to wrap, so the cell must carry the whole word.
      uniBigTog_.setBounds(90, 4, 40, 20);
    } else {
      uniDiv2Tog_.setBounds(3, 44, 25, 26);
      // Fat beside Div 2 in the y=44 band. 40 px (not the 25-px tapeEcho
      // cell pattern) so "Fat" renders instead of ellipsizing to "..."; the
      // mode combo starts at W-134 (= 90 on the 224 tile) and clears it.
      uniBigTog_.setBounds(29, 44, 40, 26);
    }
  }
  if (compressor)
    mbcToggle_.setBounds(compact_ ? 65 : 28, 4, compact_ ? 30 : 50, 20);
  if (compressor && compact_) {
    modeCycle_.setBounds(28, 4, 34, 20);
    // typeCycle_ is hidden in compact (see the ctor): the header's free slot
    // (65..95) belongs to the PCH toggle; it appears in full tiles only.
  }
  if (delay && compact_)
    modeCycle_.setBounds(62, 4, 34, 20);  // right of the Sync toggle
  if (block_.effectKind == "studioDelay" && compact_)
    modeCycle_.setBounds(28, 4, 34, 20);  // the icon slot (studioDelay has no icon art in audioIconFor): the uniMod/compressor-compact cycler pattern
  if (block_.effectKind == "oceanReverb" && compact_)
    modeCycle_.setBounds(28, 4, 34, 20);  // the icon slot (the ocean icon is hidden in compact -- the cycler takes the slot, the reverb-compact pattern)
  if (block_.effectKind == "fetCompressor" && compact_)
    modeCycle_.setBounds(28, 4, 34, 20);  // the icon slot (the fet icon is hidden in compact -- the mode cycler takes the slot, the ocean-reverb pattern; the preset button is full-tile only)
  if (block_.effectKind == "reverb" && compact_) {
    modeCycle_.setBounds(28, 4, 34, 20);  // the icon slot (reverb has no Sync): the mode cycler (34px, the comp/delay width so the title clears)
    typeCycle_.setBounds(66, 4, 34, 20); // the per-mode TYPE cycler (3-char id), right of it
  } else if (block_.effectKind == "convolution" && !compact_) {
    // Full conv tile: the Load/Change IR + Export buttons sit RIGHT of the
    // title (the user's call: "both can be moved to the right of the
    // Convolution bar"). The y=25 band is the kernel readout (filename +
    // engine length, E-2) and the y=50 band the waveform strip.
    convIrButton_.setBounds(76, 4, 68, 20);
    convExportButton_.setBounds(148, 4, 52, 20);
    convIrLabel_.setBounds(4, 25, W - 8, 14);
    convIrSeconds_.setBounds(4, 38, W - 8, 12);
  } else if (block_.effectKind == "convolution") {
    // Compact conv: ONE label line (seconds appended to the name in
    // updateConvIrLabel — no height for a second line + waveform), then a
    // clean 4x2 below. The old 30px rows collided with that band. No
    // settings chrome on the 160px tile (too crowded) — the node strip
    // carries the conv settings/export for compact tiles.
    convIrButton_.setBounds(28, 4, 68, 20);
    convIrLabel_.setBounds(4, 25, W - 8, 14);
    convIrSeconds_.setVisible(false);
  } else if (block_.effectKind == "cabinet" && !compact_) {
    // Full cabinet: two Load/Change-IR buttons + Export in the y=4 band;
    // the two IR-name readouts split the y=25 band (A left, B right); the
    // two preview strips own y=50..90 (positioned with the plots below).
    cabIrButtonA_.setBounds(76, 4, 68, 20);
    cabIrButtonB_.setBounds(148, 4, 68, 20);
    cabExportButton_.setBounds(220, 4, 52, 20);
    const int half = (W - 8) / 2;
    cabIrLabelA_.setBounds(4, 25, half - 4, 14);
    cabIrLabelB_.setBounds(4 + half + 4, 25, half - 4, 14);
  } else if (block_.effectKind == "cabinet") {
    // Compact cabinet: one Load IR A + name line; the rest rides the strip.
    cabIrButtonA_.setBounds(28, 4, 68, 20);
    cabIrLabelA_.setBounds(4, 25, W - 8, 14);
  }

  const int knobH =
      Knob::heightFor((compact_ || block_.effectKind == "convolution" || block_.effectKind == "reverb" || block_.effectKind == "bbdChorus" || block_.effectKind == "juneChorus" || block_.effectKind == "c1Chorus") ? kCompactKnobFace : theme::kKnobSizeSecondary);
  const bool convFullTile = (block_.effectKind == "convolution") && !compact_;
  const bool convCompactTile = (block_.effectKind == "convolution") && compact_;
  const bool cabFullTile = (block_.effectKind == "cabinet") && !compact_;
  const int rowGap = compact_ ? 6 : 8;
  // Full conv: the waveform strip owns y=46..90, so the knob rows start lower.
  // Full cabinet: same — the two per-slot preview strips own that band.
  // Compact conv: one label line (y 25..39) then row 1 at 44.
  const int row1Y =
      (convFullTile || cabFullTile) ? 94 : (convCompactTile ? 44 : (compact_ ? 30 : 92));
  const int row2Y = row1Y + knobH + rowGap;
  const bool reverb = block_.effectKind == "reverb";
  const bool springReverb = block_.effectKind == "springReverb";
  const bool springReverbFull = springReverb && !compact_;
  const bool oceanReverb = block_.effectKind == "oceanReverb";
  const bool oceanReverbFull = oceanReverb && !compact_;
  const bool fetCompressor = block_.effectKind == "fetCompressor";
  const bool fetCompressorFull = fetCompressor && !compact_;
  const bool tapeEcho = (block_.effectKind == "tapeEcho");
  const bool tapeEchoFull = tapeEcho && !compact_;
  const bool studioChorus = (block_.effectKind == "studioChorus");
  const bool studioChorusFull = studioChorus && !compact_;
  const bool uniModFull = (block_.effectKind == "uniMod") && !compact_;
  const bool springReverbCompact = springReverb && compact_;
  const bool chorus = block_.effectKind == "chorus";
  const bool five = delay || compressor || reverb || chorus || (block_.effectKind == "tremolo") || (block_.effectKind == "convolution") || fetCompressor;
  // The full delay tile carries a seventh and eighth knob (the shared Mod +
  // the mode's unique sig), so it runs a 5-column grid: row 1 =
  // Mix/Time/BPM/Div/Fb, row 2 = In/Width/Mod/[unique]/Out (the unique
  // slot stays, empty, in Mod mode where the shared Mod knob IS the sig).
  // The compact (4x2) delay keeps its 4 columns: Mix/Time/BPM/Div over
  // In/Fb/[unique]/Out -- Width and the non-sig Mod are hidden there.
  const bool delayFull = delay && !compact_;
  const bool compFull = compressor && !compact_;
  // Studio Delay / BBD Delay gallery faces (the gap this branch fixes had no
  // entry here, so the wired slots kept the ctor's default 36-px size at
  // 0,0 -- the overlapping top-left stack). Full faces: studioDelay is the
  // 7-col studioChorus pattern (10 wired slots = row 1's 6 + row 2's 4),
  // bbdDelay the 6-col tapeEcho pattern (8 wired slots = 5 + 3 + an empty
  // col so Out stays on the grid's last column). Compact faces ride the
  // 4-col five pattern (5 wired slots: row 1 A/B/C, row 2 D/E).
  const bool studioDelayFull = (block_.effectKind == "studioDelay") && !compact_;
  const bool bbdDelayFull = (block_.effectKind == "bbdDelay") && !compact_;
  const bool sdBbdCompact =
      (block_.effectKind == "studioDelay" || block_.effectKind == "bbdDelay") && compact_;
  // Imperator / Timotheos face: the 4 pot knobs (Drive/Tone/Presence/Volume
  // or Drive/Bass/Tone/Level) + the Mix/In/Out trio; the Clip and Supply
  // selects ride the y=44 header band as CycleToggle strips (full tiles
  // only). 4-col grid on BOTH tile sizes: row 1 = Mix | p0 | p1 | p2, row 2
  // = In | p3 | [empty] | Out (the empty slot keeps Out on the grid's last
  // column -- the bbdDelayFull pattern). Without this branch the wired slots
  // kept the ctor's default 36-px size at 0,0 (the studioDelay gap's
  // overlapping-stack bug) and knobD_ was never placed at all.
  const bool driveFace =
      (block_.effectKind == "imperator" || block_.effectKind == "timotheos" ||
       block_.effectKind == "ampTremolo");  // imperator/timotheos: 4-knob face (p3 on row 2); ampTremolo: 3-knob face (Rate/Depth/Gain -- Style moved to the node strip's mode menu)
  const bool reverbFull = reverb && !compact_;
  const bool reverbCompact = reverb && compact_;
  const bool conv = (block_.effectKind == "convolution");
  const bool convFull = conv && !compact_;
  const bool convCompact = conv && compact_;
  const int cols = convFull ? 7
                            : (springReverbFull ? 8 : (oceanReverbFull ? 7 : (fetCompressorFull ? 7 : (cabFullTile ? 5
                             : ((delayFull || compFull) ? 5 : (retroReverbFull ? 6 : (studioCompressorFull ? 6 : (studioReverbFull ? 6 : (tapeEchoFull ? 6 : (studioChorusFull ? 7 : (juneChorusFull ? 7 : (bbdChorusFull ? 7 : (uniModFull ? 6 : (reverbFull ? 6 : (springReverbCompact ? 4 : (studioDelayFull ? 7 : (bbdDelayFull ? 6 : (sdBbdCompact ? 4 : (driveFace ? 4 : (five ? 4 : (stress8Full ? 7 : (ampSpringFull ? 8 : (epTapeFull ? 8 : 3)))))))))))))))))))))));  // 2026-10-17 PLT face: 6-col even grid, rows use 6 (Mix on row 2, row 1 = 6 effect slots); June Chorus + BBD Chorus are 7-col (7x2); Studio Delay 7-col (studioChorus law), BBD Delay 6-col (tapeEcho law), their compact faces 4-col (five law); Stress-8 is 7-col (the In trim + Gain drive + the generic Out rail joined the face; Out rides row 1 col 3); Amp Spring is 8-col (the control-rework 8x2 face: row 1 Mix/In/Out/Tens/Decay/Pre/Intens/Width, row 2 Duck/Vol/HPF/Mid/Pres/LPF/ModRate/ModDepth)
  // Wave/Volume: trio-free faces (user m08349) — wave = Output|Shape on
  // row 1, volume = Volume alone; nothing on row 2. Early-out before the
  // per-kind row chains (convPlot is convFull-only, safe to skip).
  const bool waveTile = (block_.effectKind == "wave");
  const bool volumeTile = (block_.effectKind == "volume");
  if (waveTile || volumeTile) {
    const int colsW = waveTile ? 2 : 1;
    const int colWW = (W - 8) / colsW;
    knobA_.setBounds(4, row1Y, colWW, knobH);  // Output (wave) / Volume
    if (waveTile)
      knobB_.setBounds(4 + colWW, row1Y, colWW, knobH);  // Shape
    fitLabelRows();
    return;
  }
  const int colW = (W - 8) / cols;

  // Row 1: Mix, p0, p1, p2 [p3 on the full delay tile]. Reverb full =
  // Decay/Pre/LoCut/Tone/Air/Mod (PLT face 2026-10-17, Mix on row 2);
  // compact = Mix/Decay/SigA/Tone (Pre + SigB + Mod hide).
  int x = 4;
  if (cabFullTile) {
    // 5-col cabinet face: row 1 = Mix | Blend | Gain A | Gain B | Inv A.
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;  // Blend
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;  // Gain A
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;  // Gain B
    knobD_.setBounds(x, row1Y, colW, knobH);             // Inv A
  } else if (reverbFull) {
    // 2026-10-17 PLT face v2 row 1 (6 slots): Mix | Decay(A) | LoCut(F) | Tone(C) | Air(sigKnob_) | Mod(H)
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;     // Mix (row 1 this round, per user)
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;   // Decay
    knobF_.setBounds(x, row1Y, colW, knobH); x += colW;   // LoCut
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;   // Tone
    sigKnob_.setBounds(x, row1Y, colW, knobH); x += colW; // Air (mode-0 sig A)
    knobH_.setBounds(x, row1Y, colW, knobH);              // Mod
  } else if (retroReverbFull) {
    // 6-col retroreverb face: row 1 = Mix | Decay | Pre | Diffuse | XOver |
    // Treble (the core shape group on the top row; the rest of the 10 knobs
    // live on the node strip's 2 rows).
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // Decay
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Size
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Attack
    sigKnob_.setBounds(x, row1Y, colW, knobH); x += colW;  // Damp
    modKnob_.setBounds(x, row1Y, colW, knobH);             // Pre
  } else if (studioCompressorFull) {
    // 6-col studioCompressor face: row 1 = Mix | Thr(A) | Ratio(B) | Atk(C) |
    // Makeup(D) | Rel(E) -- the ps list binds slots in order (Thr, Ratio,
    // Atk, Makeup, Rel, Knee, Drive, LoGain, HiGain -> A, B, C, D, E, sig,
    // mod, F, G). "Makeup" sits in col 4 (not the edge cell) because its
    // 6-char label clips at the tile border. The 6 remaining params (SC HP,
    // Lo Freq, Mid Freq, Med EQ, Mid Q, Hi Freq) are node-strip-only: the
    // 224px tile has no third row.
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // Thr
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Ratio
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Atk
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;    // Makeup
    knobE_.setBounds(x, row1Y, colW, knobH);               // Rel
  } else if (stress8Full) {
    // 7-col Stress-8 face: row 1 = Mix | In(A) | Out | Gain(B) | Thr(C) |
    // Ratio(D) | Atk(E) -- the ps list binds slots in order (In, Gain, Thr,
    // Ratio, Atk, Rel, Makeup, HPF, Low, Med, Hi -> A, B, C, D, E, sig, mod,
    // F, G, H, I). The Detector + the four EQ tuning knobs are node-strip-
    // only (the 224px tile has no third row -- the studioCompressor pattern);
    // the audio character rides the header combo. The generic Out rail (the
    // block-level overall output trim) sits in col 3 right behind In -- the
    // trio order; row 2 carries Rel + Makeup + the EQ row.
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // In (trim)
    output_.setBounds(x, row1Y, colW, knobH); x += colW;   // Out (block rail)
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Gain (drive)
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Thr
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;    // Ratio
    knobE_.setBounds(x, row1Y, colW, knobH);               // Atk
  } else if (ampSpringFull) {
    // 8-col Amp Spring face (the control-rework 8x2 layout): row 1 =
    // Mix | In | Out | Tens(B) | Decay(C) | Pre(D) | Intens(E) | Width(sig)
    // -- the ps list binds slots in order (In, Tens, Decay, Pre, Intens,
    // Width, Duck, Vol, HPF, Mid, Pres, LPF, ModRate, ModDepth -> A, B, C,
    // D, E, sig, mod, F, G, H, I, J, K, L). The Preamp cycle rides the
    // header band left of the MIX popup (the imperator CycleToggle pattern
    // -- the 224px tile has no third row); the tank model + mix mode ride
    // the header combo + popup. The generic Out rail (the block-level
    // overall output trim) sits in col 3, right behind In -- the In rail
    // stays suppressed (the In knob IS the input stage); row 2 carries the
    // rest.
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // In
    output_.setBounds(x, row1Y, colW, knobH); x += colW;   // Out (block rail)
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Tens
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Decay
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;    // Pre
    knobE_.setBounds(x, row1Y, colW, knobH); x += colW;    // Intens
    sigKnob_.setBounds(x, row1Y, colW, knobH);             // Width
  } else if (epTapeFull) {
    // 8-col EP Tape face (the 8x2 layout, the 2026-12 8+8 wave): row 1 =
    // Mix | In | Out | Time | Fdbk | Rec | Vol | Wow -- the ps list binds
    // slots in order (In, Time, Fdbk, Rec, Vol, Wow, Bass, Mid, Treb, Speed,
    // Noise, Duck, Age, Flutter -> A, B, C, D, E, sig, mod, F, G, H, I, J,
    // K, L). The generic Out rail (the block-level overall output trim) sits
    // in col 3 right behind In (the stress8/ampspring trio order); the In
    // rail stays suppressed (the engine's In knob IS the record stage's
    // input stage); row 2 carries the tone/transport rest. The engine's Out
    // Trim + Int Mix knobs were REMOVED in the 2026-12 tweak wave (the
    // engine pins its mix fully wet -- the block Mix owns the blend; the
    // state carriers stay pinned at their default faces).
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // In (engine trim)
    output_.setBounds(x, row1Y, colW, knobH); x += colW;   // Out (block rail)
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Time
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Fdbk
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;    // Rec
    knobE_.setBounds(x, row1Y, colW, knobH); x += colW;    // Vol
    sigKnob_.setBounds(x, row1Y, colW, knobH);             // Wow
  } else if (studioReverbFull) {
    // 6-col studioreverb face: row 1 = Mix | Decay | Pre | Size | Diffuse |
    // LoCut (the core shape group on the top row; the rest of the 12 knobs
    // live on the node strip's 2 rows).
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // Decay
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Pre
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Size
    sigKnob_.setBounds(x, row1Y, colW, knobH); x += colW;  // Diffuse
    modKnob_.setBounds(x, row1Y, colW, knobH);             // LoCut
  } else if (oceanReverbFull) {
    // 7-col ocean face: row 1 = Mix | Size | Feedback | Damp | LoCut | PreDiff | TankDiff
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // Size
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Feedback
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Damp
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;    // LoCut
    knobE_.setBounds(x, row1Y, colW, knobH); x += colW;    // PreDiff
    sigKnob_.setBounds(x, row1Y, colW, knobH);             // TankDiff
  } else if (fetCompressorFull) {
    // 7-col FET face: row 1 = Mix | Ratio | Thresh | Atk | Rel | Mid |
    // Detect (sigKnob_ carries ps[5]=Mid via wireEffectKnobs; knobH_ carries
    // ps[9]=Detect; Body is ps[4]=knobE_, placed in row 2 below).
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // Ratio
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Thresh
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Atk
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;    // Rel
    sigKnob_.setBounds(x, row1Y, colW, knobH); x += colW;  // Mid
    knobH_.setBounds(x, row1Y, colW, knobH);               // Detect
  } else if (springReverbFull) {
    // 8-col spring face: row 1 = Mix | Size | Resonance | Damp | Couple |
    // Spread | Pitch | Width (A/B/C/D/E + sig + H); row 2 = In | Coils |
    // Stages | ModRate | Out (mod/F/G). ModDepth rides the node strip (the
    // face has 10 knob slots; 11 knobs).
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // Size
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Resonance
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Damp
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;    // Couple
    knobE_.setBounds(x, row1Y, colW, knobH); x += colW;    // Spread
    sigKnob_.setBounds(x, row1Y, colW, knobH); x += colW;  // Pitch
    knobH_.setBounds(x, row1Y, colW, knobH);               // Width
  } else if (tapeEchoFull) {
    // 6-col tape face: row 1 = Mix | Rate | Inten | Input | Bass | Treble
    // (the ps list binds slots in order; In/Out bracket row 2 = In | Echo |
    // Rev | Wow | Age | Out). Noise (the 10th param) rides the node strip,
    // the studioCompressor 9-cell pattern.
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // Rate
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Inten
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Input
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;    // Bass
    knobE_.setBounds(x, row1Y, colW, knobH);               // Treble
  } else if (studioChorusFull) {
    // 7-col studioChorus face: row 1 = Mix | Rate(A) | Depth(B) | Delay(G) |
    // Offset(C) | Width(D) | Color(E) (the ps list binds slots in order;
    // In/Out bracket row 2 = In | Tone(sig) | HPF(H) | Input(mod) | Output(F)
    // | [empty] | Out). Delay sits next to Depth.
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // Rate
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Depth
    knobG_.setBounds(x, row1Y, colW, knobH); x += colW;    // Delay
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Offset
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;    // Width
    knobE_.setBounds(x, row1Y, colW, knobH);               // Color
  } else if (juneChorusFull) {
    // 7-col june chorus face: row 1 = Mix | M1 Rate(A) | M1 Time(C) |
    // M2 Rate(B) | M2 Time(D) | Depth(G) | Width(I) (the ps list binds slots
    // in order; the M1/M2 enable toggles sit in the y=44 header band, the
    // tapeEcho pattern). Row 2 = In | M1 lvl(mod) | M1 Tone(E) | M2 lvl(F) |
    // M2 Tone(sig) | Fb(H) | Out.
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // M1 Rate
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // M1 Time
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // M2 Rate
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;    // M2 Time
    knobG_.setBounds(x, row1Y, colW, knobH); x += colW;    // Depth
    knobI_.setBounds(x, row1Y, colW, knobH);               // Width
  } else if (bbdChorusFull) {
    // 7-col BBD chorus face: row 1 = Mix | Delay(A) | Slow(C) | Fast(B) |
    // Depth(D) | Stages(G) | Wave(I) (the ps list binds slots in order; no
    // toggle buttons -- BBD has no voice enables).
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // Delay
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Slow
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Fast
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;    // Depth
    knobG_.setBounds(x, row1Y, colW, knobH); x += colW;    // Stages
    knobI_.setBounds(x, row1Y, colW, knobH);               // Wave
  } else if (uniModFull) {
    // 6-col Uni-Mod face: row 1 = Mix | Speed(A) | Intensity(B) | Swirl(C) |
    // Drive(D) | Match(E) (the ps list binds slots in order; the Mode + Div 2
    // toggles sit in the y=44 header band, the studioChorus pattern). Row 2 =
    // In | Tone(sig) | Feedback(mod) | Spread(F) | Width(G) | Out -- the same
    // 2x6 shape as the node strip's uniModStrip branch.
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // Speed
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Intensity
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Swirl
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;    // Drive
    knobE_.setBounds(x, row1Y, colW, knobH);               // Match
  } else if (studioDelayFull) {
    // 7-col Studio Delay face (the studioChorus 2x7 law): row 1 = Mix | Time
    // | Feedback | Offset | Width | Mod Depth | Mod Rate (the ps list
    // binds slots in order: Time..Mod Rate = A,B,C,D,E,sig). Row 2 = In |
    // Style(mod) | Duck(F) | LP EQ(G) | HP EQ(H) | [empty] | Out -- the
    // empty slot keeps Out on the 7th column (studioChorus pattern). The
    // remaining 8 params (Diffusion..T4) are node-strip-only; the mode
    // selector rides the y=44 header band.
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // Time
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Feedback
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Offset
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;    // Width
    knobE_.setBounds(x, row1Y, colW, knobH); x += colW;    // Mod Depth
    sigKnob_.setBounds(x, row1Y, colW, knobH);             // Mod Rate
  } else if (bbdDelayFull) {
    // 6-col BBD Delay face (the tapeEcho 2x6 law): row 1 = Mix | Time | Fb |
    // Tone | ModRate | Mod (the ps list binds slots in order). Row 2 = In |
    // Spread(sig) | Grain(mod) | Dirt(F) | [empty] | Out -- the empty slot
    // keeps Out on the 6th column. 8 wired slots fill the 9 effect cells.
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // Time
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Fb
    knobC_.setBounds(x, row1Y, colW, knobH); x += colW;    // Tone
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;    // ModRate
    knobE_.setBounds(x, row1Y, colW, knobH);               // Mod
  } else if (sdBbdCompact || driveFace) {
    // 4-col face row 1 = Mix | p0 | p1 | p2, ALIGNED on the 4-col grid --
    // deliberately NOT the default else below, whose
    // `if (convFull) input_...; x += colW;` line advances x
    // unconditionally (the phantom column baked into the approved delay /
    // chorus goldens): on a 160-px tile it pushes the last wired column
    // (Offset / Tone) past the right edge. (studioDelay/bbdDelay compact:
    // Time/Fb/Offset or Time/Fb/Tone; imperator/timotheos both sizes:
    // Drive/Tone-or-Bass/... p0..p2; ampTremolo both sizes: Rate/Depth/Gain
    // p0..p2.)
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // Time / Drive
    knobB_.setBounds(x, row1Y, colW, knobH); x += colW;    // Feedback, Fb / Tone, Bass
    knobC_.setBounds(x, row1Y, colW, knobH);               // Offset, Tone / p2
  } else if (stress8 && compact_) {
    // 3-col compact Stress-8: row 1 = Mix | In | Gain ON the 3-col grid.
    // The default else's unconditional `x += colW` phantom column would
    // push Gain (and everything after it) past the 160-px edge, so the
    // compact face gets its own placement; Thr rides row 2 with the Out
    // rail (the row-2 tail below).
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;      // Mix
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;    // In (trim)
    knobB_.setBounds(x, row1Y, colW, knobH);               // Gain (drive)
  } else {
    mix_.setBounds(x, row1Y, colW, knobH); x += colW;
    if (convFull)
      input_.setBounds(x, row1Y, colW, knobH); x += colW;  // Dwell (full conv)
    knobA_.setBounds(x, row1Y, colW, knobH); x += colW;  // Decay / Dry
    if (reverbCompact) {
      sigKnob_.setBounds(x, row1Y, colW, knobH); x += colW; // Sig A (right of Decay)
      knobC_.setBounds(x, row1Y, colW, knobH); x += colW;   // Tone
    } else {
      knobB_.setBounds(x, row1Y, colW, knobH); x += colW;
      knobC_.setBounds(x, row1Y, colW, knobH); x += colW;
    }
  }
  if (delayFull) {
    knobD_.setBounds(x, row1Y, colW, knobH);  // Fb joins row 1
  }
  if (compFull) {
    knobD_.setBounds(x, row1Y, colW, knobH);  // Tone sits right of Release
  }
  if (convFull) {
    knobD_.setBounds(x, row1Y, colW, knobH); x += colW;  // F Out
    knobE_.setBounds(x, row1Y, colW, knobH);  // Tone
  }

  // Row 2: In, [Width, Mod, (unique unless Mod mode), (sig slot always,
  // empty in Mod mode), Out (full delay)] / [Fb, (Mod in Mod mode else
  // unique), Out (compact delay)] / [p3, p4, Out] / [p2, Out].
  x = 4;
  if (!convFull && !stress8 && !ampSpring && !epTapeFull) {
    // Dwell/In on row 2 (full reverb re-shown it after the Mix move); the
    // full conv tile parks Dwell on row 1, so row 2 starts at Width. The
    // Stress-8 face carries no In rail (its own Input trim + Gain drive
    // knobs); the generic Out rail still ends the row. Amp Spring likewise
    // carries no In rail (the Drive knob IS the input stage); its Out rides
    // row 1 col 2 and row 2 ends on an empty slot. EP Tape's 8+8 face joins
    // them (the 2026-12 wave): its In rail stays suppressed (the engine's In
    // knob IS the record stage) and row 2 is FULL (8 knobs from col 0) --
    // without this exclusion the hidden In slot would shift the row one
    // column right and push Flutter off the face.
    input_.setBounds(x, row2Y, colW, knobH);
    x += colW;
  }
  if (delayFull) {
    knobE_.setBounds(x, row2Y, colW, knobH); x += colW;    // Width
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // the shared Mod
    sigKnob_.setBounds(x, row2Y, colW, knobH);  // the mode's unique (Rate in Mod mode)
    x += colW;
  } else if (reverbFull) {
    // 2026-10-17 PLT face v2 row 2 effect slots: Pre(B) | Early(modKnob_) | Size(D) | Width(E)
    // (Space dropped from the face; LoCut on row 1; Out ends the row)
    knobB_.setBounds(x, row2Y, colW, knobH); x += colW;   // Pre (moved down from row 1)
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW; // Early (mode-0 sig B)
    knobD_.setBounds(x, row2Y, colW, knobH); x += colW;   // Size
    knobE_.setBounds(x, row2Y, colW, knobH); x += colW;   // Width
  } else if (reverbCompact) {
    knobD_.setBounds(x, row2Y, colW, knobH); x += colW;   // Size
    knobE_.setBounds(x, row2Y, colW, knobH); x += colW;   // Width
  } else if (retroReverbFull) {
    // 6-col retroreverb face row 2: In | Mid | Bass | ModRate | ModDepth | Out
    // (the ps list binds slots in order; In/Out bracket the row).
    knobD_.setBounds(x, row2Y, colW, knobH); x += colW;    // ModRate
    knobE_.setBounds(x, row2Y, colW, knobH); x += colW;    // ModDepth
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // HiCut
    knobG_.setBounds(x, row2Y, colW, knobH); x += colW;    // LoCut
  } else if (studioCompressorFull) {
    // 6-col studioCompressor face row 2: In | LoGain(F) | Knee(sig) |
    // HiGain(G) | Drive(mod) | Out (the ps list binds slots in order; In/Out
    // bracket the row). The two 7-char gain labels are separated by a short
    // label so their text can't collide; the 6 strip-only params keep this
    // face at 9 effect knobs -- see the knobAt() comment.
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // Low EQ
    sigKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Knee
    knobG_.setBounds(x, row2Y, colW, knobH); x += colW;    // Hi EQ
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Drive
  } else if (stress8Full) {
    // 7-col Stress-8 face row 2: Rel(sig) | Makeup(mod) | HPF(F) | Low(G)
    // | Med(H) | Hi(I) | [empty] -- the ps list binds slots in order; Out
    // moved to row 1's col 3 (right behind In), and the In rail stays off
    // (the effect carries its own In trim + Gain drive). The empty slot
    // keeps the row's rhythm.
    sigKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Rel
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Makeup
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // HPF
    knobG_.setBounds(x, row2Y, colW, knobH); x += colW;    // Low EQ
    knobH_.setBounds(x, row2Y, colW, knobH); x += colW;    // Med EQ
    knobI_.setBounds(x, row2Y, colW, knobH); x += colW;    // Hi EQ
    x += colW;                                             // empty slot (Out rides row 1 now)
  } else if (ampSpringFull) {
    // 8-col Amp Spring face row 2: Duck(mod) | Vol(F) | HPF(G) | Mid(H) |
    // Pres(I) | LPF(J) | ModRate(K) | ModDepth(L) -- the ps list binds slots
    // in order; Out rides row 1's col 3 and the In rail stays off (the In
    // knob IS the input stage). The row is full (the 14-param 8x2 face).
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;   // Duck
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;     // Vol
    knobG_.setBounds(x, row2Y, colW, knobH); x += colW;     // HPF
    knobH_.setBounds(x, row2Y, colW, knobH); x += colW;     // Mid
    knobI_.setBounds(x, row2Y, colW, knobH); x += colW;     // Pres
    knobJ_.setBounds(x, row2Y, colW, knobH); x += colW;     // LPF
    knobK_.setBounds(x, row2Y, colW, knobH); x += colW;     // ModRate
    knobL_.setBounds(x, row2Y, colW, knobH);                // ModDepth
  } else if (epTapeFull) {
    // 8-col EP Tape face row 2 (the 8x2 layout): Bass(mod) | Mid(F) |
    // Treb(G) | Speed(H) | Noise(I) | Duck(J) | Age(K) | Flutter(L) -- the
    // ps list binds slots in order; the row is full (the 14-param 8x2 face,
    // the AmpSpring pattern).
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;   // Bass
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;     // Mid
    knobG_.setBounds(x, row2Y, colW, knobH); x += colW;     // Treb
    knobH_.setBounds(x, row2Y, colW, knobH); x += colW;     // Speed
    knobI_.setBounds(x, row2Y, colW, knobH); x += colW;     // Noise
    knobJ_.setBounds(x, row2Y, colW, knobH); x += colW;     // Duck
    knobK_.setBounds(x, row2Y, colW, knobH); x += colW;     // Age
    knobL_.setBounds(x, row2Y, colW, knobH);                // Flutter
  } else if (studioReverbFull) {
    // 6-col studioreverb face row 2: In | HiCut | Tone | Width | ModRate | Out
    // (the ps list binds slots in order; In/Out bracket the row).
    knobD_.setBounds(x, row2Y, colW, knobH); x += colW;    // HiCut
    knobE_.setBounds(x, row2Y, colW, knobH); x += colW;    // Tone
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // Width
    knobG_.setBounds(x, row2Y, colW, knobH); x += colW;    // ModRate
  } else if (tapeEchoFull) {
    // 6-col tape face row 2: In | Echo | Rev | Wow | Age | Out (the ps list
    // binds slots in order; In/Out bracket the row).
    sigKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Echo
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Rev
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // Wow
    knobG_.setBounds(x, row2Y, colW, knobH);               // Age
  } else if (studioDelayFull) {
    // 7-col Studio Delay face row 2: In | Style | Duck | LP EQ | HP EQ |
    // [empty] | Out (the ps list binds slots in order: Style(mod), Duck(F),
    // LP EQ(G), HP EQ(H); In/Out bracket the row; the empty slot keeps
    // Out on the 7th column).
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Style
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // Duck
    knobG_.setBounds(x, row2Y, colW, knobH); x += colW;    // LP EQ
    knobH_.setBounds(x, row2Y, colW, knobH); x += colW;    // HP EQ
    x += colW;                                             // empty slot
  } else if (bbdDelayFull) {
    // 6-col BBD Delay face row 2: In | Spread | Grain | Dirt | [empty] | Out
    // (the ps list binds slots in order: Spread(sig), Grain(mod), Dirt(F);
    // In/Out bracket the row; the empty slot keeps Out on the 6th column).
    sigKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Spread
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Grain
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // Dirt
    x += colW;                                             // empty slot
  } else if (studioChorusFull) {
    // 7-col studioChorus face row 2: In | Tone(sig) | HPF(H) | Input(mod) |
    // Output(F) | [empty] | Out (the ps list binds slots in order; In/Out
    // bracket the row). The empty slot keeps Out at the 7th column (colW
    // spacing); HPF sits next to Tone.
    sigKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Tone
    knobH_.setBounds(x, row2Y, colW, knobH); x += colW;    // HPF
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Input
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // Output
    x += colW;                                             // empty slot
  } else if (juneChorusFull) {
    // 7-col june chorus face row 2: In | M1 lvl(mod) | M1 Tone(E) | M2 lvl(F)
    // | M2 Tone(sig) | Fb(H) | Out (the ps list binds slots in order;
    // In/Out bracket the row).
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // M1 lvl
    knobE_.setBounds(x, row2Y, colW, knobH); x += colW;    // M1 Tone
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // M2 lvl
    sigKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // M2 Tone
    knobH_.setBounds(x, row2Y, colW, knobH);               // Fb
  } else if (bbdChorusFull) {
    // 7-col BBD chorus face row 2: In | Regen(mod) | Detune(E) | AA(F) |
    // LpfFreq(sig) | LpfQ(H) | Out (the ps list binds slots in order;
    // In/Out bracket the row).
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Regen
    knobE_.setBounds(x, row2Y, colW, knobH); x += colW;    // Detune
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // AA
    sigKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // LpfFreq
    knobH_.setBounds(x, row2Y, colW, knobH);               // LpfQ
  } else if (uniModFull) {
    // 6-col Uni-Mod face row 2: In | Tone(sig) | Feedback(mod) | Spread(F) |
    // Width(G) | Out (the ps list binds slots in order; In/Out bracket the
    // row -- Out is the generic tail after this chain).
    sigKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Tone
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Feedback
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // Spread
    knobG_.setBounds(x, row2Y, colW, knobH); x += colW;    // Width
  } else if (compFull) {
    knobE_.setBounds(x, row2Y, colW, knobH); x += colW;   // Thresh
    sigKnob_.setBounds(x, row2Y, colW, knobH); x += colW; // SC
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW; // KNEE (VCA) / CLIP (1-4)
  } else if (compressor) {
    // Compact comp: SC and Tone are hidden; the mode's character stays.
    knobE_.setBounds(x, row2Y, colW, knobH); x += colW;   // Thresh
    modKnob_.setBounds(x, row2Y, colW, knobH);             // KNEE (VCA) / CLIP (1-4)
  } else if (delay) {
    knobD_.setBounds(x, row2Y, colW, knobH); x += colW;    // Fb
    if (block_.delayMode == 3)
      modKnob_.setBounds(x, row2Y, colW, knobH);           // Mod IS the sig
    else
      sigKnob_.setBounds(x, row2Y, colW, knobH);           // the mode's unique
    x += colW;
  } else if (convFull) {
    // Row 2 = Width(sig) | Mod | F In(F) | F Out(G) | Out; InCrv/OutCrv
    // live in the curve bands (right-click F In / F Out).
    sigKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Width
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Mod
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // F In
    knobG_.setBounds(x, row2Y, colW, knobH); x += colW;    // F Out
  } else if (convCompact) {
    // Compact conv's Dry/Width live in knobD_/knobE_ (paramsFor maps the
    // compact list to slots A..E — sig_/mod_ are NOT children of the compact
    // tile, so bounds on them would land on nothing).
    knobD_.setBounds(x, row2Y, colW, knobH); x += colW;  // Dry (wet level)
    knobE_.setBounds(x, row2Y, colW, knobH); x += colW;  // Width
  } else if (fetCompressorFull) {
    // Row 2 = In | Pres | SC HP | SC LP | Body | [empty] | Out (In/Out placed
    // by the surrounding code; the empty slot keeps Out on the grid's last
    // column -- the bbdDelayFull pattern; Sag/Sat ride the node strip only).
    // The effect has 15 knobs (12 params + Mix/In/Out); the full face carries
    // 13 widgets (row 1's 7 + row 2's 6). Body is knobE_ (ps[4] via
    // wireEffectKnobs); Detect is knobH_ (ps[9], row 1's last column).
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Pres
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // SC HP
    knobG_.setBounds(x, row2Y, colW, knobH); x += colW;    // SC LP
    knobE_.setBounds(x, row2Y, colW, knobH); x += colW;    // Body
    x += colW;  // empty slot keeps Out on the last column
  } else if (oceanReverbFull) {
    // Row 2 = In | ModRate | ModDepth | Spread | Bloom | Out (Out placed after).
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // ModRate
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // ModDepth
    knobG_.setBounds(x, row2Y, colW, knobH); x += colW;    // Spread
    knobH_.setBounds(x, row2Y, colW, knobH); x += colW;    // Bloom
  } else if (springReverbFull) {
    // Row 2 = In | Coils | Stages | ModRate | Out (ModDepth on the node strip).
    modKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Coils
    knobF_.setBounds(x, row2Y, colW, knobH); x += colW;    // Stages
    knobG_.setBounds(x, row2Y, colW, knobH); x += colW;    // ModRate
  } else if (springReverbCompact) {
    // Compact 4-col: row 1 = Mix/Size/Resonance/Damp (default else); row 2 =
    // In | Couple | Out. The remaining 6 params ride the node strip.
    knobD_.setBounds(x, row2Y, colW, knobH); x += colW;    // Couple
  } else if (driveFace) {
    // 4-col row 2 = In | p3 | [empty] | Out -- p3 is the wired slot 3
    // (imperator Volume; timotheos Level); the empty slot keeps Out on the
    // 4th column (the bbdDelayFull pattern). ampTremolo has only 3 face
    // params (Style moved to the node strip's mode menu), so it has no p3:
    // In | [empty] | [empty] | Out, Out still on the 4th column.
    if (numParams_ >= 4) {
      knobD_.setBounds(x, row2Y, colW, knobH);
      x += colW;
    } else {
      x += colW;  // no p3 -- skip the slot
    }
    x += colW;  // empty slot
  } else if (five || sdBbdCompact) {
    // 4-col compact face (delay/comp/... and the studioDelay/bbdDelay
    // 5-slot faces): row 2 = In | p3 | p4 | Out -- p3/p4 are the wired
    // slots 3/4 (studioDelay: Width + Mod Depth; bbdDelay: ModRate + Mod).
    knobD_.setBounds(x, row2Y, colW, knobH); x += colW;
    knobE_.setBounds(x, row2Y, colW, knobH); x += colW;
  } else if (cabFullTile) {
    // row 2 = In | Inv B | Align | Out (In already placed by the !convFull above).
    // The 6th param (Align) lives in sigKnob_ (knobAt(5)), not knobF_.
    knobE_.setBounds(x, row2Y, colW, knobH); x += colW;  // Inv B
    sigKnob_.setBounds(x, row2Y, colW, knobH); x += colW;  // Align
  } else {
    knobC_.setBounds(x, row2Y, colW, knobH); x += colW;
  }
  if (!stress8Full && !ampSpringFull && !epTapeFull)
    output_.setBounds(x, row2Y, colW, knobH);  // Stress-8 + Amp Spring + EP Tape full park Out on row 1 (stress8: col 3 behind In; ampspring: col 2 behind Mix; eptape: col 3 behind In)
  if (convFullTile) {
    convPlot_.setBounds(4, 50, W - 8, 40);
  }
  fitLabelRows();
  if (cabFullTile) {
    // Two per-slot preview strips side by side (A left, B right), the same
    // y-band the conv plot owns.
    const int half = (W - 8) / 2;
    cabPlotA_.setBounds(4, 50, half - 3, 40);
    cabPlotB_.setBounds(4 + half + 2, 50, half - 3, 40);
  }
}

// The gallery tile's header title per effect kind. "Chorus" closes the chain
// as the fallback (the original gallery face): a kind missing from this map
// renders as "Chorus" -- the gap the tile-title pin in SelfTests guards.
juce::String tileTitleForKind(const juce::String& effectKind) {
  return effectKind == "delay" ? "Delay"
      : effectKind == "tremolo" ? "Tremolo"
      : effectKind == "ampTremolo" ? "Amp Tremolo"
      : effectKind == "compressor" ? "Compressor"
      : effectKind == "reverb" ? "Reverb"
      : effectKind == "convolution" ? "Convolver"
      : effectKind == "studioDelay" ? "Studio Delay"
      : effectKind == "bbdDelay" ? "BBD Delay"
      : effectKind == "tapeEcho" ? "Tape Echo"
      : effectKind == "overdrive" ? "Overdrive"
      : effectKind == "retroreverb" ? "Retro Reverb"
      : effectKind == "rackDelay" ? "Rack Delay"
      : effectKind == "rackreverb" ? "Rack Reverb"
      : effectKind == "studioreverb" ? "Studio Reverb"
      : effectKind == "studioCompressor" ? "Studio Comp"
      : effectKind == "springReverb" ? "Spring Reverb"
      : effectKind == "ampspring" ? "Vintage Spring"
      : effectKind == "eptape" ? "EP Tape"
      : effectKind == "oceanReverb" ? "Ocean Reverb"
      : effectKind == "fetCompressor" ? "FET Compressor"
      : effectKind == "cabinet" ? "Cabinet"
      : effectKind == "wave" ? "Wave"
      : effectKind == "volume" ? "Volume"
      : effectKind == "uniMod" ? "Uni-Mod"
      : effectKind == "vibrato" ? "Vibrato"
      : effectKind == "phaser" ? "Phaser"
      : effectKind == "autowah" ? "Auto Wah"
      : effectKind == "studioChorus" ? "Studio Chorus"
      : effectKind == "juneChorus" ? "June Chorus"
      : effectKind == "bbdChorus" ? "BBD Chorus"
      : effectKind == "c1Chorus" ? "C-1 Chorus"
      : effectKind == "echoBoost" ? "Echo Boost"
      : effectKind == "imperator" ? "Imperator"
      : effectKind == "timotheos" ? "Timotheos"
      : effectKind == "stress8" ? "Stress-8"
      : "Chorus";
}

void EffectTile::timerCallback() {
  // The EP Tape tape-head indicator's 30 Hz tick: advance the wobble phase
  // and repaint ONLY the tape-window band (the head marker slides with the
  // DELAY face; the wobble amplitude tracks tape age + varispeed deviation
  // from the factory speed). The guard drops the timer the moment the tile
  // stops being a full EP Tape face (the ctor starts it for that face only).
  if (block_.effectKind != "eptape" || compact_ || !isVisible())
    return;
  tapePhase_ += 1.0 / 30.0;
  repaint(juce::Rectangle<int>(2, 24, getWidth() - 4, 16));
}

void EffectTile::paint(juce::Graphics& g) {
  const int W = getWidth();
  const int H = getHeight();
  const bool delay = block_.effectKind == "delay";
  const bool compressor = block_.effectKind == "compressor";
  const bool reverb = block_.effectKind == "reverb";
  const bool convolution = block_.effectKind == "convolution";
  paint::fill(g, juce::Rectangle<float>(0, 0, W, H), gallery::kTileCorner,
              enabled_ ? theme::kSurfaceRaised : theme::kSurface);
  if (!enabled_)
    g.fillAll(juce::Colours::black.withAlpha(0.30f));  // bypassed: dim the face

  // Effect-type icon: right of the power button, power-button sized (20x20).
  // Compressor: its icon slot is the PUNCH toggle -- show the glyph only when
  // PUNCH is off (the toggle is hidden then). The compact reverb likewise puts
  // its mode cycler in the icon slot. Two-tone pedal artwork resolves per
  // mode; kinds without artwork (wave) fall back to nothing here. The compact
  // ocean likewise hides its icon -- the mode cycler takes the slot (and so
  // does the compact fet's circuit-mode cycler).
  if (!delay && !(reverb && compact_) && !convolution
      && !(compressor && block_.compMbc)
      && !(block_.effectKind == "oceanReverb" && compact_)
      && !(block_.effectKind == "fetCompressor" && compact_)) {
    const float gs = 20.0f;
    const float iconX = 28.0f;
    const float iconY = 4.0f;
    if (const char* svg = audioIconFor(block_.effectKind, block_.delayMode, block_.compMode,
                                       block_.reverbMode))
      Icons::drawTinted(g, svg, juce::Rectangle<float>(iconX, iconY, gs, gs), theme::kWhite,
                        enabled_ ? theme::kSurfaceRaised : theme::kSurface);
  }

  // Effect name: top-centred, between the power (left) and remove (right) icons.
  // Tight tiles: smaller font, starts after the header buttons (mode/PCH), and
  // the compressor is abbreviated to fit. The studioDelay, ocean and fet
  // compacts' mode cyclers take the icon slot (28..62), so their titles start
  // right of it (66 = the cycler's end + the delay-compact 4px gap). The full
  // fet tile's preset button takes the header's 66..110 slot, so its title
  // starts past it (114 = the button's end + the same 4px gap; "FET Compressor"
  // ellipsises in the 86-px band -- the golden-shot reviewer's call).
  const int chrome = theme::kIconBoxSize;
  const int titleX0 =
      compact_ ? (compressor ? 100 : (delay ? 100 : (reverb ? 106
                                                    : (convolution ? 102
                                                                : (block_.effectKind ==
                                                                                "studioDelay" ||
                                                                            block_.effectKind ==
                                                                                "oceanReverb" ||
                                                                            block_.effectKind ==
                                                                                "fetCompressor"
                                                                       ? 66
                                                                       : 50)))))
                : (convolution
                       ? 30
                       : (block_.effectKind == "fetCompressor"
                              ? 114
                              : (28 + 36 + 6)));
  juce::Font font(compact_ ? 13.0f : 16.0f, juce::Font::bold);
  // The full-face title map lives in tileTitleForKind() (EffectTile.h); only
  // the compact overrides stay here -- the 160-px face names its titles.
  const juce::String title =
      compact_ && block_.effectKind == "studioDelay"
          ? "SDelay"
          : compact_ && block_.effectKind == "oceanReverb"
              ? "Ocean"  // the 160-px face shortens it, the studioDelay "SDelay" law
          : compact_ && compressor ? "Comp" : (compact_ && reverb ? "Rev"
                             : (compact_ && convolution ? "Conv"
                                : tileTitleForKind(block_.effectKind)));
  paint::text(g, title,
              juce::Rectangle<int>(titleX0, 4, W - titleX0 - (4 + chrome), chrome),
              font, theme::kMuted, juce::Justification::centred);

  // EP Tape: the tape-transport window under the title -- the head marker
  // slides along the tape path with the DELAY face (the base position) and
  // wobbles with tape age + varispeed deviation from the factory speed (the
  // 30 Hz timer drives tapePhase_). A visual transport readout, not engine
  // telemetry: the engine's wow/flutter runs audio-side and is not metered.
  // Full tiles only -- the compact face has no band for it.
  if (block_.effectKind == "eptape" && !compact_) {
    const float bx = 4.0f, by = 26.0f, bw = (float)W - 8.0f, bh = 11.0f;
    g.setColour(theme::kSurface);
    g.fillRoundedRectangle(juce::Rectangle<float>(bx, by, bw, bh), 2.0f);
    g.setColour(theme::kWhite.withAlpha(0.16f));
    g.drawRoundedRectangle(juce::Rectangle<float>(bx, by, bw, bh), 2.0f, 1.0f);
    // The tape path: one horizontal line across the window.
    const float midY = by + bh * 0.5f;
    g.setColour(theme::kWhite.withAlpha(0.30f));
    g.drawHorizontalLine(juce::roundToInt(midY), bx + 3.0f, bx + bw - 3.0f);
    // The head: base position from the DELAY face + the wobble (worn tape
    // wobbles more; speed deviation from the factory reference adds flutter).
    const double delayFace = juce::jlimit(0.0, 1.0, block_.epTapeDelay);
    const double ageFace = juce::jlimit(0.0, 1.0, block_.epTapeAge);
    const double ips = eptape::epVarispeedIps(
        juce::jlimit(0.0, 1.0, block_.epTapeVarispeed));
    const double wobbleAmp = (1.0 - ageFace) * 1.1 +
                             std::abs(ips - eptape::kEpVarispeedFactoryIps) / 12.0 * 0.7;
    const float pad = 6.0f;
    float hx = bx + pad + (float)delayFace * (bw - 2.0f * pad);
    hx += (float)(wobbleAmp *
                  std::sin(tapePhase_ * 2.0f * juce::MathConstants<float>::pi * 0.9f));
    hx = juce::jlimit(bx + 3.0f, bx + bw - 3.0f, hx);
    g.setColour(theme::kWhite.withAlpha(0.85f));
    g.fillRect(juce::Rectangle<float>(hx - 1.0f, by + 1.5f, 2.0f, bh - 3.0f));
  }
}

}  // namespace t3k::ui
