// Node view implementation (ticket docs/tickets/ui-node-view-fixups-draft.md).
//
// One row of small squares on a drawn signal line (In -> ... -> Out), one
// square per left-lane item — effects, tones AND inserts (an empty square is
// a lane insert; the row caps at Row::kSlotCount). The selected block's
// name + mode cycler + power (+ remove) and knobs live in the strip under
// the row. Pointer grammar matches the gallery tiles: short left click
// selects (empty square: add menu), a 250 ms hold starts a lane drag, right
// click / touch-hold opens the action sheet.
//
// Crash guard (the live switch defect that sank the old grid build): nothing
// here caches a ChainItem* across a revision — the Model is rebuilt from the
// live ChainStore state on every refresh, cells carry presentation values,
// and every lookup is by block id / lane index at paint and event time.
// chainChanged() refreshes UNCONDITIONALLY (the old build skipped it while
// hidden, then dereferenced a stale snapshot the moment the node view came
// up).
#include "NodeView.h"

#include "PresetStore.h"

#include <cmath>

#include "Compressor.h"
#include "Delay.h"
#include "Reverb.h"
#include "StudioDelay.h"
#include "Overdrive.h"
#include "core/AudioIcon.h"
#include "core/AddMenuCategories.h"
#include "core/CustomIcons.h"
#include "core/DelayedCall.h"
#include "core/Fonts.h"
#include "core/Help.h"
#include "core/Icons.h"
#include "core/Paint.h"
#include "core/Theme.h"
#include "views/gallery/EffectParams.h"
#include "views/gallery/KernelPlot.h"
#include "views/nodeview/CabinetKnobSpecs.h"
#include "views/nodeview/StudioCompKnobSpecs.h"
#include "views/nodeview/StudioDelayKnobSpecs.h"
#include "widgets/ContextMenu.h"
#include "widgets/CycleToggle.h"
#include "widgets/GrMeter.h"
#include "widgets/IconButton.h"
#include "widgets/Knob.h"

namespace t3k::ui::nodeview {

namespace {

// Row geometry. The top band leaves room for the editor header chrome; the
// square is centred in the band and its label sits UNDER it (Row::kLabelH).
constexpr int kTopPad = 22;
constexpr int kRowH = 72;
constexpr int kRowGap = 10;
constexpr int kSquareMin = 38;
constexpr int kSquareMax = 50;
constexpr int kMargin = 36;  // In / Out label gutters on each side

// Strip geometry (docked to the BOTTOM, full width — m01857). Single-row
// knob grid: the value readout paints ABOVE the face, the Knob's own label
// below it (stadium-style hardware floorboard — one row, no vertical cap).
constexpr int kStripBottomGap = 16;
constexpr int kStripHeadH = 56;  // header incl. the mode type line
constexpr float kKnobFace = 44.0f;

constexpr int kHoldMs = 250;        // mouse press -> drag hold
constexpr int kMenuHoldMs = 500;    // touch press -> action sheet
constexpr int kDragTravel = 6;      // travel that beats the hold, px
constexpr int kSuppressClickMs = 200;

// The lane slot a drag ghost currently hovers (-1: none). View-local drag
// state the final header doesn't carry (exactly one NodeView is live).
int g_dropTarget = -1;
// The strip's block id, so a chain refresh while a knob is being turned
// refreshes values IN PLACE (no knob rebuild, no drag interruption).
std::string g_lastStripBlockId;
// A mode change swapped the comp's signature slot (KNEE↔CLIP) — the next
// syncStrip rebuilds the knob row (the values loop reads the stale param).
bool g_stripDirty = false;
int g_stripCompMode = 0;
// The strip's last studioCompressor mode: a mode change swaps the
// Thr/Ratio/Atk/Rel scales (scales::sc*(mode)) — same rebuild flag as the
// comp's KNEE/CLIP watch, without it the readouts stay in the old mode's
// domain until a fresh pick.
int g_stripStudioCompMode = -1;
int g_irLoaderSeq = 0;  // the active Load-IR launch (stale-token guard)
// The selected conv block's raw IR length (seconds) — an IR swap to a
// DIFFERENT length changes the Start/End scale cap, so the next sync
// rebuilds the strip knobs once (fresh scale pointers, spec 43563).
double g_lastConvRawSeconds = -1.0;

// A graphic-EQ slider that resets to 0 dB on Alt+click (user m02674). The
// range is -10..10, so 0 is the middle (noon), NOT the minimum -- a plain
// getMinimum() reset would snap to -10. setValue(..., sendNotification)
// fires onValueChange -> setBlockParam, so the param follows to 0.
class EqResetSlider : public juce::Slider {
public:
  EqResetSlider()
      : juce::Slider(juce::Slider::LinearVertical, juce::Slider::TextBoxBelow) {}
  void mouseDown(const juce::MouseEvent& e) override {
    if (e.mods.isAltDown()) {
      setValue(0.0, juce::sendNotification);
      return;
    }
    juce::Slider::mouseDown(e);
  }
};

juce::Font labelFont() { return Fonts::sans(11.0f); }
juce::Font titleFont() { return Fonts::sans(15.0f, true); }

// The block's remembered reverb type for a mode (per-mode field, the same
// table the gallery's typeCycle_ reads — EffectTile::reverbTypeOf). Type
// cycle writes the field through the pointer twin.
static int nodeReverbTypeOf(const ChainItem& b, int m) {
  switch (juce::jlimit(0, Reverb::kNumModes - 1, m)) {
    case 0: return b.reverbType0;
    case 1: return b.reverbType1;
    case 2: return b.reverbType2;
    case 3: return b.reverbType3;
    case 4: return b.reverbType4;
    default: return b.reverbType5;
  }
}

// Per-row hover text for the strip's mode/type menus (m00157 item 9: the
// bottom help line must change per entry). Short character words only —
// the engine docs carry the detail.
static juce::String modeBlurb(const juce::String& kind, int m) {
  static const char* delay[6] = {
      "clean digital field -- flat, precise, tight repeats",
      "analog tape -- soft saturation, gentle pitch dip on long feedback",
      "bucket brigade -- slow smear that thickens the tail",
      "modulated -- the delay line wobbles; the trail vibrato-smears",
      "magnetic -- wow and flutter; the smear wanders",
      "vintage vibrato -- rate rides between chorus and vibrato"};
  static const char* comp[5] = {
      "solid-state VCA -- fast, transparent, precise",
      "warm tube drive -- soft-knee saturation on transients",
      "optical cell -- slow, musical, rides with input level",
      "FET -- snappy, hard-knee, punch-restoring",
      "vari-mu -- vintage transformer colour on the release"};
  static const char* rev[6] = {
      "dense flat-plate body -- deep low-mid sustain, bright early slap",
      "single-can spring tank -- crisp metallic boing, long shimmer tail",
      "small room -- fast early set, short decay",
      "open stone chamber -- tight body, long bright tail",
      "concert hall -- slow to build, long and wide",
      "digital character -- the Digital engine's six subtypes"};
  static const char* sd[StudioDelay::kNumModes] = {
      "clean digital comb -- flat, precise, tight repeats",
      "pitch-modulated echo -- the repeat detunes as the LFO voice wavers",
      "bucket brigade -- slow smear, tone falls as the time lengthens",
      "crushed BBD grain + the always-on pitch glide -- the waver lives at Mod=0",
      "four-amp FET sum in the loop -- fast clamp, pumped body, quiet passes clean",
      "4-pt wobble + exp-quant soft-clip + a bias noise floor",
      "tape family + a deep NE570-style compander pump -- the breathing squash",
      "allpass diffusion + level follower + resonant LP",
      "resonant LP + noise-mod -- dark, smeary",
      "noise-LFO trio + soft-knee follower + extra damping",
      "worn tape transport -- deeper wow, splice dropouts, louder hiss bed",
      "optical cell in the loop -- slow, deep, program-dependent squeeze",
      "chrome tape -- metallic peak + HF gloss + bias leak + asymmetric saturation",
      "variable-tap fractional delay + allpass smoothing",
      "4-section allpass phaser ladder + delay",
      "sparse noise-LFO trio -- crystalline",
      "biquad LP + 2-state AP -- warm, tight",
      "triangle-LFO amplitude gate -- the repeats pulse at the Mod Rate",
      "optical squeeze over a tape transport -- wow + core saturation + hiss bed",
      "rate-locked 8-step gate x side-chain -- the dub/trance chop"};
  static const char* od[Overdrive::kNumModes] = {
      "Screamer 808 -- a hard, biting overdrive with a bright, lifted top",
      "Screamer 9 -- a hotter, more open screamer with mid growl",
      "Nashville Drive -- a 4558-opamp natural overdrive: a warm, singing core with a treble-boost spectrum",
      "Overseer BD -- a smooth, musical overdrive with a warm midrange",
      "Overseer DS -- a hard, aggressive distortion with a bright, tilted top",
      "Rodent -- a resonant, filter-scooped high-gain distortion",
      "Mixer Distortion -- a huge, heavy, saturated high-gain wall",
      "Big Fuzz -- a huge, dark, warm, sustained fuzz with a scooped, tilted top",
      "Germanium Boost -- a clean high-shelf treble boost (Drive sets the amount)"};
  static const char* rr[RackReverb::kNumModes] = {
      "small dry room -- discrete early reflections (image taps), 4 comb lines, tight tail",
      "dense metallic plate -- 12 short flat-damped combs, heavy diffusion, no early gap",
      "medium stone room -- 10 comb lines, 2 allpass lines, the classic '80s base algorithm",
      "huge stone space -- 10 combs + 64-line FDN diffusion, smooth massive tail",
      "non-linear space wash -- 12 combs, modulated taps + detuning shimmer tail",
      "concert hall -- 10 comb lines, lush wide tail",
      "80s digital spring -- cross-coupled coil tank, metallic boing, long shimmer tail",
      "short bright plate -- figure-eight tank, modal ripple, dead tail",
      "warm plate -- 12 short flat-damped combs, null-tuned low-mid fill + 8k lift",
      "dense chamber -- 12 combs, low-mid filled, dark 48k character",
      "lush hall -- modulated figure-eight tank, low-mid filled, dark character",
      "lush plate -- figure-eight tank tuned to a real 140 plate, long dark living tail",
      "vast stone -- 10 combs + 64-line FDN, long diffuse tail",
      "dark wash -- 12 combs + detuning shimmer, short and deep",
      "measured metal -- real spring coil IR, long boing tail",
      "dry dressing room -- image taps + 10 combs, short and tight",
      "rich plate -- dense metallic body, full low-mid warmth, null-tuned",
      "deep dark hall -- 10 combs + 64-line FDN + figure-eight tank, long diffuse tail, warm low-mid",
      "big bright hall -- 10 combs + 64-line FDN + figure-eight tank, long expansive tail, warm low-mid",
      "mid-size hall -- 10 combs + 64-line FDN + figure-eight tank, moderate tail, warm low-mid",
      "140 plate hybrid -- 12-comb plate body + figure-eight tank color, 3k PEQ + 6k sparkle, long metallic tail"};
  static const char* sp[SpringReverb::kNumModes] = {
      "modern spring -- boom bloom, metallic splash, level-driven bite",
      "tape spring -- dark, fast-decaying tape clamps on a real-length 31-83 ms tank",
      "classic '63 -- the original law: fixed combs, one-pole damping, symmetric tanh",
      "lush -- the modern spring over a wide tank layer, long and warm"};
  static const char* oc[OceanReverb::kNumModes] = {
      "wide FDN wash -- the house hall law: dense, diffuse, endless",
      "tape echo saturation -- detuned spread and drive, with real wow/flutter pitch motion and a dark rolled-off top",
      "gated sea -- the wash blooms, then an audible abrupt tail cut (the gate slams on a -30.5 dBFS threshold after a 0.25 s hold)",
      "lush shimmer -- detuned octave-up voices with slow wander; resolved, granular, no metallic comb",
      "surf -- a dense rippling spring-family bed under the wide FDN wash",
      "swell -- a deep diffuse tank bed with a slow ocean swell under the wide FDN wash"};
  static const char* sc[StudioChorus::kNumModes] = {
      "balanced all-round chorus: moderate rate and depth, normal width",
      "light, gentle detune: low depth and rate for subtle movement",
      "heavy, slow modulation: maximum depth at a slow rate with darker colour",
      "classic vintage feel: moderate depth, lighter colouration, trimmed low end",
      "maximum stereo spread: full width with heavy L/R offset",
      "fast, bright ensemble thicken: high rate, wide, more colour",
      "non-cyclic random modulation, never repeats",
      "dual-band rotary: rotating horn + warm drum",
      "octave-up shimmer feedback chorus",
      "through-zero flanger/chorus with bipolar comb"};
  // RackDelay's mode wave (DISPLAY-ONLY grouping: Normal = Standard/Smooth,
  // Modulated = Drift/Tape/BBD/Doubler, Comp = FET/Opto/Grit -- the menu
  // lists them in enum order, which already matches the grouping).
  static const char* rd[RackDelay::kNumModes] = {
      // Normal:
      "standard -- the original rack law, bit-identical; flat, precise, tight repeats",
      "smooth -- cubic-interpolated resamplers and tap reads; silky repeats (entering re-seeds the hi-fi 48k/24-bit set)",
      // Modulated:
      "drift -- organic random-walk motion + inter-tap detune fan; 10% crosstalk, warm tanh feedback, 16-bit-capped quantizer",
      "tape -- chrome-knee feedback saturation + deep 3-LFO wow/flutter transport + hiss bed on the Noise knob",
      "bbd -- sample-and-hold grain + deterministic clock feedthrough + an NE570-style compander pump in the feedback; the pump is floored and makeup-tracked so repeats 2+ stay audible",
      "doubler -- always-on two-voice ensemble locked to T1 (+/-0.7%), moving even at Mod Depth 0",
      // Comp:
      "fet -- fast, punchy JFET-knee compressor cell inside the feedback loop (sustain + duck)",
      "opto -- slow, program-dependent optical-cell breathing inside the feedback loop",
      "grit -- wavefold chain (asymmetric pre-emphasis + two-stage clipper + foldback) + glue compressor + sample-and-hold ZOH resampling + coarse 7-bit feedback grid + 10-bit cap; gritty, aliases by design, stays bounded"};
  // TapeEcho's mode wave (2026-12; DISPLAY-ONLY grouping: the Standard column
  // = Standard/Clean/Warm, Transport = Warped/Doubler/Dirty, Character =
  // Chrome/Spliced/Pump; the menu lists them in enum order within columns).
  static const char* te[TapeEcho::kNumModes] = {
      // Standard family:
      "standard -- the original tape law, bit-identical: three heads, tanh saturation, wear, dropouts, noise bed",
      "warped -- a random-walk wow drift wanders over the 3-LFO sum; the transport never repeats itself",
      "doubler -- wow phase offsets + ratio detune make the heads ensemble instead of triple-copying (your head routing is kept; entering re-seeds Rate/Wow)",
      "dirty -- driven record path: the record stage saturates early like a pushed tape machine while the feedback law stays standard (entering re-seeds Input/Age)",
      // Character:
      "chrome -- chrome-knee saturation on record + feedback, halved noise bed: new-tape gloss, tight transport",
      "spliced -- 4x dropout rate, deeper notches, and print-through: a faint ghost of the previous generation pre-echoes",
      "pump -- a classic compandor-style comp cell (~0.8 Hz) modulates the feedback gain; the loop breathes",
      // Standard family (appended, tuning round 1):
      "clean -- cleaner, crisper, less-modulated tape: 0.35x wow depth, halved noise bed, a quarter of the dropout rate (entering re-seeds Wow/Age/Noise/Hum/Treble)",
      "warm -- warmed-up nostalgic tape: a gentle ~6 kHz warmth filter on the record path plus a subtle grain texture, under heavy wear (entering re-seeds Age/Wow/Treble/Noise/Input)"};
  // BbdDelay's mode wave (2026-12; DISPLAY-ONLY grouping: Standard =
  // Standard, Character = Chip/Splice/LoFi/Warm, Motion = Warped/Doubler,
  // Drive = Pump/Grit -- the family menu in openModeMenu lists them in
  // columns, the blurbs below in enum order).
  static const char* bd[BbdDelay::kNumModes] = {
      // Standard:
      "standard -- the original BBD law, bit-identical: bucket-brigade grain, wow warble, tanh dirt, clean digital at Grain 0",
      // Character:
      "chip -- slower virtual clock (an 8 kHz hold) + clock feed-through noise, always-on at Grain 0 via a mode-internal floor that Grain deepens; crunchier, grittier stage artifacts (entering re-seeds Mod)",
      "splice -- deep dropout notches (~2/s, smoothed) + print-through: a faint ghost of the previous write pre-echoes (entering re-seeds Fb)",
      "lofi -- dark vintage floor: a 24 kHz zero-order hold + ~8-bit quantisation on the wet read (entering re-seeds Tone)",
      "warm -- a gentle grain floor, a lazy dialed-back warble and an always-on warm stage: warmth filter + soft asymmetric saturation that Dirt deepens (entering re-seeds Mod)",
      // Motion:
      "warped -- an organic random-walk warble wanders over the wow sine, decorrelated L/R; the transport never repeats itself (entering re-seeds Mod)",
      "doubler -- two detuned ensemble voices locked to the main time (+/-0.7%), thickening the repeats without touching the loop",
      // Drive:
      "pump -- a compandor-style slow pump (~0.8 Hz) modulates the feedback gain, downward-only so it is click-free; the loop breathes (entering re-seeds Fb)",
      "grit -- extra drive + a wavefold on the feedback write, always-on at Dirt 0 via a mode-internal drive floor that Dirt deepens; gritty and saturated, bounded by the fold (entering re-seeds Fb)"};
  // JuneChorus's mode wave (2026-12; DISPLAY-ONLY grouping: Standard =
  // Standard, Ensemble = Ensemble/Wide, Motion = Warped/Doubler/Sub,
  // Character = Throb/Warm/Dark -- the family menu in openModeMenu lists
  // them in columns, the blurbs below in enum order). Zero entry seeds:
  // no mode ever moves a knob -- the character is engine-internal floors
  // the dials overlay.
  static const char* jc[JuneChorus::kNumModes] = {
      // Standard:
      "standard -- the original dual-voice chorus law, bit-identical: two anti-phase voices, the stock stereo M/S combine",
      // Ensemble:
      "ensemble -- voice 2 is FORCED on, its LFO phase-offset and rate-detuned off voice 1 so the pair swells instead of cancelling; the depth rides an always-on floor (the M2 toggle returns when you leave the mode)",
      "wide -- the stereo side-gain law is boosted (2*width + 1) and voice 2's base delay is offset a few samples for an inter-voice time spread; the Width knob still overlays",
      // Motion:
      "warped -- a deterministic two-rhythm pitch wander: an irrational-ratio triangle beat that never repeats in an audible window, decorrelated left/right; the depth rides a floor",
      "doubler -- a static double-track: voice 2 is forced on with a small static spread against voice 1 and runs slightly quieter for the doubling imbalance; the rate knobs stay exactly where they are (no floor)",
      "sub -- the LFO rates run at half speed under an always-on depth floor: a slow cinematic swell instead of a wobble",
      // Character:
      "throb -- an always-on amplitude pump (2.75 Hz) breathes the wet level downward, compandor-style; the engine never stops pumping in-mode",
      "warm -- creamy warm character: the feedback write saturates at unit small-signal gain (no level collapse), the feedback rides an always-on floor, and a gentle ~6 kHz warmth filter blends onto the wet -- the Fb knob overlays",
      "dark -- vintage aged/dark character: both tone knobs ride an always-on dark floor (the voices stay dark whatever you put Tone at), and the feedback recirculation rides a gentle damping one-pole so every repeat darkens a touch more -- the Tone knob overlays"};
  // BbdChorus's mode wave (2026-12; DISPLAY-ONLY grouping: Standard =
  // Standard; Ensemble = Ensemble/Wide/Doubler; Motion = Warped/Throb;
  // Character = Warm/Damped/Chip -- the family menu in openModeMenu lists them
  // in columns, the blurbs below in ENUM ORDER). Zero entry seeds: no mode
  // ever moves a knob -- the character is engine-internal floors the dials
  // overlay.
  static const char* bc[BbdChorus::kNumModes] = {
      "standard -- the original three-line BBD chorus law, bit-identical: slow + fast LFOs clock the bucket-brigade line, nothing added",
      "ensemble -- the three lines carry fixed per-line clock offsets so they beat from the very first sample; an always-on depth floor makes the thickening instant (Depth overlays)",
      "wide -- the stereo side-gain law is boosted on the wet (2*width + 1, ramped in); the Width knob still overlays",
      "warped -- a deterministic golden-ratio two-triangle beat walk wanders the clock modulation, decorrelated left/right; the depth rides an always-on floor (no randomness)",
      "doubler -- a static double-track: a wider fixed inter-line spread + per-line gain imbalance give two 'performances'; the rate knobs stay exactly where they are (no floor)",
      "throb -- an always-on amplitude pump (~2.75 Hz) breathes the wet level downward, compandor-style; engine-side makeup holds the average level up",
      "warm -- creamy warm character: unit-gain saturation on the write path (no level collapse) under a gentle ~6 kHz warmth filter, and the regen rides an always-on floor -- the Regen knob overlays",
      "damped -- vintage aged/damped character: a per-generation write damper darkens each pass a touch more (LpfFreq maps its brightness, 400 Hz..12 kHz), plus forced BBD grain and an aged synth-noise bed -- Clean and Clarity stay as overlays",
      "chip -- max stair-step: a forced full hold (no interpolation) restores clock feed-through and the synth-noise / charge-transfer floor is raised in-mode; Clarity and Clean stay as overlays"};
  // Amp Tremolo's three styles (the names come from KnobScale::ampTremoloStyle;
  // these blurbs paraphrase the engine docs in effects/amptremolo/AmpTremolo.h).
  static const char* at[AmpTremolo::kNumStyles] = {
      "optical -- the bulb/LDR style: a bulb-driven LDR chops the level cut-only, smoothed by an asymmetric one-pole (fast ~12 ms attack, slow ~50 ms release, lamp thermal lag) and shaped by a pow curve -- the chop digs in fast and eases out slow",
      "bias -- the bias-vary tube style: the LFO swings a tanh shaper's bias, scaled by depth; the wet is crossfaded by depth, so depth 0 is an exact unity pass-through",
      "harmonic -- the dual-band harmonic style: an LR4 ~600 Hz crossover splits the signal; the low band is cut by the LFO while the high band carries its inverted copy, summed -- the chop reads as harmonic motion rather than a level pump"};
  // UniMod's mode wave (2026-12; DISPLAY-ONLY grouping: Classic = Chorus/
  // Vibrato, Motion = Swirl/Deep, Character = Ensemble/Throb/Grit/Dark -- the
  // family menu in openModeMenu lists them in columns, the blurbs below in
  // ENUM ORDER). Zero-seed wave: no mode ever moves a knob -- the character
  // is engine-internal floors layered over the Chorus base.
  static const char* um[UniMod::kNumModes] = {
      // Classic:
      "chorus -- the original optical law, bit-identical: four cascaded phase shelves glide around a steady, warm chorus",
      "vibrato -- the original vibrato law, bit-identical: the same cells on a deeper intensity curve, the dry leg folded away -- pure pitch motion",
      // Motion:
      "swirl -- a second golden-ratio rate-offset LFO swirls the lamp drive, and a bias floor keeps the cells off-center from the first sample (Swirl overlays)",
      "deep -- the lamp rate halves in-mode (phase-continuous; stacks with /2), a deeper intensity curve and a bias floor give immediate timbre body",
      // Character:
      "ensemble -- static wide decorrelation: the L/R detune offsets and the modulation depth ride fixed floors, so the ensemble beats from the very first sample (Spread/Intensity overlay)",
      "throb -- an always-on amplitude pump (~2.5 Hz) breathes the wet level, engine-side makeup holds the average up; the burst starts at the peak",
      "grit -- unit-gain soft clipping on the feedback recirculation + a feedback floor + a gentle output stage: the loop saturates and the harmonics stack (Feedback overlays)",
      "dark -- the Tone control is capped toward dark and the lamp thermal response slows ~1.6x: darker, smoother sweeps (Tone overlays)"};
  static const char* vi[Vibrato::kNumModes] = {
      // Classic:
      "smooth sine wobble with a gentle high-frequency damping coloration -- the classic analog-style pedal vibrato",
      // Tape:
      "triangle walker under a slow wow plus a fast flutter plus a random drift -- a warped tape-style wobble with a dark tone floor",
      // Modern:
      "clean, fast, undamped sine with a 90-degree quadrature spread floor -- a tight, wide spin",
      // Random:
      "stepped sample-and-hold warble, smoothed -- a glitchy, wandering pitch drift"};
  static const char* ph[Phaser::kNumModes] = {
      // Classic:
      "smooth four-section sweep under a gentle ceiling -- the classic analog-style phaser",
      // Deep:
      "denser six-section sweep with a deep lower floor and a darker ceiling -- a thick, enveloping phase",
      // Modern:
      "fast, wide four-section sweep with an extended bright ceiling -- an aggressive whooshing phase",
      // Drift:
      "six-section sweep under a sample-and-hold random wander -- a slowly drifting, evolving phase"};
  static const char* aw[AutoWah::kNumModes] = {
      // Vowel:
      "pure bandpass with a resonance floor -- the classic vowel-ish cry that rides the pick",
      // Throat:
      "pure lowpass with a capped resonance -- a darker, throatier swell",
      // Quack:
      "bandpass + lowpass blend over a resting-cutoff floor -- a static funky cluck at a fixed vowel position",
      // Swell:
      "lowpass with an always-on slow-release floor -- every note blooms in automatically"};
  if (kind == "delay") return delay[juce::jlimit(0, 5, m)];
  if (kind == "springReverb") return sp[juce::jlimit(0, SpringReverb::kNumModes - 1, m)];
  if (kind == "oceanReverb") return oc[juce::jlimit(0, OceanReverb::kNumModes - 1, m)];
  if (kind == "studioChorus") return sc[juce::jlimit(0, StudioChorus::kNumModes - 1, m)];
  if (kind == "compressor") return comp[juce::jlimit(0, 4, m)];
  if (kind == "studioDelay") return sd[juce::jlimit(0, StudioDelay::kNumModes - 1, m)];
  if (kind == "overdrive") return od[juce::jlimit(0, Overdrive::kNumModes - 1, m)];
  if (kind == "rackreverb") return rr[juce::jlimit(0, RackReverb::kNumModes - 1, m)];
  if (kind == "rackDelay") return rd[juce::jlimit(0, RackDelay::kNumModes - 1, m)];
  if (kind == "tapeEcho") return te[juce::jlimit(0, TapeEcho::kNumModes - 1, m)];
  // EP Tape's modes (the 2026-12 wave: the three topologies Echo / Off /
  // SoundOnSound + the six appended character voicings -- display names +
  // blurbs only; the mode ints are the save contract and never move).
  // Engine truth from EpTapeRanges.h's mode comments.
  static const char* ep[EpTapeDSP::kNumModes] = {
      // Echo:
      "the classic single-echo tape delay: the record stage writes the tape rings, the read head returns them through the tone bank, and Feedback (0-100 %) sets the repeats (self-oscillation near 50 %)",
      // Preamp (the engine slot is "Off"):
      "the delay out of the circuit: the preamp + tape-colour stage only (the record write is gated off; the rings drain)",
      // SoundOnSound:
      "the looping tape-recorder topology: the wet return additionally writes into a ~20 s loop whose passes attenuate ~1 dB each (Feedback not operative here)",
      // Studio:
      "clean / modern / wideband: a touch of top end, a calmer transport, no added wear",
      // Vintage:
      "darker and warmer with more wear character: an aged transport wobble, a lifted low end, a rolled-off top",
      // Worn:
      "a damaged tape: heavy jitter, dropouts and hiss, a dark worn head gap",
      // Slap:
      "tight / bright / short-throw: a fresh forward transport with minimal wobble",
      // Dub:
      "deep, dark, max-feedback washes: heavy repeats through a darkened tone bank",
      // Cosmic:
      "ambient cosmic echo: heavy wow and flutter, a lifted noise bed, long dreaming tails",
      // Punch:
      "mid-forward, snappy, tight-decay aggression: a lifted midrange with a tight fresh transport and dark, short repeats"};
  if (kind == "eptape")
    return juce::String(juce::CharPointer_UTF8(
        ep[juce::jlimit(0, EpTapeDSP::kNumModes - 1, m)]));
  if (kind == "bbdDelay") return bd[juce::jlimit(0, BbdDelay::kNumModes - 1, m)];
  if (kind == "juneChorus") return jc[juce::jlimit(0, JuneChorus::kNumModes - 1, m)];
  if (kind == "bbdChorus") return bc[juce::jlimit(0, BbdChorus::kNumModes - 1, m)];
  // C-1 Chorus's eight-mode character axis (the 2026-12 wave: the Chorus
  // family 0/2/3/4 + the Vibrato family 1/5/6/7 -- display names + blurbs
  // only; the mode ints are the save contract and never move).
  static const char* c1[C1Chorus::kNumModes] = {
      // Chorus:
      "chorus -- the classic 512-stage BBD ensemble: modulated delay voices + analog preamp saturation",
      // Vibrato:
      "vibrato -- pure pitch modulation from the same BBD engine: no ensemble thickening",
      // Ensemble:
      "ensemble -- the chorus plus a second, slightly detuned voice read from the same modulated line",
      // Wide:
      "wide -- the left and right modulation run a quarter-cycle apart for a broader, decorrelated image",
      // Warped:
      "warped -- a second modulator at a golden-ratio rate wanders under the primary sweep for evolving motion",
      // Spin:
      "spin -- quadrature pitch modulation: the channels' motion is a quarter-cycle apart (sine / cosine)",
      // Swell:
      "swell -- half-rate vibrato with a guaranteed depth floor: a slow, always-present swell",
      // Random:
      "random -- stepped sample-and-hold pitch wander, smoothed so the steps never zipper"};
  if (kind == "c1Chorus") return c1[juce::jlimit(0, C1Chorus::kNumModes - 1, m)];
  if (kind == "ampTremolo") return at[juce::jlimit(0, AmpTremolo::kNumStyles - 1, m)];
  if (kind == "uniMod") return um[juce::jlimit(0, UniMod::kNumModes - 1, m)];
  if (kind == "vibrato") return vi[juce::jlimit(0, Vibrato::kNumModes - 1, m)];
  if (kind == "phaser") return ph[juce::jlimit(0, Phaser::kNumModes - 1, m)];
  if (kind == "autowah") return aw[juce::jlimit(0, AutoWah::kNumModes - 1, m)];
  // FET Compressor: the eight circuit variations (engine-truth blurbs --
  // FetCompressor::circuitModeBlurb is the single source).
  if (kind == "fetCompressor")
    return juce::String(FetCompressor::circuitModeBlurb(
        juce::jlimit(0, FetCompressor::kNumCircuitModes - 1, m)));
  return rev[juce::jlimit(0, 5, m)];
}

// Stress-8's two header axes, one hover line per menu row (the modeBlurb
// law: the bottom help line must change per entry). COLOR = the 6 saturation
// characters (stress8AudioMode), DYNAMICS = the 5 gain-computer laws
// (stress8DynamicsMode); engine truth from Stress8DSP's shaper + gain-law
// tables. The openModeMenu axisItem lambda attaches these as
// ContextMenu::Item::helpText (the Rack Delay makeItem pattern). The em
// dashes are UTF-8: decode through CharPointer_UTF8 -- the bare
// juce::String(const char*) ctor is ASCII-only and mojibakes them on the
// Windows hint bar (the pullCabinetPreview CharPointer_UTF8 law, m03344).
static juce::String stress8AxisBlurb(const std::string& axisParam, int m) {
  static const char* color[Stress8DSP::kNumAudioModes] = {
      "No shaper stage — pure gain reduction, zero coloration and zero latency",
      "Asymmetric tanh drive — a squared bias makes second-harmonic warmth dominate",
      "Symmetric tanh clipping — odd-order harmonics, tighter and more aggressive",
      "Crossover-crackle saturation — aggressive odd/even clipping",
      "Hysteresis-style core saturation — even-order thickness; the low end lifts when quiet and sags under drive",
      "Smooth fifth-order saturation — dense odd-harmonic color under a soft limit and a stabilizing smoother"};
  static const char* dyn[Stress8DSP::kNumDynamicsModes] = {
      "Classic feedforward compression — smooth, transparent gain reduction with a soft knee",
      "Fast attack-and-recovery clamping — a tight knee snaps transients down and back",
      "Program-dependent release — the deeper the reduction, the slower the recovery; an optical-style glide",
      "Upward compression — quiet passages lifted, loud parts untouched",
      "A slow 0.5 Hz LFO modulates the envelope speeds — the gain breathes with a gentle pump"};
  if (axisParam == "stress8DynamicsMode")
    return juce::String(juce::CharPointer_UTF8(
        dyn[juce::jlimit(0, Stress8DSP::kNumDynamicsModes - 1, m)]));
  return juce::String(juce::CharPointer_UTF8(
      color[juce::jlimit(0, Stress8DSP::kNumAudioModes - 1, m)]));
}

// The Detector knob's per-detent hover line (the studioReverbSpaceTooltip
// pattern: the house hover tooltip IS the component's help text, so the knob
// carries the one-liner for the detent it is CURRENTLY set to; the
// rebuildStripKnobs + updateStripKnobValues both-places rule keeps it in
// step). Engine truth: the stress8DetectorMode help text + Stress8DSP's
// detector path.
static juce::String stress8DetectorTooltip(int detent) {
  static const char* t[Stress8DSP::kNumDetectorModes] = {
      "Clean — full-band detection; the detector listens to everything, flat",
      "SC HPF 100Hz — a 100 Hz high-pass on the sidechain; heavy lows trigger less",
      "Band Emph 6kHz — a +6 dB presence peak at 6 kHz in the detector; cymbals and shine steer the gain",
      "Both — the sidechain high-pass and the presence peak together; lows eased, brightness weighted",
      "SC LPF — a 250 Hz low-pass on the sidechain; bass-heavy triggers, bright material passes",
      "RMS — the envelope follows the signal's energy, not its peaks; smoother metering",
      "M/S — mid/side detection with a gain per side; a side transient no longer ducks the mid",
      "Feedback — the detector taps the post-gain output; an auto-leveling law that settles gentler"};
  // UTF-8 decode law (see stress8AxisBlurb): the table's em dashes are
  // multi-byte; the ASCII-only juce::String(const char*) ctor mojibakes them.
  return juce::String(juce::CharPointer_UTF8(
      t[juce::jlimit(0, Stress8DSP::kNumDetectorModes - 1, detent)]));
}

// Amp Spring's three header axes, one hover line per menu row (the
// stress8AxisBlurb law): TANK = the 8 spring-tank characters
// (ampSpringModel), MIX = the 3 wet-path topologies (ampSpringMixMode),
// PREAMP = the 5 voices (ampSpringPreampType -- the strings from
// AmpSpringRanges.h's single spelling; the tile's PREAMP menu reads the
// same table); engine truth from AmpSpringRanges.h's name tables +
// AmpSpringDSP's tank cascade. The openModeMenu axisItem lambda attaches
// these as ContextMenu::Item::helpText. ASCII-only copy, still decoded
// through CharPointer_UTF8 -- the house UTF-8 law keeps ONE decode path for
// every blurb table.
static juce::String ampspringAxisBlurb(const std::string& axisParam, int m) {
  static const char* tank[AmpSpringDSP::kNumModels] = {
      "snappy and quick: a bright, slightly grainy attack over one clear mid ring",
      "dark and dense: a deep low-mid ring under stacked low-passes, the quickest HF fade",
      "mid-focused and ringing: a strong metallic mid ring over a supporting lower one",
      "honky and aggressive: barking midrange, spitty transients",
      "smooth and rounded: a soft attack blooming into the deepest, creamiest tail",
      "sparkling and glassy: the brightest, most hi-fi tank, the widest air and image",
      "dark and low-mid heavy: a lush, rounded bloom under warm low-mid rings",
      "warm and smooth: broad soft mid rings under a gentle top, the softest attack"};
  static const char* mix[AmpSpringDSP::kNumMixModes] = {
      "the preamp distortion path only: the tank, pre-delay and ducking stages are bypassed",
      "the spring-tank reverb: the classic wet path",
      "the spring tank with envelope ducking: the wet ducks under the dry signal"};
  if (axisParam == "ampSpringMixMode")
    return juce::String(juce::CharPointer_UTF8(
        mix[juce::jlimit(0, AmpSpringDSP::kNumMixModes - 1, m)]));
  if (axisParam == "ampSpringPreampType")
    return juce::String(
        juce::CharPointer_UTF8(ampspring::asPreampTypeBlurb(m)));
  return juce::String(juce::CharPointer_UTF8(
      tank[juce::jlimit(0, AmpSpringDSP::kNumModels - 1, m)]));
}

// EP Tape's two header axes, one hover line per menu row (the
// stress8AxisBlurb law): MODE = the 3 tape topologies (epTapeMode), PREAMP =
// the 2 record-stage characters (epTapePreampType); engine truth from
// EP Tape's ERASE momentary is HIDDEN (the 2026-12 UI tweak wave): the engine's
// erase() + the epTapeErase action arm stay -- flip this to true (and restore
// the header-slot layout in layoutStripKnobs) to bring the button back.
static constexpr bool kEpTapeShowErase = false;

// EpTapeRanges.h's mode/preamp comments + EpTapeDSP's stage tables. The
// openModeMenu axisItem lambda attaches these as ContextMenu::Item::helpText.
// ASCII-only copy, still decoded through CharPointer_UTF8 -- the house UTF-8
// law keeps ONE decode path for every blurb table.
static juce::String eptapeAxisBlurb(const std::string& axisParam, int m) {
  static const char* mode[eptape::kEpNumModes] = {
      "the classic single-echo tape delay: record, playback through the tone bank, Feedback (0-100 %) sets the repeats",
      "Preamp: the delay out of the circuit -- preamp + tape colour only (the rings drain)",
      "the looping tape-recorder topology: the wet return writes into a ~20 s loop (Feedback not operative)",
      "clean / modern / wideband: a touch of top end, a calmer transport, no added wear",
      "darker and warmer with more wear character: an aged transport wobble, a lifted low end, a rolled-off top",
      "a damaged tape: heavy jitter, dropouts and hiss, a dark worn head gap",
      "tight / bright / short-throw: a fresh forward transport with minimal wobble",
      "deep, dark, max-feedback washes: heavy repeats through a darkened tone bank",
      "ambient cosmic echo: heavy wow and flutter, a lifted noise bed, long dreaming tails",
      "mid-forward, snappy, tight-decay aggression: a lifted midrange, a tight transport and dark, short repeats"};
  static const char* pre[eptape::kEpNumPreampTypes] = {
      "the brighter front end: ~2.2 kHz pre-emphasis into an asymmetric soft clip",
      "the darker, softer stage: gentler symmetric saturation with a warmer low-mid bend",
      "tight lows with a fast aggressive clip and a mid-range crunch",
      "soft saturation with gentle compression and a rolled-off top",
      "transparent and high-headroom: the knee barely engages",
      "hard-edged dirty: the lowest knee and the brightest lift",
      "hi-fi wideband with subtle glue: a light knee and a touch of lift",
      "thick low-mid weight through saturation density (the Bass knob owns the literal low end)",
      "extended shimmering top: an air-band presence shelf above 6.5 kHz"};
  if (axisParam == "epTapePreampType")
    return juce::String(juce::CharPointer_UTF8(
        pre[juce::jlimit(0, eptape::kEpNumPreampTypes - 1, m)]));
  return juce::String(juce::CharPointer_UTF8(
      mode[juce::jlimit(0, eptape::kEpNumModes - 1, m)]));
}

// The reverb TYPE row's blurb (mode 5's six subtypes carry their own;
// the other modes' single self-type reuses the mode character).
static juce::String reverbTypeBlurb(int m, int t) {
  static const char* b[Reverb::kNumModes] = {
      "dense flat-plate body -- deep low-mid sustain, bright early slap, huge smooth tail",
      "single-can spring tank -- crisp metallic boing, high bite, long shimmer tail",
      "small room -- fast early set, short decay, drier than it looks",
      "open stone chamber -- tight body, long bright tail, LF blooming off",
      "concert hall -- slow to build, long and wide, low end hangs"};
  static const char* dig[6] = {
      "clean comb field -- flat to the top, dense, even repeats (digital)",
      "single-can spring tank -- crisp metallic boing, high bite, long shimmer tail",
      "dense flat-plate body -- deep low-mid sustain, bright early slap, huge smooth tail",
      "small room -- fast early set, short decay, drier than it looks",
      "open stone chamber -- tight body, long bright tail, LF blooming off",
      "concert hall -- slow to build, long and wide, low end hangs"};
  if (m == 5) return juce::String(dig[juce::jlimit(0, 5, t)]);
  return juce::String(b[juce::jlimit(0, Reverb::kNumModes - 1, m)]);
}

// The mode+type's short cycler face name (the gallery's compact type-name
// table, mirrored here so the strip stays self-contained).
static const char* reverbTypeName(int m, int t) {
  static const char* digTypes[6] = {"DIG", "SPR", "PLT", "SML", "CHM", "HAL"};
  m = juce::jlimit(0, Reverb::kNumModes - 1, m);
  if (m == 5) return digTypes[juce::jlimit(0, 5, t)];
  static const char* self[Reverb::kNumModes] = {"DAT", "SPR", "SML", "CHM", "HAL", "DIG"};
  return self[m];
}


juce::String ellipsize(const juce::String& in, const juce::Font& f, float maxW) {
  const juce::String dots = juce::String::fromUTF8("\xe2\x80\xa6");
  juce::String s = in;
  if (juce::GlyphArrangement::getStringWidth(f, s) <= maxW) return s;
  while (s.isNotEmpty() &&
         juce::GlyphArrangement::getStringWidth(f, s + dots) > maxW)
    s = s.dropLastCharacters(1);
  return s + dots;
}

// One square's presentation state (re-solved from the live lane on every
// refresh; never a chain pointer).
struct CellState {
  bool has = false;
  bool insert = true;
  bool effect = false;
  juce::String kind;  // effectKind — drives colour + icon
  // Per-kind mode (delay/comp/reverb subtype) — the icon re-resolves when
  // the user cycles the mode (plate reverb -> digital reverb changes the
  // cell face; m02397).
  int delayMode = 0;
  int compMode = 0;
  int reverbMode = 0;
  int overdriveMode = 0;  // the 12-pedal drive multimeter: the icon re-resolves
                          // (distortion/fuzz/overdrive face) on a mode cycle.
  int retroReverbMode = 0;  // the 28-mode vintage-verb reverb: the icon is a
                            // fixed reverb face (the mode only changes the DSP).
  int studioReverbMode = 0;  // the 25-voice studio reverb: the icon is a fixed
                             // reverb face (the mode only changes the DSP).
  int rackReverbMode = 0;    // the 5-preset 80s rack reverb: the icon is a fixed
                             // reverb face (the mode only changes the DSP).
  // Tone-block classification (NAM/IR + gear) — the cell face is type-based:
  // pedal NAM -> overdrive, other NAM -> amp, IR -> speaker (m02397).
  // `tone` distinguishes tone blocks from effects: `kind` carries `effectKind`
  // which defaults to "delay" for tones, so `s.kind == "tone"` is never true.
  bool tone = false;
  bool toneIsIr = false;
  bool toneIsPedal = false;
  juce::String title;
  bool active = true;
  bool presetEmpty = false;  // the whole lane is empty/insert slots
};

// A lane is "preset empty" when it carries no real block (inserts only) —
// the grid then shows the hover "add" squares in every slot.
bool presetEmpty(const std::vector<ChainItem>& lane) {
  for (const auto& it : lane)
    if (!it.isInsert) return false;
  return true;
}

const char* kindSvg(const juce::String& k) {
  if (k == "delay") return custom_icons::kFxDelay;
  if (k == "tapeEcho") return audio_icons::kSeDelayNode;  // the SE-style tape-echo delay art
  if (k == "eptape") return custom_icons::kFxEpTape;  // the dedicated tape-echo faceplate glyph
  if (k == "studioDelay") return audio_icons::kDelayNode;  // the concentric-arc delay art (m02706: the -Node unit read as a face)
  if (k == "chorus") return custom_icons::kFxChorus;
  if (k == "tremolo") return custom_icons::kFXTremolo;
  if (k == "ampTremolo") return custom_icons::kFxAmpTremolo;  // the cab + pulse-bars glyph
  if (k == "compressor") return custom_icons::kFxCompressor;
  if (k == "fetCompressor") return audio_icons::kFetCompressorNode;  // the FET-compressor node art (same as the COMP FET mode)
  if (k == "studioCompressor") return custom_icons::kFxCompressor;  // the generic compressor art (8-character studio comp)
  if (k == "reverb") return custom_icons::kFxReverb;
  if (k == "springReverb") return custom_icons::kFxSpringReverb;
  if (k == "ampspring") return custom_icons::kFxAmpSpring;  // the spring-in-a-tank faceplate glyph
  if (k == "oceanReverb") return custom_icons::kFxOceanReverb;  // the curling ocean-wave art
  if (k == "cabinet") return custom_icons::kFxConv;  // reuses the conv node icon
  if (k == "wave") return custom_icons::kFxWave;
  if (k == "volume") return custom_icons::kFxVolume;
  if (k == "tone") return custom_icons::kFxTone;
  return custom_icons::kFxDelay;
}

// The cell square's icon: two-tone pedal artwork in its LOW-DETAIL node-
// view variant (AudioIcons.h *Node, the library set is for large renders)
// where the kind has it (including the type-based amp/pedal/speaker faces
// for tones), else the single-tone kind glyph. The mode ints come from the
// LIVE block state so cycling e.g. plate -> digital reverb changes the cell
// face (m02397).
const char* cellAudioSvg(const CellState& s) {
  if (s.kind == "overdrive") return overdriveNodeIconFor(s.overdriveMode);
  if (const char* svg = audioNodeIconFor(effectKindFromString(s.kind), s.delayMode,
                                         s.compMode, s.reverbMode))
    return svg;
  return nullptr;
}

// TONE cell: type-based face. Pedal NAM captures get the overdrive pedal
// (the closest stompbox art), every other NAM the amp face, IRs the
// speaker/cab face (user m02397). Node variants (m02584: strip cells read
// the simplified bodies).
const char* cellToneSvg(const CellState& s) {
  if (s.toneIsIr) return audio_icons::kIrSpeakerNode;
  if (s.toneIsPedal) return audio_icons::kOverdriveNode;
  return audio_icons::kAmpNode;
}

}  // namespace

// The empty-slot add menu (the shared 7-category table,
// core/AddMenuCategories.h): the SAME tree the gallery's AddTile menu
// builds; the leaves carry the kind table's bare label + the NODE artwork
// for the kind (nodeKindIcon), so a row and the node it creates show the
// same icon.
std::vector<ContextMenu::Item> NodeView::addMenuItems(
    const std::function<void(const std::string&)>& onAdd) {
  std::vector<ContextMenu::Item> items;
  for (const auto& cat : t3k::ui::effectMenuCategories()) {
    ContextMenu::Item c;
    c.label = cat.label;
    c.help = cat.help;
    for (const auto& spec : cat.kinds) {
      ContextMenu::Item leaf;
      leaf.label = Model::paletteLabel(spec.kind);
      leaf.help = spec.help;
      leaf.svg = t3k::ui::nodeKindIcon(spec.kind);
      leaf.onSelect = [kind = spec.kind, onAdd] { onAdd(kind); };
      c.submenu.push_back(std::move(leaf));
    }
    items.push_back(std::move(c));
  }
  return items;
}

// Static drag-cursor state (declared on NodeView; the anonymous namespace
// above is NOT an enclosing namespace, so the definition lives here).
juce::MouseCursor NodeView::g_savedCursor;
bool NodeView::g_dragCursorWasSet = false;
bool NodeView::g_e2eReleaseButton = false;

// ---------------------------------------------------------------- NodeCell

class NodeView::NodeCell : public juce::Component {
public:
  NodeCell(NodeView& v, int i) : v_(v), i_(i) {
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
    setHelpText(help::text(help::Key::node));
  }

  int index() const { return i_; }

  void update(CellState s) {
    state_ = s;
    // Hover tooltip (near the mouse) + the bottom hint bar both read this
    // component's help text (HintBus walks up from the event component).
    setHelpText(s.has && !s.insert
                    ? juce::String(s.title) + (s.active ? juce::String{} : " (powered off)")
                    : (s.has ? help::text(help::Key::nodeEmptySlot) : juce::String{}));
    repaint();
  }

  CellState state() const { return state_; }

  void menuSelected(int menuIndex) {
    // Reserved for a future per-cell menu state; the action sheet keeps its
    // own items (see openMenu).
    (void)menuIndex;
  }

  // Shot helper: open this cell's menu, then (if submenuIndex >= 0) open the
  // category at that index's submenu -- the deterministic stand-in for a real
  // right-click + hover, so the add-menu's centring can be pixel-verified.
  void openMenuForShot(int submenuIndex) {
    // runDispatchLoopUntil is only compiled in when JUCE allows modal loops
    // (JUCE_MODAL_LOOPS_PERMITTED, =1 for the testbed targets, =0 on the
    // Windows main-plugin build) -- this helper is shot-only, so a no-op
    // dispatch is fine where the loop is unavailable.
    auto dispatch = [](int ms) {
#if JUCE_MODAL_LOOPS_PERMITTED
      juce::MessageManager::getInstance()->runDispatchLoopUntil(ms);
#else
      (void)ms;
#endif
    };
    openMenu(getLocalBounds().getCentre());
    dispatch(100);
    if (submenuIndex < 0) return;
    if (auto* menu = menu_.get()) {
      if (auto* row = dynamic_cast<t3k::ui::MenuRow*>(menu->getChildComponent(submenuIndex)))
        if (row->onClick) row->onClick();
      dispatch(100);
    }
  }

private:
  NodeView& v_;
  int i_;
  CellState state_;
  DelayedCall hold_;
  juce::Point<int> pressAt_;
  bool suppressClickUntilMs_ = 0;
  bool hover_ = false;
  std::unique_ptr<ContextMenu> menu_;

  void openMenu(juce::Point<int> at) {
    suppressClickUntilMs_ = juce::Time::currentTimeMillis() + kSuppressClickMs;
    if (auto* old = menu_.release()) {
      old->close();
      juce::MessageManager::callAsync([old] { delete old; });
    }
    const auto* b = v_.modelRef().blockAt(i_);
    std::vector<ContextMenu::Item> items;
    if (b == nullptr || b->isInsert) {
      // m00157 item 11: an insert carries the add list — the shared
      // 7-category tree (same table as the gallery's AddTile menu).
      const int idx = i_;
      items = addMenuItems([this, idx](const std::string& kind) {
        v_.addIntoCell(idx, kind);
      });
    } else {
      items.push_back({state_.active ? "Power: off" : "Power: on", Icon::Power,
                       help::Key::blockPower,
                       [id = b->blockId, this] { v_.togglePower(id); }, false});
      // m00157 item 11: tone (NAM) nodes lost Remove when the effect-only
      // guard was written — EVERY populated node carries it.
      items.push_back({"Remove", Icon::Trash2, help::Key::removeBlock,
                       [id = b->blockId, this] {
                         v_.hostServices().chain.removeBlock(id);
                       },
                       false});
    }
    menu_ = std::make_unique<ContextMenu>(std::move(items));
    menu_->openAtPoint(*this, at);
  }

  void mouseDown(const juce::MouseEvent& e) override {
    pressAt_ = e.getPosition();
    if (e.mods.isPopupMenu() && !e.source.isTouch()) {
      openMenu(e.getPosition());
      return;
    }
    if (juce::Time::currentTimeMillis() < suppressClickUntilMs_) {
      hold_.cancel();
      return;
    }
    if (e.source.isTouch()) {
      hold_.start(kMenuHoldMs,
                  [this, at = e.getPosition()] { openMenu(at); });
    } else {
      // A mouse hold (no travel) becomes the lane drag after kHoldMs.
      hold_.start(kHoldMs, [this] { v_.beginCellDrag(*this, pressAt_); });
    }
  }

  void mouseDrag(const juce::MouseEvent& e) override {
    if (v_.isDragging()) {
      v_.cellDragMove(*this, v_.getLocalPoint(e.eventComponent, e.getPosition()).toFloat());
      return;
    }
    const auto travel = e.getPosition() - pressAt_;
    if (std::abs(travel.x) > kDragTravel || std::abs(travel.y) > kDragTravel) {
      hold_.cancel();
      v_.beginCellDrag(*this, pressAt_);
    }
  }

  void mouseUp(const juce::MouseEvent& e) override {
    hold_.cancel();
    // The LEFT release ends the lane drag (commit, or off-grid cancel). A
    // RIGHT release — the menu press of a mid-drag context menu (m06828-2)
    // — must NOT touch it. (mouseWasClicked() cannot decide this: it is
    // false on ANY up event, button up by definition.)
    if (v_.isDragging()) {
      // A LEFT release ends the drag (commit, or off-grid cancel); a RIGHT
      // release is the menu press of a mid-drag context menu (m06828-2).
      // Synthetic e2e events carry no usable button state, so the e2e
      // handler stamps the release button here (default left).
      if (!g_e2eReleaseButton)
        v_.cellDragEnd(*this);
      return;
    }

    if (juce::Time::currentTimeMillis() < suppressClickUntilMs_) return;
    if (!e.mouseWasClicked()) return;
    const auto* b = v_.modelRef().blockAt(i_);
    if (b == nullptr || b->isInsert)
      openMenu(e.getPosition());  // empty square: add menu
    else
      v_.selectCell(b->blockId);
  }

  void mouseDoubleClick(const juce::MouseEvent&) override {
    const auto* b = v_.modelRef().blockAt(i_);
    if (b != nullptr && !b->isInsert)
      v_.togglePower(b->blockId);
  }

  void mouseEnter(const juce::MouseEvent&) override {
    if (!hover_) {
      hover_ = true;
      repaint();
    }
  }

  void mouseExit(const juce::MouseEvent&) override {
    if (hover_) {
      hover_ = false;
      repaint();
    }
  }

  void paint(juce::Graphics& g) override {
    CellState s = state_;
    const int square = v_.cellSquare();
    const auto cell = getBounds();
    const auto sq = juce::Rectangle<float>(
        (cell.getWidth() - square) / 2.0f, 0.0f, (float)square, (float)square);
    const bool selected =
        s.has && !s.insert && !v_.modelRef().selectedId.empty() &&
        v_.modelRef().blockAt(i_) != nullptr &&
        v_.modelRef().blockAt(i_)->blockId == v_.modelRef().selectedId;

    // Empty lane slot: invisible by default (a mid-lane gap is a TRUE gap —
    // a continuous line through it, no square, until the mouse arrives —
    // m03708); a quiet dashed "add" hint ONLY on hover (or a wholly empty
    // lane). An insert is NOT a tone block (it read "tone" on the readout
    // and looked like an empty orange block — m02657). Transparent, so the
    // signal line shows through.
    if (!s.has || s.insert) {
      if (hover_ || s.presetEmpty) {
        // Opaque fill on hover: the signal line must not show through the
        // gap square (batch-3 m04252 item 3).
        if (hover_)
          paint::fill(g, sq, 8.0f, theme::kPanelBg);
        paint::dashedBorder(g, sq, 8.0f, theme::kMuted.withAlpha(0.5f), 1.5f);
        Icons::draw(g, Icon::Plus, sq.reduced(9.0f),
                    theme::kMuted.withAlpha(0.6f));
      }
    } else {
      // Effect / tone square: kind-colour border + block icon. Active blocks
      // get an opaque fill (the signal line stops at their edges); power-off
      // blocks stay transparent so the line runs THROUGH them.
      if (s.active) paint::fill(g, sq, 8.0f, theme::kSurface);
      // Tone blocks colour by capture type (m02397): pedal NAMs orange
      // (distortion/stompbox), every other tone red (amps/preamps/cabs/IRs);
      // the built-in effects keep their kind colour. (Tones carry kind
      // "delay" by default — never trust Model::kind for their border.)
      const juce::Colour borderColour =
          s.tone ? (s.toneIsPedal ? juce::Colour(230, 126, 34) : juce::Colour(220, 80, 70))
                 : Model::kind(s.kind).colour;
      paint::border(g, sq, 8.0f,
                    borderColour.withAlpha(s.active ? 1.0f : 0.35f), 2.0f);
      const juce::Colour iconColour =
          s.active ? juce::Colours::white : theme::kMuted.withAlpha(0.5f);
      const char* audioSvg =
          s.tone ? cellToneSvg(s) : cellAudioSvg(s);
      if (audioSvg != nullptr)
        Icons::drawTinted(g, audioSvg, sq.reduced(5.0f), iconColour, theme::kSurface);
      else
        Icons::draw(g, kindSvg(s.kind), sq.reduced(5.0f), iconColour);
    }

    if (selected)
      paint::border(g, sq.reduced(3.0f), 6.0f, theme::kHighlight, 2.0f);

    // Label under the square (suppressed for a hidden empty slot; a gap's
    // "add" label is hover-only, matching the dashed square — m03708).
    const bool gapShowing =
        !s.has || s.insert ? (hover_ || s.presetEmpty) : s.has;
    if (s.has || hover_ || s.presetEmpty) {
      juce::Font f = labelFont();
      const bool gap = !s.has || s.insert;  // an insert is an empty slot
      if (gap && !gapShowing) return;
      juce::String t = gap ? juce::String("add") : s.title;
      if (!gap && !s.active) t = t + "  (off)";
      const juce::Rectangle<int> label(
          cell.getX() + 2, cell.getBottom() - Row::kLabelH, cell.getWidth() - 4,
          Row::kLabelH);
      paint::text(
          g, ellipsize(t, f, (float)label.getWidth()), label, f,
          s.has ? (s.active ? theme::kWhite : theme::kMuted.withAlpha(0.6f))
                : theme::kMuted.withAlpha(0.6f),
          juce::Justification::centred);
    }
  }
};

// --------------------------------------------------------------- DropGlow
// The drag's target-cell glow (m06356): a SOFT radial wash in the DRAGGED
// effect's own border colour, so same-icon drags stay distinguishable (the
// reflowed grid is the location preview; the ghost shows the dragged block;
// this shows WHICH block is moving, in ITS colour). It is an overlay-layer
// child, like the Ghost — NodeView's own paint sits UNDER its children, so
// a paint-side glow over an occupied cell would be covered by it.
class NodeView::DropGlow : public juce::Component {
public:
  void setGlowColour(juce::Colour c) {
    colour_ = c;
    repaint();
  }

  void paint(juce::Graphics& g) override {
    if (colour_.isTransparent()) return;
    const auto ring = getLocalBounds().toFloat().reduced(3.0f);
    // Soft wash in the dragged block's own border colour (m06356):
    // 40% fill + 2px border — a gentle halo, not a hard ring.
    g.setColour(colour_.withAlpha(0.30f));
    g.fillRoundedRectangle(ring, 7.0f);
    g.setColour(colour_.withAlpha(0.70f));
    g.drawRoundedRectangle(ring, 7.0f, 1.5f);
  }

private:
  juce::Colour colour_;
};

// ------------------------------------------------------------------- Ghost

class NodeView::Ghost : public juce::Component {
public:
  explicit Ghost(juce::Image image) : image_(std::move(image)) {
    setSize(image_.getWidth(), image_.getHeight());
    setInterceptsMouseClicks(false, false);
    // m03710: the gallery's drag is the reference — the tile travels OPAQUE
    // (the gallery's own kDragGhostOpacity ghost is 0.75 because the faded
    // original stays under it; here the source slot VACATES via
    // fillCellsFrom, so the ghost carries the full opacity).
    setAlpha(1.0f);
  }

  void paint(juce::Graphics& g) override { g.drawImageAt(image_, 0, 0); }

private:
  juce::Image image_;
};

// --------------------------------------------------------------- NodeStrip

class NodeView::NodeStrip : public juce::Component {
public:
  explicit NodeStrip(NodeView& v)
      : v_(v),
        // Echo Boost header strip: the Tone + Style CycleToggle cycle strips
        // (the gallery tile's widgets, same 10-px mono / 1-px pad metrics --
        // EffectTile.cpp); the Link toggle would ride tapA_ (the bbdChorus
        // Clean pattern) but is hidden for now (kEchoBoostShowLink false).
        // Hidden by default; the echoBoost branch of refreshModeLine owns them.
        ebTone_({"Dark", "Mid", "Brt"}, 10.0f, 1),
        ebStyle_({"Vint", "Mod", "Hifi"}, 10.0f, 1),
        // Imperator + Timotheos header strips: the Clip (Open|Soft|Hard) +
        // Supply (9V|12V|18V) CycleToggle cycle strips (the gallery tile's
        // widgets, same metrics -- EffectTile.cpp). The two blocks share the
        // members (identical labels; refreshModeLine re-wires per kind).
        // Hidden by default; the imperator/timotheos branch of
        // refreshModeLine owns them.
        clipToggle_({"Open", "Soft", "Hard"}, 10.0f, 1),
        supplyToggle_({"9V", "12V", "18V"}, 10.0f, 1),
        // NAM Amp header strip: the Fitted/Static voicing CycleToggle (the
        // tone-stack selector's mode axis; Generic hides it -- the NAM branch
        // of refreshModeLine owns visibility). Same gallery-tile metrics as
        // the strips above.
        tsModeToggle_({"Fitted", "Static"}, 10.0f, 1),
        // Studio Compressor header strip: the None/Stan/HQ latency-mode
        // CycleToggle (the imperator Clip pattern, same metrics). Hidden by
        // default; the studioCompressor branch of refreshModeLine owns it.
        scLatencyToggle_({"None", "Stan", "HQ"}, 10.0f, 1),
        // Auto Wah header strip: the Up/Down direction CycleToggle (the
        // studioCompressor latency pattern, same dense metrics). Hidden by
        // default; the autowah branch of refreshModeLine owns it.
        awDirToggle_({"Up", "Down"}, 10.0f, 1) {
    addAndMakeVisible(name_);
    modeB_.onClick = [this] { v_.openModeMenu(); };
    addAndMakeVisible(modeB_);
    presetB_.onClick = [this] { v_.openPresetMenu(); };
    addAndMakeVisible(presetB_);
    presetB_.setVisible(false);
    presetNameB_.onClick = [this] { v_.openPresetRename(); };
    addAndMakeVisible(presetNameB_);
    presetNameB_.setVisible(false);
    savePresetB_.setButtonText("Save");
    savePresetB_.onClick = [this] { v_.saveCurrentPreset(); };
    addAndMakeVisible(savePresetB_);
    savePresetB_.setVisible(false);
    deletePresetB_.setButtonText("Delete");
    deletePresetB_.onClick = [this] { v_.deleteCurrentPreset(); };
    addAndMakeVisible(deletePresetB_);
    deletePresetB_.setVisible(false);
    // Studio ReVerb only: the Normal/Ambient space-size toggle on the mode
    // line (0 = Normal guitar-sized, 1 = Ambient full space).
    spaceB_.setClickingTogglesState(true);
    spaceB_.onClick = [this] { v_.stripSpaceToggle(); };
    addAndMakeVisible(spaceB_);
    spaceB_.setVisible(false);
    addAndMakeVisible(ebTone_);
    ebTone_.setVisible(false);
    addAndMakeVisible(ebStyle_);
    ebStyle_.setVisible(false);
    addAndMakeVisible(clipToggle_);
    clipToggle_.setVisible(false);
    addAndMakeVisible(supplyToggle_);
    supplyToggle_.setVisible(false);
    addAndMakeVisible(tsModeToggle_);
    tsModeToggle_.setVisible(false);
    addAndMakeVisible(scLatencyToggle_);
    scLatencyToggle_.setVisible(false);
    addAndMakeVisible(awDirToggle_);
    awDirToggle_.setVisible(false);
    // Studio Compressor + FET Compressor faces: the GR bar (the gallery
    // tile's GrMeter widget) rides the header's mode-line free right side;
    // only those kinds reveal it (refreshModeLine's default hide + the
    // studioCompressor and fetCompressor branches).
    // One widget for every selection: setId repoints it at the selected
    // block's store id.
    grMeter_ = std::make_unique<GrMeter>(v_.services_.meters, juce::String());
    addAndMakeVisible(*grMeter_);
    grMeter_->setVisible(false);
    typeB_.onClick = [this] { v_.openTypeMenu(); };
    addAndMakeVisible(typeB_);
    addAndMakeVisible(power_);
    addAndMakeVisible(remove_);
    hide_.onClick = [this] { v_.hideStrip(); };
    addAndMakeVisible(hide_);
    addAndMakeVisible(convPlot_);
    convPlot_.setVisible(false);
    addAndMakeVisible(convIr_);
    convIr_.setVisible(false);
    addAndMakeVisible(cabPlotB_);
    cabPlotB_.setVisible(false);
    addAndMakeVisible(cabIrB_);
    cabIrB_.setVisible(false);
    // The strip's IR / align / export buttons are KIND-AWARE: the same
    // button loads a conv IR, cabinet IR slot 1, a NAM preset, or toggles
    // the cabinet phase-align (the dispatch looks up the current block's
    // kind at click time — user m02510, the cabinet rework).
    loadIr_.onClick = [this] { v_.stripPrimaryIrLoad(); };
    loadIr_.setVisible(false);
    addAndMakeVisible(loadIr_);
    addAndMakeVisible(settingsExport_);
    settingsExport_.setVisible(false);
    settingsExport_.onClick = [this] { v_.stripExport(); };
    loadNam_.onClick = [this] { v_.stripSecondaryIrLoad(); };
    loadNam_.setVisible(false);
    addAndMakeVisible(loadNam_);
    eqPos_.onClick = [this] { v_.stripAlignToggle(); };
    eqPos_.setVisible(false);
    addAndMakeVisible(eqPos_);
    eqToggle_.onClick = [this] { v_.stripEqToggle(); };
    eqToggle_.setVisible(false);
    addAndMakeVisible(eqToggle_);
    clearContent();
  }

  NodeView& view() const { return v_; }

  juce::Label& name() { return name_; }
  juce::TextButton& modeB() { return modeB_; }
  juce::TextButton& presetB() { return presetB_; }
  juce::TextButton& presetNameB() { return presetNameB_; }
  juce::TextButton& savePresetB() { return savePresetB_; }
  juce::TextButton& deletePresetB() { return deletePresetB_; }
  juce::TextButton& spaceB() { return spaceB_; }
  CycleToggle& ebTone() { return ebTone_; }
  CycleToggle& ebStyle() { return ebStyle_; }
  CycleToggle& clipToggle() { return clipToggle_; }
  CycleToggle& supplyToggle() { return supplyToggle_; }
  CycleToggle& tsModeToggle() { return tsModeToggle_; }
  CycleToggle& scLatencyToggle() { return scLatencyToggle_; }
  CycleToggle& awDirToggle() { return awDirToggle_; }
  GrMeter& grMeter() { return *grMeter_; }
  juce::TextButton& typeB() { return typeB_; }
  IconButton& power() { return power_; }
  IconButton& remove() { return remove_; }
  IconButton& hide() { return hide_; }
  juce::TextButton& tapA() { return tapA_; }
  juce::TextButton& tapB() { return tapB_; }
  juce::TextButton& tapC() { return tapC_; }
  juce::TextButton& tapD() { return tapD_; }
  juce::TextButton& tapE() { return tapE_; }
  juce::TextButton& tapeSync() { return tapeSync_; }
  KernelPlot& convPlot() { return convPlot_; }
  juce::Label& convIr() { return convIr_; }
  juce::TextButton& loadIr() { return loadIr_; }
  KernelPlot& cabPlotB() { return cabPlotB_; }
  bool studioDelayFace() const { return studioDelayFace_; }
  void setStudioDelayFace(bool f) { studioDelayFace_ = f; }
  bool studioCompFace() const { return studioCompFace_; }
  void setStudioCompFace(bool f) { studioCompFace_ = f; }
  bool stress8Face() const { return stress8Face_; }
  void setStress8Face(bool f) { stress8Face_ = f; }
  juce::Label& cabIrB() { return cabIrB_; }
  juce::TextButton& settingsExport() { return settingsExport_; }
  // NAM Amp face chrome: the Load-NAM button, the EQ-position toggle, the
  // tone-stack pot sliders (Bass/Mid/Treb) and the 5-band graphic-EQ sliders
  // (user m00198 redesign; tone-stack pots added per the "where is the
  // tonestack eq controls" follow-up).
  juce::TextButton& loadNam() { return loadNam_; }
  juce::TextButton& eqPos() { return eqPos_; }
  IconButton& eqToggle() { return eqToggle_; }
  void setEqEnabled(bool on) { eqEnabled_ = on; }
  bool eqEnabled() const { return eqEnabled_; }
  std::vector<juce::Slider*>& eqSliders() { return eqSliders_; }
  std::vector<juce::Slider*>& toneSliders() { return toneSliders_; }
  std::vector<Knob*>& knobs() { return knobs_; }
  const std::vector<Knob*>& knobs() const { return knobs_; }
  // One value string per knob (the strip's persistent readout line).
  std::vector<juce::String>& values() { return values_; }

  void clearKnobs() {
    for (auto* k : knobs_) delete k;
    knobs_.clear();
    values_.clear();
    repaint();
  }
  void clearContent() {
    clearKnobs();
    clearEqSliders();
    clearToneSliders();
    name_.setVisible(false);
    modeB_.setVisible(false);
    typeB_.setVisible(false);
    power_.setVisible(false);
    remove_.setVisible(false);
    hide_.setVisible(false);
    convPlot_.setVisible(false);
    convIr_.setVisible(false);
    cabPlotB_.setVisible(false);
    cabIrB_.setVisible(false);
    loadIr_.setVisible(false);
    settingsExport_.setVisible(false);
    loadNam_.setVisible(false);
    eqPos_.setVisible(false);
    tapA_.setVisible(false);
    tapB_.setVisible(false);
    tapC_.setVisible(false);
    tapD_.setVisible(false);
    tapE_.setVisible(false);
    tapeSync_.setVisible(false);
    ebTone_.setVisible(false);
    ebStyle_.setVisible(false);
    clipToggle_.setVisible(false);
    supplyToggle_.setVisible(false);
    tsModeToggle_.setVisible(false);
    scLatencyToggle_.setVisible(false);
    awDirToggle_.setVisible(false);
    grMeter_->setVisible(false);
    repaint();
  }

  void clearEqSliders() {
    for (auto* s : eqSliders_) delete s;
    eqSliders_.clear();
  }
  void clearToneSliders() {
    for (auto* s : toneSliders_) delete s;
    toneSliders_.clear();
  }

  void addKnob(Knob* k, juce::String value) {
    knobs_.push_back(k);
    values_.push_back(std::move(value));
    addAndMakeVisible(*k);
  }
  void setKnobFace(int px) { knobFace_ = px; }
  int knobFace() const { return knobFace_ == 0 ? (int)kKnobFace : knobFace_; }

  int knobHeight() const { return Knob::heightFor(knobFace()); }

  void paint(juce::Graphics& g) override {
    if (!v_.nodeViewActive()) return;  // docked over the view; gallery
                                       // mode must not see it (m01805 guard)
    // Tinted, rounded panel distinct from the node-grid background.
    paint::fill(g, getLocalBounds().toFloat(), 10.0f,
                theme::kPanelBg.withAlpha(0.55f));
    // Persistent per-knob value readouts, painted BELOW each knob component
    // (inside its bounds a child component would paint over the text).
    g.setFont(labelFont());
    g.setColour(theme::kMuted);
    for (int i = 0; i < (int)knobs_.size(); ++i) {
      if (!knobs_[i]->isVisible()) continue;  // skip hidden knobs (the tap buttons)
      const auto kb = knobs_[i]->getBounds();
      g.drawText(values_[i], kb.getX() + 8, kb.getBottom() + 3, 72, 14,
                 juce::Justification::topLeft);
    }
    // NAM Amp face: the graphic-EQ band names above each slider (the
    // slider's own text box shows the live dB value below the track). The
    // tone-stack pots are knobs in the gain row, not sliders (user m01406).
    if (!eqSliders_.empty()) {
      auto row = eqSliders_[0]->getBounds();
      for (auto* s : eqSliders_) row = row.getUnion(s->getBounds());
      // Section label ABOVE the sliders, centred over the 5-slider column
      // (the On/Off toggle button sits right of it; layoutStripKnobs places
      // it at the same groupX with the same 80/6/52 metrics so they read as
      // one header group). Greyed out when the EQ is toggled off.
      const int kLabelW = 80, kGap = 6, kBtnW = 17;
      const int groupX = row.getCentreX() - (kLabelW + kGap + kBtnW) / 2;
      g.setFont(Fonts::sans(14.0f));
      g.setColour(theme::kMuted.withAlpha(eqEnabled_ ? 0.8f : 0.4f));
      g.drawText("Graphic EQ", groupX, row.getY() - 24, kLabelW, 17,
                 juce::Justification::centredLeft);
      // Band names stay in the small label font, just above each slider top.
      g.setFont(labelFont());
      static const juce::String bandNames[5] = {"100", "300", "1k", "3k",
                                                "10k"};
      for (int i = 0; i < (int)eqSliders_.size() && i < 5; ++i) {
        g.setColour(theme::kMuted.withAlpha(eqEnabled_ ? 1.0f : 0.4f));
        g.drawText(bandNames[i],
                   eqSliders_[i]->getBounds().withY(eqSliders_[i]->getY() - 4),
                   juce::Justification::centredTop);
      }
    }
  }

  void resized() override { v_.layoutStripKnobs(); }

private:
  NodeView& v_;
  juce::Label name_;
  // The mode line is a button (the Q-Cortex restyle's cycler, m01857): a
  // short click cycles the MODE; the type line under it cycles the TYPE
  // (visible only for multi-type modes, e.g. the plate arms).
  juce::TextButton modeB_;
  juce::TextButton presetB_;  // preset loader (retroreverb + studioreverb)
  juce::TextButton presetNameB_;  // current preset name (opens rename)
  juce::TextButton savePresetB_;  // save current as a user preset
  juce::TextButton deletePresetB_;  // delete current user preset
  juce::TextButton spaceB_;  // Studio ReVerb Normal/Ambient space-size toggle
  juce::TextButton typeB_;
  IconButton power_{Icon::Power, 20};
  IconButton remove_{Icon::Trash2, 20};
  IconButton hide_{Icon::X, 20};  // the strip's ONLY close (left of power)
  // The StudioDelay Taps A-D as TOGGLE buttons (user m02334: an on/off control
  // is a button, not a knob). Shown only on the studioDelay face; each is
  // highlighted while its tap is on.
  juce::TextButton tapA_, tapB_, tapC_, tapD_, tapE_;
  // The TapeEcho Sync toggle (tempo sync) — part of the strip's 5-button
  // header group (H1/H2/H3/Rev on tapA_..tapD_ + this), same 0/1 toggle
  // pattern. (Rec/Hum are pinned to fixed defaults and have no UI; the
  // spring tank is pinned to the Classic law and has no mode UI.)
  juce::TextButton tapeSync_;
  // Echo Boost header strip: the Tone + Style CycleToggle cycle strips (the
  // gallery tile's widgets, EffectTile.cpp) -- the Link toggle would ride
  // tapA_ but is hidden for now (kEchoBoostShowLink false).
  CycleToggle ebTone_, ebStyle_;
  // Imperator + Timotheos header strips: the Clip + Supply CycleToggle cycle
  // strips (the gallery tile's widgets, EffectTile.cpp); shared by both
  // kinds -- identical labels, and refreshModeLine re-wires them per kind.
  CycleToggle clipToggle_, supplyToggle_;
  // NAM Amp header strip: the Fitted/Static voicing CycleToggle (the
  // tone-stack selector's mode axis; hidden for the Generic style).
  CycleToggle tsModeToggle_;
  // Studio Compressor header strip: the None/Stan/HQ latency-mode CycleToggle
  // (the imperator Clip pattern); hidden by default, the studioCompressor
  // branch of refreshModeLine owns it.
  CycleToggle scLatencyToggle_;
  // Auto Wah header strip: the Up/Down direction CycleToggle (the
  // studioCompressor latency pattern -- the user's 2026-12-15 ruling replaced
  // the plain tapC Up/Down toggle, which was never laid out by any header
  // branch and rendered at stale bounds); hidden by default, the autowah
  // branch of refreshModeLine owns it.
  CycleToggle awDirToggle_;
  // Studio Compressor + FET Compressor faces only: the gain-reduction bar
  // (the tile's widget, fed by MeterStore::blockGrId). Built once, hidden
  // by default; the refreshModeLine studioCompressor and fetCompressor
  // branches repoint + reveal it.
  std::unique_ptr<GrMeter> grMeter_;
  juce::TextButton loadIr_;
  KernelPlot convPlot_;
  // Loaded IR's identity line above the waveform (name + real seconds +
  // mono/stereo) — the conv strip lacked it while the gallery tile carried
  // it (user m03587).
  juce::Label convIr_;
  // Cabinet face: a SECOND IR preview + name label (the cabinet blends TWO
  // loaded IRs, each with its own Load button + waveform + name line —
  // user m02510). Reuses the strip's loadNam_/eqPos_ buttons as "Load IR 2"
  // + "Phase Align: Auto/Off" (no new button members).
  KernelPlot cabPlotB_;
  bool studioDelayFace_ = false;  // the StudioDelay 20-knob 2-row face (m02102)
  bool studioCompFace_ = false;   // the StudioCompressor 10-knob 2-row face
  bool stress8Face_ = false;      // the Stress-8 18-knob 2-row face (2026-12)
  juce::Label cabIrB_;
  // Conv IR chrome: Load IR + Export (both right of the CONVOLUTION
  // mode bar; Start/End/curves live on the face / curve bands).
  juce::TextButton settingsExport_;
  // NAM Amp face: Load-NAM file button + EQ-position (pre/post) toggle.
  // (Repurposed for the cabinet: "Load IR 2" + "Phase Align: Auto/Off".)
  juce::TextButton loadNam_;
  juce::TextButton eqPos_;
  IconButton eqToggle_{Icon::Power, 17};  // graphic-EQ on/off (NAM face)
  bool eqEnabled_ = true;      // greys the sliders + label when the EQ is off
  std::vector<juce::Slider*> toneSliders_;  // Bass/Mid/Treb for the circuit
  std::vector<juce::Slider*> eqSliders_;
  std::vector<Knob*> knobs_;
  std::vector<juce::String> values_;
  int knobFace_ = 0;  // 0 = default kKnobFace; syncStrip sets the shrunk face
};

// ----------------------------------------------------------------- NodeView

NodeView::NodeView(Services& s) : services_(s), model_(s.chain.state()) {
  strip_ = new NodeStrip(*this);
  addAndMakeVisible(*strip_);
  // Conv curve bands (right-click / long-press the strip's F In / F Out):
  // the same one-knob popovers the gallery tile opens. The anchors are the
  // strip's REBUILT knobs (face indices 10 / 11 on a conv face), wired per
  // rebuild in rebuildStripKnobs; the bands themselves live here.
  curveInBand_ = std::make_unique<ConvCurveBand>("InCrv", scales::convFade(),
                                                 help::Key::convInCurve);
  curveOutBand_ = std::make_unique<ConvCurveBand>("OutCrv", scales::convFade(),
                                                  help::Key::convOutCurve);
  curveInBand_->knob().onChange = [this](float v) {
    if (g_lastStripBlockId.empty()) return;
    services_.chain.setBlockParam(g_lastStripBlockId, "convInCurve",
                                  knobToStored(scales::convFade(), (double)v));
  };
  curveOutBand_->knob().onChange = [this](float v) {
    if (g_lastStripBlockId.empty()) return;
    services_.chain.setBlockParam(g_lastStripBlockId, "convOutCurve",
                                  knobToStored(scales::convFade(), (double)v));
  };
  for (int i = 0; i < 2 * Row::kSlotCount; ++i)
    cells_.push_back(std::make_unique<NodeCell>(*this, i));
  for (auto& c : cells_) addAndMakeVisible(*c);
  services_.chain.addListener(this);
  refresh();
}

NodeView::~NodeView() {
  services_.chain.removeListener(this);
  closeConvCurveBands();
  cancelDrag();
}

void NodeView::setNodeView(bool active) {
  if (active && !nodeView_) {
    // The store may have moved on while we were behind the gallery: force a
    // fresh pull before the first node paint so nothing is stale.
    services_.chain.refresh();
  }
  nodeView_ = active;
  if (!active) cancelDrag();
  if (active) {
    // Restore what setNodeView(false) hid (batch-3 m04252 item 1/2): the
    // cells come back per-row in resized(), the strip re-syncs its
    // selection (and stays hidden with none).
    resized();
    syncStrip();
  } else {
    // The strip and the cells must not be seen (or clickable) over the
    // gallery: NodeView is a full-bounds sibling ON TOP of it, so
    // "inactive" means its children are actually hidden, not just
    // unpainted — the strip stayed docked over the gallery before
    // (batch-3 m04252 item 1+2).
    for (auto& c : cells_) c->setVisible(false);
    strip_->setVisible(false);
    strip_->clearContent();
    g_stripDirty = true;  // the next syncStrip is a fresh build (full rebuild)
  }
  refresh();
  // refresh() updates the cells (their own children) but never repaints the
  // NodeView body — the signal line / In-Out labels only exist when
  // nodeView_ is set, so a first-time activation must paint itself.
  repaint();
}

void NodeView::chainChanged(const ChainState&) {
  refresh();
  // The lane can gain/lose a row and a selected block — the body (signal
  // line, In/Out) must repaint, refresh() only touches the cell children.
  repaint();
}

void NodeView::fillCellsFrom(const std::vector<ChainItem>& lane) {
  // Rebuild the cell visuals from ANY lane (the native one on refresh, the
  // optimistic preview_ mid-drag). The dragged item's slot shows no square —
  // its opaque ghost is on the overlay (the gallery's placeholder: the slot
  // simply vacates, nothing fades).
  for (int i = 0; i < (int)cells_.size(); ++i) {
    CellState cs;
    cs.presetEmpty = presetEmpty(lane);
    if (i < (int)lane.size()) {
      const auto& it = lane[static_cast<size_t>(i)];
      cs.has = true;
      cs.insert = it.isInsert;
      cs.effect = it.isEffect;
      cs.kind = it.effectKind;
      cs.delayMode = (int)it.delayMode;
      cs.compMode = (int)it.compMode;
      cs.reverbMode = (int)it.reverbMode;
      cs.overdriveMode = (int)it.overdriveMode;
      cs.retroReverbMode = (int)it.retroReverbMode;
      cs.studioReverbMode = (int)it.studioReverbMode;
      cs.rackReverbMode = (int)it.rackReverbMode;
      cs.tone = it.isTone();
      cs.toneIsIr = !it.isEffect && it.tone.format.equalsIgnoreCase("ir");
      cs.toneIsPedal =
          !it.isEffect && it.tone.gear == "pedal";
      cs.active = it.params.enabled;
      cs.title = it.isEffect ? Model::kind(it.effectKind).label
                             : it.tone.title;
    }
    cells_[i]->update(cs);
  }
}

void NodeView::refresh() {
  // A revision is usually OUR gesture (a knob turn in the strip below —
  // the drag now commits directly from cellDragEnd; preview_ is empty by
  // then). Preserve the
  // selection across the rebuild, or the strip closes the very moment the
  // user touches a knob. clearSelection below still drops a block that
  // genuinely left the chain. While a drag is in flight the cells render the
  // OPTIMISTIC preview_ instead of the native lane (gallery law: a drag only
  // ever reflows its own lane, so nothing external can land mid-drag).
  const std::string selected = model_.selectedId;
  model_ = Model(services_.chain.state());
  if (!selected.empty()) model_.select(selected);
  if (dragCell_ == nullptr)
    fillCellsFrom(Model::laneOf(services_.chain.state()));
  if (!model_.selectedId.empty() &&
      services_.chain.state().findBlock(model_.selectedId) == nullptr)
    model_.clearSelection(model_.selectedId);
  syncStrip();
}

void NodeView::selectCell(const std::string& id) {
  model_.select(id);
  currentPresetName_ = "Default";
  currentPresetIsUser_ = false;
  syncStrip();
  for (auto& c : cells_) c->repaint();
}

void NodeView::togglePower(const std::string& id) {
  const auto* b = services_.chain.state().findBlock(id);
  if (b == nullptr) return;
  services_.chain.setBlockParam(id, "enabled",
                                b->params.enabled ? 0.0 : 1.0);
}

void NodeView::addIntoCell(int index, const juce::String& kind) {
  // Pass the raw slot through (m06828 item 4): the backend pads the lane
  // with inserts up to `index` (landToneBlock / the mock's addEffectBlock),
  // so an add on empty slot 19 lands AT slot 19, not clamped to the tail.
  (void)services_.chain.addEffect(kind, ChainSide::left, index);
}

// ------------------------------------------------------------------- drag
//
// Gallery imitation (m03710): the lane the cells render IS the drag preview.
// beginCellDrag snapshots the native lane into preview_; every pointer move
// splices that vector (moveActiveTo) and the grid reflows LIVE under the
// opaque ghost — the reflow IS the preview, no separate cascade clones. The
// original implementation did the opposite (a 0.35 Procreate ghost + a
// computed drop-target border + faded displaced clones) and the user called
// it "just wrong": "the thing you are dragging turns opaque and follows your
// cursor and whatever you drag to rearranges to preview it".

void NodeView::applyPreview() {
  fillCellsFrom(preview_);
  // A splice can grow/shrink the lane across the row cap — re-run the row
  // visibility (resized() does this for the native lane on refresh).
  if (rowY_ > 0) {
    const int nRows = (int)preview_.size() > Row::kSlotCount ? 2 : 1;
    for (int i = 0; i < (int)cells_.size(); ++i)
      cells_[i]->setVisible(i < nRows * Row::kSlotCount);
  }
}

int NodeView::countLeadingInserts(const std::vector<ChainItem>& lane) {
  int lead = 0;
  for (const auto& it : lane) {
    if (!it.isInsert) break;
    ++lead;
  }
  return lead;
}

void NodeView::moveActiveTo(int target) {
  if (activeId_.empty()) return;
  const int n = (int)preview_.size();
  if (n == 0) return;
  int from = -1;
  for (int i = 0; i < n && from < 0; ++i)
    if (preview_[static_cast<size_t>(i)].blockId == activeId_)
      from = i;
  if (from < 0) return;
  // cursor is a LIST insertion point (m06828 item 4): the 20-slot grid is
  // positional, and with leading inserts a raw list index diverges from the
  // grid slot (a far drop landed one slot late: pointer at slot 12 landed at
  // 13). The caller sends cellSlot + the crossed-neighbour direction; with
  // `lead` inserts ahead of the active item, cellSlot k corresponds to list
  // index lead+k, so the splice point is lead + cellSlot + {-1, 0, +1}.
  const int lead =
      NodeView::countLeadingInserts(preview_);
  const int to = juce::jlimit(lead, (int)preview_.size(), lead + target);
  if (to == from) return;
  // Splice with `to` as the FINAL slot: erase the active item (list shrinks
  // to n-1), then insert at index `to` (clamped to n-1 = the tail). RIGHT
  // moves land AFTER every neighbour the pointer crossed (a drop at slot 9
  // lands at the tail of the compact list); LEFT moves land one slot left
  // of the crossed neighbours. The original `if (to < from) ++to;` offset a
  // 0-based index so every LEFT move spliced straight back to its own slot
  // (m05916: "left movement is too lazy"); an intermediate clamp to n-2
  // instead put every RIGHT drop one index early (comp -> slot 9 landed at
  // index 2). Both are gone: insert at `to`.
  ChainItem active = preview_[static_cast<size_t>(from)];
  preview_.erase(preview_.begin() + from);
  const int insertAt = juce::jlimit(0, n - 1, to);
  preview_.insert(preview_.begin() + insertAt, std::move(active));
  applyPreview();
}

void NodeView::beginCellDrag(NodeCell& cell,
                             const juce::Point<int>& pressLocal) {
  if (dragCell_ != nullptr) return;
  auto* host = findParentComponentOfClass<OverlayHost>();
  if (host == nullptr) return;
  auto& overlay = host->overlayLayer();

  dragCell_ = &cell;
  dragFromCell_ = cell.index();
  activeId_.clear();
  const auto& lane = Model::laneOf(services_.chain.state());
  if (dragFromCell_ >= 0 && dragFromCell_ < (int)lane.size())
    activeId_ = lane[static_cast<size_t>(dragFromCell_)].blockId;
  // The optimistic lane starts as the native one — from here the cells are
  // driven by preview_ until finishSort/cancelDrag.
  preview_ = lane;
  applyPreview();

  cell.repaint();
  // getLocalBounds() (not getBounds()): createComponentSnapshot clips the
  // area against the component's OWN bounds — getBounds() is in the PARENT's
  // space, so for any cell past the first the intersection is empty and the
  // snapshot is 0×0 (no ghost). cell0 at x=36 < w=83 survives by luck (the
  // "quarter ghost only for the first node" bug, user m04679).
  snapshot_ = cell.createComponentSnapshot(cell.getLocalBounds());
  ghost_ = new Ghost(snapshot_);
  const auto cellInOverlay = overlay.getLocalArea(&cell, cell.getLocalBounds());
  // The ghost starts at the cell's ACTUAL overlay position (gallery pattern:
  // ghost topLeft = tile topLeft in overlay). The grab offset is the press
  // point relative to the cell top-left — the pixel under the pointer at
  // press time. The move handler repositions as pointer − grabOffset so
  // that pixel stays under the cursor.
  const auto pressOverlay =
      overlay.getLocalPoint(&cell, pressLocal).toFloat() -
      cellInOverlay.getPosition().toFloat();
  grabOffset_ = pressOverlay;
  ghost_->setTopLeftPosition(cellInOverlay.getPosition());
  overlay.addAndMakeVisible(*ghost_);
  // The target-cell glow (m06356): the DRAGGED block's own border colour, so
  // same-icon drags stay readable. Overlay child -> paints above the cells.
  dropGlow_ = new DropGlow();
  const auto* dragB = services_.chain.state().findBlock(activeId_);
  juce::String glowKind = dragB != nullptr ? dragB->effectKind : juce::String{};
  dropGlow_->setGlowColour(Model::kind(glowKind).colour);
  dropGlow_->setVisible(false);
  overlay.addAndMakeVisible(*dropGlow_);
  // The pointer cursor: the gallery's ghost is non-intercepting too and it
  // never swaps the desktop cursor (JUCE 9's juce::Desktop has no
  // setMouseCursor here), so we match the gallery exactly — the OS cursor
  // stays as-is while the opaque ghost follows it.
  g_dragCursorWasSet = false;
}

void NodeView::cellDragMove(NodeCell& /*cell*/,
                            const juce::Point<float>& centreInView) {
  if (ghost_ == nullptr) return;
  // The centre came in view coordinates; the ghost lives in the overlay
  // (an ancestor of the view) — convert, then offset from the grab point.
  const auto pos =
      ghost_->getParentComponent()->getLocalPoint(this, centreInView).toFloat() -
      grabOffset_;
  ghost_->setTopLeftPosition(pos.roundToInt());

  if (rowY_ > 0) {
    // The target slot tracks the GHOST CENTRE (gallery law: the tile's
    // centre is what aims at a slot — the raw pointer carries the grab
    // offset, so aiming from it lands a cell early when pressing off-centre).
    const auto centreInView2 =
        this->getLocalPoint(ghost_->getParentComponent(),
                            ghost_->getBounds().getCentre());
    const float x = centreInView2.x;
    const float y = centreInView2.y;
    const int row = (y >= rowY_ + kRowH + kRowGap) ? 1 : 0;
    const float gridTop = rowY_;
    const float gridBottom = rowY_ + 2 * kRowH + kRowGap;
    const bool inGrid =
        x >= rowX_ - 4.0f && x <= rowX_ + Row::kSlotCount * cellW_ + 4.0f &&
        y >= gridTop - 4.0f && y <= gridBottom - 4.0f;
    int target = -1;
    if (inGrid) {
      // SYMMETRIC swap law (m05916-1): target = the slot whose INTERIOR the
      // ghost centre is in — floor(v) with no half-tile offset. Both
      // neighbours therefore flip at EXACTLY a half-tile of travel from the
      // own centre (v = k + 1.0 / v = k + 0.0), and hovering one's own slot
      // (v = k + 0.5) targets one's OWN slot. The old roundToInt(v) ≡
      // floor(v + 0.5) evaluated k + 0.5 — a slot's own centre — and rounded
      // UP: hovering one's own slot already targeted the right neighbour
      // (the "instant right swap") while the left swap needed 1.5 tiles
      // (the "lazy left") — exactly the asymmetry the user reported.
      // (Scenarios dragTo aims at cell CENTRES and lands identically: v =
      // k + 0.5 floors to k.)
      int slot = (int)std::floor((x - rowX_) / std::max(1.0f, (float)cellW_));
      slot = juce::jlimit(0, Row::kSlotCount - 1, slot);
      target = row * Row::kSlotCount + slot;
    }
    if (target != g_dropTarget) {
      g_dropTarget = target;
      if (dropGlow_ != nullptr) {
        if (target >= 0 && target < (int)cells_.size()) {
          const auto& t = *cells_[target];
          const auto area = ghost_->getParentComponent()->getLocalArea(
              &t, t.getLocalBounds());
          // The glow is a SQUARE around the cell's visible square (m06686),
          // not the full 83x72 slot — the square sits centred in the slot,
          // so inset x by (slotW - sq)/2 and match sq in both axes.
          const int sq = (int)cellSquare_;
          const int inset = (area.getWidth() - sq) / 2;
          dropGlow_->setVisible(true);
          dropGlow_->setBounds(area.getX() + inset, area.getY(), sq, sq);
        } else {
          dropGlow_->setVisible(false);
        }
      }
      repaint();
    }
    dragInGrid_ = inGrid;
    if (target >= 0)
      moveActiveTo(target);  // the grid reflows LIVE (gallery law)
  }
}

void NodeView::cellDragEnd(NodeCell& /*cell*/) {
  // Dropping outside any grid position cancels: the node goes back to where
  // it was (m02010, reaffirmed m05916-3 — off-chain release cancels). Inside,
  // commit the FINAL preview order (it is already where the pointer left it —
  // no snap-back).
  if (!dragInGrid_) {
    // CANCEL — do NOT finishSort(): off-grid g_dropTarget is -1 and
    // orderWith clamps -1 to 0, which would MOVE the block to the FRONT of
    // the lane instead of leaving it where it started (the stale m02010
    // comment claimed cancel, the code did the opposite). The preview is
    // simply discarded by cancelDrag below.
    activeId_.clear();
  } else {
    std::vector<std::string> ids;
    ids.reserve(preview_.size());
    for (const auto& it : preview_)
      ids.push_back(it.blockId);
    const auto& native = Model::laneOf(services_.chain.state());
    preview_ = {};
    activeId_.clear();
    // `>=` (not `==`): a far-slot drag pads the preview with fresh insert
    // ids (m06828 item 4); reorderChainBlocks materialises the new ids, so
    // a longer id list is a valid commit, not a mismatch.
    if (ids.size() >= native.size()) {
      std::vector<std::string> nativeIds;
      nativeIds.reserve(native.size());
      for (const auto& it : native)
        nativeIds.push_back(it.blockId);
      if (nativeIds != ids)
        (void)services_.chain.reorderBlocks(ids);  // chainChanged -> refresh
    }
  }
  cancelDrag();
}

void NodeView::cancelDrag() {
  if (ghost_ != nullptr) {
    ghost_->setVisible(false);
    delete ghost_;
    ghost_ = nullptr;
  }
  if (dropGlow_ != nullptr) {
    dropGlow_->setVisible(false);
    delete dropGlow_;
    dropGlow_ = nullptr;
  }
  if (g_dragCursorWasSet)
    (void)juce::Desktop::getInstance();  // no cursor API in JUCE 9 here
  g_dragCursorWasSet = false;
  snapshot_ = {};
  dragCell_ = nullptr;
  activeId_.clear();
  dragFromCell_ = -1;
  dragInGrid_ = false;
  preview_ = {};
  fillCellsFrom(Model::laneOf(services_.chain.state()));
  if (g_dropTarget >= 0 && g_dropTarget < (int)cells_.size()) {
    cells_[g_dropTarget]->repaint();
  }
  g_dropTarget = -1;
  repaint();
}
// ------------------------------------------------------------------ paint

void NodeView::paint(juce::Graphics& g) {
  if (!nodeView_) return;  // must be FIRST: this component sits ON TOP of
  // the gallery in ChainScreen (added after it, same bounds) — painting the
  // panel background while inactive hides the gallery, so BOTH header pills
  // end up showing the node view (user m03703).
  paint::fill(g, getLocalBounds().toFloat(), 0.0f, theme::kPanelBg);

  // The signal line(s): row 1 always; row 2 only while it carries blocks.
  // Drawn as SEGMENTS behind the cells — the line disappears around every
  // node (active and power-off alike) and reappears in the gaps, so the
  // nodes stay visibly connected (m01834/35). Segments jump from one
  // occupied slot's right edge to the next occupied slot's left edge, so
  // empty slots in between stay clear.
  // The lane being drawn: the OPTIMISTIC preview_ while a drag is in flight
  // (the grid reflows live, m03710), the native lane otherwise — the signal
  // line follows the reflow, the way the gallery's ghost rail does.
  const bool dragging = dragCell_ != nullptr;
  const std::vector<ChainItem>& lane =
      dragging ? preview_ : Model::laneOf(services_.chain.state());
  const int nRows = (int)lane.size() > Row::kSlotCount ? 2 : 1;
  g.setColour(juce::Colours::white.withAlpha(0.45f));
  for (int r = 0; r < nRows; ++r) {
    const float midY = rowY_ + r * (kRowH + kRowGap) + cellSquare_ / 2.0f;
    const float gridRight = rowX_ + Row::kSlotCount * cellW_;
    // Real-block centers for this row. Inserts (empty slots/gaps) are SKIPPED
    // so the line runs CONTINUOUS through them — a gap only shows its dashed
    // add square on hover, the line stays visible underneath (batch-3
    // m04252 item 3). Power-off blocks stay in `occ`: their transparent
    // square lets the line show THROUGH them.
    std::vector<float> occ;
    const int off = r * Row::kSlotCount;
    for (int slot = 0; slot < Row::kSlotCount; ++slot) {
      const int li = off + slot;
      if (li >= (int)lane.size()) continue;
      if (lane[static_cast<size_t>(li)].isInsert) continue;
      occ.push_back(rowX_ + slot * cellW_ + cellW_ / 2.0f);
    }
    const auto seg = [&](float x0, float x1) {
      if (x1 - x0 > 2.0f)
        g.fillRect(juce::Rectangle<float>(x0, midY - 1.0f, x1 - x0, 2.0f));
    };
    // In stub: from the row's left edge to the first node's left edge
    // (row 1 only — row 2's entry is an elbow from row 0's end).
    if (!occ.empty()) {
      seg(rowX_, occ[0] - cellSquare_ / 2.0f - 5.0f);
      // Gap segments between consecutive nodes.
      for (size_t k = 1; k < occ.size(); ++k)
        seg(occ[k - 1] + cellSquare_ / 2.0f + 5.0f,
            occ[k] - cellSquare_ / 2.0f - 5.0f);
      // Out stub: the last node's right edge runs to the row's right edge.
      seg(occ.back() + cellSquare_ / 2.0f + 5.0f, gridRight);
    }
  }

  // Two-row transition (stadium-style hardware floorboard): NO snake elbow. Row 0's line ends
  // at the grid's right edge with a small out arrow; row 1 starts at the
  // grid's left edge with an in arrow. Both rows flow left -> right.
  if (nRows == 2) {
    const float y0 = rowY_ + cellSquare_ / 2.0f;
    const float y1 = rowY_ + (kRowH + kRowGap) + cellSquare_ / 2.0f;
    const float gridRight = rowX_ + Row::kSlotCount * cellW_;
    g.setColour(theme::kMuted);
    Icons::draw(g, Icon::ArrowRight,
                juce::Rectangle<float>(gridRight - 13.0f, y0 - 6.5f, 13.0f, 13.0f),
                theme::kMuted);
    Icons::draw(g, Icon::ArrowRight,
                juce::Rectangle<float>(rowX_ - 13.0f, y1 - 6.5f, 13.0f, 13.0f),
                theme::kMuted);
  }

  // In / Out labels: "In" left of the line start, "Out" right of the end.
  {
    auto f = labelFont();
    g.setColour(theme::kMuted);
    g.setFont(f);
    g.drawSingleLineText("In", rowX_ - 24, rowY_ + cellSquare_ / 2.0f - 4);
    const float outY = (nRows == 2) ? rowY_ + (kRowH + kRowGap) + cellSquare_ / 2.0f
                                    : rowY_ + cellSquare_ / 2.0f;
    g.drawSingleLineText("Out", rowX_ + Row::kSlotCount * cellW_ + 4, outY - 4);
  }
}

void NodeView::resized() {
  const int W = getWidth();
  rowX_ = kMargin;
  const int usable = juce::jmax(1, W - 2 * (int)rowX_);
  cellW_ = juce::jmax(1, usable / Row::kSlotCount);
  cellSquare_ = juce::jlimit(kSquareMin, kSquareMax,
                             juce::jmin(cellW_ - 4, kRowH - Row::kLabelH - 2));
  rowY_ = kTopPad;
  const auto& lane = Model::laneOf(services_.chain.state());
  const int nRows = (int)lane.size() > Row::kSlotCount ? 2 : 1;
  for (int i = 0; i < (int)cells_.size(); ++i) {
    const int r = i / Row::kSlotCount;
    if (r >= nRows) {
      cells_[i]->setVisible(false);
      continue;
    }
    cells_[i]->setVisible(true);
    cells_[i]->setBounds((int)rowX_ + (i % Row::kSlotCount) * cellW_,
                         rowY_ + r * (kRowH + kRowGap), cellW_, kRowH);
  }
  const int kh = strip_->knobHeight();
  // A conv node's strip carries the IR waveform row above the knobs.
  const std::string sel = model_.selectedId;
  const auto* selB = sel.empty() ? nullptr
                                 : services_.chain.state().findBlock(sel);
  // The NAM Amp face carries a 5-band slider row below the gain trio.
  const bool namStrip =
      selB != nullptr && selB->isNamAmp && strip_->isVisible();
    // Conv strip: a single fixed band (Load IR + Export right of the mode
  // bar over the kernel plot) — the settings view is gone (Start/End
  // moved to the face, InCrv/OutCrv to the curve bands).
  const bool cabStrip =
      selB != nullptr && selB->isEffect && selB->effectKind == "cabinet"
      && strip_->isVisible();
  // Only the cabinet keeps a top IR-plot band; the convolution's preview
  // moved to a compact bottom-right square (m02801).
  const int convBand = cabStrip ? 78 : 0;
  // The cabinet carries a 2nd per-IR knob row (2 rows of 5 under each
  // preview, user m03184) — budget the extra row's height here.
  const int cabBand = cabStrip ? kh + 12 : 0;
  // The StudioDelay face carries a 2nd knob row (22 knobs in 2 rows of 9+13 —
  // row 2 holds 9 visible knobs + the 4 hidden T1-T4 taps, user m02102) —
  // budget the extra row's height here (same as cabBand).
  const bool sdStrip =
      selB != nullptr && selB->isEffect && selB->effectKind == "studioDelay"
      && strip_->isVisible();
  const int sdBand = sdStrip ? kh + 46 : 0;  // user m02210: fit row 2 + its text
  const int namBand = namStrip ? 118 : 0;  // the graphic-EQ slider row (bigger sliders, m01466)
  // The RetroReverb face carries a 2nd knob row (13 knobs in 2 rows, user
  // m01803) — budget the extra row's height here (same as cabBand).
  const bool rrStrip =
      selB != nullptr && selB->isEffect && selB->effectKind == "retroreverb"
      && strip_->isVisible();
  const int rrBand = rrStrip ? kh + 26 : 0;  // 26 = the row gap in layoutStripKnobs
  // The StudioReverb face carries a 2nd knob row (15 knobs in 2 rows, the
  // n>=12 branch) -- budget the extra row's height here (same as rrBand).
  const bool stRrStrip =
      selB != nullptr && selB->isEffect && selB->effectKind == "studioreverb"
      && strip_->isVisible();
  const int stRrBand = stRrStrip ? kh + 26 : 0;
  // The convolution face carries a 2nd knob row (12 knobs in 2 rows of 7, the
  // n>=12 branch) -- budget the extra row's height here (same as rrBand).
  const bool convKnob2Row =
      selB != nullptr && selB->isEffect && selB->effectKind == "convolution"
      && strip_->isVisible();
  const int convKnobBand = convKnob2Row ? kh + 56 : 0;  // the top-left preview adds 30px
  // Spring Reverb face: 13 knobs in 2 rows (the n>=12 branch) — budget the
  // extra row's height here (same as rrBand). Ocean Reverb: 13. FET
  // Compressor: 3 trio + 9 effect = 12, the same n>=12 2-row layout. Tape
  // Echo: 3 trio + 15 effect = 18, the n>=12 2-row layout (2x9). Rack Delay:
  // 3 trio + 9 params = 12 knobs in the n>=12 2-row layout (2x9) -- the T1/T2
  // tap buttons ride the header row beside the "Tone" bar, not the grid --
  // the 2nd row needs its height budgeted here or the strip clips it (the
  // user's single-row screenshot). EP Tape: Mix + the generic Out rail + 13
  // engine params = 15 knobs in the n>=12 2-row layout (8 + 7) -- same law.
  const bool srStrip =
      selB != nullptr && selB->isEffect
      && (selB->effectKind == "springReverb" || selB->effectKind == "oceanReverb"
          || selB->effectKind == "ampspring"
          || selB->effectKind == "eptape"
          || selB->effectKind == "fetCompressor"
          || selB->effectKind == "studioCompressor"
          || selB->effectKind == "tapeEcho"
          || selB->effectKind == "rackDelay"
          || selB->effectKind == "rackreverb"
          || selB->effectKind == "stress8")
      && strip_->isVisible();
  const int srBand = srStrip ? kh + 26 : 0;  // 26 = the row gap in layoutStripKnobs
  // June Chorus face: 14 knobs in 2 rows of 7 (the juneChorusStrip branch) —
  // same 26px row gap as rr/stRr/sr.
  const bool juneStrip =
      selB != nullptr && selB->isEffect && selB->effectKind == "juneChorus"
      && strip_->isVisible();
  const int juneBand = juneStrip ? kh + 26 : 0;
  // BBD Chorus face: 14 knobs in 2 rows of 7 (the bbdChorusStrip branch) — the
  // 2nd row (In/Regen/Width/AA/LPF/LPFQ/Out) needs its height budgeted here
  // or the strip clips it (the user's single-row screenshot). Same 26px row
  // gap as juneBand/rrBand.
  const bool bbdStrip =
      selB != nullptr && selB->isEffect && selB->effectKind == "bbdChorus"
      && strip_->isVisible();
  const int bbdBand = bbdStrip ? kh + 26 : 0;
  // Studio Chorus face: 12 knobs in 2 rows of 7 (the studioChorusStrip branch)
  // -- the 2nd row (Color/Tone/Input/Output/Pan) needs its height budgeted here
  // or the strip clips it behind the gate deck. Same 26px row gap as bbdBand.
  const bool scStrip =
      selB != nullptr && selB->isEffect && selB->effectKind == "studioChorus"
      && strip_->isVisible();
  const int scBand = scStrip ? kh + 26 : 0;
  // Uni-Mod face: 12 knobs in 2 rows of 6 (the uniModStrip branch) -- the
  // 2nd row (Drive/Match/Tone/Feedback/Spread/Width) needs its height
  // budgeted here or the strip clips it. Same 26px row gap as scBand.
  const bool umStrip =
      selB != nullptr && selB->isEffect && selB->effectKind == "uniMod"
      && strip_->isVisible();
  const int umBand = umStrip ? kh + 26 : 0;
  // BBD Delay face: 15 knobs in 2 rows (8 + 7, the bbdDelayStrip branch) --
  // the 2nd row (ModRate/Mod/Spread/Grain/Dirt/Lvl2/Lvl3) needs its height
  // budgeted here or the strip clips it. Same 26px row gap as umBand.
  const bool bdStrip =
      selB != nullptr && selB->isEffect && selB->effectKind == "bbdDelay"
      && strip_->isVisible();
  const int bbdDelayBand = bdStrip ? kh + 26 : 0;
  const int stripH = kStripHeadH + 6 + convBand + cabBand + sdBand + namBand + rrBand + stRrBand + convKnobBand + srBand + juneBand + bbdBand + scBand + umBand + bbdDelayBand + kh + 20;
  // Docked to the BOTTOM of the view (m01857): the grid sits up top, the
  // strip fills the full width along the bottom edge, gap kStripBottomGap.
  const int stripY = juce::jmax(0, getHeight() - stripH - kStripBottomGap);
  const int stripW = juce::jmax(1, W - 16);
  strip_->setBounds(8, stripY, stripW, juce::jmax(0, stripH));
}

// ------------------------------------------------------------------ strip

// The strip mode + type line, extracted from syncStrip so the same-id path
// (a mode pick, a param change) can refresh it immediately -- batch-3
// m04252 item 7b: selecting a mode changed the engine but the strip's line
// kept showing the old one.
// Studio ReVerb's space-mode names (0 = Tight, 1 = Normal, 2 = Lush).
static juce::String studioReverbSpaceName(double v) {
  const int s = juce::jlimit(0, 2, (int)std::round(v));
  return s == 0 ? "Tight" : (s == 2 ? "Lush" : "Normal");
}
// Per-mode tooltip for the space selector: one short line summarizing the
// mode the button is currently set to (the house hover tooltip is the
// component's help text).
static juce::String studioReverbSpaceTooltip(double v) {
  const int s = juce::jlimit(0, 2, (int)std::round(v));
  if (s == 0)
    return "Tight: the smallest guitar space - decay to 10 s, pre-delay to 60 ms, mix capped at 80%.";
  if (s == 2)
    return "Lush: the full-size studio space - 0.2-30 s decay, 0-250 ms pre-delay, mix uncapped.";
  return "Normal: the guitar-sized space - decay to 12 s, pre-delay to 80 ms, mix capped at 85%.";
}

// Echo Boost's UI-side stored mappings -- mirrors EffectTile.cpp's
// kEchoBoostToneStored / kEchoBoostToneCellOfStored (duplicated here the way
// studioReverbSpaceName is: the strip and the gallery tile MUST agree or the
// node view would write a different engine mode than the gallery for the same
// highlight). The Tone strip reads Dark|Mid|Brt left-to-right while the
// engine stores Bright=0/Mid=1/Dark=2 (EchoBoost.h kNumToneModes); Style is a
// pure relabel (Vint|Mod|Hifi = the 68k/1M/none output loads, stored 0/1/2).
constexpr int kEchoBoostToneStored[3] = {2, 1, 0};        // strip cell -> stored
constexpr int kEchoBoostToneCellOfStored[3] = {2, 1, 0};  // stored -> strip cell
// The Link trim-link toggle is HIDDEN for now (spec spc-1796674140746-79150):
// echoBoostTrimLink stays registered in the model/engine and defaults OFF,
// but neither the node view nor the gallery tile renders the control. Keep in
// step with EffectTile.cpp's kEchoBoostShowLink.
constexpr bool kEchoBoostShowLink = false;
inline int echoBoostToneCell(double stored) {
  return kEchoBoostToneCellOfStored[juce::jlimit(0, 2, (int)std::lround(stored))];
}
inline int echoBoostStyleCell(double stored) {
  return juce::jlimit(0, 2, (int)std::lround(stored));
}

// Imperator + Timotheos UI-side stored mappings -- mirrors EffectTile.cpp's
// kTimotheosClipStored / kTimotheosClipCellOfStored (duplicated here the same
// way: the strip and the gallery tile MUST agree or the node view would write
// a different engine mode than the gallery for the same highlight). The
// Timotheos Clip strip reads Open|Soft|Hard left-to-right while the engine
// stores Hard=0/Open=1(default)/Soft=2 (Timotheos.h kNumClipModes); the
// imperator Clip (0/1/2 = Open/Soft/Hard) and both Supply strips (9V/12V/18V)
// are identity (cell == stored).
constexpr int kTimotheosClipStored[3] = {1, 2, 0};        // strip cell -> stored
constexpr int kTimotheosClipCellOfStored[3] = {2, 0, 1};  // stored -> strip cell
inline int timotheosClipCell(double stored) {
  return kTimotheosClipCellOfStored[juce::jlimit(0, 2, (int)std::lround(stored))];
}

void NodeView::refreshModeLine(NodeStrip& st, const ChainItem& b) {
  const std::string k = b.effectKind.toStdString();
  juce::String modeLine;
  // Preset bar (retroreverb/studioReverb): hide by default, those branches
  // show it -- guarantees no leak when switching kinds (conv/cabinet/nam
  // don't touch it).
  st.presetB().setVisible(false);
  st.presetNameB().setVisible(false);
  st.savePresetB().setVisible(false);
  st.deletePresetB().setVisible(false);
  st.spaceB().setVisible(false);
  // Echo Boost cycle strips (ebTone_/ebStyle_): hide by default, the
  // echoBoost branch shows them -- same no-leak rule as the header toggles.
  st.ebTone().setVisible(false);
  st.ebStyle().setVisible(false);
  // Imperator + Timotheos cycle strips (clipToggle_/supplyToggle_): hide by
  // default, their branch shows them -- same no-leak rule.
  st.clipToggle().setVisible(false);
  st.supplyToggle().setVisible(false);
  // Header toggle buttons (tapA_..tapE_ + tapeSync_): hide by default,
  // the branches that own them show their own set -- guarantees no leak when
  // switching kinds (e.g. rackReverb's 24k/Vint bleeding into bbdChorus).
  st.tapA().setVisible(false);
  st.tapB().setVisible(false);
  st.tapC().setVisible(false);
  st.tapD().setVisible(false);
  st.tapE().setVisible(false);
  st.tapeSync().setVisible(false);
  // IR face + NAM face chrome (conv/cabinet waveform previews + name lines,
  // Load IR / Load NAM, Export, Phase-Align, graphic-EQ toggle): hide by
  // default, the branches that own them re-show their own set -- guarantees
  // no leak when switching kinds (a conv kernel envelope or a cabinet IR row
  // must not bleed onto the next selected effect).
  st.convPlot().setVisible(false);
  st.convIr().setVisible(false);
  st.cabPlotB().setVisible(false);
  st.cabIrB().setVisible(false);
  st.loadIr().setVisible(false);
  st.loadNam().setVisible(false);
  st.eqPos().setVisible(false);
  st.settingsExport().setVisible(false);
  st.eqToggle().setVisible(false);
  // Studio Compressor GR bar: hide by default, the studioCompressor branch
  // reveals it -- same no-leak rule as the header chrome above.
  st.grMeter().setVisible(false);
  // Studio Compressor latency cycle strip: hidden by default, the
  // studioCompressor branch reveals it -- same no-leak rule.
  st.scLatencyToggle().setVisible(false);
  // Auto Wah direction cycle strip: hidden by default, the autowah branch
  // reveals it -- same no-leak rule.
  st.awDirToggle().setVisible(false);
  // NAM Amp Fitted/Static voicing toggle: hidden by default, the isNamAmp
  // branch reveals it (style > 0) -- same no-leak rule; it used to ride
  // onto other kinds' strips with stale NAM bounds (user screenshot).
  st.tsModeToggle().setVisible(false);
  // The 5 NAM graphic-EQ sliders are owned by rebuildStripKnobs; every
  // non-NAM kind drops them here (the convolution branch used to leak them
  // from a previous NAM strip). NAM keeps them: refreshModeLine runs on
  // every same-block refresh, where the sliders must survive.
  if (!b.isNamAmp) st.clearEqSliders();
  if (k == "delay") {
    modeLine = Delay::modeName(b.delayMode);
  } else if (k == "compressor") {
    modeLine = Compressor::modeName(b.compMode);
  } else if (k == "reverb") {
    modeLine = juce::String(std::string(Reverb::modeName(b.reverbMode)));
    modeLine = b.effectKind.toUpperCase();
  } else if (k == "studioDelay") {
    modeLine = StudioDelay::modeName(b.studioDelayMode);
    // The T1-T4 tap buttons are built in rebuildStripKnobs, which does NOT run
    // on the in-place refresh path -- re-show them here so a tap toggle
    // (chain revision, no rebuild) can't hide them via the default hide above.
    st.tapA().setVisible(true);
    st.tapB().setVisible(true);
    st.tapC().setVisible(true);
    st.tapD().setVisible(true);
  } else if (k == "overdrive") {
    modeLine = Overdrive::modeName(b.overdriveMode);
    // Germanium Boost (mode 8): grey out the Tone knob (it has no tone control).
    const bool isBoost = (b.overdriveMode == 8);
    for (int ki = 0; ki < static_cast<int>(st.knobs().size()); ++ki) {
      st.knobs()[ki]->setVisible(true);
      const bool disabled = isBoost && ki == 4;
      st.knobs()[ki]->setEnabled(!disabled);
      st.knobs()[ki]->setAlpha(disabled ? 0.4f : 1.0f);
    }
  } else if (k == "springReverb") {
    modeLine = SpringReverb::modeName(b.springReverbMode);
  } else if (k == "oceanReverb") {
    modeLine = OceanReverb::modeName(b.oceanReverbMode);
  } else if (k == "retroreverb") {
    // Alt toggle (stage 2): the curated alternate voicing for the 22 XL
    // characters. DISABLED on the base modes 0..5 (the engine ignores alt
    // there until the base wave lands -- owner ruling pending): greyed with
    // setEnabled(false)+setAlpha(0.4f), the overdrive Germanium precedent.
    // The mode line carries the Alt suffix when lit ("<Mode> · Alt: <word>",
    // the bbdDelay tap-summary idiom); refreshModeLine owns the resync so a
    // chain revision or state restore can't leave a stale highlight.
    const int rmode = juce::jlimit(
        0, RetroReverb::kNumModes - 1, (int)std::lround(b.retroReverbMode));
    const bool altOn = b.retroReverbAlt >= 0.5;
    if (altOn)
      modeLine = juce::String(RetroReverb::modeName(rmode)) +
                 juce::String(juce::CharPointer_UTF8(" \u00b7 Alt: ")) +
                 juce::String(RetroReverb::altName(rmode));
    else
      modeLine = RetroReverb::modeName(rmode);
    juce::TextButton* tb = &st.tapA();
    tb->setClickingTogglesState(true);
    tb->setButtonText("Alt");
    tb->setToggleState(altOn, juce::dontSendNotification);
    tb->setHelpText(help::text(help::Key::retroReverbAlt));
    tb->onClick = [this, btn = tb]() {
      const bool on = btn->getToggleState();
      btn->setButtonText(juce::String("Alt") + (on ? ": On" : ": Off"));
      services_.chain.setBlockParam(
          model_.selectedId, juce::String("retroReverbAlt"), on ? 1.0 : 0.0);
    };
    const bool altDisabled = b.retroReverbMode < 6;
    tb->setEnabled(!altDisabled);
    tb->setAlpha(altDisabled ? 0.4f : 1.0f);
    tb->setVisible(true);
    st.addAndMakeVisible(*tb);
  } else if (k == "rackreverb") {
    modeLine = RackReverb::modeName(b.rackReverbMode);
    // The 24k + Vint buttons sit beside the mode bar (before the preset bar)
    // -- same 0/1 toggle pattern, label format and header-row placement as the
    // rackDelay/TapeEcho buttons. 24k switches the internal line rate
    // (24 kHz = vintage ON, 48 kHz = hi-fi OFF); Vint is the one-shot fidelity
    // latch (see the setBlockParam re-seed).
    juce::TextButton* tbs[2] = {&st.tapA(), &st.tapB()};
    const char* tparams[2] = {"rackReverbRate48", "rackReverbVint"};
    const char* tlabels[2] = {"24k", "Vint"};
    const help::Key tkeys[2] = {help::Key::rackReverbRate48,
                                help::Key::rackReverbVint};
    // Lit state per button. 24k is the one INVERSE entry: lit = rate48 == 0
    // (24 kHz = vintage ON), while Vint lights when its param is 1 -- so 24k's
    // click writes the complement (writeInv). Writing `on` straight for 24k
    // would store the value it already holds in BOTH directions: a dead
    // button (the same no-op class Rack Delay's 24k had before its writeInv
    // fix).
    const bool ton[2] = {b.rackReverbRate48 < 0.5, b.rackReverbVint >= 0.5};
    const bool writeInv[2] = {true, false};
    for (int i = 0; i < 2; ++i) {
      tbs[i]->setClickingTogglesState(true);
      tbs[i]->setButtonText(tlabels[i]);
      tbs[i]->setToggleState(ton[i], juce::dontSendNotification);
      tbs[i]->setHelpText(help::text(tkeys[i]));
      const std::string param = tparams[i];
      const char* label = tlabels[i];
      const bool inv = writeInv[i];
      tbs[i]->onClick = [this, param, label, inv, btn = tbs[i]]() {
        const bool on = btn->getToggleState();
        btn->setButtonText(juce::String(label) + (on ? ": On" : ": Off"));
        const double v = inv ? (on ? 0.0 : 1.0) : (on ? 1.0 : 0.0);
        services_.chain.setBlockParam(model_.selectedId,
                                      juce::String(param), v);
      };
      tbs[i]->setVisible(true);
      st.addAndMakeVisible(*tbs[i]);
    }
  } else if (k == "juneChorus") {
    // The June mode wave (2026-12): the mode line carries the ACTIVE mode
    // name + a voice summary ("Ensemble · 1+2"), the bbdDelay mode-line idiom;
    // it live-updates as the M1/M2 toggles flip (refreshModeLine runs on every
    // same-block chain revision).
    {
      const int mode = juce::jlimit(
          0, JuneChorus::kNumModes - 1, (int)std::lround(b.juneChorusMode));
      juce::String voices;
      if (b.juneChorusC1Enable >= 0.5) voices = "1";
      if (b.juneChorusC2Enable >= 0.5) voices += "+2";
      if (voices.isEmpty())
        voices = "off";
      modeLine = juce::String(JuneChorus::modeName(mode)) +
                 juce::String(juce::CharPointer_UTF8(" \u00b7 ")) + voices;
    }
    juce::TextButton* tbs[2] = {&st.tapA(), &st.tapB()};
    const char* tparams[2] = {"juneChorusC1Enable", "juneChorusC2Enable"};
    const char* tlabels[2] = {"M1", "M2"};
    const help::Key tkeys[2] = {help::Key::juneChorusC1Enable,
                                help::Key::juneChorusC2Enable};
    const bool ton[2] = {b.juneChorusC1Enable >= 0.5, b.juneChorusC2Enable >= 0.5};
    for (int i = 0; i < 2; ++i) {
      tbs[i]->setClickingTogglesState(true);
      tbs[i]->setButtonText(tlabels[i]);
      tbs[i]->setToggleState(ton[i], juce::dontSendNotification);
      tbs[i]->setHelpText(help::text(tkeys[i]));
      const std::string param = tparams[i];
      const char* label = tlabels[i];
      tbs[i]->onClick = [this, param, label, btn = tbs[i]]() {
        const bool on = btn->getToggleState();
        btn->setButtonText(juce::String(label) + (on ? ": On" : ": Off"));
        services_.chain.setBlockParam(model_.selectedId, juce::String(param), on ? 1.0 : 0.0);
      };
      tbs[i]->setVisible(true);
      st.addAndMakeVisible(*tbs[i]);
    }
    st.tapC().setVisible(false);
    st.tapD().setVisible(false);
    st.tapE().setVisible(false);
    st.tapeSync().setVisible(false);
    // Preset bar (the 2026-12 mode wave): juneChorus carries its OWN branch
    // (the shared reveal branch never sees it), so reveal the four preset
    // buttons here -- the same wiring the bbdDelay branch uses (the Default/
    // Ensemble/Warm factory presets live in presetFactoryTable; user presets
    // persist via t3k::presets::Store).
    st.presetB().setButtonText("Presets");
    st.presetB().setHelpText("Choose a preset (built-in or user)");
    st.presetB().setVisible(true);
    st.presetNameB().setHelpText("Rename the current user preset");
    st.presetNameB().setVisible(true);
    st.savePresetB().setHelpText("Save the current program + controls as a user preset");
    st.savePresetB().setVisible(true);
    st.deletePresetB().setHelpText("Delete the current user preset");
    st.deletePresetB().setVisible(true);
    updatePresetButtons();
  } else if (k == "bbdChorus") {
    // BBD Chorus: same 14-knob bbdChorusFull face as June Chorus + the Clean
    // gain-stage toggle (tapA slot) -> attenuate into the grain stage + make up
    // after. The mode line carries the ACTIVE mode name (the mode button's
    // family menu picks it); the Clean toggle keeps riding the tapA header slot.
    {
      const int mode = juce::jlimit(
          0, BbdChorus::kNumModes - 1, (int)std::lround(b.bbdChorusMode));
      modeLine = juce::String(BbdChorus::modeName(mode));
    }
    auto* cb = &st.tapA();
    cb->setClickingTogglesState(true);
    cb->setButtonText("Clean");
    cb->setToggleState(b.bbdChorusClean >= 0.5, juce::dontSendNotification);
    cb->setHelpText(help::text(help::Key::bbdChorusClean));
    cb->onClick = [this, btn = cb]() {
      const bool on = btn->getToggleState();
      btn->setButtonText(on ? "Clean: On" : "Clean: Off");
      services_.chain.setBlockParam(model_.selectedId, "bbdChorusClean", on ? 1.0 : 0.0);
    };
    cb->setVisible(true);
    st.addAndMakeVisible(*cb);
    st.tapB().setVisible(false);
    st.tapC().setVisible(false);
    st.tapD().setVisible(false);
    st.tapE().setVisible(false);
    st.tapeSync().setVisible(false);
    // Preset bar (the 2026-12 mode wave): bbdChorus carries its OWN branch (the
    // shared reveal branch never sees it), so reveal the four preset buttons
    // here -- the same wiring the juneChorus branch uses (the Default/Ensemble/
    // Warm factory presets live in presetFactoryTable; user presets persist via
    // t3k::presets::Store).
    st.presetB().setButtonText("Presets");
    st.presetB().setHelpText("Choose a preset (built-in or user)");
    st.presetB().setVisible(true);
    st.presetNameB().setHelpText("Rename the current user preset");
    st.presetNameB().setVisible(true);
    st.savePresetB().setHelpText("Save the current program + controls as a user preset");
    st.savePresetB().setVisible(true);
    st.deletePresetB().setHelpText("Delete the current user preset");
    st.deletePresetB().setVisible(true);
    updatePresetButtons();
  } else if (k == "c1Chorus") {
    // C-1 Chorus: the mode line carries the ACTIVE mode name (the mode
    // button's menu picks it). Stereo Spread is a strip KNOB now (the
    // spc-1797562717247 wave replaced the tapA On/Off toggle) -- the grid
    // carries it as the 8th entry of c1ChorusStripSpecs; no header slot.
    {
      const int mode = juce::jlimit(
          0, C1Chorus::kNumModes - 1, (int)std::lround(b.c1ChorusMode));
      modeLine = juce::String(C1Chorus::modeName(mode));
      // Mode-inactive grey-out (spec spc-1797562658291, the overdrive
      // Germanium precedent: setEnabled(false) + setAlpha; the 2026-12
      // eight-mode wave extends the law from the mode pair to the FAMILIES
      // via C1Chorus::isVibratoFamily -- the one spelling the engine reads).
      // The Chorus family leaves the Vibrato dials inert; the Vibrato family
      // supersedes Intensity (the vibRate/vibDepth pair drives rate+depth)
      // and mutes the dry, which makes Stereo Spread behaviorally inert
      // (keepWet = 1 - spread*gate, C1Chorus.cpp). This runs on every
      // in-place refresh, so a mode-menu pick dims live; the fresh-pick path
      // re-applies at the rebuildStripKnobs tail (the Germanium both-places
      // rule).
      const bool vib = C1Chorus::isVibratoFamily(mode);
      for (auto* knob : st.knobs()) {
        const auto lbl = knob->knobLabel();
        const bool dim = vib ? (lbl == "Intensity" || lbl == "Spread")
                             : (lbl == "Vib Depth" || lbl == "Vib Rate");
        knob->setEnabled(!dim);
        knob->setAlpha(dim ? theme::kDisabledOpacity : 1.0f);
      }
    }
    // Preset bar (the 2026-12 mode wave): c1Chorus carries its OWN branch (the
    // bbdChorus pattern -- the shared reveal branch never sees it), so reveal
    // the four preset buttons here (the Default/Classic/Ensemble/Spin factory
    // rows live in presetFactoryTable; user presets persist via
    // t3k::presets::Store).
    st.presetB().setButtonText("Presets");
    st.presetB().setHelpText("Choose a preset (built-in or user)");
    st.presetB().setVisible(true);
    st.presetNameB().setHelpText("Rename the current user preset");
    st.presetNameB().setVisible(true);
    st.savePresetB().setHelpText("Save the current program + controls as a user preset");
    st.savePresetB().setVisible(true);
    st.deletePresetB().setHelpText("Delete the current user preset");
    st.deletePresetB().setVisible(true);
    updatePresetButtons();
  } else if (k == "studioCompressor") {
    modeLine = StudioCompressor::modeName(b.studioCompressorMode);
    // The GR bar joins the mode line (the gallery tile's GrMeter widget):
    // repoint it at THIS block's store id and reveal it -- the only kind
    // that shows it (the default hide above keeps it off every other face).
    st.grMeter().setId(MeterStore::blockGrId(std::string(b.blockId)));
    st.grMeter().setVisible(true);
    // The None/Stan/HQ latency cycle rides the header row beside the mode
    // bar (the imperator Clip/Supply CycleToggle pattern) -- its UI home
    // (review MAJOR-1): the cycle is paramsFor entry 16, but the strip's
    // 2x9 grid is full at 18 knobs (kMaxKnobs) and the studioCompFace layout
    // maps rows into two Y-bands only, so a 19th knob would overlap. The
    // strip's knob table (studioCompStripSpecs) deliberately excludes it;
    // this strip is the control. refreshModeLine OWNS the resync (the
    // echoBoost rule): setSelected / onCycle come from the param on every
    // refresh, so a chain revision or a state restore can't leave a stale
    // highlight. The screen-reader name rides the (invisible) button text --
    // "Latency: Stan" -- the same a11y contract as the imperator strips.
    const int latencyCell =
        juce::jlimit(0, 2, (int)std::lround(b.studioCompressorLatencyMode));
    st.scLatencyToggle().setSelected(latencyCell);
    st.scLatencyToggle().setHelpText(
        help::text(help::Key::studioCompressorLatencyMode));
    st.scLatencyToggle().setButtonText(
        juce::String("Latency: ") +
        st.scLatencyToggle().labels()[(size_t)latencyCell]);
    st.scLatencyToggle().onCycle = [this](int cell) {
      services_.chain.setBlockParam(
          model_.selectedId, juce::String(kStudioCompHeaderCycleParam),
          (double)cell);
    };
    st.scLatencyToggle().setVisible(true);
    st.addAndMakeVisible(st.scLatencyToggle());
  } else if (k == "fetCompressor") {
    // Three-axis contract: the mode line carries the ACTIVE CIRCUIT mode (the
    // mode button's menu picks it -- modeTable's fetCompressor entry); the
    // factory presets ride the shared preset bar (the second chain's shared
    // reveal list -- the node-strip preset-bar pattern; the type-line preset
    // menu was retired in its favor); the DETECT knob is the strip's 12th
    // effect knob. The GR bar joins the mode line (the studioCompressor
    // pattern): repoint it at THIS block's store id and reveal it. The bar
    // takes the header row unshifted (FET carries no header toggles) and the
    // GR meter right-aligns past it (no overlap at the design width).
    modeLine = juce::String(FetCompressor::circuitModeName(
        juce::jlimit(0, FetCompressor::kNumCircuitModes - 1, b.fetMode)));
    st.grMeter().setId(MeterStore::blockGrId(std::string(b.blockId)));
    st.grMeter().setVisible(true);
    // The type button stays hidden -- fetCompressor is listed in the second
    // chain's shared preset-bar branch, whose tb state this kind must assert
    // itself (the final else's tb.setVisible(false) never runs for it; the
    // ampTremolo precedent). The retired type-line preset menu left no other
    // reader of fetPreset on the strip.
    st.typeB().setVisible(false);
  } else if (k == "studioChorus") {
    modeLine = StudioChorus::modeName(b.studioChorusMode);
  } else if (k == "vibrato") {
    // Vibrato: the mode line carries the ACTIVE mode name (the mode button's
    // family menu picks it -- modeTable's vibrato entry); no header-slot
    // toggles in v1 (the six knobs ride the generic 2-rows-of-6 strip grid).
    modeLine = juce::String(Vibrato::modeName(
        juce::jlimit(0, Vibrato::kNumModes - 1, b.vibratoMode)));
    st.tapA().setVisible(false);
    st.tapB().setVisible(false);
    st.tapC().setVisible(false);
    st.tapD().setVisible(false);
    st.tapE().setVisible(false);
    st.tapeSync().setVisible(false);
  } else if (k == "phaser") {
    // Phaser: the mode line carries the ACTIVE mode name (the mode button's
    // family menu picks it -- modeTable's phaser entry); no header-slot
    // toggles in v1 (the four knobs ride the generic strip grid).
    modeLine = juce::String(Phaser::modeName(
        juce::jlimit(0, Phaser::kNumModes - 1, b.phaserMode)));
    st.tapA().setVisible(false);
    st.tapB().setVisible(false);
    st.tapC().setVisible(false);
    st.tapD().setVisible(false);
    st.tapE().setVisible(false);
    st.tapeSync().setVisible(false);
  } else if (k == "autowah") {
    // Auto Wah: the mode line carries the ACTIVE mode NAME ONLY ("Quack" --
    // the 2026-12-15 ruling: the direction moved OFF the mode line onto the
    // Up|Down CycleToggle beside the name, the studioCompressor latency idiom;
    // the old "· Up" half is redundant with the highlighted cycle cell).
    // modeTable's single-column autowah entry picks the mode. The six knobs
    // ride the generic strip grid.
    modeLine = juce::String(AutoWah::modeName(
        juce::jlimit(0, AutoWah::kNumModes - 1, b.autoWahMode)));
    st.tapA().setVisible(false);
    st.tapB().setVisible(false);
    st.tapC().setVisible(false);
    st.tapD().setVisible(false);
    st.tapE().setVisible(false);
    st.tapeSync().setVisible(false);
    // The Direction cycle (the studioCompressor latency recipe -- the
    // user's 2026-12-15 ruling replaced the plain tapC Up/Down toggle, which
    // no header branch ever laid out): a momentary segmented cycler whose
    // highlight rides the stored autowahDirection. refreshModeLine OWNS the
    // resync (the echoBoost rule): setSelected / onCycle come from the param
    // on every refresh, so a chain revision or a state restore can't leave a
    // stale highlight. Clicking glides the polarity engine-side (no click);
    // NEVER moves a knob (the zero-seed law). The screen-reader name rides
    // the (invisible) button text -- "Direction: Up" -- the same a11y
    // contract as the imperator/studioCompressor strips.
    const int dirCell =
        juce::jlimit(0, AutoWah::kNumDirections - 1, b.autoWahDirection);
    st.awDirToggle().setSelected(dirCell);
    st.awDirToggle().setHelpText(help::text(help::Key::autowahDirection));
    st.awDirToggle().setButtonText(
        juce::String("Direction: ") +
        st.awDirToggle().labels()[(size_t)dirCell]);
    st.awDirToggle().onCycle = [this](int cell) {
      services_.chain.setBlockParam(model_.selectedId, "autowahDirection",
                                    (double)cell);
    };
    st.awDirToggle().setVisible(true);
    st.addAndMakeVisible(st.awDirToggle());
  } else if (k == "uniMod") {
    modeLine = juce::String(UniMod::modeName(
        juce::jlimit(0, UniMod::kNumModes - 1, b.uniModMode)));
    // The 2026-12 mode wave: the old Chor|Vib toggle PAIR is gone -- the
    // mode button above carries the ACTIVE mode name and the family menu in
    // openModeMenu picks among all 8 modes (the juneChorus pattern). What
    // stays in the header slot: the /2 lamp-rate sub-octave toggle and the
    // Fat toggle (both 0/1 toggle buttons, refreshModeLine owns state).
    auto* d2 = &st.tapC();
    d2->setClickingTogglesState(true);
    d2->setButtonText("/2");
    d2->setToggleState(b.uniModSpeedDiv2 >= 1, juce::dontSendNotification);
    d2->setHelpText(help::text(help::Key::uniModSpeedDiv2));
    d2->onClick = [this, btn = d2]() {
      const bool on = btn->getToggleState();
      btn->setButtonText(juce::String("/2") + (on ? ": On" : ": Off"));
      services_.chain.setBlockParam(
          model_.selectedId, "uniModSpeedDiv2", on ? 1.0 : 0.0);
    };
    d2->setVisible(true);
    st.addAndMakeVisible(*d2);
    // The Fat toggle (same 0/1 pattern as the /2 above): greatly strengthens
    // the effect in every mode (kBigAmpMul drive scale + kBigDryMax dry leg).
    auto* big = &st.tapD();
    big->setClickingTogglesState(true);
    big->setButtonText("Fat");
    big->setToggleState(b.uniModBig >= 1, juce::dontSendNotification);
    big->setHelpText(help::text(help::Key::uniModBig));
    big->onClick = [this, btn = big]() {
      const bool on = btn->getToggleState();
      btn->setButtonText(juce::String("Fat") + (on ? ": On" : ": Off"));
      services_.chain.setBlockParam(
          model_.selectedId, "uniModBig", on ? 1.0 : 0.0);
    };
    big->setVisible(true);
    st.addAndMakeVisible(*big);
    st.tapE().setVisible(false);
    st.tapeSync().setVisible(false);
  } else if (k == "studioreverb") {
    modeLine = StudioReverb::modeName(b.studioReverbMode);
    // Space-size selector on the mode line, between the voice name and the
    // preset bar. Click cycles Tight > Normal > Lush.
    st.spaceB().setButtonText(studioReverbSpaceName(b.studioReverbSpace));
    st.spaceB().setToggleState(std::round(b.studioReverbSpace) == 2.0,
                               juce::dontSendNotification);
    st.spaceB().setHelpText(studioReverbSpaceTooltip(b.studioReverbSpace));
    st.spaceB().setVisible(true);
  } else if (k == "tapeEcho") {
    // Compact summary of the four toggles: "H1+H3 · Rev" ("Rev" only when
    // the spring return is on; "No heads" when none are active).
    juce::String heads;
    if (b.tapeEchoHead1 >= 0.5) heads += "H1";
    if (b.tapeEchoHead2 >= 0.5) { if (heads.isNotEmpty()) heads += "+"; heads += "H2"; }
    if (b.tapeEchoHead3 >= 0.5) { if (heads.isNotEmpty()) heads += "+"; heads += "H3"; }
    if (heads.isEmpty()) heads = "No heads";
    if (b.tapeEchoRev >= 0.5)
      heads += juce::String(juce::CharPointer_UTF8(" \u00b7 Rev"));
    // Mode wave (2026-12): the bar leads with the current MODE name (the mode
    // button's menu picks it) and keeps the head summary alongside -- the
    // same " \u00b7 " separator idiom as the rackDelay branch below.
    const int mode =
        juce::jlimit(0, TapeEcho::kNumModes - 1, (int)std::lround(b.tapeEchoMode));
    modeLine = juce::String(TapeEcho::modeName(mode)) +
               juce::String(juce::CharPointer_UTF8(" \u00b7 ")) + heads;
    // The five H1/H2/H3/Rev/Sync toggle buttons in the strip (same 0/1
    // toggle pattern as the studioDelay Tap A-D buttons below). (Rec/Hum are
    // pinned to fixed defaults -- record on, 60 Hz hum -- no UI; the spring
    // tank is pinned to the Classic law and has no mode UI.) The ping-pong
    // toggle came off the strip 2026-12 (product call -- the feature returns
    // later after character tuning); tapeEchoPingPong stays settable via
    // saved states and the engine law is untouched.
    juce::TextButton* tbs[5] = {&st.tapA(), &st.tapB(), &st.tapC(), &st.tapD(),
                                &st.tapeSync()};
    const char* tparams[5] = {"tapeEchoHead1", "tapeEchoHead2",
                              "tapeEchoHead3", "tapeEchoRev", "tapeEchoSync"};
    const char* tlabels[5] = {"H1", "H2", "H3", "Rev", "Sync"};
    const help::Key tkeys[5] = {help::Key::tapeEchoHead1, help::Key::tapeEchoHead2,
                                help::Key::tapeEchoHead3, help::Key::tapeEchoRev,
                                help::Key::tapeEchoSync};
    const bool ton[5] = {b.tapeEchoHead1 >= 0.5, b.tapeEchoHead2 >= 0.5,
                         b.tapeEchoHead3 >= 0.5, b.tapeEchoRev >= 0.5,
                         b.tapeEchoSync >= 0.5};
    for (int i = 0; i < 5; ++i) {
      tbs[i]->setClickingTogglesState(true);
      tbs[i]->setButtonText(tlabels[i]);
      tbs[i]->setToggleState(ton[i], juce::dontSendNotification);
      tbs[i]->setHelpText(help::text(tkeys[i]));
      const std::string param = tparams[i];
      const char* label = tlabels[i];
      tbs[i]->onClick = [this, param, label, btn = tbs[i]]() {
        const bool on = btn->getToggleState();
        btn->setButtonText(juce::String(label) + (on ? ": On" : ": Off"));
        services_.chain.setBlockParam(
            model_.selectedId, juce::String(param), on ? 1.0 : 0.0);
      };
      tbs[i]->setVisible(true);
      st.addAndMakeVisible(*tbs[i]);
    }
    // Preset bar (the 2026-12 mode wave): tapeEcho carries its OWN branch
    // above (the shared reveal branch below never sees it), so reveal the
    // four preset buttons here -- the same wiring the retroreverb/rackreverb
    // branch uses (the Fresh/Vintage factory presets live in
    // presetFactoryTable; user presets persist via t3k::presets::Store).
    st.presetB().setButtonText("Presets");
    st.presetB().setHelpText("Choose a preset (built-in or user)");
    st.presetB().setVisible(true);
    st.presetNameB().setHelpText("Rename the current user preset");
    st.presetNameB().setVisible(true);
    st.savePresetB().setHelpText("Save the current program + controls as a user preset");
    st.savePresetB().setVisible(true);
    st.deletePresetB().setHelpText("Delete the current user preset");
    st.deletePresetB().setVisible(true);
    updatePresetButtons();
  } else if (k == "rackDelay") {
    // The mode bar shows a TAP SUMMARY of which taps are on, mirroring the
    // TapeEcho head-summary format ("H1" / "H1+H2" / "No heads") with T1/T2/T3:
    // "T1" / "T1+T2" / "T1+T3" / "T1+T2+T3" / "No taps". It live-updates as the
    // T1/T2/T3 buttons toggle (refreshModeLine runs on every same-block chain
    // revision).
    juce::String taps;
    if (b.rackDelayTap1 >= 0.5) taps += "T1";
    if (b.rackDelayTap2 >= 0.5) { if (taps.isNotEmpty()) taps += "+"; taps += "T2"; }
    if (b.rackDelayTap3 >= 0.5) { if (taps.isNotEmpty()) taps += "+"; taps += "T3"; }
    if (taps.isEmpty()) taps = "No taps";
    // Mode wave (2026-12): the bar leads with the current MODE name (the mode
    // button's menu picks it) and keeps the tap summary alongside -- the same
    // " \u00b7 " separator idiom as the echoBoost "Tone · Style" line.
    const int mode =
        juce::jlimit(0, RackDelay::kNumModes - 1, (int)std::lround(b.rackDelayMode));
    modeLine = juce::String(RackDelay::modeName(mode)) +
               juce::String(juce::CharPointer_UTF8(" \u00b7 ")) + taps;
    // The six 24k/Vint/T1/T2/T3/2x toggle buttons sit beside the mode bar --
    // same 0/1 toggle pattern, label format and header-row placement as the
    // TapeEcho H1/H2/H3/Rev/Sync heads above. 24k is leftmost (directly right
    // of the mode readout), Vint sits beside it (the one-shot fidelity latch:
    // ON = the vintage 24k/12-bit/80 Hz floor, the boot default; OFF = the
    // 48k/24-bit/20 Hz hi-fi set -- the serialized key stays rackDelayVint
    // for save-state compatibility), 2x sits far right after T3. T1/T2/T3 are
    // the routing controls (the bar reflects their state); 2x doubles the time
    // and 24k switches the internal line rate (24 kHz = vintage ON, 48 kHz =
    // hi-fi OFF; each shows its own On/Off state). The ping-pong toggle came
    // off the strip 2026-12 (product call -- the feature returns later after
    // character tuning); rackDelayPingPong stays settable via saved states and
    // the engine law is untouched.
    juce::TextButton* tbs[6] = {&st.tapA(), &st.tapB(), &st.tapC(), &st.tapD(),
                                &st.tapE(), &st.tapeSync()};
    const char* tparams[6] = {"rackDelayRate48", "rackDelayVint", "rackDelayTap1",
                              "rackDelayTap2", "rackDelayTap3",
                              "rackDelayTime2x"};
    const char* tlabels[6] = {"24k", "Vint", "T1", "T2", "T3", "2x"};
    const help::Key tkeys[6] = {help::Key::rackDelayRate48,
                                help::Key::rackDelayVint,
                                help::Key::rackDelayTap1,
                                help::Key::rackDelayTap2,
                                help::Key::rackDelayTap3,
                                help::Key::rackDelayTime2x};
    // Lit state per button. 24k is the one INVERSE entry: lit = rate48 == 0
    // (24 kHz = vintage ON), while Vint/T1/T2/T3/2x light when their param is
    // 1 -- so 24k's click writes the complement (writeInv). Writing `on`
    // straight for 24k would store the value it already holds in BOTH
    // directions: a dead button (the same no-op class the inverse "Hifi"
    // presentation had on rackDelayVint).
    const bool ton[6] = {b.rackDelayRate48 < 0.5, b.rackDelayVint >= 0.5,
                         b.rackDelayTap1 >= 0.5,
                         b.rackDelayTap2 >= 0.5,
                         b.rackDelayTap3 >= 0.5,
                         b.rackDelayTime2x >= 0.5};
    const bool writeInv[6] = {true, false, false, false, false, false};
    for (int i = 0; i < 6; ++i) {
      tbs[i]->setClickingTogglesState(true);
      tbs[i]->setButtonText(tlabels[i]);
      tbs[i]->setToggleState(ton[i], juce::dontSendNotification);
      tbs[i]->setHelpText(help::text(tkeys[i]));
      const std::string param = tparams[i];
      const char* label = tlabels[i];
      const bool inv = writeInv[i];
      tbs[i]->onClick = [this, param, label, inv, btn = tbs[i]]() {
        const bool on = btn->getToggleState();
        btn->setButtonText(juce::String(label) + (on ? ": On" : ": Off"));
        const double v = inv ? (on ? 0.0 : 1.0) : (on ? 1.0 : 0.0);
        services_.chain.setBlockParam(model_.selectedId, juce::String(param), v);
      };
      tbs[i]->setVisible(true);
      st.addAndMakeVisible(*tbs[i]);
    }
  } else if (k == "bbdDelay") {
    // The mode bar leads with the current MODE name (the mode button's family
    // menu picks it) and keeps the TAP SUMMARY alongside -- the ACTIVE taps
    // only ("T1" / "T2+T3" / "No taps"), the rackDelay " \u00b7 " idiom. It
    // live-updates as the T1/T2/T3 buttons toggle (refreshModeLine runs on
    // every same-block chain revision).
    juce::String taps;
    if (b.bbdDelayTap1 >= 0.5) taps = "T1";
    if (b.bbdDelayTap2 >= 0.5) taps += (taps.isEmpty() ? "T2" : "+T2");
    if (b.bbdDelayTap3 >= 0.5) taps += (taps.isEmpty() ? "T3" : "+T3");
    if (taps.isEmpty())
      taps = "No taps";
    const int mode =
        juce::jlimit(0, BbdDelay::kNumModes - 1, (int)std::lround(b.bbdDelayMode));
    modeLine = juce::String(BbdDelay::modeName(mode)) +
               juce::String(juce::CharPointer_UTF8(" \u00b7 ")) + taps;
    // The T1/T2/T3 tap toggles sit beside the mode bar (the rackDelay header
    // pattern; layoutStripKnobs' bd slot positions them, the preset bar shifts
    // right around them). refreshModeLine OWNS the resync: toggle state +
    // labels come from the params on every refresh, so a chain revision or a
    // state restore can't leave a stale highlight. The screen-reader name
    // rides the button text ("T2: On"). T1 gates the MAIN read into the wet
    // sum (default ON); toggling it off keeps the loop recirculating.
    juce::TextButton* tbs[3] = {&st.tapA(), &st.tapB(), &st.tapC()};
    const char* tparams[3] = {"bbdDelayTap1", "bbdDelayTap2", "bbdDelayTap3"};
    const char* tlabels[3] = {"T1", "T2", "T3"};
    const help::Key tkeys[3] = {help::Key::bbdDelayTap1,
                                help::Key::bbdDelayTap2,
                                help::Key::bbdDelayTap3};
    const bool ton[3] = {b.bbdDelayTap1 >= 0.5, b.bbdDelayTap2 >= 0.5,
                         b.bbdDelayTap3 >= 0.5};
    for (int i = 0; i < 3; ++i) {
      tbs[i]->setClickingTogglesState(true);
      tbs[i]->setButtonText(tlabels[i]);
      tbs[i]->setToggleState(ton[i], juce::dontSendNotification);
      tbs[i]->setHelpText(help::text(tkeys[i]));
      const std::string param = tparams[i];
      const char* label = tlabels[i];
      tbs[i]->onClick = [this, param, label, btn = tbs[i]]() {
        const bool on = btn->getToggleState();
        btn->setButtonText(juce::String(label) + (on ? ": On" : ": Off"));
        services_.chain.setBlockParam(
            model_.selectedId, juce::String(param), on ? 1.0 : 0.0);
      };
      tbs[i]->setVisible(true);
      st.addAndMakeVisible(*tbs[i]);
    }
    st.tapD().setVisible(false);
    st.tapE().setVisible(false);
    st.tapeSync().setVisible(false);
    // Preset bar (the 2026-12 mode wave): bbdDelay carries its OWN branch
    // (the shared reveal branch never sees it), so reveal the four preset
    // buttons here -- the same wiring the tapeEcho branch uses (the
    // Default/Chip factory presets live in presetFactoryTable; user presets
    // persist via t3k::presets::Store).
    st.presetB().setButtonText("Presets");
    st.presetB().setHelpText("Choose a preset (built-in or user)");
    st.presetB().setVisible(true);
    st.presetNameB().setHelpText("Rename the current user preset");
    st.presetNameB().setVisible(true);
    st.savePresetB().setHelpText("Save the current program + controls as a user preset");
    st.savePresetB().setVisible(true);
    st.deletePresetB().setHelpText("Delete the current user preset");
    st.deletePresetB().setVisible(true);
    updatePresetButtons();
  } else if (k == "echoBoost") {
    // Compact summary of the two cycle selects -- "Mid · Mod" (Tone · Style),
    // the tapeEcho head-summary format (the same short labels the strips use). Tone/Style/Link were unreachable in
    // the node view (paramsFor deliberately keeps them off the knob face --
    // EffectParams.cpp): they ride the strip header here as the gallery's
    // CycleToggle strips; the 0/1 Link toggle (the bbdChorus Clean pattern)
    // stays wired but is HIDDEN while kEchoBoostShowLink is false.
    static const char* toneNames[3] = {"Brt", "Mid", "Dark"};  // stored order
    static const char* styleNames[3] = {"Vint", "Mod", "Hifi"};  // stored order
    const int tone = juce::jlimit(0, 2, (int)std::lround(b.echoBoostMode));
    const int style = juce::jlimit(0, 2, (int)std::lround(b.echoBoostOutputLoad));
    modeLine = juce::String(toneNames[tone]) +
               juce::String(juce::CharPointer_UTF8(" \u00b7 ")) +
               juce::String(styleNames[style]);
    // refreshModeLine OWNS the resync (the rackDelay rule): setSelected /
    // toggle state come from the params on every refresh, so a chain revision
    // or a state restore can't leave a stale highlight. The screen-reader
    // name rides the (invisible) button text -- "Tone: Dark" -- the same
    // a11y contract as the gallery tile's updateEchoBoostA11y.
    const int toneCell = echoBoostToneCell(b.echoBoostMode);
    const int styleCell = echoBoostStyleCell(b.echoBoostOutputLoad);
    st.ebTone().setSelected(toneCell);
    st.ebTone().setHelpText(help::text(help::Key::echoBoostMode));
    st.ebTone().setButtonText(
        juce::String("Tone: ") + st.ebTone().labels()[static_cast<size_t>(toneCell)]);
    st.ebTone().onCycle = [this](int cell) {
      services_.chain.setBlockParam(model_.selectedId, "echoBoostMode",
                                    (double)kEchoBoostToneStored[cell]);
    };
    st.ebTone().setVisible(true);
    st.addAndMakeVisible(st.ebTone());
    st.ebStyle().setSelected(styleCell);
    st.ebStyle().setHelpText(help::text(help::Key::echoBoostOutputLoad));
    st.ebStyle().setButtonText(
        juce::String("Style: ") + st.ebStyle().labels()[static_cast<size_t>(styleCell)]);
    st.ebStyle().onCycle = [this](int cell) {
      services_.chain.setBlockParam(model_.selectedId, "echoBoostOutputLoad",
                                    (double)cell);
    };
    st.ebStyle().setVisible(true);
    st.addAndMakeVisible(st.ebStyle());
    // Link: the trim-link 0/1 toggle (tapA slot, the bbdChorus Clean pattern).
    // Hidden for now (kEchoBoostShowLink false) -- tapA_ keeps the
    // refreshModeLine default setVisible(false), so no control is attached.
    if (kEchoBoostShowLink) {
      auto* lb = &st.tapA();
      lb->setClickingTogglesState(true);
      lb->setButtonText("Link");
      lb->setToggleState(b.echoBoostTrimLink >= 0.5, juce::dontSendNotification);
      lb->setHelpText(help::text(help::Key::echoBoostTrimLink));
      lb->onClick = [this, btn = lb]() {
        const bool on = btn->getToggleState();
        btn->setButtonText(on ? "Link: On" : "Link: Off");
        services_.chain.setBlockParam(model_.selectedId, "echoBoostTrimLink",
                                      on ? 1.0 : 0.0);
      };
      lb->setVisible(true);
      st.addAndMakeVisible(*lb);
    }
    st.tapB().setVisible(false);
    st.tapC().setVisible(false);
    st.tapD().setVisible(false);
    st.tapE().setVisible(false);
    st.tapeSync().setVisible(false);
  } else if (k == "imperator" || k == "timotheos") {
    // Live summaries of the two detent selects (the tapeEcho head-summary
    // pattern): Imperator "Soft · 9V" (clip + supply), Timotheos "Open · 9V".
    // The imperator names come from the KnobScale detent faces (identity
    // storage -- format() keeps working); the Timotheos Clip name routes
    // through the kTimotheosClipCellOfStored swap into the strip's OWN labels
    // (display Open|Soft|Hard over the engine's Hard=0/Open=1/Soft=2 storage),
    // so summary and highlight cannot drift. Clip + Supply were unreachable
    // on the knob face (paramsFor deliberately keeps them off --
    // EffectParams.cpp): they ride the strip header here as the gallery's
    // CycleToggle strips. refreshModeLine OWNS the resync (the echoBoost
    // rule): setSelected / onCycle come from the params on every refresh, so
    // a chain revision or a state restore can't leave a stale highlight. The
    // screen-reader name rides the (invisible) button text -- "Clip: Open" --
    // the same a11y contract as the gallery tile's updateClipSupplyA11y.
    const juce::String dot = juce::String(juce::CharPointer_UTF8(" \u00b7 "));
    const bool timo = (k == "timotheos");
    const int clipCell =
        timo ? timotheosClipCell(b.timotheosClip)
             : juce::jlimit(0, 2, (int)std::lround(b.imperatorClipMode));
    const int supplyCell =
        juce::jlimit(0, 2, (int)std::lround(timo ? b.timotheosSupply
                                                 : b.imperatorSupply));
    modeLine =
        (timo ? juce::String(st.clipToggle().labels()[(size_t)clipCell])
              : scales::imperatorClipMode().format(b.imperatorClipMode / 2.0))
        + dot
        + (timo ? scales::timotheosSupply().format(b.timotheosSupply / 2.0)
                : scales::imperatorSupply().format(b.imperatorSupply / 2.0));
    st.clipToggle().setSelected(clipCell);
    st.clipToggle().setHelpText(help::text(
        timo ? help::Key::timotheosClip : help::Key::imperatorClipMode));
    st.clipToggle().setButtonText(
        juce::String("Clip: ") +
        st.clipToggle().labels()[static_cast<size_t>(clipCell)]);
    st.clipToggle().onCycle = [this, timo](int cell) {
      services_.chain.setBlockParam(
          model_.selectedId,
          timo ? juce::String("timotheosClip") : juce::String("imperatorClipMode"),
          timo ? (double)kTimotheosClipStored[cell] : (double)cell);
    };
    st.clipToggle().setVisible(true);
    st.addAndMakeVisible(st.clipToggle());
    st.supplyToggle().setSelected(supplyCell);
    st.supplyToggle().setHelpText(help::text(
        timo ? help::Key::timotheosSupply : help::Key::imperatorSupply));
    st.supplyToggle().setButtonText(
        juce::String("Supply: ") +
        st.supplyToggle().labels()[static_cast<size_t>(supplyCell)]);
    st.supplyToggle().onCycle = [this, timo](int cell) {
      services_.chain.setBlockParam(
          model_.selectedId,
          timo ? juce::String("timotheosSupply") : juce::String("imperatorSupply"),
          (double)cell);
    };
    st.supplyToggle().setVisible(true);
    st.addAndMakeVisible(st.supplyToggle());
  } else if (k == "ampTremolo") {
    // Style rides the mode line + menu (the bbdChorus pattern): the knob face
    // dropped it, so the strip header is the only Style control now. The
    // value formats through KnobScale::ampTremoloStyle -- the names source.
    modeLine = scales::ampTremoloStyle().format(
        juce::jlimit(0, AmpTremolo::kNumStyles - 1, b.ampTremoloStyle) /
        (double)(AmpTremolo::kNumStyles - 1));
    // The preset bar is revealed by the SECOND if-chain's shared branch below
    // (the retroreverb/rackreverb pattern; ampTremolo joined that list during
    // the no-preset-UI fix, when the final else's presetB hide still squashed
    // first-chain reveals -- the pin is AmpTremoloStripShowsPresetBar).
    // The strip carries no header toggles, so the bar takes the header row
    // unshifted. The type button stays hidden -- ampTremolo is listed in the
    // second chain's reverb-family branch, whose tb state this kind must
    // assert itself (the final else's tb.setVisible(false) never runs for it).
    st.typeB().setVisible(false);
  } else if (k == "stress8") {
    // Stress-8: the mode line carries BOTH header mode axes -- the active
    // COLOR and the active DYNAMICS law (the mode button's two-column menu
    // picks them; the gallery tile's header combo + dynamics popup are the
    // same axes). The GR bar joins the mode line (the
    // studioCompressor / fetCompressor pattern): repoint it at THIS block's
    // store id and reveal it. The strip carries no header toggles, so the bar
    // takes the header row unshifted. The type button stays hidden --
    // stress8 is listed in the second chain's shared preset-bar branch, whose
    // tb state this kind must assert itself (the fetCompressor precedent).
    modeLine = juce::String(stress8::s8AudioModeName(
                   juce::jlimit(0, Stress8DSP::kNumAudioModes - 1,
                                b.stress8AudioMode))) +
               juce::String(juce::CharPointer_UTF8(" \u00b7 ")) +
               juce::String(stress8::s8DynamicsModeName(
                   juce::jlimit(0, Stress8DSP::kNumDynamicsModes - 1,
                                b.stress8DynamicsMode)));
    st.grMeter().setId(MeterStore::blockGrId(std::string(b.blockId)));
    st.grMeter().setVisible(true);
    st.typeB().setVisible(false);
  } else if (k == "ampspring") {
    // Amp Spring: the mode line carries ALL THREE mode axes -- the active
    // TANK model, the active MIX mode, and the active PREAMP voice (Clean /
    // Tube / FET / Germ / HiFi; the mode button's menu picks them, the
    // gallery tile's header combo + mix popup + preamp popup are the same
    // axes). NO GR meter: a spring reverb has no gain reduction to show (the
    // default hide above keeps it off). The type button stays hidden --
    // ampspring is listed in the second chain's shared preset-bar branch,
    // whose tb state this kind must assert itself (the stress8 precedent).
    modeLine = juce::String(ampspring::asModelName(
                   juce::jlimit(0, AmpSpringDSP::kNumModels - 1,
                                b.ampSpringModel))) +
               juce::String(juce::CharPointer_UTF8(" \u00b7 ")) +
               juce::String(ampspring::asMixModeName(
                   juce::jlimit(0, AmpSpringDSP::kNumMixModes - 1,
                                b.ampSpringMixMode))) +
               juce::String(juce::CharPointer_UTF8(" \u00b7 ")) +
               juce::String(ampspring::asPreampTypeName(
                   juce::jlimit(0, AmpSpringDSP::kNumPreampTypes - 1,
                                b.ampSpringPreampType)));
    st.typeB().setVisible(false);
  } else if (k == "eptape") {
    // EP Tape: the mode line carries BOTH header mode axes -- the active
    // MODE (Echo / Off / SoundOnSound + the character voicings Studio /
    // Vintage / Worn / Slap / Dub / Cosmic / Punch) and the active PREAMP
    // character
    // (Early / Late / FET / Tube / Clean / Grit / Modern / Fat / Air; the mode button's two-column menu picks them, the
    // gallery tile's header combo + preamp popup are the same axes). The
    // ERASE momentary rides the header slot as a 44-px button (the
    // bbdChorus Clean single-button pattern; the preset bar shifts right
    // around it -- see layoutStripKnobs). The type button stays hidden --
    // eptape is listed in the second chain's shared preset-bar branch,
    // whose tb state this kind must assert itself (the stress8 precedent).
    // The active-heads summary rides the line in the TapeEcho format
    // ("Echo · Early · H1+H3"; "No heads" when every head is off) -- it
    // live-updates as the header toggles flip (refreshModeLine runs on every
    // same-block chain revision).
    juce::String heads;
    if (b.epTapeHead1 >= 0.5) heads += "H1";
    if (b.epTapeHead2 >= 0.5) { if (heads.isNotEmpty()) heads += "+"; heads += "H2"; }
    if (b.epTapeHead3 >= 0.5) { if (heads.isNotEmpty()) heads += "+"; heads += "H3"; }
    if (heads.isEmpty()) heads = "No heads";
    modeLine = scales::epTapeModeDisplayName(b.epTapeMode) +
               juce::String(juce::CharPointer_UTF8(" \u00b7 ")) +
               juce::String(eptape::epPreampTypeName(
                   juce::jlimit(0, EpTapeDSP::kNumPreampTypes - 1,
                                b.epTapePreampType))) +
               juce::String(juce::CharPointer_UTF8(" \u00b7 ")) + heads;
    // The ERASE momentary: a fire-and-forget setBlockParam on the
    // epTapeErase ACTION param (no state, no undo -- ProcessorChain's
    // action arm zero-fills the tape rings + the sound-on-sound loop).
    // Momentary: NOT a toggle (the value is ignored; the call IS the
    // action), so the toggle state stays off and the click re-fires every
    // press (the tap-button contract, minus the toggle).
    // The momentary rides tapE now: tapA/B/C are the H1/H2/H3 head toggles
    // below (the head wave took the old Erase slot's buttons).
    st.tapE().setClickingTogglesState(false);
    st.tapE().setButtonText("Erase");
    st.tapE().setHelpText(help::text(help::Key::epTapeErase));
    st.tapE().onClick = [this] {
      services_.chain.setBlockParam(model_.selectedId, "epTapeErase", 1.0);
    };
    // The ERASE momentary is HIDDEN (the 2026-12 UI tweak wave): the engine's
    // erase() + the epTapeErase action arm above stay -- kEpTapeShowErase
    // restores the button (and the header-slot layout in layoutStripKnobs).
    if constexpr (kEpTapeShowErase) {
      st.tapE().setVisible(true);
      st.addAndMakeVisible(st.tapE());
    } else {
      st.tapE().setVisible(false);
    }
    // The H1/H2/H3 playback-head toggles ride the header row right of the
    // mode button, left of the preset bar (the TapeEcho head pattern: pure
    // 0/1 routing buttons; STRIP-HEADER placement per the operator call --
    // the gallery tile face is unchanged). The mode line carries the
    // active-heads summary above.
    {
      juce::TextButton* tbs[3] = {&st.tapA(), &st.tapB(), &st.tapC()};
      const char* tparams[3] = {"epTapeHead1", "epTapeHead2", "epTapeHead3"};
      const char* tlabels[3] = {"H1", "H2", "H3"};
      const help::Key tkeys[3] = {help::Key::epTapeHead1, help::Key::epTapeHead2,
                                  help::Key::epTapeHead3};
      const bool ton[3] = {b.epTapeHead1 >= 0.5, b.epTapeHead2 >= 0.5,
                           b.epTapeHead3 >= 0.5};
      for (int i = 0; i < 3; ++i) {
        tbs[i]->setClickingTogglesState(true);
        tbs[i]->setButtonText(tlabels[i]);
        tbs[i]->setToggleState(ton[i], juce::dontSendNotification);
        tbs[i]->setHelpText(help::text(tkeys[i]));
        const std::string param = tparams[i];
        const char* label = tlabels[i];
        tbs[i]->onClick = [this, param, label, btn = tbs[i]]() {
          const bool on = btn->getToggleState();
          btn->setButtonText(juce::String(label) + (on ? ": On" : ": Off"));
          services_.chain.setBlockParam(
              model_.selectedId, juce::String(param), on ? 1.0 : 0.0);
        };
        tbs[i]->setVisible(true);
        st.addAndMakeVisible(*tbs[i]);
      }
    }
    st.typeB().setVisible(false);
  } else {
    modeLine = "Tone";
  }
  auto& mb = st.modeB();
  mb.setButtonText(modeLine);
  mb.setHelpText("Click to open the mode menu");
  mb.setVisible(true);
  auto& tb = st.typeB();
  if (b.isNamAmp) {
    // NAM Amp: the mode button IS the tone-stack selector -- "Tonestack:
    // <selected>" opens the full amp-circuit library on click (the type line
    // is folded into it, so it's hidden here). Load NAM + EQ Pos sit in the
    // same header row to its right (user m01371).
    const juce::String tsName =
        juce::String(AmpHeadToneStack::toneStack(b.ampToneStackStyle).name);
    mb.setButtonText("Tonestack: " + tsName);
    mb.setHelpText("Click to choose the tone stack (" +
                   juce::String(AmpHeadToneStack::numToneStacks()) +
                   " amp circuits)");
    tb.setVisible(false);
    // Load NAM / EQ Pos / EQ toggle: built + shown in rebuildStripKnobs,
    // which does NOT run on the in-place refresh path -- re-show them here
    // so a same-block refresh can't hide them via the default hide above
    // (same rule as the studioDelay tap buttons).
    st.loadNam().setVisible(true);
    st.eqPos().setVisible(true);
    st.eqToggle().setVisible(true);
    // Grey out inactive tone-stack knobs on every selection (not just rebuild).
    if (b.ampToneStackStyle >= 0 &&
        b.ampToneStackStyle < AmpHeadToneStack::numToneStacks()) {
      const int bands = AmpHeadToneStack::activeBands(b.ampToneStackStyle);
      for (int band = 0; band < 3; ++band) {
        const size_t ki = (size_t)(6 + band);
        const bool active = ((bands >> band) & 1) != 0;
        if (ki < st.knobs().size()) {
          st.knobs()[ki]->setEnabled(active);
          st.knobs()[ki]->setAlpha(active ? 1.0f : theme::kDisabledOpacity);
          if (!active)
            st.knobs()[ki]->setValue(0.5f);
        }
      }
    }
    // Fitted/Static voicing toggle: the mode axis next to the tone-stack
    // selector. Circuit styles switch between the exact modelled circuit
    // (Fitted, the default) and the simplified three-band Static voicing;
    // Generic has no Static mode (it IS the neutral generalized engine), so
    // the toggle hides there (style 0).
    if (b.ampToneStackStyle > 0 &&
        b.ampToneStackStyle < AmpHeadToneStack::numToneStacks()) {
      const int voicingCell = b.ampToneStackStatic ? 1 : 0;
      st.tsModeToggle().setSelected(voicingCell);
      st.tsModeToggle().setHelpText(
          "Voicing: Fitted = the exact modelled circuit; "
          "Static = a simplified three-band voicing of its character");
      // The screen-reader name rides the (invisible) button text -- the same
      // a11y contract as the echoBoost strips.
      st.tsModeToggle().setButtonText(
          juce::String("Voicing: ") +
          st.tsModeToggle().labels()[static_cast<size_t>(voicingCell)]);
      st.tsModeToggle().onCycle = [this](int cell) {
        services_.chain.setBlockParam(model_.selectedId, "ampToneStackStatic",
                                      (double)cell);
      };
      st.tsModeToggle().setVisible(true);
      st.addAndMakeVisible(st.tsModeToggle());
    } else {
      st.tsModeToggle().setVisible(false);
    }
  } else if (k == "convolution") {
    // The convolver has no mode axis: the line shows the kind, and the
    // waveform preview + IR loader fill the body (m01868).
    mb.setButtonText("CONVOLUTION");
    mb.setHelpText("Convolver -- IR waveform preview (the loaded kernel's envelope)");
    tb.setVisible(false);
    pullConvPreview(st, b);
    st.loadIr().setButtonText("Load IR...");
    st.loadIr().setVisible(true);
    // Export is always visible on the conv strip (right of Load IR, both
    // right of the CONVOLUTION mode bar — the user's m03044 call); the
    // no-IR guard toasts on click.
    st.settingsExport().setButtonText("Export");
    st.settingsExport().setVisible(true);
  } else if (k == "cabinet") {
    // Cabinet: TWO loaded IRs, each with its own Load button + waveform +
    // name line, + a Phase-Align button + Export (user m02510). Reuses the
    // strip's loadNam_/eqPos_ as "Load IR 2" + "Phase Align: Auto/Off".
    mb.setButtonText("CABINET");
    mb.setHelpText("Cabinet -- dual-IR blend (two loaded IRs, crossfaded by Blend)");
    tb.setVisible(false);
    st.loadIr().setButtonText("Load IR 1");
    st.loadIr().setVisible(true);
    st.loadNam().setButtonText("Load IR 2");
    st.loadNam().setVisible(true);
    st.eqPos().setButtonText(b.cabAutoAlign ? "Phase Align: Auto" : "Phase Align: Off");
    st.eqPos().setVisible(true);
    st.settingsExport().setButtonText("Export");
    st.settingsExport().setVisible(true);
    st.convPlot().setVisible(true);
    st.cabPlotB().setVisible(true);
    st.clearEqSliders();  // no NAM graphic-EQ sliders on the cabinet
    pullCabinetPreview(st, b);
  } else if (k == "reverb") {
    mb.setHelpText("Click to open the mode menu -- type: " +
                   juce::String(reverbTypeName(b.reverbMode, nodeReverbTypeOf(b, b.reverbMode))) +
                   " (click the type line to switch it)");
    const int nt = Reverb::numTypes(b.reverbMode);
    tb.setButtonText(reverbTypeName(b.reverbMode, nodeReverbTypeOf(b, b.reverbMode)));
    tb.setHelpText("Click to open the " +
                   juce::String(std::string(Reverb::modeName(b.reverbMode))) + " type menu");
    tb.setVisible(nt > 1);
  } else if (k == "retroreverb" || k == "studioreverb" || k == "rackreverb"
             || k == "studioChorus" || k == "springReverb"
             || k == "oceanReverb" || k == "ampTremolo" || k == "uniMod"
             || k == "vibrato" || k == "phaser" || k == "autowah" || k == "rackDelay"
             || k == "fetCompressor" || k == "stress8" || k == "ampspring"
             || k == "eptape") {
    // Preset bar: the retroreverb one carries the factory-224 preset table;
    // the studioreverb one carries the Default row (the 2026-12-15
    // default-preset law wave gave it a factory table -- before that its
    // Presets button was a dead no-op: openPresetMenu early-returns on an
    // empty factory table, so even the USER presets could not load) plus the
    // user's saved presets; the rackreverb one carries the Default row +
    // the 5 factory presets (Tight/Short/Medium/Long/Huge); the
    // springReverb one carries the 5 factory spring presets (mode pinned per
    // preset, RackReverb precedent); the oceanReverb one carries the 6
    // factory ocean presets (M6 re-cut: ONE per mode law --
    // Hall/Tape/Gated/Shimmer/Surf/Swell); the ampTremolo one carries the 5
    // factory ampTremolo presets (the 2026-12 wave -- ampTremolo rides this
    // list from the original no-preset-UI fix; the final else no longer
    // squashes first-chain reveals, so either chain would do); the uniMod one
    // carries the 5 factory UniMod presets (the 2026-12-15 mode wave --
    // Default/Swirl/Ensemble/Throb/Grit); the vibrato one carries the 7
    // vibrato rows (the 2026-12-15 wave + the default-preset-law Default
    // row -- Shimmer/Classic/Tape Wobble/Spin/Wide Drift/Random Warble);
    // the rackDelay one carries the Default row (the 2026-12-15
    // default-preset law wave's reachability repair -- the row existed but
    // the kind was missing from this list, so the bar never revealed and
    // Save captured nothing: presetCapture had no rackDelay branch). The
    // fetCompressor one carries the 6 factory FET presets (the node-strip
    // preset-bar wave -- the type-line preset menu was retired in its favor;
    // the rows reuse FetCompressor::presetName/presetForMode, each led by
    // its fetPreset label; the circuit mode and Detect knob stay off the
    // preset axis).
    // Factory-224 preset loader: a button right of the mode bar.
    st.presetB().setButtonText("Presets");
    st.presetB().setHelpText("Choose a preset (built-in or user)");
    st.presetB().setVisible(true);
    st.presetNameB().setHelpText("Rename the current user preset");
    st.presetNameB().setVisible(true);
    st.savePresetB().setHelpText("Save the current program + controls as a user preset");
    st.savePresetB().setVisible(true);
    st.deletePresetB().setHelpText("Delete the current user preset");
    st.deletePresetB().setVisible(true);
    updatePresetButtons();
    st.convPlot().setVisible(false);
    st.convIr().setVisible(false);
    st.cabPlotB().setVisible(false);
    st.cabIrB().setVisible(false);
    st.loadIr().setVisible(false);
    st.settingsExport().setVisible(false);
    st.loadNam().setVisible(false);
    st.eqPos().setVisible(false);
    st.clearEqSliders();
  } else {
    mb.setHelpText("Click to open the mode menu");
    tb.setVisible(false);
    // NO presetB hide here: this used to run st.presetB().setVisible(false),
    // which squashed the first chain's reveals for juneChorus / bbdChorus /
    // tapeEcho / bbdDelay (their branches reveal the bar, then this final else
    // hid it again -- the sibling preset-bar bug; the pins are
    // JuneChorusStripShowsPresetBar & friends). The no-leak law does not need
    // it: refreshModeLine's default hide at the top drops all four preset
    // buttons for every kind before the branches run, so a kind that never
    // reveals stays hidden. The rest of this else is preserved as-is: the
    // type-line hide (these kinds carry no type menu) and the conv-state
    // clears (redundant with the top default hides, kept harmless).
    // Clear the conv-only strip state (waveform preview, IR name line, Load
    // IR button) so switching from a convolution block to any other kind
    // doesn't leak the kernel's envelope onto the new effect (m06828 item 1).
    st.convPlot().setVisible(false);
    st.convIr().setVisible(false);
    st.cabPlotB().setVisible(false);
    st.cabIrB().setVisible(false);
    st.loadIr().setVisible(false);
    st.settingsExport().setVisible(false);
    st.loadNam().setVisible(false);
    st.eqPos().setVisible(false);
    st.clearEqSliders();  // hide any leaked NAM graphic-EQ sliders (m02510)
  }
}

void NodeView::syncStrip() {
  auto& st = *strip_;
  const juce::String idS = model_.selectedId;
  const std::string id = idS.toStdString();
  const auto* b =
      idS.isEmpty() ? nullptr : services_.chain.state().findBlock(id);
  if (b == nullptr) {
    g_lastStripBlockId = {};
    st.clearContent();
    strip_->setVisible(false);
    return;
  }
  strip_->setVisible(true);
  if (g_lastStripBlockId == id) {
    // IR swap to a different length: the Start/End knobs carry the OLD
    // convTrimScale(cap) pointer; map through it and the new stored
    // values (End is reset to the new raw length on load) land on wrong
    // positions (knobs jumping, m05125 item 4). Rebuild once — fresh
    // scales AND fresh values — only when the length actually changed.
    if (b->isEffect && b->effectKind == "convolution"
        && b->convRawSeconds != g_lastConvRawSeconds)
      g_stripDirty = true;
    // Same block: a chain revision landed (a knob in flight, a param from
    // the chain). Refresh values + chrome IN PLACE so the drag survives.
    updateStripChrome(*b);
    updateStripKnobValues(st, *b);
    refreshModeLine(st, *b);  // a mode pick must be visible immediately
    if (g_stripDirty) rebuildStripKnobs(st, *b);
    layoutStripKnobs();
    g_lastConvRawSeconds =
        (b->isEffect && b->effectKind == "convolution") ? b->convRawSeconds : -1.0;
    return;
  }

  st.clearKnobs();  // fresh pick: no knobs yet; keep the header components
  g_lastStripBlockId = id;
  g_lastConvRawSeconds =
      (b->isEffect && b->effectKind == "convolution") ? b->convRawSeconds : -1.0;

  // Stacked header (Q-Cortex style): block name (bold white) over the
  // coloured MODE cycler + TYPE cycler; power/remove at the far right.
  // A click on the mode line cycles the mode, on the type line the type.
  st.name().setText(
      b->isEffect
          ? juce::String(Model::kind(b->effectKind).label).toUpperCase()
          : b->tone.title,
      juce::dontSendNotification);
  st.name().setFont(titleFont());
  st.name().setColour(juce::Label::textColourId, theme::kWhite);
  st.name().setVisible(true);
  st.power().onClick = [this, id] { togglePower(id); };
  st.power().setVisible(true);
  st.remove().setVisible(b->isEffect);
  if (b->isEffect) {
    st.remove().onClick = [this, id] { services_.chain.removeBlock(id); };
  }
  refreshModeLine(st, *b);
  st.hide().setVisible(true);  // the X is the strip's ONLY close (batch-3)

  updateStripChrome(*b);
  rebuildStripKnobs(st, *b);
  // layoutStripKnobs positions the header (name/mode/type buttons) — the
  // old fresh-pick called it here directly; rebuildStripKnobs must carry
  // that responsibility (without it modeB_ stays 0x0 and its menu never opens).
  layoutStripKnobs();
  // A fresh pick starts clean: the comp-mode watch arms on this block's mode.
  g_stripCompMode = b->compMode;
  g_stripStudioCompMode = b->studioCompressorMode;
  st.repaint();
  // The strip's height depends on the knob count and face size — re-run the
  // layout so a freshly selected 12-knob block grows/shrinks correctly
  // (resized only fires on a size change, which never happens here).
  resized();
}
void NodeView::updateStripChrome(const ChainItem& b) {
  auto& st = *strip_;
  st.power().setActive(b.params.enabled);
  st.power().setFillWhenActive(false);
  // Power state: ON = LIT (white), OFF = dim (kMuted). 2026-10-17: this was
  // inverted (enabled painted kMuted, the "OFF" look) — user A/B in the
  // node-view bug batch (m00157 item 6).
  st.power().setColour(b.params.enabled ? theme::kWhite : theme::kMuted);
  st.power().setHelpText(help::text(help::Key::blockPower));
  st.hide().setVisible(true);  // the X is the strip's ONLY close (batch-3)
  if (b.isEffect) {
    st.remove().setColour(std::nullopt);
    st.remove().setHelpText(help::text(help::Key::removeBlock));
  }
}

// Builds (or rebuilds) the strip knob row for b. Fresh selection: the full
// list. Same-block rebuild (g_stripDirty): the comp SIGNATURE slot changed
// under us (KNEE on VCA / CLIP on the other four) — the gallery's
// syncCompSig rebinds the knob on every mode change; the strip used to
// rebind only reverb sig slots, so a mode switch mid-session left a stale
// KNEE/CLIP param showing the wrong value (user m03659: Vari-Mu CLIP 0 %
// in the strip vs 100 % on the gallery tile). Count/order are stable across
// comp modes (one sig slot, 8 engine params), so the in-place rebuild keeps
// every other knob and the selection; a reverb sig swap (Air/Early…) is the
// same one-slot shape. The drag survives the rebuild the same way it does
// in updateStripKnobValues.
// BBD Delay strip face (the 2026-12 mode wave): 3 trio + 12 params = 15
// knobs in a 2-row strip -- row 1 = Mix In Out Time Time2 Time3 Fb Tone (8),
// row 2 = ModRate Mod Spread Grain Dirt Lvl2 Lvl3 (7). The GALLERY face stays
// the 8-knob paramsFor table (EffectParams.cpp, UNCHANGED); the strip builds
// its own list here (the cabinet m03636 / studioComp MAJOR-1 pattern) so the
// build + resync orders can't drift -- updateStripKnobValues iterates THIS
// same function. The T2/T3 tap toggles ride the header row beside the mode
// bar (the rackDelay header-button pattern), not the grid.
static std::vector<EffectParams> bbdDelayStripSpecs(const ChainItem& b) {
  std::vector<EffectParams> list;
  auto add = [&](const KnobScale* scale, const char* param, const char* label,
                 double raw, help::Key hk) {
    list.push_back(EffectParams{scale, param, label, raw, hk});
  };
  add(&scales::percent(), "mix", "Mix", b.params.mix, help::Key::effectMix);
  add(&scales::gainDb(), "inputGain", "In", b.params.inputGain,
      help::Key::effectInput);
  add(&scales::gainDb(), "outputGain", "Out", b.params.outputGain,
      help::Key::effectOutput);
  add(&scales::bbdDelayTimeMs(), "bbdDelayTime", "Time", b.bbdDelayTime,
      help::Key::effectTime);
  add(&scales::bbdDelayTimeMs(), "bbdDelayTime2", "Time2", b.bbdDelayTime2,
      help::Key::bbdDelayTime2);
  add(&scales::bbdDelayTimeMs(), "bbdDelayTime3", "Time3", b.bbdDelayTime3,
      help::Key::bbdDelayTime3);
  add(&scales::bbdDelayFeedback(), "bbdDelayFeedback", "Feedback",
      b.bbdDelayFeedback, help::Key::effectFeedback);
  add(&scales::fraction01(), "bbdDelayTone", "Tone", b.bbdDelayTone,
      help::Key::bbdDelayTone);
  add(&scales::fraction01(), "bbdDelayModRate", "ModRate", b.bbdDelayModRate,
      help::Key::bbdDelayModRate);
  add(&scales::fraction01(), "bbdDelayModDepth", "Mod", b.bbdDelayModDepth,
      help::Key::bbdDelayModDepth);
  add(&scales::fraction01(), "bbdDelayWidth", "Spread", b.bbdDelayWidth,
      help::Key::bbdDelayWidth);
  add(&scales::fraction01(), "bbdDelayGrain", "Grain", b.bbdDelayGrain,
      help::Key::bbdDelayGrain);
  add(&scales::fraction01(), "bbdDelayDirt", "Dirt", b.bbdDelayDirt,
      help::Key::bbdDelayDirt);
  add(&scales::convWidth(), "bbdDelayLevel2", "Lvl2", b.bbdDelayLevel2,
      help::Key::bbdDelayLevel2);
  add(&scales::convWidth(), "bbdDelayLevel3", "Lvl3", b.bbdDelayLevel3,
      help::Key::bbdDelayLevel3);
  return list;
}

// Stress-8 strip face (18 knobs, TWO ROWS OF 9 -- the stress8Face branch in
// layoutStripKnobs): SINGLE SOURCE OF TRUTH for the strip's visual slot order
// (the studioCompStripSpecs pattern). Both NodeView::rebuildStripKnobs (build)
// and NodeView::updateStripKnobValues (resync) iterate THIS table, so the
// build order and the resync order cannot drift apart.
//
// Visual layout (row-major, 9 + 9):
// row 1 = Mix | In | Out | Gain | Thr | Ratio | Atk | Rel | Makeup;
// row 2 = HPF | Low EQ | Med EQ | Hi EQ | Detector | Lo Freq | Mid Freq |
//         Mid Q | Hi Freq.
//
// The generic Out rail is back (the user's "missing Out as an overall volume"
// call): it is the block-level output trim, distinct from the effect's Makeup
// knob -- the studioComp trio-prepend pattern, minus In. The In rail stays
// OFF (the effect carries its own In trim + Gain drive knobs, so the
// block-level In would be a confusing second input -- the gallery tile drops
// it too). The 2026-12 input redesign split the input side: In = trim
// (-24..+24 dB, applied FIRST), Gain = drive (0..+30 dB, factory default
// +14 dB). The audio character rides the header mode menu (modeTable's
// stress8 entry); the GR meter rides the header row (refreshModeLine).
static std::vector<EffectParams> stress8StripSpecs(const ChainItem& b) {
  std::vector<EffectParams> list;
  auto add = [&](const KnobScale* scale, const char* param, const char* label,
                 double raw, help::Key hk) {
    list.push_back(EffectParams{scale, param, label, raw, hk});
  };
  add(&scales::percent(), "mix", "Mix", b.params.mix, help::Key::effectMix);
  add(&scales::gainDb(), "stress8InputTrim", "In", b.stress8InputTrim,
      help::Key::stress8InputTrim);
  add(&scales::gainDb(), "outputGain", "Out", b.params.outputGain,
      help::Key::effectOutput);
  add(&scales::stress8InputGain(), "stress8InputGain", "Gain",
      b.stress8InputGain, help::Key::stress8InputGain);
  add(&scales::stress8Threshold(), "stress8Threshold", "Thr",
      b.stress8Threshold, help::Key::stress8Threshold);
  add(&scales::stress8Ratio(), "stress8Ratio", "Ratio",
      static_cast<double>(b.stress8Ratio), help::Key::stress8Ratio);
  add(&scales::stress8Attack(), "stress8Attack", "Atk", b.stress8Attack,
      help::Key::stress8Attack);
  add(&scales::stress8Release(), "stress8Release", "Rel",
      b.stress8Release, help::Key::stress8Release);
  add(&scales::gainDb(), "stress8OutputGain", "Makeup", b.stress8OutputGain,
      help::Key::stress8OutputGain);
  add(&scales::stress8Hpf(), "stress8Hpf", "HPF", b.stress8Hpf,
      help::Key::stress8Hpf);
  add(&scales::eqGainDb(), "stress8EqLowGain", "Low EQ", b.stress8EqLowGain,
      help::Key::stress8EqLowGain);
  add(&scales::eqGainDb(), "stress8EqMidGain", "Med EQ", b.stress8EqMidGain,
      help::Key::stress8EqMidGain);
  add(&scales::eqGainDb(), "stress8EqHighGain", "Hi EQ", b.stress8EqHighGain,
      help::Key::stress8EqHighGain);
  add(&scales::stress8DetectorMode(), "stress8DetectorMode", "Detector",
      static_cast<double>(b.stress8DetectorMode),
      help::Key::stress8DetectorMode);
  add(&scales::eqLowFreqHz(), "stress8EqLowFreq", "Lo Freq",
      b.stress8EqLowFreq, help::Key::stress8EqLowFreq);
  add(&scales::eqMidFreqHz(), "stress8EqMidFreq", "Mid Freq",
      b.stress8EqMidFreq, help::Key::stress8EqMidFreq);
  add(&scales::eqMidQ(), "stress8EqMidQ", "Mid Q", b.stress8EqMidQ,
      help::Key::stress8EqMidQ);
  add(&scales::eqHighFreqHz(), "stress8EqHighFreq", "Hi Freq",
      b.stress8EqHighFreq, help::Key::stress8EqHighFreq);
  return list;
}

// Amp Spring strip face (14 knobs, TWO ROWS OF 7 -- the generic n>=12 branch
// in layoutStripKnobs lays it out; stress8StripSpecs is the single-source
// pattern). Both NodeView::rebuildStripKnobs (build) and
// NodeView::updateStripKnobValues (resync) iterate THIS table, so the build
// order and the resync order cannot drift apart.
//
// Visual layout (row-major, 7 + 7):
// row 1 = Mix | Out | Drive | Tension | Decay | Predelay | Intensity;
// row 2 = Width | Ducking | Mid | Presence | Volume | HPF | LPF. The Preamp cycle
// is NOT a strip knob: it rides the header row as a CycleToggle (the
// studioCompressor latency recipe, refreshed by refreshModeLine).
//
// The In rail stays OFF (the gallery tile suppresses it too -- the Drive
// knob IS the input stage; the engine has no separate block-level input
// trim for this kind). The generic Out rail STAYS: it is the block-level
// overall output trim, distinct from the effect's Volume knob (the
// stress8 Out-rail law). The TANK + MIX axes ride the header mode menu
// (modeTable's ampspring entry); there is no GR meter (a spring reverb has
// no gain reduction).
static std::vector<EffectParams> ampspringStripSpecs(const ChainItem& b) {
  std::vector<EffectParams> list;
  auto add = [&](const KnobScale* scale, const char* param, const char* label,
                 double raw, help::Key hk) {
    list.push_back(EffectParams{scale, param, label, raw, hk});
  };
  // The strip mirrors the tile's 8x2 face order (the control-rework
  // layout): row 1 = Mix | Dwell | Out | Tension | Decay | Predelay |
  // Intensity | Width; row 2 = Ducking | Volume | HPF | Mid | Presence |
  // LPF | ModRate | ModDepth. "Dwell" is the display rename of the bipolar
  // wet-path input gain (the key ampSpringDrive never moved).
  add(&scales::percent(), "mix", "Mix", b.params.mix, help::Key::effectMix);
  add(&scales::asDriveDb(), "ampSpringDrive", "Dwell", b.ampSpringDrive,
      help::Key::ampSpringDrive);
  add(&scales::gainDb(), "outputGain", "Out", b.params.outputGain,
      help::Key::effectOutput);
  add(&scales::asTension(), "ampSpringTension", "Tension", b.ampSpringTension,
      help::Key::ampSpringTension);
  add(&scales::asDecay(), "ampSpringDecay", "Decay", b.ampSpringDecay,
      help::Key::ampSpringDecay);
  add(&scales::asPredelayMs(), "ampSpringPredelay", "Predelay",
      b.ampSpringPredelay, help::Key::ampSpringPredelay);
  add(&scales::asExcitation(), "ampSpringExcitation", "Intensity",
      b.ampSpringExcitation, help::Key::ampSpringExcitation);
  add(&scales::asWidth(), "ampSpringWidth", "Width", b.ampSpringWidth,
      help::Key::ampSpringWidth);
  add(&scales::asDucking(), "ampSpringDucking", "Ducking", b.ampSpringDucking,
      help::Key::ampSpringDucking);
  add(&scales::asVolumeDb(), "ampSpringVolume", "Volume", b.ampSpringVolume,
      help::Key::ampSpringVolume);
  add(&scales::asHpf(), "ampSpringHpf", "HPF", b.ampSpringHpf,
      help::Key::ampSpringHpf);
  add(&scales::asMidDb(), "ampSpringMid", "Mid", b.ampSpringMid,
      help::Key::ampSpringMid);
  add(&scales::asPresenceDb(), "ampSpringPresence", "Presence",
      b.ampSpringPresence, help::Key::ampSpringPresence);
  add(&scales::asLpf(), "ampSpringLpf", "LPF", b.ampSpringLpf,
      help::Key::ampSpringLpf);
  // The MODULATOR (the mod wave): the control rework moved both onto the
  // tile's bottom row; the strip carries them in the same order.
  add(&scales::asModRateHz(), "ampSpringModRate", "ModRate", b.ampSpringModRate,
      help::Key::ampSpringModRate);
  add(&scales::asModDepthMs(), "ampSpringModDepth", "ModDepth", b.ampSpringModDepth,
      help::Key::ampSpringModDepth);
  return list;
}

// EP Tape strip face (16 knobs, 2 rows via the generic n >= 12 branch --
// 8 + 8, the n > 14 perRow=8 law). Row 1 = Mix | In | Out | Time | Feedback |
// Record | Echo Volume | Wow; row 2 = Bass | Mid | Treble | Speed | Noise |
// Ducking | Age | Flutter (the 2026-12 8+8 wave added MID, WOW, FLUTTER).
// The 2026-12 UI tweak wave REMOVED the engine's Out Trim + Engine Mix knobs
// (the engine pins its mix fully wet -- the block Mix owns the blend; both
// state carriers stay, pinned at their default faces). The MODE + PREAMP axes ride the header mode
// menu (the openModeMenu eptape branch); the ERASE momentary is HIDDEN
// (kEpTapeShowErase).
static std::vector<EffectParams> eptapeStripSpecs(const ChainItem& b) {
  std::vector<EffectParams> list;
  auto add = [&](const KnobScale* scale, const char* param, const char* label,
                 double raw, help::Key hk) {
    list.push_back(EffectParams{scale, param, label, raw, hk});
  };
  add(&scales::percent(), "mix", "Mix", b.params.mix, help::Key::effectMix);
  add(&scales::epInDb(), "epTapeInGain", "In", b.epTapeInGain,
      help::Key::epTapeInGain);
  add(&scales::gainDb(), "outputGain", "Out", b.params.outputGain,
      help::Key::effectOutput);
  add(&scales::epDelayMs(), "epTapeDelay", "Time", b.epTapeDelay,
      help::Key::epTapeDelay);
  add(&scales::epSustain(), "epTapeSustain", "Feedback", b.epTapeSustain,
      help::Key::epTapeSustain);
  add(&scales::epRecord(), "epTapeRecord", "Record", b.epTapeRecord,
      help::Key::epTapeRecord);
  add(&scales::epEchoVolume(), "epTapeVolume", "Echo Volume", b.epTapeVolume,
      help::Key::epTapeVolume);
  add(&scales::epWow(), "epTapeWow", "Wow", b.epTapeWow, help::Key::epTapeWow);
  add(&scales::epBassDb(), "epTapeBass", "Bass", b.epTapeBass,
      help::Key::epTapeBass);
  add(&scales::epMidDb(), "epTapeMid", "Mid", b.epTapeMid,
      help::Key::epTapeMid);
  add(&scales::epTrebleDb(), "epTapeTreble", "Treble", b.epTapeTreble,
      help::Key::epTapeTreble);
  add(&scales::epVarispeedIps(), "epTapeVarispeed", "Speed", b.epTapeVarispeed,
      help::Key::epTapeVarispeed);
  add(&scales::epNoise(), "epTapeNoise", "Noise", b.epTapeNoise,
      help::Key::epTapeNoise);
  add(&scales::epDucking(), "epTapeDucking", "Ducking", b.epTapeDucking,
      help::Key::epTapeDucking);
  add(&scales::epAge(), "epTapeAge", "Age", b.epTapeAge, help::Key::epTapeAge);
  add(&scales::epFlutter(), "epTapeFlutter", "Flutter", b.epTapeFlutter,
      help::Key::epTapeFlutter);
  return list;
}

// C-1 Chorus strip face (8 knobs, ONE row -- the default layout branch lays
// it out, the delay/tremolo 8-knob precedent): trio + the 5 continuous dials.
// Stereo Spread is a strip knob now (the spc-1797562717247 wave replaced the
// tapA On/Off toggle -- scales::c1Spread, identity 0..1 storage). The resync
// path (updateStripKnobValues) iterates the SAME table, so build + resync +
// labels + readouts can't drift (the bbdDelay MAJOR-1 lesson).
static std::vector<EffectParams> c1ChorusStripSpecs(const ChainItem& b) {
  std::vector<EffectParams> list;
  auto add = [&](const KnobScale* scale, const char* param, const char* label,
                 double raw, help::Key hk) {
    list.push_back(EffectParams{scale, param, label, raw, hk});
  };
  add(&scales::percent(), "mix", "Mix", b.params.mix, help::Key::effectMix);
  add(&scales::gainDb(), "inputGain", "In", b.params.inputGain,
      help::Key::effectInput);
  add(&scales::gainDb(), "outputGain", "Out", b.params.outputGain,
      help::Key::effectOutput);
  add(&scales::fraction01(), "c1ChorusLevel", "Gain", b.c1ChorusLevel,
      help::Key::c1ChorusLevel);
  add(&scales::fraction01(), "c1ChorusIntensity", "Intensity",
      b.c1ChorusIntensity, help::Key::c1ChorusIntensity);
  add(&scales::fraction01(), "c1ChorusVibDepth", "Vib Depth",
      b.c1ChorusVibDepth, help::Key::c1ChorusVibDepth);
  add(&scales::c1VibRateHz(), "c1ChorusVibRate", "Vib Rate",
      b.c1ChorusVibRate, help::Key::c1ChorusVibRate);
  add(&scales::c1Spread(), "c1ChorusStereoSpread", "Spread",
      b.c1ChorusStereoSpread, help::Key::c1ChorusStereoSpread);
  return list;
}

void NodeView::rebuildStripKnobs(NodeStrip& st, const ChainItem& b) {
  const juce::String id = b.blockId;
  // The face flags are per-KIND and the NodeStrip is reused across blocks:
  // reset both first, or a StudioDelay block leaks its 10-column face onto
  // the next selected block (a Rack Delay strip then laid its 15 knobs out
  // as 10+5 and parked the header tap buttons in grid cells, so the last
  // row-2 knobs looked missing at non-testbed widths).
  st.setStudioDelayFace(false);
  st.setStudioCompFace(false);
  st.setStress8Face(false);
  // The cap must reach the gallery's full-conv face (3 trio + 9) — a tighter
  // cap silently drops trailing knobs (2026-10-17: 10 hid reverb LoCut
  // territory, user m00896). Dense strips shrink the face so 12 fit (task #9).
  // The cabinet carries the full per-IR grid (23, user m02588/m02628), so its
  // cap is raised below.
  int kMaxKnobs = 12;
  if (b.isEffect && b.effectKind == "studioDelay") {
    // StudioDelay: the full 19-knob face (Wave 2B added Width; Task 5 added
    // Air) + the Mix/In/Out trio = 22 knobs in a 2-row strip (user m02102:
    // "add a second row", not one long strip).
    kMaxKnobs = 22;
    st.setStudioDelayFace(true);
  } else if (b.isEffect && b.effectKind == "retroreverb") {
    // RetroReverb: 3 trio + 11 effect = 14 knobs in a 2-row strip (user
    // m01803: "NODE BLOCK needs 2 rows"). Does NOT set studioDelayFace —
    // the n>=12 / perRow=7 branch in layoutStripKnobs handles the 2x7 layout.
    kMaxKnobs = 14;
  } else if (b.isEffect && b.effectKind == "studioreverb") {
    // StudioReverb: 3 trio + 12 effect = 15 knobs in a 2-row strip; the
    // n>=12 branch in layoutStripKnobs handles the 2-row layout (2x8).
    kMaxKnobs = 15;
  } else if (b.isEffect
             && (b.effectKind == "springReverb" || b.effectKind == "oceanReverb")) {
    // Spring/Ocean Reverb: 3 trio + 10 effect = 13 knobs in a 2-row strip (the
    // n>=12 / perRow=7 branch in layoutStripKnobs handles the 2x7 layout).
    kMaxKnobs = 14;
  } else if (b.isEffect && b.effectKind == "rackDelay") {
    // Rack Delay: 3 trio + 15 effect = 18 knobs in a 2-row strip of 9 (the
    // n==18 explicit-cell branch in layoutStripKnobs lays out the vertically
    // paired Time/Level knobs; Drive sits on row 2, Noise at its end).
    kMaxKnobs = 18;
  } else if (b.isEffect && b.effectKind == "rackreverb") {
    // RackReverb: 3 trio + 15 effect = 18 knobs, 2 rows of 9 (the
    // rackReverbStrip perRow branch in layoutStripKnobs handles the 9 + 9
    // layout, mirroring rackDelayStrip).
    kMaxKnobs = 18;
  } else if (b.isEffect && b.effectKind == "tapeEcho") {
    // Tape Echo: 3 trio + 15 effect = 18 knobs in a 2-row strip of 9 (the E
    // Pan / R Pan / Dwell / Detune knobs ride the strip; the n>=12 branch in
    // layoutStripKnobs handles the 9 + 9 layout). Spring Dark/Diffuse are
    // hidden from the face.
    kMaxKnobs = 18;
  } else if (b.isEffect && b.effectKind == "bbdDelay") {
    // BBD Delay: 3 trio + 12 params = 15 knobs in a 2-row strip (8 + 7; the
    // bbdDelayStrip n==15 explicit-cell branch in layoutStripKnobs). The
    // T2/T3 tap toggles ride the header row beside the mode bar (the
    // rackDelay header-button pattern), not the grid. The GALLERY face stays
    // the 8-knob paramsFor table; the strip list is built separately
    // (bbdDelayStripSpecs -- the cabinet m03636 pattern).
    kMaxKnobs = 15;
  } else if (b.isEffect && b.effectKind == "fetCompressor") {
    // FET Compressor: 3 trio + 12 effect = 15 knobs; the n>=12 / perRow=8
    // branch in layoutStripKnobs handles the 2-row layout (8 + 7, the
    // bbdDelay 15-knob precedent -- Detect is the 12th effect knob).
    kMaxKnobs = 15;
  } else if (b.isEffect && b.effectKind == "studioCompressor") {
    // StudioCompressor: 3 trio + 15 effect knobs = 18 in a 2-row strip
    // (row 1: Mix/In/Out/Thr/Ratio/Atk/Makeup/Rel/Knee, row 2:
    // Sag/SC HP/Low EQ/Med EQ/Hi EQ/Lo Freq/Mid Freq/Mid Q/Hi Freq —
    // studioCompStripSpecs() is the single source of that order) — the
    // studioCompFace branch in layoutStripKnobs handles the 2x9 layout. HQ
    // (paramsFor entry 16) is NOT a strip knob: it rides the header row as
    // a toggle button (refreshModeLine, the rackReverb 24k/Vint pattern) —
    // the 2x9 face has two Y-bands only, so a 19th knob would overlap
    // (review MAJOR-1). The internal Mix knob is gone (engine mix
    // hardwired to 100%).
    kMaxKnobs = 18;
    st.setStudioCompFace(true);
  } else if (b.isEffect && b.effectKind == "stress8") {
    // Stress-8: Mix + the generic Out rail + 16 effect knobs = 18 in a 2-row
    // strip of 9 (row 1: Mix/In/Out/Gain/Thr/Ratio/Atk/Rel/Makeup, row 2:
    // HPF/Low EQ/Med EQ/Hi EQ/Detector/Lo Freq/Mid Freq/Mid Q/Hi Freq --
    // stress8StripSpecs() is the single source of that order). The generic
    // OUT rail is back (the block-level overall output trim -- the user's
    // "missing Out as an overall volume" call); the IN rail stays off (the
    // effect carries its own In trim + Gain drive knobs -- the gallery
    // tile drops In too). The audio character rides the header mode menu
    // (modeTable) and the GR meter the header row (refreshModeLine). The
    // stress8Face branch in layoutStripKnobs handles the 9 + 9 layout.
    kMaxKnobs = 18;
    st.setStress8Face(true);
  } else if (b.isEffect && b.effectKind == "ampspring") {
    // Amp Spring: Mix + the generic Out rail + 14 effect knobs = 16 in a
    // 2-row strip (row 1: Mix/Out/Drive/Tension/Decay/Predelay/Intensity,
    // row 2: Width/Ducking/Mid/Presence/Volume/HPF/LPF/ModRate/ModDepth --
    // the mod wave appended the two drift knobs at the tail). The generic
    // n >= 12 branch in layoutStripKnobs lays 16 out as 8 + 8 (no face flag
    // needed). ampspringStripSpecs()
    // is the single source of that order. The IN rail stays off (the Drive
    // knob IS the input stage; the gallery tile suppresses it too). The TANK
    // + MIX axes ride the header mode menu (modeTable) and the mode line
    // (refreshModeLine); the
    // Preamp cycle rides the header row as a CycleToggle (refreshModeLine).
    kMaxKnobs = 16;
  } else if (b.isEffect && b.effectKind == "eptape") {
    // EP Tape: Mix + In + the generic Out rail + 13 engine params = 16 knobs
    // in a 2-row strip (the generic n >= 12 / n > 14 perRow=8 branch lays 16
    // out as 8 + 8; no face flag needed -- the kMaxKnobs == table-size law).
    // eptapeStripSpecs() is the single source of that order. The MODE + PREAMP axes ride the header mode menu (modeTable) +
    // the mode line (refreshModeLine); the ERASE momentary is HIDDEN
    // (kEpTapeShowErase -- it no longer rides the header row).
    kMaxKnobs = 16;
  } else if (b.isEffect && b.effectKind == "juneChorus") {
    // June Chorus: 3 trio + 11 effect = 14 knobs in a 2-row strip of 7 (the
    // juneChorusStrip branch in layoutStripKnobs handles the logical
    // grouping: Row1=Mix|M1Rate|M1Time|M2Rate|M2Time|Depth|Width;
    // Row2=In|M1lvl|M1Tone|M2lvl|M2Tone|Fb|Out). Width is the house M/S
    // side-gain on the 2ch WET (0=mono, 0.5=stock, 1=extended; see
    // JuneChorus.h).
    kMaxKnobs = 14;
  } else if (b.isEffect && b.effectKind == "bbdChorus") {
    // BBD Chorus: 3 trio + 11 effect = 14 knobs in a 2-row strip of 7 (parity
    // with the 7x2 gallery bbdChorusFull face; no header toggles -- BBD has
    // no voice enables).
    kMaxKnobs = 14;
  } else if (b.isEffect && b.effectKind == "c1Chorus") {
    // C-1 Chorus: 3 trio + 5 dials = 8 knobs in the single-row strip (the
    // default layout branch; the delay/tremolo 8-knob precedent). Stereo
    // Spread is a grid knob now (the spc-1797562717247 wave replaced the
    // tapA toggle) -- c1ChorusStripSpecs is the source.
    kMaxKnobs = 8;
  } else if (b.isEffect && b.effectKind == "studioChorus") {
    // Studio Chorus: 3 trio + 11 effect = 14 knobs in a 2-row strip of 7 (the
    // studioChorusStrip branch in layoutStripKnobs handles the 2x7 layout,
    // with Delay next to Depth and HPF next to Tone).
    kMaxKnobs = 14;
  } else if (b.isEffect && b.effectKind == "uniMod") {
    // Uni-Mod: 3 trio + 9 params = 12 knobs in 2 rows of 6 (the uniModStrip
    // branch in layoutStripKnobs handles the 2x6 layout; the Chor/Vib//2
    // header toggles ride the header row, not the grid).
    kMaxKnobs = 12;
  }
  std::vector<EffectParams> list;
  auto add = [&](const KnobScale* scale, const char* param, const char* label,
                 double raw, help::Key hk) {
    list.push_back(EffectParams{scale, param, label, raw, hk});
  };
  if (b.isEffect && b.effectKind == "cabinet") {
    // Cabinet face (user m02510/m02628): the 23-knob per-IR grid. Single
    // source of truth in cabinetKnobSpecs() (m03636/m03644) — the resync path
    // (updateStripKnobValues) iterates the SAME list, so the build + resync
    // orders can't drift. No "In" (Gain A/B cover the level) + no "Align"
    // knob (it's the header's Phase-Align button).
    kMaxKnobs = 24;
    list = cabinetKnobSpecs(b);
  } else if (b.isEffect && b.effectKind == "studioDelay") {
    // StudioDelay face (22 knobs, user m02102/m02210): the 2-row visual
    // layout lives in studioDelayStripSpecs() (the cabinet m03636 pattern) —
    // the resync path (updateStripKnobValues) iterates the SAME table, so
    // build + resync + labels + readouts can't drift (2026-12-06: the
    // resync walked the raw paramsFor order while this build walked the
    // re-seated order, so "LP EQ" showed Style's enum name and every drag
    // snapped back on the resync).
    list = studioDelayStripSpecs(b);
  } else if (b.isEffect && b.effectKind == "studioCompressor") {
    // StudioCompressor face (review MAJOR-1): the 18-slot visual order lives
    // in studioCompStripSpecs() (the studioDelay m0-20261206 pattern) — the
    // resync path (updateStripKnobValues) iterates the SAME table, so build
    // + resync + the strip-parity pin cannot drift. HQ (paramsFor entry 16)
    // is excluded here: it rides the header row as a toggle button
    // (refreshModeLine), keeping the strip at trio + 15 = 18 = kMaxKnobs.
    list = studioCompStripSpecs(b);
  } else if (b.isEffect && b.effectKind == "stress8") {
    // Stress-8 strip face (18 knobs, 2 rows of 9): stress8StripSpecs() is the
    // single source of that order -- the resync path
    // (updateStripKnobValues) iterates the SAME table, so build + resync +
    // labels + readouts can't drift (the studioComp MAJOR-1 lesson).
    list = stress8StripSpecs(b);
  } else if (b.isEffect && b.effectKind == "ampspring") {
    // Amp Spring strip face (16 knobs, 2 rows of 8 via the generic n >= 12
    // branch): ampspringStripSpecs() is the single source of that order --
    // the resync path (updateStripKnobValues) iterates the SAME table, so
    // build + resync + labels + readouts can't drift (the studioComp MAJOR-1
    // lesson).
    list = ampspringStripSpecs(b);
  } else if (b.isEffect && b.effectKind == "eptape") {
    // EP Tape strip face (16 knobs, 2 rows of 8 via the generic n >= 12 /
    // n > 14 perRow=8 branch): eptapeStripSpecs() is the single source of
    // that order -- the resync
    // path (updateStripKnobValues) iterates the SAME table, so build + resync
    // + labels + readouts can't drift (the studioComp MAJOR-1 lesson).
    list = eptapeStripSpecs(b);
  } else if (b.isEffect && b.effectKind == "bbdDelay") {
    // BBD Delay strip face (15 knobs, 2 rows): bbdDelayStripSpecs() is the
    // single source of that order -- the resync path
    // (updateStripKnobValues) iterates the SAME table, so build + resync +
    // labels + readouts can't drift (the studioComp MAJOR-1 lesson).
    list = bbdDelayStripSpecs(b);
  } else if (b.isEffect && b.effectKind == "c1Chorus") {
    // C-1 Chorus strip face (8 knobs, one row): c1ChorusStripSpecs() is the
    // single source of that order (the bbdDelay m03636 pattern) -- Stereo
    // Spread is the 8th knob now (the spc-1797562717247 wave replaced the
    // tapA toggle).
    list = c1ChorusStripSpecs(b);
  } else if (b.isEffect) {
    // Parity law (m01128): strip face == full gallery face. The trio is
    // NOT part of paramsFor — the baseline inline loop added it first.
    // Wave/Volume faces carry NO trio (user m08349): the mix machinery
    // stays internal, both kinds default to 100% mix.
    const bool noTrio = (b.effectKind == "wave" || b.effectKind == "volume");
    if (!noTrio) {
      add(&scales::percent(), "mix", "Mix", b.params.mix, help::Key::effectMix);
      if (b.effectKind == "convolution") {
        // Dwell: the convolver's wet input gain — the shared inputGain store
        // read on the +-18 dB window (the same law the conv tile's input_ uses;
        // user m04334: the strip still showed a +-24 "In").
        add(&scales::convDwell(), "inputGain", "Dwell", b.params.inputGain,
            help::Key::reverbDwell);
      } else {
        add(&scales::gainDb(), "inputGain", "In", b.params.inputGain,
            help::Key::effectInput);
      }
      add(&scales::gainDb(), "outputGain", "Out", b.params.outputGain,
          help::Key::effectOutput);
    }
    auto rest = paramsFor(b, false);
    for (auto& p : rest) list.push_back(p);
  } else {
    add(&scales::gainDb(), "inputGain", b.isNamAmp ? "Gain" : "In",
        b.params.inputGain, help::Key::effectInput);
    if (b.isNamAmp) {
      // NAM layout (user m01989):  Top    = Gain Mix Out LC HC
      //                           Bottom = Depth Bass Mid Treb Pres
      add(&scales::percent(), "mix", "Mix", b.params.mix, help::Key::effectMix);
      add(&scales::gainDb(), "outputGain", "Out", b.params.outputGain,
          help::Key::effectOutput);
      // Low Cut / High Cut: log-tapered high-pass / low-pass, off at the
      // extreme (LC off at 0% / 20 Hz, HC off at 100% / 20 kHz).
      add(&scales::lowCutHz(), "ampGraphicEqLoCut", "LC", b.ampGraphicEqLoCut,
          help::Key::ampLC);
      add(&scales::highCutHz(), "ampGraphicEqHiCut", "HC", b.ampGraphicEqHiCut,
          help::Key::ampHC);
      add(&scales::tonePot(), "ampDensity", "Depth", b.ampDensity,
          help::Key::ampDepth);
      // Tone-stack pots (user m01406): the selected circuit's Bass/Mid/Treb
      // control positions (0..10 store).
      add(&scales::tonePot(), "ampToneStackBass", "Bass", b.ampToneStackBass,
          help::Key::ampToneBass);
      add(&scales::tonePot(), "ampToneStackMid", "Mid", b.ampToneStackMid,
          help::Key::ampToneMid);
      add(&scales::tonePot(), "ampToneStackTreb", "Treb", b.ampToneStackTreb,
          help::Key::ampToneTreb);
      // Generic Presence: always-post NFB power-amp tone (user m01466).
      add(&scales::tonePot(), "ampPresence", "Pres", b.ampPresence,
          help::Key::ampPres);
    } else {
      add(&scales::gainDb(), "outputGain", "Out", b.params.outputGain,
          help::Key::effectOutput);
      add(&scales::percent(), "mix", "Mix", b.params.mix, help::Key::effectMix);
    }
    // Plain tone/IR blocks also stay trio-only.
  }
  if (b.effectKind == "reverb") {
    const int mode = juce::jlimit(0, Reverb::kNumModes - 1, b.reverbMode);
    list.push_back(reverbSigSlot(b, mode, 0));
    list.push_back(reverbSigSlot(b, mode, 1));
  }
  // The NAM Amp keeps the full 44px face even at 10 knobs (user m02489): the
  // 2 cut knobs fill the white space, so the face must NOT shrink to 32px the
  // way other dense strips do.
  const int face =
      b.isNamAmp
          ? (int)kKnobFace
          : ((int)std::min(list.size(), (size_t)kMaxKnobs) > 8 ? 32
                                                               : (int)kKnobFace);
  st.setKnobFace(face);
  closeConvCurveBands();  // the anchors below are about to be deleted
  st.clearKnobs();  // knobs only — clearContent hides the header (modeB_)
  g_stripDirty = false;
  auto addOne = [&](int, const EffectParams& p) {
    const auto* sc = p.scale;
    // Identity-stored knobs (mix/in/out): the stored value IS the 0..1 knob
    // position. Display-stored (paramsFor): convert through the scale.
    // The gallery does mix_.setValue(raw) / knob->setValue(knobFromStored) —
    // the strip must match (batch-3 m04252 item 4/9, m04302).
    const bool identity =
        (sc == &scales::percent() || sc == &scales::gainDb());
    const float pos =
        identity ? (float)p.raw : (float)knobFromStored(*sc, p.raw);
    Knob::Options o;
    o.label = p.label.toStdString();
    o.size = face;
    o.scale = sc;
    o.labelOnTop = true;  // value slot above the face, name below
    o.defaultValue = pos;
    o.help = p.help;
    auto* knob = new Knob(o);
    knob->setValue(pos);
    knob->onChange = [this, id = id.toStdString(), sc, identity,
                         param = p.param.toStdString()](float v) {
      services_.chain.setBlockParam(
          id, param, identity ? (double)v : knobToStored(*sc, (double)v));
    };
    st.addKnob(knob, sc->format(pos));
  };
  for (int i = 0; i < (int)std::min(list.size(), (size_t)kMaxKnobs); ++i)
    addOne(i, list[i]);
  // Overdrive: the Tone knob is always enabled (the no-tone models run the tone
  // stack as unity internally, so the knob is harmless there). The earlier
  // per-mode grey-out was misfiring in the built binary (greying out every mode),
  // so it's removed.
  // StudioDelay: the T1-T4 taps are TOGGLE BUTTONS on the HEADER row beside
  // the mode bar (the Rack Delay pattern), not knobs. Hide the 4 tap knobs
  // (the last 4 of the 22 -- in the 9-per-row grid all four wrap onto row-2
  // columns 0-3, hidden); the header layout places the buttons next to the
  // mode bar.
  if (b.isEffect && b.effectKind == "studioDelay") {
    const char* tapParams[4] = {"studioDelayTapA", "studioDelayTapB",
                                "studioDelayTapC", "studioDelayTapD"};
    const char* tapLabels[4] = {"T1", "T2", "T3", "T4"};
    const help::Key tapKeys[4] = {help::Key::studioDelayTapA,
                                  help::Key::studioDelayTapB,
                                  help::Key::studioDelayTapC,
                                  help::Key::studioDelayTapD};
    juce::TextButton* tapBtns[4] = {&st.tapA(), &st.tapB(), &st.tapC(), &st.tapD()};
    const bool tapOn[4] = {b.studioDelayTapA, b.studioDelayTapB,
                           b.studioDelayTapC, b.studioDelayTapD};
    for (int i = 0; i < 4; ++i) {
      if (kStudioDelayTapSlot0 + i < (int)st.knobs().size()) {
        st.knobs()[kStudioDelayTapSlot0 + i]->setVisible(false);  // the header button replaces it
        st.values()[kStudioDelayTapSlot0 + i] = "";  // no leftover "Off" readout
      }
      auto* btn = tapBtns[i];
      btn->setClickingTogglesState(true);
      // Plain "T1".."T4" label; the JUCE toggle-state highlight IS the active
      // state -- the Rack Delay header-button look exactly (user: no "On/Off"
      // text on the buttons). refreshModeLine does not reset this text, so
      // nothing may append ": On/Off" to it.
      btn->setButtonText(tapLabels[i]);
      btn->setHelpText(help::text(tapKeys[i]));
      btn->setToggleState(tapOn[i], juce::dontSendNotification);
      const std::string param = tapParams[i];
      btn->onClick = [this, id, param, btn]() {
        const bool on = btn->getToggleState();
        services_.chain.setBlockParam(
            id.toStdString(), juce::String(param), on ? 1.0 : 0.0);
      };
      btn->setVisible(true);
      st.addAndMakeVisible(*btn);
    }
  }
  // NAM Amp face: Load-NAM button + EQ-position toggle + 5 compact
  // graphic-EQ sliders (user m00198). Built after the trio knobs so the
  // layout pass (layoutStripKnobs) can place them in their own row.
  if (b.isNamAmp) {
    st.loadNam().setVisible(true);
    st.loadNam().setButtonText("Load NAM...");
    st.eqPos().setVisible(true);
    st.eqPos().setButtonText(
        juce::String(b.ampToneStackPre ? "EQ Pos: Pre" : "EQ Pos: Post"));
    auto makeSlider = [&](double raw, double lo, double hi,
                          const char* param, bool isDb) {
      auto* s = new EqResetSlider();
      s->setRange(lo, hi, 0.1);
      s->setValue(raw, juce::dontSendNotification);
      if (isDb) s->setTextValueSuffix(" dB");
      const std::string p(param);
      s->onValueChange = [this, id, p, sl = s]() {
        services_.chain.setBlockParam(id.toStdString(), juce::String(p),
                                      sl->getValue());
      };
      return s;
    };
    // 5-band graphic EQ (the post tone-stack shelf/bell section). The
    // tone-stack pots are now KNOBS in the gain row (user m01406), so no
    // tone sliders here.
    st.clearToneSliders();
    st.clearEqSliders();
    {
      const char* bandParams[5] = {"ampGraphicEqB0", "ampGraphicEqB1",
                                   "ampGraphicEqB2", "ampGraphicEqB3",
                                   "ampGraphicEqB4"};
      const double eqRaw[5] = {b.ampGraphicEqB0, b.ampGraphicEqB1,
                               b.ampGraphicEqB2, b.ampGraphicEqB3,
                               b.ampGraphicEqB4};
      for (int i = 0; i < 5; ++i) {
        auto* s = makeSlider(eqRaw[i], -10.0, 10.0, bandParams[i], true);
        st.eqSliders().push_back(s);
        st.addAndMakeVisible(*s);
      }
      // On/Off toggle: the graphic-EQ bypass (the button sits right of the
      // centred "Graphic EQ" label). When off, the 5 sliders + the label
      // grey out and the DSP path is bypassed (ampGraphicEq.isActive()==false).
      const bool eqOn = b.ampGraphicEqOn > 0.5;
      st.setEqEnabled(eqOn);
      st.eqToggle().setVisible(true);
      st.eqToggle().setActive(eqOn);
      st.eqToggle().setFillWhenActive(false);
      st.eqToggle().setColour(eqOn ? theme::kWhite : theme::kMuted);
      for (auto* s : st.eqSliders()) {
        s->setEnabled(eqOn);
        s->setAlpha(eqOn ? 1.0f : theme::kDisabledOpacity);
      }
    }
  }
  // Conv face: long-press F In (10) / F Out (11) opens the curve band —
  // the touch counterpart of the right-click (gate-deck pattern).
  if (b.isEffect && b.effectKind == "convolution") {
    const int n = (int)st.knobs().size();
    // Only F In (10) / F Out (11) + their band knobs are black (m05141).
    if (n > 10) {
      st.knobs()[10]->setThumb(Knob::Thumb::secondary);
      st.knobs()[10]->onLongPress = [this, k = st.knobs()[10]]() mutable {
        this->openConvCurveBand(k);
      };
    }
    if (n > 11) {
      st.knobs()[11]->setThumb(Knob::Thumb::secondary);
      st.knobs()[11]->onLongPress = [this, k = st.knobs()[11]]() mutable {
        this->openConvCurveBand(k);
      };
    }
  }
  // Germanium Boost (mode 8): grey out the Tone knob on every (re)build.
  if (b.isEffect && b.effectKind == "overdrive" && b.overdriveMode == 8) {
    for (auto& k : st.knobs()) { k->setEnabled(true); k->setAlpha(1.0f); }
    if (st.knobs().size() > 4) {
      st.knobs()[4]->setEnabled(false);
      st.knobs()[4]->setAlpha(0.4f);
    }
  }
  // C-1 Chorus: grey out the mode-inactive dials on every (re)build (the
  // Germanium precedent just above; refreshModeLine re-applies on the
  // in-place mode-menu refresh -- the both-places rule). The Chorus family
  // leaves the Vibrato dials inert; the Vibrato family supersedes Intensity
  // and mutes the dry, which makes Stereo Spread behaviorally inert (spec
  // spc-1797562658291; the 2026-12 eight-mode wave extends the law to the
  // families via C1Chorus::isVibratoFamily).
  if (b.isEffect && b.effectKind == "c1Chorus") {
    const int mode = juce::jlimit(
        0, C1Chorus::kNumModes - 1, (int)std::lround(b.c1ChorusMode));
    const bool vib = C1Chorus::isVibratoFamily(mode);
    for (auto& k : st.knobs()) {
      const auto lbl = k->knobLabel();
      const bool dim = vib ? (lbl == "Intensity" || lbl == "Spread")
                           : (lbl == "Vib Depth" || lbl == "Vib Rate");
      k->setEnabled(!dim);
      k->setAlpha(dim ? theme::kDisabledOpacity : 1.0f);
    }
  }
  // Stress-8: the Detector knob's hover tooltip names the detent it is
  // CURRENTLY set to (the studioReverbSpaceTooltip pattern -- the house hover
  // tooltip is the component's help text). updateStripKnobValues re-applies
  // it on the in-place refresh path (the both-places rule: the fresh-pick
  // path calls rebuildStripKnobs WITHOUT updateStripKnobValues, so both must
  // own the tooltip or a fresh pick leaves the generic detector help text).
  if (b.isEffect && b.effectKind == "stress8") {
    const auto specs = stress8StripSpecs(b);
    for (size_t i = 0; i < specs.size() && i < st.knobs().size(); ++i) {
      if (specs[i].param == "stress8DetectorMode") {
        st.knobs()[i]->setHelpText(stress8DetectorTooltip(
            juce::jlimit(0, Stress8DSP::kNumDetectorModes - 1,
                         b.stress8DetectorMode)));
        break;
      }
    }
  }
}

void NodeView::updateStripKnobValues(NodeStrip& st, const ChainItem& b) {
  auto& knobs = st.knobs();
  auto& vals = st.values();
  const double mix = b.params.mix;
  const double in = b.params.inputGain;
  const double out = b.params.outputGain;
  auto setv = [&](size_t i, const KnobScale* sc, double raw, bool identity) {
    const double pos = identity ? raw : knobFromStored(*sc, raw);
    if (i < knobs.size()) knobs[i]->setValue((float)pos);
    if (i < vals.size()) vals[i] = sc->format(pos);
  };
  if (b.isEffect && b.effectKind == "cabinet") {
    // Cabinet face: resync EVERY knob from the SAME 23-knob spec the build
    // uses (cabinetKnobSpecs, m03636/m03644). The stale 7-knob list here used
    // to write each param into the wrong slot ("moving Out moves HP").
    const auto specs = cabinetKnobSpecs(b);
    for (size_t i = 0; i < specs.size(); ++i) {
      const bool identity =
          (specs[i].scale == &scales::percent() ||
           specs[i].scale == &scales::gainDb());
      setv(i, specs[i].scale, specs[i].raw, identity);
    }
  } else if (b.isEffect && b.effectKind == "studioDelay") {
    // StudioDelay face: resync EVERY knob from the SAME studioDelayStripSpecs
    // table the build (rebuildStripKnobs) uses (the cabinet m03636 pattern).
    // The 2026-12-06 bug: this path walked the raw paramsFor order while the
    // build walked the re-seated visual order, so each param write landed its
    // value + readout in a NEIGHBOUR's slot ("LP EQ" showed Style's enum
    // name, "Style" showed a percent) and every drag snapped back when the
    // resync rewrote the knob from the wrong param.
    const auto specs = studioDelayStripSpecs(b);
    for (size_t i = 0; i < specs.size(); ++i) {
      const bool identity =
          (specs[i].scale == &scales::percent() ||
           specs[i].scale == &scales::gainDb());
      setv(i, specs[i].scale, specs[i].raw, identity);
    }
    // The T1-T4 taps (slots kStudioDelayTapSlot0..21) are toggle BUTTONS on
    // the header row (the Rack Delay pattern), not knobs (m02334) -- blank
    // their readouts and resync the button state + label from the params.
    // Plain "T1".."T4" label only -- the JUCE toggle-state highlight IS the
    // active state (no ": On/Off" text).
    for (size_t ti = kStudioDelayTapSlot0;
         ti < (size_t)kStudioDelayStripKnobs && ti < vals.size(); ++ti)
      vals[ti] = "";
    juce::TextButton* tbs[4] = {&st.tapA(), &st.tapB(), &st.tapC(), &st.tapD()};
    const bool on[4] = {b.studioDelayTapA, b.studioDelayTapB,
                        b.studioDelayTapC, b.studioDelayTapD};
    const char* tl[4] = {"T1", "T2", "T3", "T4"};
    for (int i = 0; i < 4; ++i) {
      tbs[i]->setToggleState(on[i], juce::dontSendNotification);
      tbs[i]->setButtonText(tl[i]);
    }
  } else if (b.isEffect && b.effectKind == "studioCompressor") {
    // StudioCompressor face: resync EVERY knob from the SAME spec table the
    // build (rebuildStripKnobs) uses (studioCompStripSpecs — the review
    // MAJOR-1 fix replaced the positional "last 8" EQ re-seat, which slid by
    // one when HQ joined paramsFor). HQ is not a knob here: the header
    // toggle resyncs its own state in refreshModeLine, which runs right
    // after this call on the in-place refresh path.
    const auto specs = studioCompStripSpecs(b);
    for (size_t i = 0; i < specs.size(); ++i) {
      const bool identity =
          (specs[i].scale == &scales::percent() ||
           specs[i].scale == &scales::gainDb());
      setv(i, specs[i].scale, specs[i].raw, identity);
    }
    // The mode-aware Thr/Ratio/Atk/Rel scales (and their onChange
    // write-conversion) must re-bind on a mode change — the same
    // full-rebuild flag as the comp's signature-slot watch.
    if (g_stripStudioCompMode != b.studioCompressorMode) {
      g_stripStudioCompMode = b.studioCompressorMode;
      g_stripDirty = true;
    }
  } else if (b.isEffect && b.effectKind == "bbdDelay") {
    // BBD Delay strip face: resync EVERY knob from the SAME spec list the
    // build (rebuildStripKnobs) uses (bbdDelayStripSpecs -- the cabinet
    // m03636 pattern), so build + resync + labels + readouts can't drift.
    // The T2/T3 header toggles are owned by refreshModeLine (the rackDelay
    // rule: it runs right after this call on the in-place refresh path).
    const auto specs = bbdDelayStripSpecs(b);
    for (size_t i = 0; i < specs.size(); ++i) {
      const bool identity =
          (specs[i].scale == &scales::percent() ||
           specs[i].scale == &scales::gainDb());
      setv(i, specs[i].scale, specs[i].raw, identity);
    }
  } else if (b.isEffect && b.effectKind == "c1Chorus") {
    // C-1 strip face: resync EVERY knob from the SAME spec list the build
    // uses (c1ChorusStripSpecs -- the bbdDelay pattern), so build + resync +
    // labels + readouts can't drift. Stereo Spread is a grid knob now (the
    // spc-1797562717247 wave removed the tapA toggle), so this loop owns its
    // resync too; the mode-inactive grey-out re-applies in refreshModeLine
    // (the bbdDelay rule: it runs right after this call on the in-place
    // refresh path).
    const auto specs = c1ChorusStripSpecs(b);
    for (size_t i = 0; i < specs.size(); ++i) {
      const bool identity =
          (specs[i].scale == &scales::percent() ||
           specs[i].scale == &scales::gainDb());
      setv(i, specs[i].scale, specs[i].raw, identity);
    }
  } else if (b.isEffect && b.effectKind == "stress8") {
    // Stress-8 strip face: resync EVERY knob from the SAME stress8StripSpecs
    // table the build uses (the studioComp pattern), so build + resync +
    // labels + readouts can't drift.
    const auto specs = stress8StripSpecs(b);
    for (size_t i = 0; i < specs.size(); ++i) {
      const bool identity =
          (specs[i].scale == &scales::percent() ||
           specs[i].scale == &scales::gainDb());
      setv(i, specs[i].scale, specs[i].raw, identity);
      // The Detector knob's hover tooltip follows the detent it is CURRENTLY
      // set to (rebuildStripKnobs owns the fresh-pick side -- the
      // both-places rule), so a drag or a preset load can't stale it.
      if (specs[i].param == "stress8DetectorMode" && i < knobs.size())
        knobs[i]->setHelpText(stress8DetectorTooltip(
            juce::jlimit(0, Stress8DSP::kNumDetectorModes - 1,
                         b.stress8DetectorMode)));
    }
  } else if (b.isEffect && b.effectKind == "ampspring") {
    // Amp Spring strip face: resync EVERY knob from the SAME
    // ampspringStripSpecs table the build uses (the stress8 pattern), so
    // build + resync + labels + readouts can't drift. Every continuous face
    // carries the identity storage contract (the block param IS the 0..1
    // face), so knobFromStored routes them exactly. The Preamp cycle is NOT
    // in this table: it resyncs through refreshModeLine's header CycleToggle
    // (the studioCompressor latency recipe).
    const auto specs = ampspringStripSpecs(b);
    for (size_t i = 0; i < specs.size(); ++i) {
      const bool identity =
          (specs[i].scale == &scales::percent() ||
           specs[i].scale == &scales::gainDb());
      setv(i, specs[i].scale, specs[i].raw, identity);
    }
  } else if (b.isEffect && b.effectKind == "eptape") {
    // EP Tape strip face: resync EVERY knob from the SAME eptapeStripSpecs
    // table the build uses (the stress8 pattern), so build + resync + labels
    // + readouts can't drift. Every continuous face carries the identity
    // storage contract (the block param IS the 0..1 face), so knobFromStored
    // routes them exactly. The MODE + PREAMP axes + the ERASE momentary are
    // NOT in this table: they resync through refreshModeLine's header
    // controls (the bbdChorus/rackReverb recipe).
    const auto specs = eptapeStripSpecs(b);
    for (size_t i = 0; i < specs.size(); ++i) {
      const bool identity =
          (specs[i].scale == &scales::percent() ||
           specs[i].scale == &scales::gainDb());
      setv(i, specs[i].scale, specs[i].raw, identity);
    }
  } else if (b.isEffect) {
    const bool noTrio = (b.effectKind == "wave" || b.effectKind == "volume");
    if (!noTrio) {
      setv(0, &scales::percent(), mix, true);
      if (b.effectKind == "convolution")
        setv(1, &scales::convDwell(), in, false);  // Dwell (convDwell stores identity)
      else
        setv(1, &scales::gainDb(), in, true);
      setv(2, &scales::gainDb(), out, true);
    }
    auto rest = paramsFor(b, false);
    size_t i = 0;
    // noTrio faces start at knob 0 (wave/volume carry only the paramsFor
    // knobs); the gainDb storage contract (KnobScale.h) keeps the Volume
    // knob from snapping to noon on resync (m08349).
    for (auto& p : rest)
      setv((noTrio ? 0 : 3) + i++, p.scale, p.raw, false);
    // TapeEcho: the five H1/H2/H3/Rev/Sync toggles (same buttons as the
    // studioDelay taps + the Sync tape-specific member) resync their state +
    // text from the params.
    if (b.effectKind == "tapeEcho") {
      juce::TextButton* tbs[5] = {&st.tapA(), &st.tapB(), &st.tapC(), &st.tapD(),
                                  &st.tapeSync()};
      const bool on[5] = {b.tapeEchoHead1 >= 0.5, b.tapeEchoHead2 >= 0.5,
                          b.tapeEchoHead3 >= 0.5, b.tapeEchoRev >= 0.5,
                          b.tapeEchoSync >= 0.5};
      const char* tl[5] = {"H1", "H2", "H3", "Rev", "Sync"};
      for (int i = 0; i < 5; ++i) {
        tbs[i]->setToggleState(on[i], juce::dontSendNotification);
        tbs[i]->setButtonText(juce::String(tl[i]) + (on[i] ? ": On" : ": Off"));
      }
    }
    // RackDelay: no resync here -- refreshModeLine owns all six header
    // buttons (24k/Vint/T1/T2/T3/2x: text + toggle from the params) and runs
    // right after this call on the in-place refresh path. (A stale two-button
    // resync here wrote the tap1/tap2 state and ": On/Off" text onto the
    // Vint/T1 slots after the 6-button layout shift.)
    if (b.effectKind == "reverb") {
      const int mode = juce::jlimit(0, Reverb::kNumModes - 1, b.reverbMode);
      for (int s = 0; s < 2; ++s) {
        const auto p = reverbSigSlot(b, mode, s);
        setv(3 + i++, p.scale, p.raw, false);
      }
    }
    // The compressor's mode-dependent signature slot (KNEE↔CLIP, the LAST
    // entry of paramsFor) rebinds on a mode change — same-block, so the
    // values loop above just read the OLD param into the new knob. Flag a
    // full knob rebuild; syncStrip runs it right after this call.
    if (b.effectKind == "compressor" && g_stripCompMode != b.compMode) {
      g_stripCompMode = b.compMode;
      g_stripDirty = true;
    }
  } else {
    setv(0, &scales::gainDb(), in, true);
    if (b.isNamAmp) {
      // NAM face (user m01989): Top = Gain Mix Out LC HC,
      //                        Bottom = Depth Bass Mid Treb Pres.
      setv(1, &scales::percent(), mix, true);
      setv(2, &scales::gainDb(), out, true);
      setv(3, &scales::lowCutHz(), b.ampGraphicEqLoCut, false);
      setv(4, &scales::highCutHz(), b.ampGraphicEqHiCut, false);
      setv(5, &scales::tonePot(), b.ampDensity, false);
      setv(6, &scales::tonePot(), b.ampToneStackBass, false);
      setv(7, &scales::tonePot(), b.ampToneStackMid, false);
      setv(8, &scales::tonePot(), b.ampToneStackTreb, false);
      setv(9, &scales::tonePot(), b.ampPresence, false);
      // Grey out + pin to noon any tone band the selected circuit doesn't
      // actually use (the 2-pot circuits have no mid, user m03264). Mask from
      // activeBands(): bit 0=bass, 1=mid, 2=treb; knob index = 6+band.
      const int bands = AmpHeadToneStack::activeBands(b.ampToneStackStyle);
      for (int band = 0; band < 3; ++band) {
        const size_t ki = (size_t)(6 + band);
        const bool active = ((bands >> band) & 1) != 0;
        if (ki < knobs.size()) {
          knobs[ki]->setEnabled(active);
          knobs[ki]->setAlpha(active ? 1.0f : theme::kDisabledOpacity);
          if (!active)
            knobs[ki]->setValue(0.5f);  // noon on the 0..10 tonePot scale
        }
      }
      const double eqRaw[5] = {b.ampGraphicEqB0, b.ampGraphicEqB1,
                               b.ampGraphicEqB2, b.ampGraphicEqB3,
                               b.ampGraphicEqB4};
      auto& sls = st.eqSliders();
      for (int i = 0; i < 5 && i < (int)sls.size(); ++i)
        sls[i]->setValue(eqRaw[i], juce::dontSendNotification);
      // Re-apply the graphic-EQ on/off grey-out on the SAME-block refresh
      // path (syncStrip line ~1579): clicking the power toggle changes the
      // param + lands a chain revision, which takes this in-place branch
      // (NOT rebuildStripKnobs), so the sliders/label/toggle must re-grey
      // here or the click appears to do nothing (user m02581).
      const bool eqOn = b.ampGraphicEqOn > 0.5;
      st.setEqEnabled(eqOn);
      st.eqToggle().setActive(eqOn);
      st.eqToggle().setColour(eqOn ? theme::kWhite : theme::kMuted);
      for (auto* s : st.eqSliders()) {
        s->setEnabled(eqOn);
        s->setAlpha(eqOn ? 1.0f : theme::kDisabledOpacity);
      }
      st.eqPos().setButtonText(
          juce::String(b.ampToneStackPre ? "EQ Pos: Pre" : "EQ Pos: Post"));
    } else {
      setv(1, &scales::gainDb(), out, true);
      setv(2, &scales::percent(), mix, true);
    }
  }
  st.repaint();
}

void NodeView::layoutStripKnobs() {
  auto& st = *strip_;
  if (!strip_->isVisible()) return;
  // Header: name left; power / remove / hide at the far right (buttons fixed
  // first). The hide X is the strip's ONLY close — left of the power button.
  st.power().setBounds(st.getWidth() - 32, 10, 20, 20);
  st.remove().setBounds(st.power().getX() - 8 - 20, 9, 20, 24);
  st.hide().setBounds(st.remove().getX() - 8 - 20, 9, 20, 24);
  // Stacked header: bold name over the coloured mode line (Q-Cortex).
  const int nameW = juce::jmax(0, juce::jmin(st.getWidth() - 248, 320));
  st.name().setBounds(14, 3, nameW, 20);
  st.modeB().setBounds(14, 23, nameW, 22);
  if (st.presetB().isVisible()) {
    // The Normal/Lush space-size toggle (Studio ReVerb only) sits BETWEEN the
    // mode button and the preset bar: [mode] [Normal/Lush] [Presets] [Default]
    // [Save] [Delete].
    int px = 14 + nameW + 8;
    // RackReverb: the 24k + Vint toggle buttons sit in the header row right of
    // the mode button and BEFORE the preset bar, so the bar shifts right by
    // their width (2 x 44-px buttons + 6-px gap).
    {
      const auto* blk0 = services_.chain.state().findBlock(model_.selectedId);
      // The sibling preset-wave kinds keep their bars visible too, so their
      // header-slot toggles (the rackReverb 24k/Vint pattern) shift the bar
      // right the same way: 2 buttons (M1/M2) for juneChorus, 1 (Clean) for
      // bbdChorus, 3 (T1/T2/T3) for bbdDelay, 2 (24k/Vint) for rackReverb.
      if (blk0 && blk0->isEffect && blk0->effectKind == "rackreverb")
        px += 2 * 44 + 6;
      if (blk0 && blk0->isEffect && blk0->effectKind == "juneChorus")
        px += 2 * 44 + 6;  // M1/M2 hold the header slot (the june branch below lays them out)
      if (blk0 && blk0->isEffect && blk0->effectKind == "uniMod")
        px += 2 * 44 + 6;  // /2 + Fat hold the header slot (the 2026-12 mode wave dropped the Chor/Vib pair -- the mode menu picks it)
      if (blk0 && blk0->isEffect && blk0->effectKind == "bbdChorus")
        px += 44 + 6;      // Clean holds the header slot (the bcChorus branch below lays it out)
      if (blk0 && blk0->isEffect && blk0->effectKind == "bbdDelay")
        px += 3 * 44 + 6;
      if (blk0 && blk0->isEffect && blk0->effectKind == "retroreverb")
        px += 44 + 6;      // Alt holds the header slot (the retro branch below lays it out)
      if (blk0 && blk0->isEffect && blk0->effectKind == "eptape")
        // H1/H2/H3 head toggles hold the header slot (the eptape branch
        // below lays them out). The trio is 3 x 44 + 2 x 6 = 144 px wide, so
        // the bar shifts by 144 + a 6 px gap (the n*44+6 idiom under-shifts
        // 3-button rows by 6 px -- the overlap the first shot caught).
        px += 3 * 44 + 2 * 6 + 6;
      // AutoWah: the Up/Down direction CycleToggle holds the header slot
      // beside the mode button (the 2026-12-15 cycle wave). It is the ONE
      // content-sized header control in this block (the others are fixed
      // 44-px TextButton slots), so the bar shifts by the widget's OWN
      // preferredWidth(). Without this shift the cycle (laid out at
      // tx = 14 + nameW + 8 by the aw branch below) landed ON the preset
      // bar's left edge -- the user's autowah6 screenshot overlap.
      if (blk0 && blk0->isEffect && blk0->effectKind == "autowah")
        px += st.awDirToggle().preferredWidth() + 6;
    }
    if (st.spaceB().isVisible()) {
      st.spaceB().setBounds(px, 23, 78, 22);
      px += 78 + 6;
    }
    st.presetB().setBounds(px, 23, 70, 22);
    st.presetNameB().setBounds(px + 70 + 6, 23, 100, 22);
    st.savePresetB().setBounds(px + 70 + 6 + 100 + 6, 23, 50, 22);
    st.deletePresetB().setBounds(px + 70 + 6 + 100 + 6 + 50 + 6, 23, 58, 22);
  }
  // TapeEcho: the five H1/H2/H3/Rev/Sync toggle buttons ride the SECOND
  // header row (the preset bar owns the first -- see the heads guard below;
  // the mode selector is gone -- the buttons ARE the routing controls).
  // RackDelay: the six 24k/Vint/T1/T2/T3/2x toggles take the header spot
  // beside the tap-summary mode bar. StudioDelay: the four T1-T4 tap toggles
  // sit beside the mode bar (the Rack Delay pattern). 5 x 44-px buttons
  // (5*44 + 4*6 = 248 px) may not always fit next to the (up-to-320-px) mode
  // button, so when the header row overflows the trailing one wraps to a
  // second row above the knob grid.
  {
    const auto* blk = services_.chain.state().findBlock(model_.selectedId);
    // tapeEcho keeps its preset bar visible (the sibling preset-wave fix), so
    // its five H1/H2/H3/Rev/Sync toggles lay out WITHOUT the !presetB guard:
    // they wrap to the second header row below (the user's row-2 call -- the
    // stale 2026-11-30 guard used to SKIP laying them out entirely once the
    // bar was visible, stranding them at stale bounds).
    const bool heads = blk && blk->isEffect && blk->effectKind == "tapeEcho";
    const bool taps = blk && blk->isEffect && blk->effectKind == "rackDelay"
                      && !st.presetB().isVisible();
    const bool sdtaps =
        blk && blk->isEffect && blk->effectKind == "studioDelay"
        && !st.presetB().isVisible();
    // RackReverb keeps its preset bar visible, so its 24k + Vint toggles are
    // positioned here WITHOUT the !presetB guard (the preset bar is shifted
    // right to make room; see above).
    const bool rev = blk && blk->isEffect && blk->effectKind == "rackreverb";
    // RetroReverb: the Alt toggle rides this header slot (the bbdChorus Clean
    // single-button pattern; refreshModeLine owns label/state/enabled).
    const bool retro =
        blk && blk->isEffect && blk->effectKind == "retroreverb";
    const bool june = blk && blk->isEffect && blk->effectKind == "juneChorus";
    const bool bcChorus =
        blk && blk->isEffect && blk->effectKind == "bbdChorus";
    const bool uni = blk && blk->isEffect && blk->effectKind == "uniMod";
    const bool eb = blk && blk->isEffect && blk->effectKind == "echoBoost";
    const bool drive =
        blk && blk->isEffect &&
        (blk->effectKind == "imperator" || blk->effectKind == "timotheos");
    // StudioCompressor (NOT studioChorus — resized()'s scStrip/scBand is the
    // CHORUS band): the HQ toggle rides this header slot (the rackReverb
    // 24k/Vint pattern); the GR bar takes the row's remaining right side.
    const bool scComp =
        blk && blk->isEffect && blk->effectKind == "studioCompressor";
    // BBD Delay (NOT bbdChorus -- resized()'s bbdStrip/bbdBand is the CHORUS
    // band): the T1/T2/T3 tap toggles ride this header slot beside the mode
    // bar (the rackReverb 24k/Vint pattern -- no !presetB guard; the preset
    // bar is shifted right to make room, see above).
    const bool bd = blk && blk->isEffect && blk->effectKind == "bbdDelay";
    // EP Tape: the H1/H2/H3 head toggles ride this header slot beside the
    // mode bar (the bbdDelay trio pattern; the preset bar shifts right --
    // the +3*44+6 entry above).
    const bool eptapeHeads = blk && blk->isEffect && blk->effectKind == "eptape";
    // AutoWah: the Up/Down direction cycle rides the same header slot (the
    // scComp pattern). NOTE: the old tapC direction toggle had NO layout
    // branch -- it rendered at stale bounds; this branch is its first real
    // placement.
    const bool aw = blk && blk->isEffect && blk->effectKind == "autowah";
    if (june) {
      juce::TextButton* tbs[2] = {&st.tapA(), &st.tapB()};   // M1 / M2
      const int tx = 14 + nameW + 8;
      for (int i = 0; i < 2; ++i)
        tbs[i]->setBounds(tx + i * (44 + 6), 23, 44, 22);
    } else if (bcChorus) {
      // BBD Chorus: the Clean gain-stage toggle (the june/rev header slot;
      // refreshModeLine owns its label/state/onClick). It used to be revealed
      // but never laid out -- no branch positioned it, so it rendered at stale
      // bounds (overlapping the bar after a kind switch) -- the preset bar
      // shifts right around it (the +44+6 slot shift above).
      st.tapA().setBounds(14 + nameW + 8, 23, 44, 22);
    } else if (rev) {
      juce::TextButton* tbs[2] = {&st.tapA(), &st.tapB()};
      const int tx = 14 + nameW + 8;
      for (int i = 0; i < 2; ++i)
        tbs[i]->setBounds(tx + i * (44 + 6), 23, 44, 22);
    } else if (retro) {
      // RetroReverb: the Alt toggle right of the mode button (the bbdChorus
      // Clean single-button slot; the preset bar shifts right around it --
      // the +44+6 entry above).
      st.tapA().setBounds(14 + nameW + 8, 23, 44, 22);
    } else if (bd) {
      // BBD Delay: T1 / T2 / T3 tap toggles (3 x 44-px buttons, the june/rev
      // header slot; refreshModeLine owns their labels/state/onClick). Same
      // overflow wrap as the uni slot: the 3rd button drops to the second row
      // when the header row is too narrow.
      juce::TextButton* tbs[3] = {&st.tapA(), &st.tapB(), &st.tapC()};
      const int tx = 14 + nameW + 8;
      const int rowW = 3 * 44 + 2 * 6;
      if (tx + rowW <= st.getWidth() - 44) {
        for (int i = 0; i < 3; ++i)
          tbs[i]->setBounds(tx + i * (44 + 6), 23, 44, 22);
      } else {
        for (int i = 0; i < 2; ++i)
          tbs[i]->setBounds(tx + i * (44 + 6), 23, 44, 22);
        tbs[2]->setBounds(14, 45, 44, 18);
      }
    } else if (eptapeHeads) {
      // EP Tape: H1 / H2 / H3 head toggles (3 x 44-px buttons, the bbdDelay
      // trio pattern -- same slots, same overflow wrap). The (hidden) Erase
      // momentary rides tapE and would sit after the trio when
      // kEpTapeShowErase is restored.
      juce::TextButton* tbs[3] = {&st.tapA(), &st.tapB(), &st.tapC()};
      const int tx = 14 + nameW + 8;
      const int rowW = 3 * 44 + 2 * 6;
      if (tx + rowW <= st.getWidth() - 44) {
        for (int i = 0; i < 3; ++i)
          tbs[i]->setBounds(tx + i * (44 + 6), 23, 44, 22);
      } else {
        for (int i = 0; i < 2; ++i)
          tbs[i]->setBounds(tx + i * (44 + 6), 23, 44, 22);
        tbs[2]->setBounds(14, 45, 44, 18);
      }
      if constexpr (kEpTapeShowErase)
        st.tapE().setBounds(tx + 3 * (44 + 6), 23, 44, 22);
    } else if (uni) {
      // Uni-Mod: the /2 sub-octave toggle + the Fat toggle (2 x 44-px
      // buttons, the june/rev header slot; the 2026-12 mode wave dropped the
      // Chor/Vib pair -- the mode button's family menu picks the mode).
      // Same overflow wrap as the heads/taps row below: the 2nd button drops
      // to the second row when the header row is too narrow.
      juce::TextButton* tbs[2] = {&st.tapC(), &st.tapD()};
      const int tx = 14 + nameW + 8;
      const int rowW = 2 * 44 + 6;
      if (tx + rowW <= st.getWidth() - 44) {
        for (int i = 0; i < 2; ++i)
          tbs[i]->setBounds(tx + i * (44 + 6), 23, 44, 22);
      } else {
        tbs[0]->setBounds(tx, 23, 44, 22);
        tbs[1]->setBounds(14, 45, 44, 18);
      }
    } else if (eb) {
      // Echo Boost: [Tone strip][Style strip] right of the mode bar (the
      // june/rev header slot). The two CycleToggles are content-sized
      // (preferredWidth(), the gallery tile's 10-px mono metrics). The
      // trailing 44-px Link toggle is HIDDEN for now (kEchoBoostShowLink
      // false); when it returns, the same overflow wrap applies: the trailing
      // Link drops to the second row when the header row is too narrow.
      const int tx = 14 + nameW + 8;
      const int tw = st.ebTone().preferredWidth();
      const int sw = st.ebStyle().preferredWidth();
      const int rowW = tw + 6 + sw + (kEchoBoostShowLink ? 6 + 44 : 0);
      if (tx + rowW <= st.getWidth() - 44) {
        st.ebTone().setBounds(tx, 23, tw, 22);
        st.ebStyle().setBounds(tx + tw + 6, 23, sw, 22);
        if (kEchoBoostShowLink)
          st.tapA().setBounds(tx + tw + 6 + sw + 6, 23, 44, 22);
      } else {
        st.ebTone().setBounds(tx, 23, tw, 22);
        st.ebStyle().setBounds(tx + tw + 6, 23, sw, 22);
        if (kEchoBoostShowLink)
          st.tapA().setBounds(14, 45, 44, 18);
      }
    } else if (drive) {
      // Imperator / Timotheos: [Clip strip][Supply strip] right of the mode
      // bar (the echoBoost header slot). Both CycleToggles are content-sized
      // (preferredWidth(), the gallery tile's 10-px mono metrics: Clip
      // 3 x 26 px = 78, Supply 3 x 20 px = 60). When the header row is too
      // narrow the Supply strip wraps to the second row (the uniMod overflow
      // convention) -- both strips are required controls, so neither hides.
      const int tx = 14 + nameW + 8;
      const int cw = st.clipToggle().preferredWidth();
      const int sw = st.supplyToggle().preferredWidth();
      const int rowW = cw + 6 + sw;
      if (tx + rowW <= st.getWidth() - 44) {
        st.clipToggle().setBounds(tx, 23, cw, 22);
        st.supplyToggle().setBounds(tx + cw + 6, 23, sw, 22);
      } else {
        st.clipToggle().setBounds(tx, 23, cw, 22);
        st.supplyToggle().setBounds(14, 45, sw, 18);
      }
    } else if (scComp) {
      // The None/Stan/HQ latency cycle strip (the drive pattern: content-sized
      // via preferredWidth() -- CycleToggle's uniform-cell metric, one cell
      // per option so the three options carry consistent spacing). When the
      // header row is too narrow it wraps to the second row (the uniMod
      // overflow convention): the cycle is a required control, so it never
      // hides.
      const int tx = 14 + nameW + 8;
      const int cw = st.scLatencyToggle().preferredWidth();
      if (tx + cw <= st.getWidth() - 44)
        st.scLatencyToggle().setBounds(tx, 23, cw, 22);
      else
        st.scLatencyToggle().setBounds(14, 45, cw, 18);
    } else if (aw) {
      // AutoWah: the Up/Down direction cycle right of the mode button (the
      // scComp pattern: content-sized via preferredWidth()). The preset bar
      // shifts right by this width + 6 (the autowah entry in the px block
      // above), so the cycle sits BETWEEN the mode button and the bar with
      // no overlap by construction -- the user's autowah6 screenshot had the
      // cycle on the bar's left edge because the bar did not shift. When the
      // header row is too narrow it wraps to the second row (the uniMod
      // overflow convention): the cycle is a required control, so it never
      // hides.
      const int tx = 14 + nameW + 8;
      const int cw = st.awDirToggle().preferredWidth();
      if (tx + cw <= st.getWidth() - 44)
        st.awDirToggle().setBounds(tx, 23, cw, 22);
      else
        st.awDirToggle().setBounds(14, 45, cw, 18);
    } else if (heads || taps || sdtaps) {
      // The header-row toggle buttons: 6 rackDelay (24k + Vint + T1/T2/T3 +
      // 2x), 5 tapeEcho (H1/H2/H3/Rev/Sync), 4 studioDelay taps (T1-T4).
      const int nBtns = taps ? 6 : (sdtaps ? 4 : 5);
      juce::TextButton* tbs[6] = {&st.tapA(), &st.tapB(), &st.tapC(), &st.tapD(),
                                  &st.tapE(), &st.tapeSync()};
      if (heads) {
        tbs[4] = &st.tapeSync();  // tapeEcho's 5th button is tapeSync, not tapE
      }
      const int tx = 14 + nameW + 8;
      const int rowW = nBtns * 44 + (nBtns - 1) * 6;
      if (heads) {
        // TapeEcho: the preset bar owns the header row, so ALL five routing
        // toggles move to the second header row (the uniMod overflow slot:
        // y=45, 44x18 buttons, the row's left edge). The dense 32-px tape face
        // puts the knob grid at knobTop = 64, so the 18-px row ends at y=63 --
        // nothing clips and the strip height needs no extension.
        for (int i = 0; i < nBtns; ++i)
          tbs[i]->setBounds(14 + i * (44 + 6), 45, 44, 18);
      } else if (tx + rowW <= st.getWidth() - 44) {
        for (int i = 0; i < nBtns; ++i) {
          tbs[i]->setBounds(tx + i * (44 + 6), 23, 44, 22);
        }
      } else {
        for (int i = 0; i < nBtns - 1; ++i)
          tbs[i]->setBounds(tx + i * (44 + 6), 23, 44, 22);
        // Second row: below the mode button (ends at y=45), above the knob
        // grid (knobTop >= 64 on the dense 32-px face); the wrap button sits
        // at the row's left edge.
        tbs[nBtns - 1]->setBounds(14, 45, 44, 18);
      }
    }
  }
  st.typeB().setBounds(14, 46, nameW, 14);

  // Studio Compressor face: the GR bar takes the mode line's free right
  // side, right-aligned before the hide/power cluster. The HQ toggle (the
  // scComp header slot above) sits beside the mode button, so the bar starts
  // right of it. Too-tight rows park it at zero size; a later layout pass
  // (window widen) restores it.
  if (st.grMeter().isVisible()) {
    const int grRight = st.hide().getX() - 8;
    const int grLeft = st.tapA().isVisible() ? st.tapA().getRight() + 6
                                             : 14 + nameW + 8;
    const int grAvail = grRight - grLeft;
    if (grAvail >= 96)
      st.grMeter().setBounds(grRight - juce::jmin(160, grAvail), 23,
                             juce::jmin(160, grAvail), 22);
    else
      st.grMeter().setBounds(0, 0, 0, 0);
  }

  // Knobs: a single row across the whole strip. Each cell holds one knob
  // (value readout painted above the face, name label below it).
  const int kh = st.knobHeight();
  const int n = (int)st.knobs().size();
  if (n == 0) return;
  const int cw = (n <= 5) ? (st.getWidth() - 24) / n : juce::jmin(140, (st.getWidth() - 24) / n);
  const int gridW = cw * n;
  const int x0 = (st.getWidth() - gridW) / 2;
  // juneBlk = the selected block; feeds both the June- and BBD-chorus strip checks below.
  const auto* juneBlk = services_.chain.state().findBlock(model_.selectedId);
  const bool juneChorusStrip = juneBlk != nullptr && juneBlk->isEffect
                               && juneBlk->effectKind == "juneChorus";
  // BBD Chorus strip: same 14-knob 2x7 geometry as June Chorus (the
  // bbdChorusFull face), no header toggles.
  const bool bbdChorusStrip = juneBlk != nullptr && juneBlk->isEffect
                              && juneBlk->effectKind == "bbdChorus";
  // Studio Chorus strip: 12 knobs (trio + 9) in a 2x7 grid (the
  // studioChorusStrip branch below), no header toggles.
  const bool studioChorusStrip = juneBlk != nullptr && juneBlk->isEffect
                                 && juneBlk->effectKind == "studioChorus";
  // Uni-Mod strip: 12 knobs (trio + 9) in 2 rows of 6 (the uniModStrip
  // branch below); the Chor/Vib//2 header toggles ride the header row.
  const bool uniModStrip = juneBlk != nullptr && juneBlk->isEffect
                           && juneBlk->effectKind == "uniMod";
  // BBD Delay strip: 15 knobs (trio + 12) in 2 rows (8 + 7, the
  // bbdDelayStrip branch below); the T2/T3 header toggles ride the header row
  // (the bd header slot above), not the grid.
  const bool bbdDelayStrip = juneBlk != nullptr && juneBlk->isEffect
                             && juneBlk->effectKind == "bbdDelay";
  // Conv node: the IR waveform plot + Load-IR button sit above the knob
  // row (m01868); the strip's extra height for it is budgeted in resized().
  const bool conv = st.convPlot().isVisible();
  const bool cab = st.cabPlotB().isVisible();
  const int plotTop = kStripHeadH + 6 + (conv ? 3 : 0);  // convIr_ line (tight gap, m03322)
  const int plotH = cab ? 64 : 0;  // only the cabinet keeps a top plot band
  // Dense strips (face < kKnobFace): tighten the vertical budget so the
  // shrunk face doesn't leave dead space.
  const int headPad = st.knobFace() < (int)kKnobFace ? 2 : 6;
  if (conv) {
    // User's call (m05125, superseding m04482's below-the-bar position):
    // Load IR + Export sit RIGHT OF THE CONVOLUTION mode bar AND inline
    // with it (same Y), in the gap the red annotation pointed at.
    const int btnY = 23;  // == modeB_ y (setBounds above)
    const int btnX = 14 + nameW + 8;
    if (cab) {
      // Cabinet (user m02510): Load IR 1 / Load IR 2 / Phase Align / Export
      // in the header row, two side-by-side waveform plots, two IR name
      // lines (one per IR). The NAM chrome (loadNam_/eqPos_) is repurposed
      // as "Load IR 2" + "Phase Align: Auto/Off".
      st.loadIr().setBounds(btnX, btnY, 96, 22);            // Load IR 1
      st.loadNam().setBounds(btnX + 96 + 6, btnY, 96, 22);   // Load IR 2
      st.eqPos().setBounds(btnX + (96 + 6) * 2 + 6, btnY, 118, 22);  // Phase Align
      st.settingsExport().setBounds(btnX + (96 + 6) * 2 + 6 + 118 + 6, btnY, 58, 22); // Export
      // Align the two IR previews + name lines to the per-IR knob regions
      // below (2-row layout, user m03184): each preview sits directly above
      // its 2 rows of 5 controls, Mix far left, Blend/Out column in the middle.
      const int avail = st.getWidth() - 28;
      const int cW = 108;
      const int aW = juce::jmax(200, (avail - cW - 2 * 8) / 2);
      const int aX = 14, bX = aX + aW + 8 + cW + 8;
      st.convPlot().setBounds(aX, plotTop, aW, 56);              // IR-1 (above its knobs)
      st.cabPlotB().setBounds(bX, plotTop, aW, 56);              // IR-2 (above its knobs)
      st.convIr().setFont(labelFont());
      st.convIr().setColour(juce::Label::textColourId, theme::kWhite);
      st.convIr().setBounds(aX, 47, aW, 14);
      st.cabIrB().setFont(labelFont());
      st.cabIrB().setColour(juce::Label::textColourId, theme::kWhite);
      st.cabIrB().setBounds(bX, 47, aW, 14);
    } else {
      st.loadIr().setBounds(btnX, btnY, 120, 22);
      st.settingsExport().setBounds(btnX + 120 + 8, btnY, 58, 22);
      // The plot is positioned in the conv knob-layout branch (top-left, m03096).
      st.convIr().setFont(labelFont());
      st.convIr().setColour(juce::Label::textColourId, theme::kWhite);
      st.convIr().setBounds(14, 47, st.getWidth() - 280 - 200 - 14, 14);
    }
  }
  const int knobTop = plotTop + plotH + (conv ? 0 : headPad);
  if (cab && n >= 23) {
    // 2-row-per-IR layout (user m03184, reverted to the 10-knob spec m02628,
    // m04061): each IR's 10 controls in 2 rows of 5 directly under its
    // preview (top: Level/Pan/Smth/Punch/PhTm, bottom: HP/Low/Mid/High/LP).
    // Mix sits in the center column between the two previews, above Blend;
    // Blend/Out in the center knob rows (m03253).
    const int row1Y = knobTop;
    const int row2Y = row1Y + kh + 12;  // m03513: a bit more gap between rows
    const int avail = st.getWidth() - 28;
    const int cW = 108;
    const int aW = juce::jmax(200, (avail - cW - 2 * 8) / 2);
    const int a5 = aW / 5, b5 = aW / 5;  // 5 columns per row
    const int aX = 14, cX = aX + aW + 8, bX = cX + cW + 8;
    st.knobs()[0]->setBounds(cX, plotTop - 6, cW, 56);  // Mix (center, m03615)
    for (int i = 0; i < 5; ++i)
      st.knobs()[1 + i]->setBounds(aX + i * a5, row1Y, a5, kh);  // A top: Level/Pan/Smth/Punch/PhTm
    for (int i = 0; i < 5; ++i)
      st.knobs()[6 + i]->setBounds(aX + i * a5, row2Y, a5, kh);  // A bottom: HP/Low/Mid/High/LP
    st.knobs()[11]->setBounds(cX, row1Y, cW, kh);              // Blend
    for (int i = 0; i < 5; ++i)
      st.knobs()[12 + i]->setBounds(bX + i * b5, row1Y, b5, kh);  // B top: Level/Pan/Smth/Punch/PhTm
    for (int i = 0; i < 5; ++i)
      st.knobs()[17 + i]->setBounds(bX + i * b5, row2Y, b5, kh);  // B bottom: HP/Low/Mid/High/LP
    st.knobs()[22]->setBounds(cX, row2Y, cW, kh);             // Out
  } else if (st.studioDelayFace() && n >= 13) {
    // StudioDelay: 22 knob slots in 2 rows of 9 + 13 (m02102; the Wave 2B
    // Width knob and the Task-5 Air knob made it 22). Row 1: the Mix/In/Out
    // trio + the core knobs through Mod Rate (9 slots); row 2: the re-seated
    // EQ pair + Air + diffusion/colour pairs + Style/Duck (9 visible). The
    // last 4 slots (the T1-T4 taps) are toggle BUTTONS on the header row
    // beside the mode bar (the Rack Delay pattern) -- hidden here, so row 2
    // shows its 9 knobs in columns 0-8 (the taps wrap onto row-2 columns 0-3
    // but stay hidden, so nothing renders there).
    const int perRow = 9;
    const int row1Y = knobTop;
    const int row2Y = row1Y + kh + 26;  // user m02210: more space between the rows
    const int avail = st.getWidth() - 28;
    const int cW = juce::jmin(140, avail / perRow);
    const int gridW = cW * perRow;
    const int sx0 = (st.getWidth() - gridW) / 2;
    for (int i = 0; i < n; ++i) {
      const int r = i / perRow;
      const int c = i % perRow;
      st.knobs()[i]->setBounds(sx0 + c * cW, r == 0 ? row1Y : row2Y, cW, kh);
    }
  } else if (conv && !cab && n == 12) {
    // Conv (user m03096): the IR preview occupies the top-left (columns 0-1
    // of row 1, where Mix + Dwell used to be); the 12 knobs shift right +
    // Pre/Start drop to row 2. Row 1: 5 knobs (columns 2-6); row 2: 7 knobs.
    const int perRow = 7;
    const int avail = st.getWidth() - 28;
    const int cW = juce::jmin(140, avail / perRow);
    const int gridW = cW * perRow;
    const int sx0 = (st.getWidth() - gridW) / 2;
    const int row1Y = knobTop;
    const int row2Y = row1Y + kh + 30 + 26;  // below the (kh+30) preview
    st.convPlot().setBounds(sx0, row1Y, 2 * cW, kh + 30);  // preview top-left
    for (int i = 0; i < 5; ++i)  // row 1: knobs 0-4 in columns 2-6
      st.knobs()[i]->setBounds(sx0 + (2 + i) * cW, row1Y, cW, kh);
    for (int i = 0; i < 7; ++i)  // row 2: knobs 5-11 in columns 0-6
      st.knobs()[5 + i]->setBounds(sx0 + i * cW, row2Y, cW, kh);
  } else if ((st.studioCompFace() || st.stress8Face()) && n >= 10) {
    // StudioCompressor (18 knobs) / Stress-8 (18 knobs): 2 rows of 9 — row 1
    // the first nine slots, row 2 the rest (studioCompStripSpecs /
    // stress8StripSpecs are the single sources of those orders). Same grid
    // math as the n>=12 branch below.
    const int perRow = 9;
    const int row1Y = knobTop;
    const int row2Y = row1Y + kh + 26;
    const int avail = st.getWidth() - 28;
    const int cW = juce::jmin(140, avail / perRow);
    const int gridW = cW * perRow;
    const int sx0 = (st.getWidth() - gridW) / 2;
    for (int i = 0; i < n; ++i) {
      const int r = i / perRow;
      const int c = i % perRow;
      st.knobs()[i]->setBounds(sx0 + c * cW, r == 0 ? row1Y : row2Y, cW, kh);
    }
  } else if (juneChorusStrip && n == 14) {
    // June Chorus (trio + 11 = 14 knobs): 2 rows of 7 matching the gallery
    // juneChorusFull face.
    // Row1=Mix|M1Rate|M1Time|M2Rate|M2Time|Depth|Width;
    // Row2=In|M1lvl|M1Tone|M2lvl|M2Tone|Fb|Out.
    // Knob order is the paramsFor list: 0 Mix, 1 In, 2 Out, 3 M1Rate, 4
    // M2Rate, 5 M1Time, 6 M2Time, 7 M1Tone, 8 M2Tone, 9 M1lvl, 10 M2lvl,
    // 11 Depth, 12 Fb, 13 Width.
    const int perRow = 7;
    const int row1Y = knobTop;
    const int row2Y = row1Y + kh + 26;
    const int avail = st.getWidth() - 28;
    const int cW = juce::jmin(140, avail / perRow);
    const int gridW = cW * perRow;
    const int sx0 = (st.getWidth() - gridW) / 2;
    const int rrow[14] = {0, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 1, 0};
    const int rcol[14] = {0, 0, 6, 1, 3, 2, 4, 2, 4, 1, 3, 5, 5, 6};
    for (int i = 0; i < n; ++i) {
      const int ry = (rrow[i] == 0) ? row1Y : row2Y;
      st.knobs()[i]->setBounds(sx0 + rcol[i] * cW, ry, cW, kh);
    }
  } else if (bbdChorusStrip && n == 14) {
    // BBD Chorus (trio + 11 = 14 knobs): 2 rows of 7 matching the gallery
    // bbdChorusFull face.
    // BBD  Row1=Mix|Delay|Slow|Fast|Depth|Stages|Wave;
    //      Row2=In|Regen|Detune|AA|LpfFreq|LpfQ|Out. The strip knob order is
    // [Mix,In,Out, p0..p10] in the paramsFor order (BBD: Delay,Fast,Slow,
    // Depth,Detune,LpfFreq,Regen,AA,Stages,LpfQ,Wave).
    const int perRow = 7;
    const int row1Y = knobTop;
    const int row2Y = row1Y + kh + 26;
    const int avail = st.getWidth() - 28;
    const int cW = juce::jmin(140, avail / perRow);
    const int gridW = cW * perRow;
    const int sx0 = (st.getWidth() - gridW) / 2;
    const int rrow[14] = {0, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 1, 0};
    const int rcol[14] = {0, 0, 6, 1, 3, 2, 4, 2, 4, 1, 3, 5, 5, 6};
    for (int i = 0; i < n; ++i) {
      const int ry = (rrow[i] == 0) ? row1Y : row2Y;
      st.knobs()[i]->setBounds(sx0 + rcol[i] * cW, ry, cW, kh);
    }
  } else if (studioChorusStrip && n == 14) {
    // Studio Chorus (trio + 11 = 14 knobs): 2 rows of 7. Delay sits next to
    // Depth and HPF next to Tone (logical grouping, matching the gallery 7x2
    // studioChorusFull face). Knob order is the paramsFor list:
    // 0 Mix, 1 In, 2 Out, 3 Rate, 4 Depth, 5 Offset, 6 Width, 7 Color, 8 Tone,
    // 9 Input, 10 Output, 11 Delay, 12 HPF, 13 Pan.
    //   row 1: Mix In Out Rate Depth Delay Offset   (cols 0-6)
    //   row 2: Color Tone HPF Input Output Width Pan (cols 0-6)
    // The 2nd row's height is budgeted in resized() (scBand), so nothing is
    // clipped behind the gate deck.
    const int perRow = 7;
    const int row1Y = knobTop;
    const int row2Y = row1Y + kh + 26;
    const int avail = st.getWidth() - 28;
    const int cW = juce::jmin(140, avail / perRow);
    const int gridW = cW * perRow;
    const int sx0 = (st.getWidth() - gridW) / 2;
    const int rrow[14] = {0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 0, 1, 1};
    const int rcol[14] = {0, 1, 2, 3, 4, 6, 5, 0, 1, 3, 4, 5, 2, 6};
    for (int i = 0; i < n; ++i) {
      const int ry = (rrow[i] == 0) ? row1Y : row2Y;
      st.knobs()[i]->setBounds(sx0 + rcol[i] * cW, ry, cW, kh);
    }
  } else if (uniModStrip && n == 12) {
    // Uni-Mod (trio + 9 params = 12 knobs): 2 rows of 6 (the user's 2x6
    // strip call). Knob order is the paramsFor list: 0 Mix, 1 In, 2 Out,
    // 3 Speed, 4 Intensity, 5 Swirl, 6 Drive, 7 Match, 8 Tone, 9 Feedback,
    // 10 Spread, 11 Width -- row-major fill, so the plain perRow loop is the
    // whole layout. The 2nd row's height is budgeted in resized() (umBand).
    const int perRow = 6;
    const int row1Y = knobTop;
    const int row2Y = row1Y + kh + 26;  // 26 = the house row gap
    const int avail = st.getWidth() - 28;
    const int cW = juce::jmin(140, avail / perRow);
    const int gridW = cW * perRow;
    const int sx0 = (st.getWidth() - gridW) / 2;
    for (int i = 0; i < n; ++i) {
      const int r = i / perRow;
      const int c = i % perRow;
      st.knobs()[i]->setBounds(sx0 + c * cW, r == 0 ? row1Y : row2Y, cW, kh);
    }
  } else if (bbdDelayStrip && n == 15) {
    // BBD Delay (trio + 12 = 15 knobs): row 1 = Mix In Out Time Time2 Time3
    // Fb Tone (8), row 2 = ModRate Mod Spread Grain Dirt Lvl2 Lvl3 (7) --
    // the bbdDelayStripSpecs() order. The 2nd row's height is budgeted in
    // resized() (bbdDelayBand), so nothing is clipped behind the gate deck.
    const int perRow = 8;
    const int row1Y = knobTop;
    const int row2Y = row1Y + kh + 26;  // 26 = the house row gap
    const int avail = st.getWidth() - 28;
    const int cW = juce::jmin(140, avail / perRow);
    const int gridW = cW * perRow;
    const int sx0 = (st.getWidth() - gridW) / 2;
    const int rrow[15] = {0, 0, 0, 0, 0, 0, 0, 0,
                          1, 1, 1, 1, 1, 1, 1};
    const int rcol[15] = {0, 1, 2, 3, 4, 5, 6, 7,
                          0, 1, 2, 3, 4, 5, 6};
    for (int i = 0; i < n; ++i) {
      const int ry = (rrow[i] == 0) ? row1Y : row2Y;
      st.knobs()[i]->setBounds(sx0 + rcol[i] * cW, ry, cW, kh);
    }
  } else if (n >= 12) {
    // RetroReverb (14 knobs with Color): 2 rows of 7 (user m02272). FET
    // Compressor (16): 2 rows of 8. Tape Echo (17): 3 rows — 8 + 8 + 1, the
    // 17th knob (Width) rides the 3rd row at row 1's first x position (the
    // 18-knob 8 + 8 + 2 shape is the same generic loop).
    // Tape Echo (17-18): 2 rows of 9 -- the user's 2-row strip call (the
    // 8 + 8 + 2 3-row shape is gone for tape; the generic loop below keeps
    // the 3-row path available for other blocks).
    const auto* kindBlk = services_.chain.state().findBlock(model_.selectedId);
    const bool tapeEchoStrip =
        kindBlk != nullptr && kindBlk->isEffect &&
        kindBlk->effectKind == "tapeEcho";
    // Rack Delay: 12 knobs (trio + 9 params) in 2 rows of 9. The T1/T2 tap
    // toggle buttons live in the header row beside the "Tone" mode bar (see
    // the tapeEcho/rackDelay header block above), NOT in the knob grid.
    const bool rackDelayStrip =
        kindBlk != nullptr && kindBlk->isEffect &&
        kindBlk->effectKind == "rackDelay";
    // Rack Reverb: 18 knobs (trio + 15 params) in 2 rows of 9, same generic
    // row-major fill as the rackDelayStrip perRow branch.
    const bool rackReverbStrip =
        kindBlk != nullptr && kindBlk->isEffect &&
        kindBlk->effectKind == "rackreverb";
    const int perRow = (tapeEchoStrip && n >= 17) ? 9
                        : (rackDelayStrip && n >= 12) ? 9
                        : (rackReverbStrip && n >= 12) ? 9
                        : (n > 14 ? 8 : 7);
    const int row1Y = knobTop;
    const int row2Y = row1Y + kh + 26;
    const int row3Y = row2Y + kh + 26;  // 3rd row (n > 16: tapeEcho's 18 knobs)
    const int avail = st.getWidth() - 28;
    const int cW = juce::jmin(140, avail / perRow);
    const int gridW = cW * perRow;
    const int sx0 = (st.getWidth() - gridW) / 2;
    if (rackDelayStrip && n == 18) {
      // Rack Delay (18 knobs): VERTICALLY-PAIRED tap controls. Time 1 / Time 2 /
      // Time 3 sit side by side on row 1 (cols 3/4/5) with Level 1 / Level 2 /
      // Level 3 DIRECTLY beneath them on row 2 (cols 3/4/5); Drive sits on row 2
      // (col 2) and Noise at the row-2 end (col 8); Mod Rate / Mod Depth take the
      // remaining free row-2 cells. This is explicit cell assignment (not
      // row-major fill). Knob order is the paramsFor list: 0 Mix, 1 In, 2 Out,
      // 3 Time1, 4 Feedback, 5 Drive, 6 HP, 7 Dark, 8 Bits, 9 Width, 10 Noise,
      // 11 Time2, 12 Time3, 13 Level2, 14 Level3, 15 Level1, 16 ModRate, 17
      // ModDepth.
      //   row 1: Mix In Out Time1 Time2 Time3 Feedback HP Dark     (cols 0-8)
      //   row 2: Bits Width Drive Level1 Level2 Level3 ModRate ModDepth Noise
      const int rrow[18] = {0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 1, 1};
      const int rcol[18] = {0, 1, 2, 3, 6, 2, 7, 8, 0, 1, 8, 4, 5, 4, 5, 3, 6, 7};
      for (int i = 0; i < n; ++i) {
        const int ry = (rrow[i] == 0) ? row1Y : row2Y;
        st.knobs()[i]->setBounds(sx0 + rcol[i] * cW, ry, cW, kh);
      }
    } else if (rackDelayStrip && n == 15) {
      // Rack Delay (15 knobs): VERTICALLY-PAIRED tap controls. Time 1 / Time 2
      // sit side by side on row 1 (cols 3/4) with Level 1 / Level 2 DIRECTLY
      // beneath them on row 2 (cols 3/4); the Mod Rate / Mod Depth knobs take
      // the remaining free row-2 cells. This is explicit cell assignment (not
      // row-major fill -- there aren't enough row-2 items to land the pair
      // under via fill order).
      //   row 1: Mix In Out Time1 Time2 Feedback Drive HP Dark  (cols 0-8)
      //   row 2: Bits Width ModRate Level1 Level2 ModDepth      (cols 0-5)
      const int rrow[15] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 1, 1, 1};
      const int rcol[15] = {0, 1, 2, 3, 5, 6, 7, 8, 0, 1, 4, 4, 3, 2, 5};
      for (int i = 0; i < n; ++i) {
        const int ry = (rrow[i] == 0) ? row1Y : row2Y;
        st.knobs()[i]->setBounds(sx0 + rcol[i] * cW, ry, cW, kh);
      }
    } else {
      for (int i = 0; i < n; ++i) {
        const int r = i / perRow;
        const int c = i % perRow;
        const int ry = (r == 0) ? row1Y : (r == 1 ? row2Y : row3Y);
        st.knobs()[i]->setBounds(sx0 + c * cW, ry, cW, kh);
      }
    }
  } else {
    for (int i = 0; i < n; ++i)
      st.knobs()[i]->setBounds(x0 + i * cw, knobTop, cw, kh);
  }

  // NAM Amp face: Load-NAM + EQ-Pos buttons to the right of the gain trio,
  // and a compact 5-band graphic-EQ slider row below (user m00198). The
  // cabinet repurposes loadNam_/eqPos_ as "Load IR 2" + "Phase Align" and
  // lays them out in the if(cab) branch above, so skip this NAM reposition.
  if (st.loadNam().isVisible() && !cab) {
    // Header row: [Tonestack: <sel>] [Load NAM...] [EQ Pos: Pre] -- the mode
    // button is the tone-stack selector; Load NAM + EQ Pos sit right of it
    // (user m01371). The tone-stack pots are knobs in the gain row (m01406).
    st.modeB().setBounds(14, 23, 175, 24);
    const int hbX = 14 + 175 + 8;
    st.loadNam().setBounds(hbX, 23, 92, 24);
    st.eqPos().setBounds(hbX + 92 + 8, 23, 96, 24);
    // Fitted/Static voicing toggle: right of EQ Pos on the header row (it is
    // the tone-stack selector's mode axis); wraps under the mode bar on
    // narrow strips (the uniMod overflow convention -- the wrap slot at
    // y=47 starts where the 24-px mode bar ends and the knob rows begin at
    // knobTop >= 64). Hidden for Generic in refreshModeLine; bounds on a
    // hidden component are harmless.
    const int tw = st.tsModeToggle().preferredWidth();
    const int txv = hbX + 92 + 8 + 96 + 8;
    if (txv + tw <= st.getWidth() - 44)
      st.tsModeToggle().setBounds(txv, 23, tw, 22);
    else
      st.tsModeToggle().setBounds(14, 47, tw, 16);

    // NAM Amp face (user m00971 / m01989): 2 rows of 5 knobs on the LEFT +
    // 5 tall graphic-EQ sliders on the RIGHT.
    //   Top row:    Gain Mix Out LC  HC       (knobs 0,1,2,3,4)
    //   Bottom row: Depth Bass Mid Treb Pres  (knobs 5,6,7,8,9)
    const int nKnobs = (int)st.knobs().size();
    const int nSl = (int)st.eqSliders().size();
    if (nKnobs >= 10 && nSl > 0) {
      // Keep the knobs at their pre-LC/HC size (the 8-knob cell width) so
      // adding the 2 cut knobs doesn't shrink the existing 8 — the row just
      // extends into the white space that used to sit before the graphic EQ
      // (user m02351). The "Graphic EQ" label + toggle live in the header row
      // above the sliders, so the old 96px pre-slider gap is dropped and the
      // sliders keep their original width.
      const int cwNam = juce::jmin(140, (st.getWidth() - 24) / 8);
      const int row1Y = knobTop;
      const int rowGap = 18;
      const int row2Y = row1Y + kh + rowGap;
      const int knobX0 = 14;
      const int leftW = 5 * cwNam;
      const int topOrder[5] = {0, 1, 2, 3, 4};  // Gain Mix Out LC HC
      const int botOrder[5] = {5, 6, 7, 8, 9};  // Depth Bass Mid Treb Pres
      for (int c = 0; c < 5; ++c) {
        st.knobs()[topOrder[c]]->setBounds(knobX0 + c * cwNam, row1Y, cwNam, kh);
        st.knobs()[botOrder[c]]->setBounds(knobX0 + c * cwNam, row2Y, cwNam, kh);
      }
      // 5 tall sliders on the right, as tall as the 2 knob rows. The old 96px
      // pre-slider gap is dropped (the header row above carries the label +
      // toggle) so the sliders keep their pre-LC/HC width (user m02351).
      const int slX0 = knobX0 + leftW + 8;
      const int slRight = st.getWidth() - 14;
      const int slW = juce::jmax(20, (slRight - slX0) / nSl);
      // "Graphic EQ" + On/Off toggle sit in a header row ABOVE the sliders,
      // centred over the 5-slider column (the label is painted in paint() at
      // the same groupX). The sliders start lower — their max height is
      // reduced to make room for the header row.
      const int eqLabelY = row1Y + 2;  // on the knob-name line
      const int colCX = slX0 + (nSl * slW) / 2;
      const int kLabelW = 80, kGap = 6, kBtnW = 17;
      const int groupX = colCX - (kLabelW + kGap + kBtnW) / 2;
      st.eqToggle().setBounds(groupX + kLabelW + kGap, eqLabelY, kBtnW, 17);
      const int slTop = eqLabelY + 24;  // 24px below for the header row
      const int slH = (row2Y + kh + 17) - slTop;
      for (int i = 0; i < nSl; ++i)
        st.eqSliders()[i]->setBounds(slX0 + i * slW, slTop, slW, slH);
    }
  }
  // NAM Amp: re-apply the tone-stack grey-out as the LAST step so nothing
  // after this can re-enable the knobs (fixes the un-grey on re-select).
  if (st.loadNam().isVisible() && !cab) {
    const auto* b = services_.chain.state().findBlock(
        model_.selectedId);
    if (b && b->isNamAmp && b->ampToneStackStyle >= 0 &&
        b->ampToneStackStyle < AmpHeadToneStack::numToneStacks()) {
      const int bands = AmpHeadToneStack::activeBands(b->ampToneStackStyle);
      for (int band = 0; band < 3; ++band) {
        const size_t ki = (size_t)(6 + band);
        const bool active = ((bands >> band) & 1) != 0;
        if (ki < st.knobs().size()) {
          st.knobs()[ki]->setEnabled(active);
          st.knobs()[ki]->setAlpha(active ? 1.0f : theme::kDisabledOpacity);
          if (!active)
            st.knobs()[ki]->setValue(0.5f);
        }
      }
    }
  }
}

  // ------------------------------------------------------- conv curve bands (m04334 item 2)

void NodeView::openConvCurveBand(Knob* anchor) {
  auto* st = strip_;
  if (st == nullptr || !st->isVisible() || anchor == nullptr) return;
  const auto* b = model_.selectedId.empty()
                      ? nullptr
                      : services_.chain.state().findBlock(model_.selectedId);
  if (b == nullptr || b->effectKind != "convolution") return;
  if (findParentComponentOfClass<OverlayHost>() == nullptr) return;
  ConvCurveBand* band = nullptr;
  auto& knobs = st->knobs();
  for (int i = 0; i < (int)knobs.size(); ++i) {
    if (knobs[i] != anchor) continue;
    band = (i == 10) ? curveInBand_.get() : (i == 11 ? curveOutBand_.get()
                                                     : nullptr);
    break;
  }
  if (band == nullptr) return;
  // One band at a time: dismiss the other (its onDismiss disarms its anchor),
  // then resync this one's knob from the live block and arm the anchor.
  closeConvCurveBands();
  const double stored = (band == curveInBand_.get()) ? b->convInCurve
                                                     : b->convOutCurve;
  band->knob().setValue((float)knobFromStored(scales::convFade(), stored));
  for (auto* k : knobs)
    k->setArmed(k == anchor);
  band->open(*anchor, Popover::Align::left, 6, 0, Popover::Placement::above);
}

void NodeView::closeConvCurveBands() {
  if (curveInBand_ != nullptr && curveInBand_->isOpen())
    curveInBand_->dismiss();
  if (curveOutBand_ != nullptr && curveOutBand_->isOpen())
    curveOutBand_->dismiss();
}

void NodeView::secondaryPressImpl(const juce::MouseEvent& e) {
  if (!isSecondaryPress(e)) return;
  auto* st = strip_;
  if (st == nullptr || !st->isVisible()) return;
  const auto* b = model_.selectedId.empty()
                      ? nullptr
                      : services_.chain.state().findBlock(model_.selectedId);
  if (b == nullptr || b->effectKind != "convolution") return;
  auto& knobs = st->knobs();
  for (int i = 0; i < (int)knobs.size(); ++i)
    if (knobs[i] == e.eventComponent && (i == 10 || i == 11)) {
      openConvCurveBand(knobs[i]);
      return;
    }
}

void NodeView::secondaryPress(const juce::MouseEvent& e) {
  secondaryPressImpl(e);  // Knob::mouseDown forwards secondary presses up here
}

void NodeView::mouseDown(const juce::MouseEvent& e) {
  // The strip's own empty space reaching us directly (the knobs route
  // through secondaryPress); everything else keeps the default behaviour.
  secondaryPressImpl(e);
}

// ------------------------------------------------------- strip cyclers (m01857)



// The strip's mode/type menu shares the cell-menu lifecycle: one live
// ContextMenu at a time, released before the next opens.
void NodeView::showStripMenu(std::vector<ContextMenu::Item> items,
                             const juce::Point<int>& anchor,
                             int columns, int colWidth) {
  if (auto* old = stripMenu_.release()) {
    old->close();
    juce::MessageManager::callAsync([old] { delete old; });
  }
  stripMenu_ = std::make_unique<ContextMenu>(std::move(items), columns, colWidth);
  // openAtPoint takes the CONTEXT component's LOCAL coordinates (same
  // convention as NodeCell::openMenu). The menu top-left opens at the
  // triggering button's top-left (m00157 item 9: the old centre-of-strip
  // point offset the panel away from the button).
  stripMenu_->openAtPoint(*strip_, anchor);
}

void NodeView::showStripMenu(std::vector<ContextMenu::Column> columns,
                             const juce::Point<int>& anchor, int colWidth,
                             MenuRow::Metrics metrics) {
  if (auto* old = stripMenu_.release()) {
    old->close();
    juce::MessageManager::callAsync([old] { delete old; });
  }
  stripMenu_ = std::make_unique<ContextMenu>(std::move(columns), colWidth, metrics);
  stripMenu_->openAtPoint(*strip_, anchor);
}

// Menu opener for the strip's mode line (m02657: menus, not click/hold
// cyclers). A row per mode of the block's engine; the current one is marked.
namespace {
// The simple-list mode kinds: one entry per kind drives the mode menu. Adding
// a kind = add its entry here (numModes + the <kind>Mode param name + the
// per-class name function). Special cases (NAM tone-stack type menu,
// conv/cabinet IR pickers) and no-mode kinds (chorus/tremolo) are NOT here.
struct ModeTableEntry {
  int numModes;
  const char* paramName;
  std::function<juce::String(int)> name;
};
static std::optional<ModeTableEntry> modeTable(const std::string& kind) {
  if (kind == "delay")
    return ModeTableEntry{Delay::kNumModes, "delayMode",
                          [](int m) { return Delay::modeName(m); }};
  if (kind == "compressor")
    return ModeTableEntry{Compressor::kNumModes, "compMode",
                          [](int m) { return Compressor::modeName(m); }};
  if (kind == "studioDelay")
    return ModeTableEntry{StudioDelay::kNumModes, "studioDelayMode",
                          [](int m) { return StudioDelay::modeName(m); }};
  if (kind == "overdrive")
    return ModeTableEntry{Overdrive::kNumModes, "overdriveMode",
                          [](int m) { return Overdrive::modeName(m); }};
  if (kind == "reverb")
    return ModeTableEntry{Reverb::kNumModes, "reverbMode",
                          [](int m) {
                            return juce::String(std::string(Reverb::modeName(m)));
                          }};
  if (kind == "retroreverb")
    return ModeTableEntry{RetroReverb::kNumModes, "retroReverbMode",
                          [](int m) { return RetroReverb::modeName(m); }};
  if (kind == "rackreverb")
    return ModeTableEntry{RackReverb::kNumModes, "rackReverbMode",
                          [](int m) { return RackReverb::modeName(m); }};
  if (kind == "springReverb")
    return ModeTableEntry{SpringReverb::kNumModes, "springReverbMode",
                          [](int m) { return SpringReverb::modeName(m); }};
  if (kind == "oceanReverb")
    return ModeTableEntry{OceanReverb::kNumModes, "oceanReverbMode",
                          [](int m) { return OceanReverb::modeName(m); }};
  if (kind == "studioCompressor")
    return ModeTableEntry{StudioCompressor::kNumModes, "studioCompressorMode",
                          [](int m) { return StudioCompressor::modeName(m); }};
  if (kind == "studioChorus")
    return ModeTableEntry{StudioChorus::kNumModes, "studioChorusMode",
                          [](int m) { return StudioChorus::modeName(m); }};
  if (kind == "studioreverb")
    return ModeTableEntry{StudioReverb::kNumModes, "studioReverbMode",
                          [](int m) { return StudioReverb::modeName(m); }};
  if (kind == "rackDelay")
    return ModeTableEntry{RackDelay::kNumModes, "rackDelayMode",
                          [](int m) { return RackDelay::modeName(m); }};
  if (kind == "tapeEcho")
    return ModeTableEntry{TapeEcho::kNumModes, "tapeEchoMode",
                          [](int m) { return TapeEcho::modeName(m); }};
  if (kind == "bbdDelay")
    return ModeTableEntry{BbdDelay::kNumModes, "bbdDelayMode",
                          [](int m) { return juce::String(BbdDelay::modeName(m)); }};
  if (kind == "juneChorus")
    return ModeTableEntry{JuneChorus::kNumModes, "juneChorusMode",
                          [](int m) { return juce::String(JuneChorus::modeName(m)); }};
  if (kind == "bbdChorus")
    return ModeTableEntry{BbdChorus::kNumModes, "bbdChorusMode",
                          [](int m) { return juce::String(BbdChorus::modeName(m)); }};
  if (kind == "c1Chorus")
    return ModeTableEntry{C1Chorus::kNumModes, "c1ChorusMode",
                          [](int m) { return juce::String(C1Chorus::modeName(m)); }};
  if (kind == "uniMod")
    return ModeTableEntry{UniMod::kNumModes, "uniModMode",
                          [](int m) { return juce::String(UniMod::modeName(m)); }};
  if (kind == "vibrato")
    return ModeTableEntry{Vibrato::kNumModes, "vibratoMode",
                          [](int m) { return juce::String(Vibrato::modeName(m)); }};
  if (kind == "phaser")
    return ModeTableEntry{Phaser::kNumModes, "phaserMode",
                          [](int m) { return juce::String(Phaser::modeName(m)); }};
  // Auto Wah: the 4 modes are a flat character wave (no family grouping) --
  // they join the generic single-column menu path; Direction rides the strip's
  // header toggle (refreshModeLine), NOT this table.
  if (kind == "autowah")
    return ModeTableEntry{AutoWah::kNumModes, "autowahMode",
                          [](int m) { return juce::String(AutoWah::modeName(m)); }};
  // Amp Tremolo: Style is a mode (the face knob is gone); the names come from
  // KnobScale::ampTremoloStyle, and the selection rides the existing
  // ampTremoloStyle param through setBlockParam -- no re-seed needed (the
  // engine crossfades style switches), so it joins the generic single-column
  // menu path in openModeMenu.
  if (kind == "ampTremolo")
    return ModeTableEntry{AmpTremolo::kNumStyles, "ampTremoloStyle",
                          [](int m) {
                            return scales::ampTremoloStyle().format(
                                m / (double)(AmpTremolo::kNumStyles - 1));
                          }};
  // FET Compressor: the eight circuit variations (the engine's
  // circuitModeName order is authoritative: Classic .. Smooth, append-only).
  // The preset axis is INDEPENDENT and rides the shared preset bar
  // (presetFactoryTable's fetCompressor rows) -- this table is the circuit
  // axis only.
  if (kind == "fetCompressor")
    return ModeTableEntry{FetCompressor::kNumCircuitModes, "fetMode",
                          [](int m) {
                            return juce::String(FetCompressor::circuitModeName(m));
                          }};
  // Stress-8: the COLOR axis (the six saturation characters) is the kind's
  // simple-list mode axis -- a menu param outside paramsFor (the gallery tile
  // carries the same axis as its header combo; the DYNAMICS axis rides the
  // same menu as a second column -- see openModeMenu's stress8 branch).
  // The names come from the engine's law table (stress8::s8AudioModeName);
  // the selection rides the stress8AudioMode param through setBlockParam --
  // no re-seed needed (the engine's setParams is stateless per call).
  if (kind == "stress8")
    return ModeTableEntry{Stress8DSP::kNumAudioModes, "stress8AudioMode",
                          [](int m) {
                            return juce::String(stress8::s8AudioModeName(m));
                          }};
  // Amp Spring: the TANK axis (the six spring-tank characters) is the kind's
  // simple-list mode axis -- a menu param outside paramsFor (the gallery tile
  // carries the same axis as its header combo; the MIX axis rides the same
  // menu as a second column -- see openModeMenu's ampspring branch). The
  // names come from the engine's law table (ampspring::asModelName); the
  // selection rides the ampSpringModel param through setBlockParam -- no
  // re-seed needed (the engine's setParams is stateless per call).
  if (kind == "ampspring")
    return ModeTableEntry{AmpSpringDSP::kNumModels, "ampSpringModel",
                          [](int m) {
                            return juce::String(ampspring::asModelName(m));
                          }};
  // EP Tape: the MODE axis (the 3 tape topologies + the 7 appended character
  // voicings) is the kind's simple-list
  // mode axis -- a menu param outside paramsFor (the gallery tile carries the
  // same axis as its header combo; the PREAMP axis rides the same menu as a
  // second column -- see openModeMenu's eptape branch). The names come from
  // the engine's law table (eptape::epModeName); the selection rides the
  // epTapeMode param through setBlockParam -- no re-seed needed (the engine's
  // setParams is stateless per call).
  if (kind == "eptape")
    return ModeTableEntry{EpTapeDSP::kNumModes, "epTapeMode",
                          [](int m) {
                            return scales::epTapeModeDisplayName(m);
                          }};
  return std::nullopt;
}
}  // namespace

void NodeView::openModeMenu() {
  const auto* b = model_.selectedId.empty()
                      ? nullptr
                      : services_.chain.state().findBlock(model_.selectedId);
  if (b == nullptr) return;
  if (b->isNamAmp) { openTypeMenu(); return; }  // mode button IS the tone-stack selector
  if (!b->isEffect) return;
  const juce::String k = b->effectKind;
  auto entry = modeTable(k.toStdString());
  if (!entry) return;  // no simple-list mode axis
  const std::string id = model_.selectedId;
  const std::string param = entry->paramName;
  // One mode row (shared by the single-column and the family layouts): bare
  // label + a per-mode hover description + the mode set (the Rack Reverb mode
  // is a preset loader -- push its re-seed values so the knob positions
  // reflect the loaded preset; the wrapper's modeChanged covers the DSP).
  auto makeItem = [this, id, param, k, entry](int m) -> ContextMenu::Item {
    ContextMenu::Item it;
    it.label = entry->name(m);
    it.help = help::Key::nodeMode;
    it.helpText = modeBlurb(k, m);
    it.onSelect = [this, id, param, m, k] {
      services_.chain.setBlockParam(id, param, (double)m);
      if (k == "rackreverb") {
        const auto p9 = RackReverb::presetForMode(m);
        services_.chain.setBlockParam(id, "rackReverbDecay", p9.decay);
        services_.chain.setBlockParam(id, "rackReverbDamp", p9.damp);
        services_.chain.setBlockParam(id, "rackReverbPre", p9.pre);
        services_.chain.setBlockParam(id, "rackReverbDiffuse", p9.diffuse);
        services_.chain.setBlockParam(id, "rackReverbEarly", p9.early);
        services_.chain.setBlockParam(id, "rackReverbLate", p9.late);
        services_.chain.setBlockParam(id, "rackReverbSize", p9.size);
        services_.chain.setBlockParam(id, "rackReverbDark", p9.dark);
        services_.chain.setBlockParam(id, "rackReverbHp", p9.hp);
      }
      if (k == "studioChorus") {
        // The 10 modes are a preset LOADER: picking one writes the 11 continuous
        // params so the knob positions reflect the loaded preset (the wrapper's
        // modeChanged covers the DSP).
        const auto p9 = StudioChorus::presetForMode(m);
        services_.chain.setBlockParam(id, "studioChorusRate", p9.studioChorusRate);
        services_.chain.setBlockParam(id, "studioChorusDepth", p9.studioChorusDepth);
        services_.chain.setBlockParam(id, "studioChorusOffset", p9.studioChorusOffset);
        services_.chain.setBlockParam(id, "studioChorusWidth", p9.studioChorusWidth);
        services_.chain.setBlockParam(id, "studioChorusColor", p9.studioChorusColor);
        services_.chain.setBlockParam(id, "studioChorusTone", p9.studioChorusTone);
        services_.chain.setBlockParam(id, "studioChorusInput", p9.studioChorusInput);
        services_.chain.setBlockParam(id, "studioChorusOutput", p9.studioChorusOutput);
        services_.chain.setBlockParam(id, "studioChorusDelay", p9.studioChorusDelay);
        services_.chain.setBlockParam(id, "studioChorusHpf", p9.studioChorusHpf);
        services_.chain.setBlockParam(id, "studioChorusPan", p9.studioChorusPan);
      }
      if (k == "studioCompressor") {
        // Mode picks are preset LOADERS (the sibling pattern): push the
        // mode's factory voicing so the mode-aware Thr/Ratio/Atk/Rel faces
        // reflect the loaded preset (ProcessorChain's mode handler re-seeds
        // the engine defaults; the wrapper covers the DSP).
        const auto p = StudioCompressor::presetForMode(m);
        services_.chain.setBlockParam(id, "studioCompressorThreshold", p.threshold);
        services_.chain.setBlockParam(id, "studioCompressorRatio", p.ratio);
        services_.chain.setBlockParam(id, "studioCompressorAttack", p.attack);
        services_.chain.setBlockParam(id, "studioCompressorRelease", p.release);
        services_.chain.setBlockParam(id, "studioCompressorMakeup", p.makeup);
        services_.chain.setBlockParam(id, "studioCompressorKnee", p.knee);
        services_.chain.setBlockParam(id, "studioCompressorDrive", p.drive);
      }
    };
    return it;
  };
  const auto anchor = strip_->modeB().getLocalBounds().getTopLeft();
  if (k == "stress8") {
    // Stress-8: the TWO header mode axes as a Rack-Delay-style two-column
    // family menu -- COLOR (the 6 saturation characters, stress8AudioMode)
    // and DYNAMICS (the 5 gain-computer laws, stress8DynamicsMode). Neither
    // axis is a preset loader: the plain setBlockParam is the whole action.
    // Two columns -> default row metrics (148px).
    auto axisItem = [this, id](const std::string& axisParam, int m,
                               const char* name) -> ContextMenu::Item {
      ContextMenu::Item it;
      it.label = name;
      it.help = help::Key::nodeMode;
      // Per-row hover text (the Rack Delay makeItem rule): the help line
      // says what THIS mode does, not the generic axis text.
      it.helpText = stress8AxisBlurb(axisParam, m);
      it.onSelect = [this, id, axisParam, m] {
        services_.chain.setBlockParam(id, axisParam, (double)m);
      };
      return it;
    };
    std::vector<ContextMenu::Column> cols;
    ContextMenu::Column colorCol;
    colorCol.header = "Color";
    for (int m = 0; m < Stress8DSP::kNumAudioModes; ++m)
      colorCol.items.push_back(
          axisItem("stress8AudioMode", m, stress8::s8AudioModeName(m)));
    cols.push_back(std::move(colorCol));
    ContextMenu::Column dynCol;
    dynCol.header = "Dynamics";
    for (int d = 0; d < Stress8DSP::kNumDynamicsModes; ++d)
      dynCol.items.push_back(
          axisItem("stress8DynamicsMode", d, stress8::s8DynamicsModeName(d)));
    cols.push_back(std::move(dynCol));
    showStripMenu(std::move(cols), anchor);
    return;
  }
  if (k == "ampspring") {
    // Amp Spring: the THREE header mode axes as a stress8-style three-column
    // family menu -- TANK (the 8 spring-tank characters, ampSpringModel),
    // MIX (the 3 wet-path topologies, ampSpringMixMode) and PREAMP (the 5
    // voices, ampSpringPreampType, listed in display order
    // Clean/Tube/FET/Germ/HiFi over the stored ints). No axis is a preset
    // loader: the plain setBlockParam is the whole action. Three columns ->
    // default row metrics (148px).
    auto axisItem = [this, id](const std::string& axisParam, int m,
                               const char* name) -> ContextMenu::Item {
      ContextMenu::Item it;
      it.label = name;
      it.help = help::Key::nodeMode;
      // Per-row hover text (the Rack Delay makeItem rule): the help line
      // says what THIS choice does, not the generic axis text.
      it.helpText = ampspringAxisBlurb(axisParam, m);
      it.onSelect = [this, id, axisParam, m] {
        services_.chain.setBlockParam(id, axisParam, (double)m);
      };
      return it;
    };
    std::vector<ContextMenu::Column> cols;
    ContextMenu::Column tankCol;
    tankCol.header = "Tank";
    for (int m = 0; m < AmpSpringDSP::kNumModels; ++m)
      tankCol.items.push_back(
          axisItem("ampSpringModel", m, ampspring::asModelName(m)));
    cols.push_back(std::move(tankCol));
    ContextMenu::Column mixCol;
    mixCol.header = "Mix";
    for (int d = 0; d < AmpSpringDSP::kNumMixModes; ++d)
      mixCol.items.push_back(
          axisItem("ampSpringMixMode", d, ampspring::asMixModeName(d)));
    cols.push_back(std::move(mixCol));
    ContextMenu::Column preampCol;
    preampCol.header = "Preamp";
    for (int cell = 0; cell < AmpSpringDSP::kNumPreampTypes; ++cell) {
      // Display order (Clean/Tube/FET/Germ/HiFi) over the stored ints --
      // the display order never moves a stored int (the save contract).
      const int stored = ampspring::asPreampTypeStoredFromCell(cell);
      preampCol.items.push_back(
          axisItem("ampSpringPreampType", stored,
                   ampspring::asPreampTypeName(stored)));
    }
    cols.push_back(std::move(preampCol));
    showStripMenu(std::move(cols), anchor);
    return;
  }
  if (k == "eptape") {
    // EP Tape: the TWO header mode axes as a stress8-style two-column family
    // menu -- MODE (the 9 visible entries, epTapeMode: Echo + Preamp + the 7
    // character voicings Studio / Vintage / Worn / Slap / Dub / Cosmic /
    // Punch; the
    // engine's SoundOnSound slot stays hidden from the UI -- a legacy project
    // saved in it still loads and the mode line shows its stored name) and
    // PREAMP (the 9 record-stage characters, epTapePreampType). Neither axis
    // is a preset loader: the plain setBlockParam is the whole action. Two
    // columns -> default row metrics (148px).
    auto axisItem = [this, id](const std::string& axisParam, int m,
                               juce::String name) -> ContextMenu::Item {
      ContextMenu::Item it;
      it.label = name;
      it.help = help::Key::nodeMode;
      // Per-row hover text (the Rack Delay makeItem rule): the help line
      // says what THIS choice does, not the generic axis text.
      it.helpText = eptapeAxisBlurb(axisParam, m);
      it.onSelect = [this, id, axisParam, m] {
        services_.chain.setBlockParam(id, axisParam, (double)m);
      };
      return it;
    };
    std::vector<ContextMenu::Column> cols;
    ContextMenu::Column modeCol;
    modeCol.header = "Mode";
    for (int m = 0; m < EpTapeDSP::kNumModes; ++m) {
      if (m == 2) continue;  // SoundOnSound: hidden from the UI selector (the engine slot stays)
      modeCol.items.push_back(
          axisItem("epTapeMode", m, scales::epTapeModeDisplayName(m)));
    }
    cols.push_back(std::move(modeCol));
    ContextMenu::Column preCol;
    preCol.header = "Preamp";
    for (int d = 0; d < EpTapeDSP::kNumPreampTypes; ++d)
      preCol.items.push_back(
          axisItem("epTapePreampType", d, eptape::epPreampTypeName(d)));
    cols.push_back(std::move(preCol));
    showStripMenu(std::move(cols), anchor);
    return;
  }
  if (k == "rackreverb") {
    // The 21 modes as an 8-column family menu (uneven heights OK). Plate is
    // split into the COMB plates (Plate 1 / Warm Plate 8) and the TANK/modal
    // plates (Modal Plate 7 / Lush Plate 11 / Rich Plate 16 / 140 Plate 20 --
    // Rich Plate + 140 Plate are tank-side, see the mode table). 8 columns at
    // 113px (was 7 at 130px) keep the total width at 932px, <= the old
    // 7-column 934px (the hard constraint); kContextTight (font 12, padX 10)
    // keeps the longest label fitting.
    struct Family { const char* name; int modes[5]; int n; };
    static const Family families[8] = {
        {"Room",        {0, 15},              2},
        {"Plate",       {1, 8},               2},
        {"Modal Plate", {7, 11, 16, 20},      4},
        {"Chamber",     {2, 9},               2},
        {"Hall",        {5, 10, 17, 18, 19}, 5},
        {"Cathedral",   {3, 12},              2},
        {"Ambience",    {4, 13},              2},
        {"Spring",      {6, 14},              2},
    };
    std::vector<ContextMenu::Column> cols;
    for (const auto& fam : families) {
      ContextMenu::Column col;
      col.header = fam.name;
      for (int i = 0; i < fam.n; ++i)
        col.items.push_back(makeItem(fam.modes[i]));
      cols.push_back(std::move(col));
    }
    showStripMenu(std::move(cols), anchor, 113, MenuRow::kContextTight);
    return;
  }
  if (k == "studioChorus") {
    // The 10 modes as a 3-column family menu (same Rack Reverb family
    // layout): Digital (Standard/Subtle/Deep/Wide/Ensemble), Analog
    // (Vintage/Rotary), Studio FX (Shimmer/Throaty/Flutter -- Flutter sits at
    // the BOTTOM of the column per the user's move request; the mode int is
    // carried explicitly by makeItem, so the reorder is display-only).
    // Default row
    // metrics at the 148px column width -- only three columns, so the
    // rackreverb kContextTight squeeze (which exists to fit eight) isn't
    // needed here.
    struct Family { const char* name; int modes[5]; int n; };
    static const Family families[3] = {
        {"Digital",   {0, 1, 2, 4, 5}, 5},
        {"Analog",    {3, 7},          2},
        {"Studio FX", {8, 9, 6},       3},
    };
    std::vector<ContextMenu::Column> cols;
    for (const auto& fam : families) {
      ContextMenu::Column col;
      col.header = fam.name;
      for (int i = 0; i < fam.n; ++i)
        col.items.push_back(makeItem(fam.modes[i]));
      cols.push_back(std::move(col));
    }
    showStripMenu(std::move(cols), anchor);
    return;
  }
  if (k == "studioDelay") {
    // The 20 modes as a 4-column family menu (same Studio Chorus family
    // layout): Digital (Digital/FET/Bloom/Opto/Crystal), Motion
    // (Pitch/Drifter/Lush/Phase/Tremolo), Analog (BBD/Tape/
    // Shiny Tape/Analog/Opto Tape), Texture (Grain Waver/BBD Squash/LoFi/
    // Worn Tape/Trance Gate -- the character modes, Wave 4 renamed from
    // "Duck"). The Studio Delay mode
    // is NOT a preset loader (the handler only sets the mode), so makeItem
    // needs no extra push branch -- the plain setBlockParam is the whole
    // action. makeItem carries the explicit mode int, so the family names and
    // grouping are display-only (the mode ints never move: save compat).
    struct Family { const char* name; int modes[5]; int n; };
    static const Family families[4] = {
        {"Digital",   {0, 4, 7, 11, 15},     5},
        {"Motion",    {1, 8, 13, 14, 17},    5},
        {"Analog",    {2, 5, 12, 16, 18},    5},
        {"Texture",   {3, 6, 9, 10, 19},     5},
    };
    std::vector<ContextMenu::Column> cols;
    for (const auto& fam : families) {
      ContextMenu::Column col;
      col.header = fam.name;
      for (int i = 0; i < fam.n; ++i)
        col.items.push_back(makeItem(fam.modes[i]));
      cols.push_back(std::move(col));
    }
    showStripMenu(std::move(cols), anchor);
    return;
  }
  if (k == "rackDelay") {
    // The 9 modes as a 3-column family menu (same Studio Chorus/Studio Delay
    // family layout): Normal (Standard/Smooth), Modulated
    // (Drift/Tape/BBD/Doubler), Comp (FET/Opto/Grit). The category grouping
    // is display-only: makeItem carries the true mode int, so the enum order
    // and save contract never move. Three columns -> default row metrics
    // (148px); the rackreverb kContextTight squeeze (which exists to fit
    // eight) isn't needed here.
    struct Family { const char* name; int modes[5]; int n; };
    static const Family families[3] = {
        {"Normal",    {0, 1},          2},
        {"Modulated", {2, 3, 4, 5},    4},
        {"Comp",      {6, 7, 8},       3},
    };
    std::vector<ContextMenu::Column> cols;
    for (const auto& fam : families) {
      ContextMenu::Column col;
      col.header = fam.name;
      for (int i = 0; i < fam.n; ++i)
        col.items.push_back(makeItem(fam.modes[i]));
      cols.push_back(std::move(col));
    }
    showStripMenu(std::move(cols), anchor);
    return;
  }
  if (k == "tapeEcho") {
    // The 9 modes as a 3-column family menu (the RackDelay family layout):
    // the Standard column (Standard/Clean/Warm -- the tuning round 1 pairing),
    // Transport (Warped/Doubler/Dirty), Character (Chrome/Spliced/Pump). The
    // category grouping is DISPLAY-ONLY: makeItem carries the true mode int,
    // so the enum order and the save contract never move. The TapeEcho mode is
    // NOT a preset loader on the menu row (the wrapper's tapeEchoMode setter
    // mirrors the entry seed itself), so the plain setBlockParam is the whole
    // action. Three columns -> default row metrics (148px).
    struct Family { const char* name; int modes[5]; int n; };
    static const Family families[3] = {
        {"Standard",  {0, 7, 8},   3},
        {"Transport", {1, 2, 3},    3},
        {"Character", {4, 5, 6},    3},
    };
    std::vector<ContextMenu::Column> cols;
    for (const auto& fam : families) {
      ContextMenu::Column col;
      col.header = fam.name;
      for (int i = 0; i < fam.n; ++i)
        col.items.push_back(makeItem(fam.modes[i]));
      cols.push_back(std::move(col));
    }
    showStripMenu(std::move(cols), anchor);
    return;
  }
  if (k == "bbdDelay") {
    // The 9 modes as a 4-column family menu (the RackDelay/TapeEcho family
    // layout): Standard (Standard alone -- the bit-identical reference law),
    // Character (Chip/Splice/LoFi/Warm), Motion (Warped/Doubler), Drive
    // (Pump/Grit). The category grouping is DISPLAY-ONLY: makeItem carries
    // the true mode int, so the enum order and the save contract never move.
    // The BbdDelay mode is NOT a preset loader on the menu row (the wrapper's
    // bbdDelayMode setter mirrors the entry seed itself), so the plain
    // setBlockParam is the whole action.
    struct Family { const char* name; int modes[5]; int n; };
    static const Family families[4] = {
        {"Standard",  {0},       1},
        {"Character", {1, 6, 7, 8}, 4},
        {"Motion",    {2, 4},    2},
        {"Drive",     {3, 5},    2},
    };
    std::vector<ContextMenu::Column> cols;
    for (const auto& fam : families) {
      ContextMenu::Column col;
      col.header = fam.name;
      for (int i = 0; i < fam.n; ++i)
        col.items.push_back(makeItem(fam.modes[i]));
      cols.push_back(std::move(col));
    }
    showStripMenu(std::move(cols), anchor);
    return;
  }
  if (k == "phaser") {
    // The 4 phaser modes as a 2-column family menu (the juneChorus family
    // layout): Sweeps (Classic/Modern -- the smooth four-section sweeps),
    // Characters (Deep/Drift -- the dense six-section characters). The
    // category grouping is DISPLAY-ONLY: makeItem carries the true mode int,
    // so the enum order and the save contract never move. The zero-seed wave
    // means the plain setBlockParam is the whole action -- no knob is
    // mirrored on a live mode switch.
    struct Family { const char* name; int modes[5]; int n; };
    static const Family families[2] = {
        {"Sweeps",     {0, 2}, 2},
        {"Characters", {1, 3}, 2},
    };
    std::vector<ContextMenu::Column> cols;
    for (const auto& fam : families) {
      ContextMenu::Column col;
      col.header = fam.name;
      for (int i = 0; i < fam.n; ++i)
        col.items.push_back(makeItem(fam.modes[i]));
      cols.push_back(std::move(col));
    }
    showStripMenu(std::move(cols), anchor);
    return;
  }
  if (k == "juneChorus") {
    // The 9 June modes as a 4-column family menu (the bbdDelay family layout):
    // Standard (Standard alone -- the bit-identical reference law), Ensemble
    // (Ensemble/Wide), Motion (Warped/Doubler/Sub), Character (Throb/Warm/
    // Dark). The category grouping is DISPLAY-ONLY: makeItem carries the true
    // mode int, so the enum order and the save contract never move. The zero-
    // seed wave means the plain setBlockParam is the whole action -- no knob
    // is mirrored on a live mode switch.
    struct Family { const char* name; int modes[5]; int n; };
    static const Family families[4] = {
        {"Standard",  {0},       1},
        {"Ensemble",  {1, 2},    2},
        {"Motion",    {3, 4, 8}, 3},
        {"Character", {5, 6, 7}, 3},
    };
    std::vector<ContextMenu::Column> cols;
    for (const auto& fam : families) {
      ContextMenu::Column col;
      col.header = fam.name;
      for (int i = 0; i < fam.n; ++i)
        col.items.push_back(makeItem(fam.modes[i]));
      cols.push_back(std::move(col));
    }
    showStripMenu(std::move(cols), anchor);
    return;
  }
  if (k == "uniMod") {
    // The 8 UniMod modes as a 3-column family menu (the juneChorus family
    // layout): Classic (Chorus/Vibrato alone -- the bit-identical reference
    // laws), Motion (Swirl/Deep), Character (Ensemble/Throb/Grit/Dark). The
    // category grouping is DISPLAY-ONLY: makeItem carries the true mode int,
    // so the enum order and the save contract never move. The zero-seed wave
    // means the plain setBlockParam is the whole action -- no knob is mirrored
    // on a live mode switch.
    struct Family { const char* name; int modes[5]; int n; };
    static const Family families[3] = {
        {"Classic",   {0, 1},       2},
        {"Motion",    {2, 4},       2},
        {"Character", {3, 5, 6, 7}, 4},
    };
    std::vector<ContextMenu::Column> cols;
    for (const auto& fam : families) {
      ContextMenu::Column col;
      col.header = fam.name;
      for (int i = 0; i < fam.n; ++i)
        col.items.push_back(makeItem(fam.modes[i]));
      cols.push_back(std::move(col));
    }
    showStripMenu(std::move(cols), anchor);
    return;
  }
  if (k == "bbdChorus") {
    // The 9 BbdChorus modes as a 4-column family menu (the juneChorus/bbdDelay
    // family layout): Standard (Standard alone -- the bit-identical reference
    // law), Ensemble (Ensemble/Wide/Doubler), Motion (Warped/Throb), Character
    // (Warm/Damped/Chip). The category grouping is DISPLAY-ONLY: makeItem carries
    // the true mode int, so the enum order and the save contract never move. The
    // zero-seed wave means the plain setBlockParam is the whole action -- no knob
    // is mirrored on a live mode switch.
    struct Family { const char* name; int modes[5]; int n; };
    static const Family families[4] = {
        {"Standard",  {0},       1},
        {"Ensemble",  {1, 2, 4}, 3},
        {"Motion",    {3, 5},    2},
        {"Character", {6, 7, 8}, 3},
    };
    std::vector<ContextMenu::Column> cols;
    for (const auto& fam : families) {
      ContextMenu::Column col;
      col.header = fam.name;
      for (int i = 0; i < fam.n; ++i)
        col.items.push_back(makeItem(fam.modes[i]));
      cols.push_back(std::move(col));
    }
    showStripMenu(std::move(cols), anchor);
    return;
  }
  if (k == "c1Chorus") {
    // The 8 C-1 modes as a 2-column family menu (the juneChorus/uniMod
    // family layout): Chorus (Chorus/Ensemble/Wide/Warped -- the
    // intensity-driven ensemble voices) and Vibrato (Vibrato/Spin/Swell/
    // Random -- the vibRate/vibDepth dials with the dry muted; the split IS
    // the engine's C1Chorus::isVibratoFamily law, pinned by
    // c1_chorus_tests.cpp's ModeMenuFamilyWiring). The category grouping is
    // DISPLAY-ONLY: makeItem carries the true mode int, so the enum order
    // and the save contract never move. The zero-seed wave means the plain
    // setBlockParam is the whole action -- no knob is mirrored on a live
    // mode switch.
    struct Family { const char* name; int modes[5]; int n; };
    static const Family families[2] = {
        {"Chorus",  {0, 2, 3, 4}, 4},
        {"Vibrato", {1, 5, 6, 7}, 4},
    };
    std::vector<ContextMenu::Column> cols;
    for (const auto& fam : families) {
      ContextMenu::Column col;
      col.header = fam.name;
      for (int i = 0; i < fam.n; ++i)
        col.items.push_back(makeItem(fam.modes[i]));
      cols.push_back(std::move(col));
    }
    showStripMenu(std::move(cols), anchor);
    return;
  }
  if (k == "studioreverb") {
    // Studio reverb: the 25 voices as a 5-column x 5-row grid in
    // StudioReverb::kModeDisplayOrder (display-only: Reverse Swell sits
    // directly below Reverse Taps; makeItem carries the true mode int, so
    // the stored value never moves -- save compat). The 140px columns fit
    // the longest label ("Nonlinear Medium", ~106px at the kContext 13px
    // font + 2x12 padX) with margin; 5 columns at 140px + gaps = 716px,
    // well inside the 932px the rackreverb menu already uses.
    std::vector<ContextMenu::Item> items;
    for (int slot = 0; slot < StudioReverb::kNumModes; ++slot)
      items.push_back(makeItem(StudioReverb::modeForDisplaySlot(slot)));
    showStripMenu(std::move(items), anchor, 5, 140);
    return;
  }
  std::vector<ContextMenu::Item> items;
  for (int m = 0; m < entry->numModes; ++m)
    items.push_back(makeItem(m));
  // Retro reverb: the 28 characters (6 base + 22 extended) in a 4-column
  // dropdown (7 rows); the other kinds use the default single column.
  if (k == "retroreverb")
    showStripMenu(std::move(items), anchor, 4, 130);
  else
    showStripMenu(std::move(items), anchor);
}

// The six authentic 224 factory presets, extracted from the original firmware
// (each program's real factory control values). dirt is 0 for all: the 224 has
// no dirt control (that is our analog-model addition).
struct RetroPreset {
  const char* name;
  int mode;
  double decay, pre, diffusion, crossover, treble, mid, bass, modRate, modDepth, dirt,
      width, alt;
};
// The ten built-in presets: a Default (the factory knob positions) plus the
// nine curated starters. Each is mode/program dependent — it sets the program
// and all eleven control values. The nine starters are taken from the
// reference character list and cast onto this block's control set (the reference's
// seconds/Hz/ms units are mapped onto the 0..1 knob ranges).
static const RetroPreset kRetroPresets[] = {
    // alt = 0.00 on every row: the factory rows predate the Alt toggle, and
    // the Default row must equal the fresh-insert NSDMI state (preset law).
    {"Default",                0, 0.50, 0.20, 0.15, 0.50, 0.50, 0.50, 0.50, 0.25, 0.40, 0.00, 0.50, 0.00},
    {"Small Hall A",           5, 0.49, 0.30, 0.71, 0.37, 0.65, 0.42, 0.31, 0.40, 0.53, 0.00, 0.50, 0.00},
    {"Small Hall B",           0, 0.70, 0.16, 0.51, 0.43, 0.51, 0.51, 0.61, 0.67, 0.93, 0.00, 0.50, 0.00},
    {"Large Hall",             2, 0.85, 0.43, 0.64, 0.32, 0.56, 0.78, 0.89, 0.53, 0.50, 0.00, 0.80, 0.00},
    {"Plate A",                4, 0.21, 0.07, 0.95, 0.29, 0.81, 0.20, 0.10, 0.13, 1.00, 0.00, 0.50, 0.00},
    {"Plate B",                1, 0.35, 0.36, 0.79, 0.34, 0.60, 0.27, 0.16, 0.27, 0.40, 0.30, 0.50, 0.00},
    {"Constant Density Plate", 3, 0.28, 0.12, 0.87, 0.25, 0.74, 0.16, 0.12, 0.20, 0.40, 0.00, 0.50, 0.00},
    {"Chamber",                3, 0.56, 0.18, 0.50, 0.37, 0.68, 0.24, 0.25, 0.27, 0.50, 0.00, 0.80, 0.00},
    {"Room",                   3, 0.42, 0.03, 0.71, 0.32, 0.70, 0.04, 0.05, 0.07, 0.80, 0.00, 0.50, 0.00},
    {"Chorus",                 1, 0.30, 0.49, 0.50, 0.25, 0.90, 0.44, 0.00, 0.30, 0.17, 0.00, 1.00, 0.00},
};

namespace {
// Generic per-kind preset capture: the block params a preset records. Adding
// a kind = add its branch here + a factory table entry below. The param names
// mirror the <kind>Mode/<kind><Knob> strings the chain's setBlockParam matches.
static std::vector<t3k::presets::PresetValue> presetCapture(const ChainItem& b) {
  if (b.effectKind.toStdString() == "rackreverb")
    return {
        // Audit B7: rackReverbVint FIRST so the recalled order is safe -- the
        // engine's vint-latch push (ProcessorChain setBlockParam rackReverbVint
        // branch) re-seeds rate48/bits/noise/hp, and every one of those fields
        // is captured explicitly AFTER it, so the recall overwrites the re-seed
        // with the captured values. The restore path is non-latching
        // (RackReverb::setParamsFromState), so the latch does not re-fire.
        {"rackReverbVint", b.rackReverbVint},
        {"rackReverbMode", (double)b.rackReverbMode},
        {"rackReverbDecay", b.rackReverbDecay},
        {"rackReverbDamp", b.rackReverbDamp},
        {"rackReverbPre", b.rackReverbPre},
        {"rackReverbDiffuse", b.rackReverbDiffuse},
        {"rackReverbEarly", b.rackReverbEarly},
        {"rackReverbLate", b.rackReverbLate},
        {"rackReverbSize", b.rackReverbSize},
        {"rackReverbBits", b.rackReverbBits},
        {"rackReverbNoise", b.rackReverbNoise},
        {"rackReverbDark", b.rackReverbDark},
        {"rackReverbHp", b.rackReverbHp},
        {"rackReverbDrive", b.rackReverbDrive},
        {"rackReverbWidth", b.rackReverbWidth},
        {"rackReverbRate48", b.rackReverbRate48},
        {"rackReverbModRate", b.rackReverbModRate},
        {"rackReverbModDepth", b.rackReverbModDepth},
    };
  if (b.effectKind.toStdString() == "studioreverb")
    return {
        {"studioReverbMode", (double)b.studioReverbMode},
        {"studioReverbDecay", b.studioReverbDecay},
        {"studioReverbPre", b.studioReverbPre},
        {"studioReverbSize", b.studioReverbSize},
        {"studioReverbDiffusion", b.studioReverbDiffusion},
        {"studioReverbLoCut", b.studioReverbLoCut},
        {"studioReverbHiCut", b.studioReverbHiCut},
        {"studioReverbTone", b.studioReverbTone},
        {"studioReverbWidth", b.studioReverbWidth},
        {"studioReverbModRate", b.studioReverbModRate},
        {"studioReverbModDepth", b.studioReverbModDepth},
        {"studioReverbDuck", b.studioReverbDuck},
        {"studioReverbSpace", b.studioReverbSpace},
    };
  if (b.effectKind.toStdString() == "studioChorus")
    return {
        {"studioChorusMode", (double)b.studioChorusMode},
        {"studioChorusRate", b.studioChorusRate},
        {"studioChorusDepth", b.studioChorusDepth},
        {"studioChorusOffset", b.studioChorusOffset},
        {"studioChorusWidth", b.studioChorusWidth},
        {"studioChorusColor", b.studioChorusColor},
        {"studioChorusTone", b.studioChorusTone},
        {"studioChorusInput", b.studioChorusInput},
        {"studioChorusOutput", b.studioChorusOutput},
        {"studioChorusDelay", b.studioChorusDelay},
        {"studioChorusHpf", b.studioChorusHpf},
        {"studioChorusPan", b.studioChorusPan},
    };
  if (b.effectKind.toStdString() == "oceanReverb")
    return {
        // The mode key first (the SpringReverb pattern): a saved capture
        // restores the mode through the same recomputation --
        // OceanReverb::setParams is stateless per call, so the restore is
        // non-latching. M0 pins every factory preset at mode 0 (kHall).
        {"oceanReverbMode", (double)b.oceanReverbMode},
        {"oceanSize", b.oceanSize},
        {"oceanFeedback", b.oceanFeedback},
        {"oceanDamping", b.oceanDamping},
        {"oceanLoCut", b.oceanLoCut},
        {"oceanPreDiffuse", b.oceanPreDiffuse},
        {"oceanTankDiffuse", b.oceanTankDiffuse},
        {"oceanModRate", b.oceanModRate},
        {"oceanModDepth", b.oceanModDepth},
        {"oceanSpread", b.oceanSpread},
        {"oceanBloom", b.oceanBloom},
    };
  if (b.effectKind.toStdString() == "springReverb")
    return {
        {"springReverbMode", (double)b.springReverbMode},
        {"springSize", b.springSize},
        {"springResonance", b.springResonance},
        {"springDamping", b.springDamping},
        {"springCoupling", b.springCoupling},
        {"springSpread", b.springSpread},
        {"springPitch", b.springPitch},
        {"springCoils", b.springCoils},
        {"springStages", b.springStages},
        {"springModRate", b.springModRate},
        {"springWidth", b.springWidth},
        {"springModDepth", b.springModDepth},
    };
  if (b.effectKind.toStdString() == "ampTremolo")
    return {
        // Style key FIRST (the mode-key rule): ampTremoloStyle leads the
        // capture even though ProcessorChain's ampTremoloStyle setter has no
        // re-seed latch -- the house order law keeps the recall order safe.
        // Only the effect's own params are captured (the block-level
        // mix/inputGain/outputGain are NEVER captured).
        {"ampTremoloStyle", (double)b.ampTremoloStyle},
        {"ampTremoloRateHz", b.ampTremoloRateHz},
        {"ampTremoloDepth", b.ampTremoloDepth},
        {"ampTremoloGainDb", b.ampTremoloGainDb},
    };
  if (b.effectKind.toStdString() == "juneChorus")
    return {
        // Mode wave (2026-12): juneChorusMode FIRST so the recall order is
        // safe -- the zero-seed law means no mode transition re-seeds any
        // field, but the mode key still leads (the bbdDelay rule) and every
        // field is captured explicitly AFTER it. Key order mirrors
        // ChainBlock.h's juneChorusParams() packer.
        {"juneChorusMode", (double)b.juneChorusMode},
        {"juneChorusC1Enable", b.juneChorusC1Enable},
        {"juneChorusC2Enable", b.juneChorusC2Enable},
        {"juneChorusC1Rate", b.juneChorusC1Rate},
        {"juneChorusC2Rate", b.juneChorusC2Rate},
        {"juneChorusDepth", b.juneChorusDepth},
        {"juneChorusC1Time", b.juneChorusC1Time},
        {"juneChorusC2Time", b.juneChorusC2Time},
        {"juneChorusC1Tone", b.juneChorusC1Tone},
        {"juneChorusC2Tone", b.juneChorusC2Tone},
        {"juneChorusFeedback", b.juneChorusFeedback},
        {"juneChorusWidth", b.juneChorusWidth},
        {"juneChorusC1Level", b.juneChorusC1Level},
        {"juneChorusC2Level", b.juneChorusC2Level},
    };
  if (b.effectKind.toStdString() == "vibrato")
    return {
        // Mode wave (2026-12-15): vibratoMode FIRST so the recall order is
        // safe -- the zero-seed law means no mode transition re-seeds any
        // field, but the mode key still leads (the juneChorus/uniMod rule)
        // and every field is captured explicitly AFTER it. Key order mirrors
        // ChainBlock.h's vibratoParams() packer (7 params; mode is LAST
        // there, leads the capture).
        {"vibratoMode", (double)b.vibratoMode},
        {"vibratoRate", b.vibratoRate},
        {"vibratoDepth", b.vibratoDepth},
        {"vibratoTime", b.vibratoTime},
        {"vibratoSpread", b.vibratoSpread},
        {"vibratoTone", b.vibratoTone},
        {"vibratoFeedback", b.vibratoFeedback},
    };
  if (b.effectKind.toStdString() == "phaser")
    return {
        // Mode wave (2026-12-15): phaserMode FIRST so the recall order is
        // safe -- the zero-seed law means no mode transition re-seeds any
        // field, but the mode key still leads (the juneChorus/uniMod rule)
        // and every field is captured explicitly AFTER it. Key order mirrors
        // ChainBlock.h's phaserParams() packer (mode is LAST there, leads
        // the capture).
        {"phaserMode", (double)b.phaserMode},
        {"phaserRate", b.phaserRate},
        {"phaserDepth", b.phaserDepth},
        {"phaserFeedback", b.phaserFeedback},
        {"phaserTone", b.phaserTone},
    };
  if (b.effectKind.toStdString() == "autowah")
    return {
        // Mode wave: autowahMode FIRST + autowahDirection SECOND so the
        // recall order is safe -- the zero-seed law means no mode/direction
        // transition re-seeds any field, but the discrete axes still lead
        // (the juneChorus/uniMod rule) and every field is captured
        // explicitly AFTER them. Key order mirrors ChainBlock.h's
        // autowahParams() packer (mode + direction are LAST there, lead the
        // capture).
        {"autowahMode", (double)b.autoWahMode},
        {"autowahDirection", (double)b.autoWahDirection},
        {"autowahSensitivity", b.autoWahSensitivity},
        {"autowahAttack", b.autoWahAttack},
        {"autowahRelease", b.autoWahRelease},
        {"autowahMinFreq", b.autoWahMinFreq},
        {"autowahMaxFreq", b.autoWahMaxFreq},
        {"autowahResonance", b.autoWahResonance},
    };
  if (b.effectKind.toStdString() == "uniMod")
    return {
        // Mode wave (2026-12-15): uniModMode FIRST so the recall order is
        // safe -- the zero-seed law means no mode transition re-seeds any
        // field, but the mode key still leads (the juneChorus rule) and every
        // field is captured explicitly AFTER it. Key order mirrors
        // ChainBlock.h's uniModParams() packer (the 12 params; mode is
        // position 10 there, leads the capture).
        {"uniModMode", (double)b.uniModMode},
        {"uniModSpeed", b.uniModSpeed},
        {"uniModIntensity", b.uniModIntensity},
        {"uniModSwirl", b.uniModSwirl},
        {"uniModDrive", b.uniModDrive},
        {"uniModMatch", b.uniModMatch},
        {"uniModTone", b.uniModTone},
        {"uniModFeedback", b.uniModFeedback},
        {"uniModSpread", b.uniModSpread},
        {"uniModWidth", b.uniModWidth},
        {"uniModSpeedDiv2", b.uniModSpeedDiv2},
        {"uniModBig", b.uniModBig},
    };
  if (b.effectKind.toStdString() == "bbdChorus")
    return {
        // Mode wave (2026-12): bbdChorusMode FIRST (the juneChorus/bbdDelay
        // rule) -- the zero-seed law means no mode transition re-seeds any
        // field, but the mode key still leads and every field is captured
        // explicitly AFTER it. Key order mirrors ChainBlock.h's bbdChorusParams()
        // packer (the 15 params; mode appended LAST there, leads the capture).
        {"bbdChorusMode", (double)b.bbdChorusMode},
        {"bbdChorusMix", b.bbdChorusMix},
        {"bbdChorusDelay", b.bbdChorusDelay},
        {"bbdChorusRegen", b.bbdChorusRegen},
        {"bbdChorusStages", b.bbdChorusStages},
        {"bbdChorusWave", b.bbdChorusWave},
        {"bbdChorusSlowRate", b.bbdChorusSlowRate},
        {"bbdChorusFastRate", b.bbdChorusFastRate},
        {"bbdChorusDepth", b.bbdChorusDepth},
        {"bbdChorusDetune", b.bbdChorusDetune},
        {"bbdChorusAA", b.bbdChorusAA},
        {"bbdChorusLpfFreq", b.bbdChorusLpfFreq},
        {"bbdChorusLpfQ", b.bbdChorusLpfQ},
        {"bbdChorusWidth", b.bbdChorusWidth},
        {"bbdChorusClarity", b.bbdChorusClarity},
        {"bbdChorusClean", b.bbdChorusClean},
    };
  if (b.effectKind.toStdString() == "c1Chorus")
    return {
        // Mode wave (2026-12): c1ChorusMode FIRST (the bbdChorus rule) -- the
        // zero-seed law means no mode transition re-seeds any field, but the
        // mode key still leads and every field is captured explicitly AFTER
        // it. Key order mirrors ChainBlock.h's c1ChorusParams() packer (mode
        // appended LAST there, leads the capture). The block Mix rides the
        // standard params.mix path (not a c1 key -- the bbdChorus pattern).
        {"c1ChorusMode", (double)b.c1ChorusMode},
        {"c1ChorusLevel", b.c1ChorusLevel},
        {"c1ChorusIntensity", b.c1ChorusIntensity},
        {"c1ChorusVibDepth", b.c1ChorusVibDepth},
        {"c1ChorusVibRate", b.c1ChorusVibRate},
        {"c1ChorusStereoSpread", b.c1ChorusStereoSpread},
    };
  if (b.effectKind.toStdString() == "bbdDelay")
    return {
        // Mode wave (2026-12): bbdDelayMode FIRST so the recall order is safe
        // -- the ProcessorChain bbdDelayMode setter can re-seed the entry
        // fields on a live transition (the tapeEcho rule), and every field is
        // captured explicitly AFTER it, so the recall overwrites any re-seed
        // with the captured values. Key order mirrors ChainBlock.h's
        // bbdDelayParams() packer.
        {"bbdDelayMode", (double)b.bbdDelayMode},
        {"bbdDelayTime", b.bbdDelayTime},
        {"bbdDelayFeedback", b.bbdDelayFeedback},
        {"bbdDelayTone", b.bbdDelayTone},
        {"bbdDelayModRate", b.bbdDelayModRate},
        {"bbdDelayModDepth", b.bbdDelayModDepth},
        {"bbdDelayWidth", b.bbdDelayWidth},
        {"bbdDelayGrain", b.bbdDelayGrain},
        {"bbdDelayDirt", b.bbdDelayDirt},
        {"bbdDelayTime2", b.bbdDelayTime2},
        {"bbdDelayTime3", b.bbdDelayTime3},
        {"bbdDelayLevel2", b.bbdDelayLevel2},
        {"bbdDelayLevel3", b.bbdDelayLevel3},
        {"bbdDelayTap2", b.bbdDelayTap2},
        {"bbdDelayTap3", b.bbdDelayTap3},
        {"bbdDelayTap1", b.bbdDelayTap1},
    };
  if (b.effectKind.toStdString() == "tapeEcho")
    return {
        // Mode wave (2026-12): tapeEchoMode FIRST so the recall order is safe
        // -- the ProcessorChain tapeEchoMode setter can re-seed the entry
        // fields on a live transition (rackReverbVint-first rule), and every
        // field is captured explicitly AFTER it, so the recall overwrites any
        // re-seed with the captured values. Key order mirrors
        // ChainBlock.h's tapeEchoParams() packer.
        {"tapeEchoMode", (double)b.tapeEchoMode},
        {"tapeEchoHead1", b.tapeEchoHead1},
        {"tapeEchoHead2", b.tapeEchoHead2},
        {"tapeEchoHead3", b.tapeEchoHead3},
        {"tapeEchoRev", b.tapeEchoRev},
        {"tapeEchoRate", b.tapeEchoRate},
        {"tapeEchoIntensity", b.tapeEchoIntensity},
        {"tapeEchoInput", b.tapeEchoInput},
        {"tapeEchoRecord", b.tapeEchoRecord},
        {"tapeEchoAge", b.tapeEchoAge},
        {"tapeEchoNoise", b.tapeEchoNoise},
        {"tapeEchoHum", b.tapeEchoHum},
        {"tapeEchoWow", b.tapeEchoWow},
        {"tapeEchoBass", b.tapeEchoBass},
        {"tapeEchoTreble", b.tapeEchoTreble},
        {"tapeEchoEchoLevel", b.tapeEchoEchoLevel},
        {"tapeEchoReverbLevel", b.tapeEchoReverbLevel},
        {"tapeEchoSpring", b.tapeEchoSpring},
        {"tapeEchoSync", b.tapeEchoSync},
        {"tapeEchoEchoPan", b.tapeEchoEchoPan},
        {"tapeEchoReverbPan", b.tapeEchoReverbPan},
        {"tapeEchoDwell", b.tapeEchoDwell},
        {"tapeEchoSpringSize", b.tapeEchoSpringSize},
        {"tapeEchoSpringDecay", b.tapeEchoSpringDecay},
        {"tapeEchoSpringDark", b.tapeEchoSpringDark},
        {"tapeEchoSpringDiffuse", b.tapeEchoSpringDiffuse},
        {"tapeEchoWidth", b.tapeEchoWidth},
        {"tapeEchoDetune", b.tapeEchoDetune},
        // PP toggle rides at the END of the capture (the mode key stays FIRST
        // -- the re-seed rule above); PP has no latch, order is free.
        {"tapeEchoPingPong", b.tapeEchoPingPong},
    };
  if (b.effectKind.toStdString() == "rackDelay")
    return {
        // The 2026-12-15 default-preset law wave's reachability repair:
        // rackDelay joins the preset-bar reveal list + this capture branch,
        // so Save captures the full state again. Key-order law: BOTH latch
        // keys lead -- rackDelayMode FIRST (its setter MIRRORS the
        // vint/fidelity fields on a live transition, RackDelay::
        // kModeEntersVintage) and rackDelayVint SECOND (its latch re-seeds
        // rate48/bits/high; noise is NOT in the set -- the 2026-12 user
        // ruling), so every field they can touch is captured explicitly
        // AFTER them and the recall overwrites any re-seed. This is the
        // rackReverb B7 order with the two latch keys SWAPPED: there the
        // mode setter never touches vint (vint leads); here the mode setter
        // mirrors vint itself, so vint must follow mode or the mirror would
        // clobber the captured latch value. The remaining 21 keys are in
        // ChainBlock packer order -- the same 23-key set as the Default row.
        {"rackDelayMode", (double)b.rackDelayMode},
        {"rackDelayVint", b.rackDelayVint},
        {"rackDelayTime", b.rackDelayTime},
        {"rackDelayLevel1", b.rackDelayLevel1},
        {"rackDelayFeedback", b.rackDelayFeedback},
        {"rackDelayDrive", b.rackDelayDrive},
        {"rackDelayHigh", b.rackDelayHigh},
        {"rackDelayDark", b.rackDelayDark},
        {"rackDelayBits", b.rackDelayBits},
        {"rackDelayWidth", b.rackDelayWidth},
        {"rackDelayTime2", b.rackDelayTime2},
        {"rackDelayLevel2", b.rackDelayLevel2},
        {"rackDelayTap1", b.rackDelayTap1},
        {"rackDelayTap2", b.rackDelayTap2},
        {"rackDelayTime3", b.rackDelayTime3},
        {"rackDelayLevel3", b.rackDelayLevel3},
        {"rackDelayTap3", b.rackDelayTap3},
        {"rackDelayTime2x", b.rackDelayTime2x},
        {"rackDelayRate48", b.rackDelayRate48},
        {"rackDelayModRate", b.rackDelayModRate},
        {"rackDelayModDepth", b.rackDelayModDepth},
        {"rackDelayNoise", b.rackDelayNoise},
        {"rackDelayPingPong", b.rackDelayPingPong},
    };
  if (b.effectKind.toStdString() == "fetCompressor")
    return {
        // Re-base law: fetRatio FIRST, fetThreshold SECOND -- a ratio detent
        // change re-bases the threshold (ProcessorChain's fetRatio branch),
        // so the threshold must land after the ratio or the captured one is
        // clobbered by the re-base (pinned by
        // FetCompressorPresetPushOrderingIsRebaseSafe; Pump's 3/9 threshold
        // is the discriminator). fetMode/fetDetect are NOT captured: the
        // preset axis is independent of both (PresetReseedContract asserts
        // the preset never touches detect). The block-level mix/inputGain/
        // outputGain are never captured for any kind.
        {"fetRatio", b.fetRatio},
        {"fetThreshold", b.fetThreshold},
        {"fetAttack", b.fetAttack},
        {"fetRelease", b.fetRelease},
        {"fetSag", b.fetSag},
        {"fetScHp", b.fetScHp},
        {"fetScLp", b.fetScLp},
        {"fetBody", b.fetBody},
        {"fetMid", b.fetMid},
        {"fetPresence", b.fetPresence},
        {"fetSat", b.fetSat},
    };
  if (b.effectKind.toStdString() == "stress8")
    return {
        // Mode wave (2026-12): stress8AudioMode FIRST (the house rule: the
        // mode axis leads the capture) -- the engine's setParams is stateless
        // per call (no re-seed law to order around), but the mode still leads
        // so a recall re-creates the character before the faces land. The
        // DYNAMICS axis rides right behind it (the header's second mode
        // axis). Key order mirrors the presetFactoryTable stress8 rows. The
        // legacy
        // stress8StereoLink is NOT captured (the engine always links).
        {"stress8AudioMode", (double)b.stress8AudioMode},
        {"stress8DynamicsMode", (double)b.stress8DynamicsMode},
        {"stress8InputTrim", b.stress8InputTrim},
        {"stress8InputGain", b.stress8InputGain},
        {"stress8Threshold", b.stress8Threshold},
        {"stress8Attack", b.stress8Attack},
        {"stress8Release", b.stress8Release},
        {"stress8Ratio", (double)b.stress8Ratio},
        {"stress8DetectorMode", (double)b.stress8DetectorMode},
        {"stress8Hpf", b.stress8Hpf},
        {"stress8OutputGain", b.stress8OutputGain},
        {"stress8EqLowGain", b.stress8EqLowGain},
        {"stress8EqLowFreq", b.stress8EqLowFreq},
        {"stress8EqMidGain", b.stress8EqMidGain},
        {"stress8EqMidFreq", b.stress8EqMidFreq},
        {"stress8EqMidQ", b.stress8EqMidQ},
        {"stress8EqHighGain", b.stress8EqHighGain},
        {"stress8EqHighFreq", b.stress8EqHighFreq},
    };
  if (b.effectKind.toStdString() == "ampspring")
    return {
        // Mode wave (the stress8 law): ampSpringModel FIRST (the house rule:
        // the mode axis leads the capture) -- the engine's setParams is
        // stateless per call (no re-seed law to order around), but the mode
        // still leads so a recall re-creates the tank character before the
        // faces land. The MIX axis rides right behind it (the header's
        // second mode axis). The face keys follow the engine's Params order
        // (the signal chain: drive -> filters -> preamp -> pre-delay ->
        // tank -> width -> ducking -> presence -> volume). Key order mirrors
        // the presetFactoryTable ampspring rows. Block mix / inputGain /
        // outputGain are NEVER captured (the block-level rails).
        {"ampSpringModel", (double)b.ampSpringModel},
        {"ampSpringMixMode", (double)b.ampSpringMixMode},
        {"ampSpringDrive", b.ampSpringDrive},
        {"ampSpringHpf", b.ampSpringHpf},
        {"ampSpringLpf", b.ampSpringLpf},
        {"ampSpringPreampType", (double)b.ampSpringPreampType},
        {"ampSpringPredelay", b.ampSpringPredelay},
        {"ampSpringTension", b.ampSpringTension},
        {"ampSpringDecay", b.ampSpringDecay},
        {"ampSpringExcitation", b.ampSpringExcitation},
        {"ampSpringWidth", b.ampSpringWidth},
        {"ampSpringDucking", b.ampSpringDucking},
        {"ampSpringMid", b.ampSpringMid},
        {"ampSpringPresence", b.ampSpringPresence},
        {"ampSpringVolume", b.ampSpringVolume},
        {"ampSpringModRate", b.ampSpringModRate},
        {"ampSpringModDepth", b.ampSpringModDepth},
    };
  if (b.effectKind.toStdString() == "eptape")
    return {
        // The discrete axes FIRST (the juneChorus/uniMod rule): epTapeMode +
        // epTapePreampType lead, then all sixteen faces in the engine's
        // Params order. The engine's setParams is stateless per call (no
        // re-seed law to order around). Key order mirrors the
        // presetFactoryTable eptape rows. Block mix / inputGain / outputGain
        // are NEVER captured (the block-level rails).
        {"epTapeMode", (double)b.epTapeMode},
        {"epTapePreampType", (double)b.epTapePreampType},
        {"epTapeDelay", b.epTapeDelay},
        {"epTapeSustain", b.epTapeSustain},
        {"epTapeRecord", b.epTapeRecord},
        {"epTapeVolume", b.epTapeVolume},
        {"epTapeBass", b.epTapeBass},
        {"epTapeTreble", b.epTapeTreble},
        {"epTapeVarispeed", b.epTapeVarispeed},
        {"epTapeNoise", b.epTapeNoise},
        {"epTapeDucking", b.epTapeDucking},
        {"epTapeAge", b.epTapeAge},
        {"epTapeInGain", b.epTapeInGain},
        {"epTapeOutGain", b.epTapeOutGain},
        {"epTapeMix", b.epTapeMix},
        {"epTapeMid", b.epTapeMid},
        {"epTapeWow", b.epTapeWow},
        {"epTapeFlutter", b.epTapeFlutter},
        {"epTapeHead1", b.epTapeHead1},
        {"epTapeHead2", b.epTapeHead2},
        {"epTapeHead3", b.epTapeHead3},
    };
  if (b.effectKind.toStdString() != "retroreverb") return {};
  return {
      {"retroReverbMode", (double)b.retroReverbMode},
      {"retroReverbDecay", b.retroReverbDecay},
      {"retroReverbPre", b.retroReverbPre},
      {"retroReverbDiffusion", b.retroReverbDiffusion},
      {"retroReverbCrossover", b.retroReverbCrossover},
      {"retroReverbTreble", b.retroReverbTreble},
      {"retroReverbMid", b.retroReverbMid},
      {"retroReverbBass", b.retroReverbBass},
      {"retroReverbModRate", b.retroReverbModRate},
      {"retroReverbModDepth", b.retroReverbModDepth},
      {"retroReverbDirt", b.retroReverbDirt},
      {"retroReverbWidth", b.retroReverbWidth},
      {"retroReverbAlt", b.retroReverbAlt},
  };
}

// Generic factory-preset table per kind (name + captured param map).
static std::vector<t3k::presets::Preset> presetFactoryTable(
    const std::string& kind) {
  if (kind == "rackreverb") {
    // The 6 factory rows: Default (the EXACT fresh-insert NSDMI, the
    // 2026-12-15 default-preset law -- one click restores the fresh state)
    // + the 5 Hall (mode 5) size scales (Tight -> Huge). damp/diffuse/
    // early/late stay at Hall's stock values; the curated rows' character
    // controls sit at their vint=1 vintage fidelity set (the ruling comment
    // in the loop below). Key order mirrors presetCapture's rackreverb
    // branch.
    struct HallPreset {
      const char* name;
      double size, decay, pre, dark, hp;
    };
    static const HallPreset kHallPresets[] = {
        {"Tight",  0.10,   0.65,   0.15,   0.08333, 0.10},
        {"Short",  0.20,   0.75,   0.25,   0.11667, 0.12},
        {"Medium", 0.3714, 0.7571, 0.3125, 0.16667, 0.15},  // stock Hall (B2: new presetForMode(5) defaults)
        {"Long",   0.50,   0.88,   0.45,   0.21667, 0.18},
        {"Huge",   0.75,   0.93,   0.60,   0.26667, 0.22},
    };
    std::vector<t3k::presets::Preset> out;
    // Default row: the EXACT fresh-insert NSDMI (ChainBlock.h rackReverb
    // fields, the mode-5 Hall preset values) -- all 18 captured keys,
    // rackReverbVint FIRST (the audit-B7 capture order). The vint=0 latch
    // re-seed (rate48 1.0 / bits 3.0 / noise 0.0 / hp 0.0) is overwritten by
    // the row's explicit hp 0.15 + the NSDMI fidelity values that follow.
    {
      t3k::presets::Preset pr;
      pr.name = "Default";
      pr.values = {
          {"rackReverbVint", 0.0},
          {"rackReverbMode", 5.0},
          {"rackReverbDecay", 0.7571},
          {"rackReverbDamp", 0.5},
          {"rackReverbPre", 0.3125},
          {"rackReverbDiffuse", 0.55},
          {"rackReverbEarly", 0.22},
          {"rackReverbLate", 0.2},
          {"rackReverbSize", 0.3714},
          {"rackReverbBits", 3.0},
          {"rackReverbNoise", 0.0},
          {"rackReverbDark", 0.16667},
          {"rackReverbHp", 0.15},
          {"rackReverbDrive", 0.0},
          {"rackReverbWidth", 0.5},
          {"rackReverbRate48", 1.0},
          {"rackReverbModRate", 0.05},
          {"rackReverbModDepth", 0.0},
      };
      out.push_back(std::move(pr));
    }
    for (const auto& p : kHallPresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          // The Vint ruling (the 2026-12-15 wave made the rows DETERMINISTIC:
          // they used to OMIT vint, so applying one left the block's vint at
          // whatever it held): 1.0 uniformly. Rationale: every curated row's
          // explicit fidelity set (rate48 0.0 = 24 kHz, bits 1.0 = 12-bit,
          // noise 0.0 = dither off) IS the vint=1 latch re-seed set, so the
          // latch STATE now agrees with the knobs the row loads; and the five
          // rows are ONE Hall character at five size scales -- no per-row
          // fidelity argument exists. vint stays FIRST (audit B7): its re-seed
          // (incl. hp 0.125) is overwritten by each row's explicit hp/dark
          // keys below, so the row lands exactly as written.
          {"rackReverbVint", 1.0},
          {"rackReverbMode", 5.0},
          {"rackReverbDecay", p.decay},
          {"rackReverbDamp", 0.5},
          {"rackReverbPre", p.pre},
          {"rackReverbDiffuse", 0.70},
          {"rackReverbEarly", 0.22},
          {"rackReverbLate", 0.39},
          {"rackReverbSize", p.size},
          {"rackReverbBits", 1.0},
          {"rackReverbNoise", 0.0},
          {"rackReverbDark", p.dark},
          {"rackReverbHp", p.hp},
          {"rackReverbDrive", 0.0},
          {"rackReverbWidth", 0.5},
          {"rackReverbRate48", 0.0},
          {"rackReverbModRate", 0.05},
          {"rackReverbModDepth", 0.0},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "studioChorus") {
    // One factory preset per mode, named by the mode -- the FIRST row is the
    // exception ("Default" per the 2026-12-15 user-law amendment: the
    // de-facto-default row is named Default; its values ARE the mode-0
    // NSDMI). Each carries the mode int plus the eleven knobs; the values
    // match StudioChorus::presetForMode (Delay is the mode's natural base,
    // HPF = 0.0 = bypass for every mode). Key order mirrors presetCapture's
    // studioChorus branch.
    struct ChorusPreset {
      const char* name;
      int mode;
      double rate, depth, offset, width, color, tone, input, output, pan;
      double delay, hpf;
    };
    static const ChorusPreset kStudioChorusPresets[] = {
        {"Default",  0, 0.30, 0.50, 0.50, 0.70, 0.50, 0.50, 0.50, 0.50, 0.50, 0.50, 0.0},
        {"Subtle",   1, 0.18, 0.22, 0.50, 0.60, 0.55, 0.55, 0.50, 0.50, 0.50, 0.00, 0.0},
        {"Deep",     2, 0.10, 0.85, 0.50, 0.75, 0.40, 0.45, 0.50, 0.50, 0.50, 0.63, 0.0},
        {"Vintage",  3, 0.35, 0.55, 0.55, 0.65, 0.25, 0.30, 0.50, 0.50, 0.50, 0.50, 0.0},
        {"Wide",     4, 0.30, 0.60, 0.90, 1.00, 0.50, 0.50, 0.50, 0.50, 0.50, 0.56, 0.0},
        {"Ensemble", 5, 0.55, 0.45, 0.50, 0.80, 0.60, 0.55, 0.50, 0.50, 0.50, 0.50, 0.0},
        {"Flutter",  6, 0.30, 0.50, 0.50, 0.65, 0.40, 0.50, 0.50, 0.50, 0.50, 0.48, 0.0},
        {"Rotary",   7, 0.45, 0.40, 0.50, 0.70, 0.55, 0.55, 0.50, 0.50, 0.50, 0.48, 0.0},
        {"Shimmer",  8, 0.25, 0.45, 0.50, 0.75, 0.60, 0.35, 0.50, 0.50, 0.50, 0.45, 0.0},
        {"Throaty",  9, 0.35, 0.70, 0.50, 0.60, 0.50, 0.50, 0.50, 0.50, 0.50, 0.10, 0.0},
    };
    std::vector<t3k::presets::Preset> out;
    for (const auto& p : kStudioChorusPresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"studioChorusMode", (double)p.mode},
          {"studioChorusRate", p.rate},
          {"studioChorusDepth", p.depth},
          {"studioChorusOffset", p.offset},
          {"studioChorusWidth", p.width},
          {"studioChorusColor", p.color},
          {"studioChorusTone", p.tone},
          {"studioChorusInput", p.input},
          {"studioChorusOutput", p.output},
          {"studioChorusDelay", p.delay},
          {"studioChorusHpf", p.hpf},
          {"studioChorusPan", p.pan},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "rackDelay") {
    // One "Default" preset carrying the full default set (house rule: the
    // values match ChainBlock.h + RackDelay.h -- Time 1 270 ms, Time 2
    // 513 ms, Time 3 743 ms, feedback 0.30, mod depth 0.05, and the vint = 1
    // latch set 24k/12-bit/80 Hz). Key order mirrors the ChainBlock
    // rackDelayParams() packer order. Applying it drives every value through
    // setBlockParam, so the Vint latch's re-seed set lands consistently.
    t3k::presets::Preset pr;
    pr.name = "Default";
    pr.values = {
        {"rackDelayTime", 260.0 / 1490.0},
        {"rackDelayLevel1", 1.0},
        {"rackDelayFeedback", 0.30},
        {"rackDelayDrive", 0.0},
        {"rackDelayHigh", 1.0 / 3.0},
        {"rackDelayDark", 0.7},
        {"rackDelayBits", 1.0},
        {"rackDelayWidth", 0.5},
        {"rackDelayTime2", 503.0 / 1490.0},
        {"rackDelayLevel2", 1.0},
        {"rackDelayTap1", 1.0},
        {"rackDelayTap2", 0.0},
        {"rackDelayTime3", 733.0 / 1490.0},
        {"rackDelayLevel3", 1.0},
        {"rackDelayTap3", 0.0},
        {"rackDelayTime2x", 0.0},
        {"rackDelayRate48", 0.0},
        {"rackDelayModRate", 0.05},
        {"rackDelayModDepth", 0.05},
        {"rackDelayNoise", 0.0},
        {"rackDelayVint", 1.0},
        {"rackDelayMode", 0.0},        // 0..8 (RackDelay::kNumModes); 0 = Standard
        {"rackDelayPingPong", 0.0},    // 0/1: PP off (mode wave defaults)
    };
    return {std::move(pr)};
  }
  if (kind == "oceanReverb") {
    // The 7 factory ocean rows: Default (the exact fresh-insert NSDMI, the
    // 2026-12-15 default-preset law) + ONE per mode law (M6 re-cut -- the M0-M5
    // seeds all pinned mode 0; the mode key was captured from M0, presetCapture
    // parity). Application is pure recomputation (OceanReverb::setParams is
    // stateless per call, SpringReverb precedent). Seeds respect the
    // audit-wave-A semantics: spread is the M/S WIDTH landmark (0 = mono,
    // 0.5 = unity, 1 = extended) and bloom is the even/odd parity
    // DECORRELATION. Key order mirrors presetCapture's oceanReverb branch.
    // Names are product language only (house feedback rule -- no internal
    // research/measurement vocabulary, no mode-family names).
    struct OceanPreset {
      const char* name;
      int mode;  // OceanReverb::Mode; one per mode (M6 re-cut)
      double size, feedback, damping, loCut, preDiffuse, tankDiffuse;
      double modRate, modDepth, spread, bloom;
    };
    static const OceanPreset kOceanPresets[] = {
        // Hall: the wide FDN wash -- bright, moderate motion (the M0 seed).
        {"Bright Wash",   0, 0.45, 0.62, 0.12, 0.08, 0.60, 0.50, 0.45, 0.06, 0.50, 0.70},
        // Tape: darker damping rides the tape law's HF ceiling; gentle wow.
        {"Analog Tide",   1, 0.60, 0.66, 0.55, 0.15, 0.70, 0.58, 0.30, 0.10, 0.45, 0.35},
        // Gated: a big body before the G1 gate terminates it (-30.5 dBFS
        // threshold, 0.25 s hold) -- long feedback + wide spread (the gate
        // is the character; pick musical knobs around it, don't fight it in
        // the seed).
        {"Gated Sea",     2, 0.65, 0.75, 0.35, 0.12, 0.65, 0.55, 0.55, 0.12, 0.80, 0.60},
        // Shimmer: MID/HIGH size pins the wrap-granularity law (small Size
        // -> buzzy wrap artifacts every W/2 samples); bright + live mod.
        {"Shimmer Drift", 3, 0.62, 0.68, 0.28, 0.10, 0.60, 0.50, 0.65, 0.10, 0.70, 0.75},
        // Surf (mode 4): feedback high enough to keep the bank alive (the
        // bank is driven by the wash; a live wash = the rippling bed).
        {"Spring Tide",   4, 0.58, 0.70, 0.45, 0.14, 0.62, 0.52, 0.40, 0.15, 0.60, 0.50},
        // Swell (mode 5): wider spread for the room-within-the-wash; larger
        // size for room scale; the tank bed adds the slow-swelling body.
        {"Harbor Room",   5, 0.72, 0.72, 0.42, 0.18, 0.66, 0.58, 0.35, 0.08, 0.85, 0.55},
    };
    std::vector<t3k::presets::Preset> out;
    // Default row (the 2026-12-15 default-preset law): the EXACT fresh-insert
    // NSDMI (ChainBlock.h oceanReverb fields) -- one click restores the fresh
    // state; applying never writes to the store. EXCLUDED from the pairwise
    // character-distinctness matrix (a defaults row is legitimately close to
    // gentle character rows). Key order mirrors presetCapture's oceanReverb
    // branch.
    {
      t3k::presets::Preset pr;
      pr.name = "Default";
      pr.values = {
          {"oceanReverbMode", 0.0},
          {"oceanSize", 0.5},
          {"oceanFeedback", 0.58},
          {"oceanDamping", 0.3},
          {"oceanLoCut", 0.1},
          {"oceanPreDiffuse", 0.65},
          {"oceanTankDiffuse", 0.53},
          {"oceanModRate", 0.48},
          {"oceanModDepth", 0.08},
          {"oceanSpread", 0.5},
          {"oceanBloom", 0.5},
      };
      out.push_back(std::move(pr));
    }
    for (const auto& p : kOceanPresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"oceanReverbMode", (double)p.mode},
          {"oceanSize", p.size},
          {"oceanFeedback", p.feedback},
          {"oceanDamping", p.damping},
          {"oceanLoCut", p.loCut},
          {"oceanPreDiffuse", p.preDiffuse},
          {"oceanTankDiffuse", p.tankDiffuse},
          {"oceanModRate", p.modRate},
          {"oceanModDepth", p.modDepth},
          {"oceanSpread", p.spread},
          {"oceanBloom", p.bloom},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "springReverb") {
    // The 6 factory spring rows: Default (the exact fresh-insert NSDMI, the
    // 2026-12-15 default-preset law) + one per mode law (Tape / Classic / Lush)
    // plus two Standard-mode seeds. Each pins its mode -- the mode is a captured
    // param (RackReverb precedent), and the restore path is non-latching
    // (SpringReverb::setParams is stateless per call), so application is pure
    // recomputation. Key order mirrors presetCapture's springReverb branch.
    struct SpringPreset {
      const char* name;
      int mode;
      double size, resonance, damping, coupling, spread, pitch;
      double coils, stages, modRate, width, modDepth;
    };
    static const SpringPreset kSpringPresets[] = {
        {"Tape Spring",  1, 0.50, 0.70, 0.75, 0.30, 0.20, 0.45, 0.25, 0.50, 0.00, 0.50, 0.40},
        {"Classic '63",  2, 0.55, 0.72, 0.55, 0.25, 0.25, 0.50, 0.30, 0.30, 0.15, 0.50, 0.35},
        {"Lush Tank",    3, 0.60, 0.78, 0.45, 0.40, 0.35, 0.42, 0.45, 0.35, 0.20, 0.60, 0.40},
        {"Studio Boing", 0, 0.45, 0.80, 0.35, 0.35, 0.30, 0.55, 0.60, 0.25, 0.30, 0.55, 0.50},
        // Console Bed keeps its measured-bed drift: the seed was raised
        // 0.05 -> 0.18 so the retuned musical law (norm^2 * 8 Hz) still
        // lands at ~0.26 Hz, the rate the 0.05 seed gave under the legacy
        // 0..100 Hz law (0.25 Hz).
        {"Console Bed",  0, 0.70, 0.85, 0.70, 0.15, 0.15, 0.35, 0.35, 0.50, 0.18, 0.45, 0.25},
    };
    std::vector<t3k::presets::Preset> out;
    // Default row (the 2026-12-15 default-preset law): the EXACT fresh-insert
    // NSDMI (ChainBlock.h springReverb fields) -- one click restores the
    // fresh state; applying never writes to the store. EXCLUDED from the
    // pairwise character-distinctness matrix (a defaults row is legitimately
    // close to gentle character rows). Key order mirrors presetCapture's
    // springReverb branch.
    {
      t3k::presets::Preset pr;
      pr.name = "Default";
      pr.values = {
          {"springReverbMode", 0.0},
          {"springSize", 0.5},
          {"springResonance", 0.65},
          {"springDamping", 0.4},
          {"springCoupling", 0.2},
          {"springSpread", 0.2},
          {"springPitch", 0.5},
          {"springCoils", 0.167},
          {"springStages", 0.12},
          {"springModRate", 0.0},
          {"springWidth", 0.5},
          {"springModDepth", 0.4},
      };
      out.push_back(std::move(pr));
    }
    for (const auto& p : kSpringPresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"springReverbMode", (double)p.mode},
          {"springSize", p.size},
          {"springResonance", p.resonance},
          {"springDamping", p.damping},
          {"springCoupling", p.coupling},
          {"springSpread", p.spread},
          {"springPitch", p.pitch},
          {"springCoils", p.coils},
          {"springStages", p.stages},
          {"springModRate", p.modRate},
          {"springWidth", p.width},
          {"springModDepth", p.modDepth},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "ampTremolo") {
    // The 5 factory ampTremolo presets: Default = the engine defaults
    // (style 0 Optical, 4.0 Hz, depth 0.5, 0 dB -- the ChainBlock.h
    // bit-identity reference law), plus one character row per style and a
    // gentler Optical seed. Every row carries ALL 4 params with
    // ampTremoloStyle FIRST (the zero-seed law -- never rely on defaults);
    // values sit inside the engine clamps (rate 0.5..12 Hz, depth 0..1,
    // gain -24..+24 dB). Names are product language only (the ocean rule --
    // SHORT, the 156px menu column ellipsizes). Key order mirrors
    // presetCapture's ampTremolo branch.
    struct AmpTremPreset {
      const char* name;
      double style, rateHz, depth, gainDb;
    };
    static const AmpTremPreset kAmpTremPresets[] = {
        {"Default",        0.0,  4.0, 0.50,  0.0},
        {"Slow Chop",      0.0,  1.5, 0.70,  0.0},
        {"Bias Grind",     1.0,  5.0, 0.85,  3.0},
        {"Harmonic Pulse", 2.0,  8.0, 0.60,  0.0},
        {"Clean Trem",     0.0,  4.0, 0.30, -6.0},
    };
    std::vector<t3k::presets::Preset> out;
    for (const auto& p : kAmpTremPresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"ampTremoloStyle", p.style},
          {"ampTremoloRateHz", p.rateHz},
          {"ampTremoloDepth", p.depth},
          {"ampTremoloGainDb", p.gainDb},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "bbdDelay") {
    // The 2 factory bbdDelay presets (the 2026-12 mode wave): Default = the
    // engine defaults (mode 0, extra taps off, T1 on -- the bit-identical
    // reference law), Chip = mode 1 + an EXPLICIT texture overlay (grain 0.6 /
    // dirt 0.2) + modDepth 0.4 -- the preset dials the grain on top of the
    // mode's always-on S&H floor (entry seeds no longer carry grain/dirt).
    // Both carry ALL 16 bbdDelay params + bbdDelayMode FIRST (the mode key
    // leads because the setter can re-seed on a live transition -- the
    // ocean/spring/tapeEcho precedent). Key order mirrors presetCapture's
    // bbdDelay branch (ChainBlock packer order).
    struct BbdPreset {
      const char* name;
      double mode, grain, dirt, modDepth;
    };
    static const BbdPreset kBbdPresets[] = {
        {"Default", 0.0, 0.0, 0.0, 0.5},
        {"Chip",    1.0, 0.6, 0.2, 0.4},
    };
    std::vector<t3k::presets::Preset> out;
    for (const auto& p : kBbdPresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"bbdDelayMode", p.mode},
          {"bbdDelayTime", 0.135},
          {"bbdDelayFeedback", 0.3},
          {"bbdDelayTone", 0.5},
          {"bbdDelayModRate", 0.5},
          {"bbdDelayModDepth", p.modDepth},
          {"bbdDelayWidth", 0.5},
          {"bbdDelayGrain", p.grain},
          {"bbdDelayDirt", p.dirt},
          {"bbdDelayTime2", 0.2},
          {"bbdDelayTime3", 0.3},
          {"bbdDelayLevel2", 1.0},
          {"bbdDelayLevel3", 1.0},
          {"bbdDelayTap2", 0.0},
          {"bbdDelayTap3", 0.0},
          {"bbdDelayTap1", 1.0},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "juneChorus") {
    // The 3 factory juneChorus presets (the 2026-12 mode wave): Default =
    // the engine defaults (mode 0, the bit-identical reference law),
    // Ensemble = mode 1 + its character dials (depth up so the forced second
    // voice swells, Fb a touch for body), Warm = mode 6 + character dials
    // (feedback up -- the mode's floor is 0.3 and Fb overlays it --; the warm
    // saturation + warmth filter are engine-internal, so the tone stays at the
    // factory 0.87). The zero-seed law means every preset carries ALL 14 june
    // params with juneChorusMode FIRST (the bbdDelay rule); no mode ever
    // moves a knob, so the captured dials ARE what runs.
    struct JunePreset {
      const char* name;
      double mode, depth, feedback, c2Tone, width;
    };
    static const JunePreset kJunePresets[] = {
        {"Default",  0.0, 0.50, 0.00, 0.87, 0.5},
        {"Ensemble", 1.0, 0.70, 0.15, 0.87, 0.6},
        {"Warm",     6.0, 0.55, 0.35, 0.87, 0.5},
    };
    std::vector<t3k::presets::Preset> out;
    for (const auto& p : kJunePresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"juneChorusMode", p.mode},
          {"juneChorusC1Enable", 1.0},
          {"juneChorusC2Enable", 0.0},  // Ensemble forces voice 2 on IN-MODE; the saved toggle stays off (it returns when you leave the mode)
          {"juneChorusC1Rate", 0.5},
          {"juneChorusC2Rate", 0.83},
          {"juneChorusDepth", p.depth},
          {"juneChorusC1Time", 0.35},
          {"juneChorusC2Time", 0.35},
          {"juneChorusC1Tone", 0.87},
          {"juneChorusC2Tone", p.c2Tone},
          {"juneChorusFeedback", p.feedback},
          {"juneChorusWidth", p.width},
          {"juneChorusC1Level", 0.5},
          {"juneChorusC2Level", 0.5},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "uniMod") {
    // The 5 factory uniMod presets (the 2026-12-15 mode wave): Default =
    // the engine defaults (mode 0, the bit-identical reference law), then one
    // per standout new mode -- Swirl (mode 2: swirl up so the bias floor has
    // something to overlay, a touch of feedback for body), Ensemble (mode 3:
    // spread/width up so the static decorrelation reads wide; the engine's
    // 0.85/0.70 floors do the heavy lifting), Throb (mode 5: feedback up so
    // the pump has signal to breathe), Grit (mode 6: feedback pushed -- the
    // mode's 0.35 floor is the minimum, the dial is the grit amount). The
    // zero-seed law means every preset carries ALL 12 uniMod params with
    // uniModMode FIRST (the juneChorus rule); no mode ever moves a knob, so
    // the captured dials ARE what runs. Deep/Dark are covered by the
    // character dials' universality (no dedicated factory row).
    struct UniModPreset {
      const char* name;
      double mode, speed, intensity, swirl, drive, match, tone, feedback,
          spread, width;
    };
    static const UniModPreset kUniModPresets[] = {
        {"Default",  0.0, 0.50, 0.65, 0.25, 0.50, 0.50, 0.50, 0.00, 0.50, 0.50},
        {"Swirl",    2.0, 0.55, 0.75, 0.60, 0.55, 0.50, 0.50, 0.15, 0.55, 0.60},
        {"Ensemble", 3.0, 0.50, 0.70, 0.35, 0.50, 0.55, 0.50, 0.20, 0.70, 0.75},
        {"Throb",    5.0, 0.45, 0.70, 0.30, 0.50, 0.50, 0.50, 0.30, 0.50, 0.50},
        {"Grit",     6.0, 0.50, 0.75, 0.30, 0.60, 0.50, 0.45, 0.70, 0.50, 0.50},
    };
    std::vector<t3k::presets::Preset> out;
    for (const auto& p : kUniModPresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"uniModMode", p.mode},
          {"uniModSpeed", p.speed},
          {"uniModIntensity", p.intensity},
          {"uniModSwirl", p.swirl},
          {"uniModDrive", p.drive},
          {"uniModMatch", p.match},
          {"uniModTone", p.tone},
          {"uniModFeedback", p.feedback},
          {"uniModSpread", p.spread},
          {"uniModWidth", p.width},
          {"uniModSpeedDiv2", 0.0},
          {"uniModBig", 0.0},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "vibrato") {
    // The 7 factory vibrato rows: Default (the exact fresh-insert NSDMI, the
    // 2026-12-15 default-preset law) + the 6 mode-wave characters: one per
    // mode-law character -- Shimmer (mode 0, slow+shallow+gentle: the subtle guitar
    // shimmer), Classic (mode 0, ~6 Hz medium depth mono: the analog-style
    // pedal vibrato), Tape Wobble (mode 1, slow+dark+drifty: the warped
    // tape-style wobble), Spin (mode 2, pushed rate/depth clean: the fast
    // spin), Wide Drift (mode 2, spread maxed: the wide stereo drift),
    // Random Warble (mode 3, the glitchy random warble). The zero-seed law
    // means every preset carries ALL 7 vibrato params with vibratoMode FIRST
    // (the juneChorus/uniMod rule); no mode ever moves a knob, so the
    // captured dials ARE what runs.
    struct VibratoPreset {
      const char* name;
      double mode, rate, depth, time, spread, tone, feedback;
    };
    static const VibratoPreset kVibratoPresets[] = {
        {"Shimmer",       0.0, 0.25, 0.30, 0.30, 0.40, 0.50, 0.00},
        {"Classic",       0.0, 0.62, 0.50, 0.40, 0.00, 0.55, 0.00},
        {"Tape Wobble",   1.0, 0.35, 0.55, 0.45, 0.20, 0.30, 0.10},
        {"Spin",          2.0, 0.80, 0.70, 0.40, 0.30, 0.60, 0.00},
        {"Wide Drift",    2.0, 0.45, 0.50, 0.50, 0.90, 0.50, 0.00},
        {"Random Warble", 3.0, 0.55, 0.65, 0.45, 0.50, 0.45, 0.15},
    };
    std::vector<t3k::presets::Preset> out;
    // Default row (the 2026-12-15 default-preset law): the EXACT fresh-insert
    // NSDMI (ChainBlock.h vibrato fields) -- one click restores the fresh
    // state; applying never writes to the store. EXCLUDED from the pairwise
    // character-distinctness matrix (a defaults row is legitimately close to
    // gentle character rows). Key order mirrors presetCapture's vibrato
    // branch.
    {
      t3k::presets::Preset pr;
      pr.name = "Default";
      pr.values = {
          {"vibratoMode", 0.0},
          {"vibratoRate", 0.5},
          {"vibratoDepth", 0.5},
          {"vibratoTime", 0.4},
          {"vibratoSpread", 0.0},
          {"vibratoTone", 0.5},
          {"vibratoFeedback", 0.0},
      };
      out.push_back(std::move(pr));
    }
    for (const auto& p : kVibratoPresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"vibratoMode", p.mode},
          {"vibratoRate", p.rate},
          {"vibratoDepth", p.depth},
          {"vibratoTime", p.time},
          {"vibratoSpread", p.spread},
          {"vibratoTone", p.tone},
          {"vibratoFeedback", p.feedback},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "phaser") {
    // The 7 factory phaser rows: Default (the exact fresh-insert NSDMI, the
    // 2026-12-15 default-preset law) + the 6 mode-wave characters: one per
    // mode-law character -- Shimmer (mode 0, slow+shallow+gentle: the subtle studio
    // phaser), Slow Swirl (mode 0, slower+deeper: the enveloping sweep), Deep
    // Notch (mode 1, deep+feedback: the dense ringing notch), Reso Peak
    // (mode 1, feedback max-up: the resonant peak sweep), Fast Wide (mode 2,
    // fast+very deep: the aggressive whooshing phase), Random Drift (mode 3,
    // the wandering S&H phase). The zero-seed law means every preset carries
    // ALL 5 phaser params with phaserMode FIRST (the juneChorus/uniMod rule);
    // no mode ever moves a knob, so the captured dials ARE what runs.
    struct PhaserPreset {
      const char* name;
      double mode, rate, depth, feedback, tone;
    };
    static const PhaserPreset kPhaserPresets[] = {
        {"Shimmer",      0.0, 0.25, 0.35, 0.50, 0.50},
        {"Slow Swirl",   0.0, 0.45, 0.60, 0.58, 0.55},
        {"Deep Notch",   1.0, 0.40, 0.70, 0.68, 0.45},
        {"Reso Peak",    1.0, 0.55, 0.50, 0.92, 0.60},
        {"Fast Wide",    2.0, 0.70, 0.75, 0.62, 0.65},
        {"Random Drift", 3.0, 0.50, 0.60, 0.56, 0.50},
    };
    std::vector<t3k::presets::Preset> out;
    // Default row (the 2026-12-15 default-preset law): the EXACT fresh-insert
    // NSDMI (ChainBlock.h phaser fields) -- one click restores the fresh
    // state; applying never writes to the store. EXCLUDED from the pairwise
    // character-distinctness matrix (a defaults row is legitimately close to
    // gentle character rows). Key order mirrors presetCapture's phaser
    // branch.
    {
      t3k::presets::Preset pr;
      pr.name = "Default";
      pr.values = {
          {"phaserMode", 0.0},
          {"phaserRate", 0.5},
          {"phaserDepth", 0.55},
          {"phaserFeedback", 0.5},
          {"phaserTone", 0.6},
      };
      out.push_back(std::move(pr));
    }
    for (const auto& p : kPhaserPresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"phaserMode", p.mode},
          {"phaserRate", p.rate},
          {"phaserDepth", p.depth},
          {"phaserFeedback", p.feedback},
          {"phaserTone", p.tone},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "autowah") {
    // The 6 factory auto-wah rows: Default (the exact fresh-insert NSDMI, the
    // 2026-12-15 default-preset law) + 5 character rows -- Funk Swell (Vowel,
    // Up, mid sensitivity, moderate ~200 ms release: the funky swell), Talker
    // (Vowel, Up, high sensitivity, fast ~5 ms attack, short ~50 ms release:
    // the articulate vowel talk), Deep Dive (Throat, Down, low ~1.5 kHz max:
    // the dark suck-down), Static Quack (Quack, Up: the fixed-position funk
    // cluck -- the mode's 400 Hz resting floor IS the static vowel), Cathedral
    // Bloom (Swell, Up, long ~550 ms release, high ~3.8 kHz max: the auto
    // bloom). The zero-seed law means every preset carries ALL 8 auto-wah
    // params with autowahMode FIRST + autowahDirection SECOND (the
    // juneChorus/uniMod rule extended to the second discrete axis); no mode
    // or direction ever moves a knob, so the captured dials ARE what runs.
    // All faces are real-unit positions inside the engine clamps (the log
    // face laws: attack 1..100 ms, release 20..800 ms, min 120..1200 Hz, max
    // 800..5000 Hz, Q 0.7..12).
    struct AutoWahPreset {
      const char* name;
      double mode, direction, sensitivity, attack, release,
          minFreq, maxFreq, resonance;
    };
    static const AutoWahPreset kAutoWahPresets[] = {
        // name,            mode dir sens  atk   rel   minF  maxF  res
        {"Funk Swell",      0.0, 0.0, 0.55, 0.50, 0.625, 0.35, 0.65, 0.62},
        {"Talker",          0.0, 0.0, 0.85, 0.35, 0.25,  0.40, 0.60, 0.68},
        {"Deep Dive",       1.0, 1.0, 0.50, 0.60, 0.85,  0.25, 0.35, 0.45},
        {"Static Quack",    2.0, 0.0, 0.60, 0.40, 0.30,  0.30, 0.55, 0.72},
        {"Cathedral Bloom", 3.0, 0.0, 0.65, 0.65, 0.90,  0.45, 0.85, 0.50},
    };
    std::vector<t3k::presets::Preset> out;
    // Default row (the 2026-12-15 default-preset law): the EXACT fresh-insert
    // NSDMI (ChainBlock.h autowah fields) -- one click restores the fresh
    // state; applying never writes to the store. EXCLUDED from the pairwise
    // character-distinctness matrix (a defaults row is legitimately close to
    // gentle character rows). Key order mirrors presetCapture's autowah
    // branch (mode FIRST, direction SECOND).
    {
      t3k::presets::Preset pr;
      pr.name = "Default";
      pr.values = {
          {"autowahMode", 2.0},  // Quack -- the 2026-12-15 audition ruling; the row stays BYTE-EXACT to the fresh-insert NSDMI
          {"autowahDirection", 0.0},
          {"autowahSensitivity", 0.60},
          {"autowahAttack", 0.5},
          {"autowahRelease", 0.4621316888892222},
          {"autowahMinFreq", 0.4259687322722811},
          {"autowahMaxFreq", 0.6431664947275296},
          {"autowahResonance", 0.7560699358096267},
      };
      out.push_back(std::move(pr));
    }
    for (const auto& p : kAutoWahPresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"autowahMode", p.mode},
          {"autowahDirection", p.direction},
          {"autowahSensitivity", p.sensitivity},
          {"autowahAttack", p.attack},
          {"autowahRelease", p.release},
          {"autowahMinFreq", p.minFreq},
          {"autowahMaxFreq", p.maxFreq},
          {"autowahResonance", p.resonance},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "bbdChorus") {
    // The 3 factory bbdChorus presets (the 2026-12 mode wave): Default = the
    // engine defaults (mode 0, the bit-identical reference law), Ensemble =
    // mode 1 + character dials (depth up so the static spread swells, regen a
    // touch for body), Warm = mode 6 + character dials (regen up -- the mode's
    // floor is 0.3 and Regen overlays it --; the warm saturation + warmth
    // filter are engine-internal, so the LPF stays at the factory 0.40 -- the
    // 2026-12-14 AA-audibility default raise). The zero-seed law means every
    // preset carries ALL 16 bbdChorus params with bbdChorusMode FIRST (the
    // juneChorus rule); no mode ever moves a knob, so the captured
    // dials ARE what runs. Key order mirrors presetCapture's bbdChorus branch.
    struct BbdChorusPreset {
      const char* name;
      double mode, depth, regen, lpfFreq;
    };
    static const BbdChorusPreset kBbdChorusPresets[] = {
        {"Default",  0.0, 0.50, 0.08, 0.40},
        {"Ensemble", 1.0, 0.70, 0.12, 0.40},
        {"Warm",     6.0, 0.50, 0.35, 0.40},
    };
    std::vector<t3k::presets::Preset> out;
    for (const auto& p : kBbdChorusPresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"bbdChorusMode", p.mode},
          {"bbdChorusMix", 0.5},
          {"bbdChorusDelay", 0.12},
          {"bbdChorusRegen", p.regen},
          {"bbdChorusStages", 0.25},
          {"bbdChorusWave", 0.0},
          {"bbdChorusSlowRate", 0.35},
          {"bbdChorusFastRate", 0.3},
          {"bbdChorusDepth", p.depth},
          {"bbdChorusDetune", 0.0},
          {"bbdChorusAA", 0.4},
          {"bbdChorusLpfFreq", p.lpfFreq},
          {"bbdChorusLpfQ", 0.65},
          {"bbdChorusWidth", 0.5},
          {"bbdChorusClarity", 0.0},
          {"bbdChorusClean", 1.0},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "c1Chorus") {
    // The 4 factory c1Chorus presets: Default = the BYTE-EXACT fresh-insert
    // state (the 2026-12-15 default-preset law: level 0.5, mode 0, intensity
    // 0.5, vibDepth 0.5, vibRate 0.5, stereoSpread 1, block mix 0.5), Classic
    // = the subtle ensemble (low intensity, spread ON), Ensemble = the wide
    // wash (high intensity, spread OFF), Spin = the 2026-12 eight-mode wave's
    // quadrature vibrato (mode 5 -- the dry is muted, so the audition is the
    // pure modulated wet; the row could NOT be named "Ensemble": the mode-0
    // wash row above already carries that name). The zero-seed law: every row
    // carries ALL params (incl. the block mix) with c1ChorusMode FIRST (the
    // bbdChorus rule); no mode ever moves a knob, so the captured dials ARE
    // what runs. Key order mirrors presetCapture's c1Chorus branch.
    struct C1Preset {
      const char* name;
      double mode, level, intensity, vibDepth, vibRate, spread;
    };
    static const C1Preset kC1ChorusPresets[] = {
        {"Default",  0.0, 0.5, 0.50, 0.5, 0.50, 1.0},
        {"Classic",  0.0, 0.5, 0.25, 0.3, 0.40, 1.0},
        {"Ensemble", 0.0, 0.5, 0.85, 0.6, 0.55, 0.0},
        {"Spin",     5.0, 0.5, 0.50, 0.7, 0.40, 1.0},
    };
    std::vector<t3k::presets::Preset> out;
    for (const auto& p : kC1ChorusPresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"c1ChorusMode", p.mode},
          {"c1ChorusLevel", p.level},
          {"c1ChorusIntensity", p.intensity},
          {"c1ChorusVibDepth", p.vibDepth},
          {"c1ChorusVibRate", p.vibRate},
          {"c1ChorusStereoSpread", p.spread},
          {"mix", 0.5},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "tapeEcho") {
    // The 2 factory tapeEcho rows: Default = the EXACT fresh-insert NSDMI
    // (the 2026-12-15 default-preset law -- the row was named "Fresh" and
    // DIVERGED from the NSDMI on wow 0.15 vs 0.25 + treble 0.6 vs 0.5; both
    // values re-cut to the NSDMI and the row renamed -- the clean-new-tape
    // character IS the factory state), Vintage = the worn transport (Old
    // tape, hum bed, deep wow). Both carry ALL 27 tape params
    // + tapeEchoMode 0 FIRST (the mode key leads because the setter can
    // re-seed on a live transition -- the ocean/spring precedent). Key order
    // mirrors presetCapture's tapeEcho branch (ChainBlock packer order).
    struct TapePreset {
      const char* name;
      double age, noise, hum, wow, treble;
    };
    static const TapePreset kTapePresets[] = {
        {"Default", 0.0, 0.0,  0.0, 0.25, 0.5},
        {"Vintage", 2.0, 0.5,  1.0, 0.5,  0.35},
    };
    std::vector<t3k::presets::Preset> out;
    for (const auto& p : kTapePresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"tapeEchoMode", 0.0},
          {"tapeEchoHead1", 1.0},
          {"tapeEchoHead2", 0.0},
          {"tapeEchoHead3", 0.0},
          {"tapeEchoRev", 0.0},
          {"tapeEchoRate", 0.5},
          {"tapeEchoIntensity", 0.3},
          {"tapeEchoInput", 0.8},
          {"tapeEchoRecord", 1.0},
          {"tapeEchoAge", p.age},
          {"tapeEchoNoise", p.noise},
          {"tapeEchoHum", p.hum},
          {"tapeEchoWow", p.wow},
          {"tapeEchoBass", 0.5},
          {"tapeEchoTreble", p.treble},
          {"tapeEchoEchoLevel", 0.7},
          {"tapeEchoReverbLevel", 0.5},
          {"tapeEchoSpring", 1.0},
          {"tapeEchoSync", 0.0},
          {"tapeEchoEchoPan", 0.5},
          {"tapeEchoReverbPan", 0.5},
          {"tapeEchoDwell", 0.7},
          {"tapeEchoSpringSize", 0.8},
          {"tapeEchoSpringDecay", 0.8},
          {"tapeEchoSpringDark", 0.65},
          {"tapeEchoSpringDiffuse", 0.6},
          {"tapeEchoWidth", 0.5},
          {"tapeEchoDetune", 0.5},
          {"tapeEchoPingPong", 0.0},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "studioreverb") {
    // The 2026-12-15 default-preset law wave: studioreverb had NO factory
    // branch, so openPresetMenu's empty-table early-return made its revealed
    // Presets button a dead no-op -- even the user's SAVED presets could not
    // load. This single "Default" row (the exact fresh-insert NSDMI, all 13
    // captured keys) makes the button functional for the factory row + the
    // user presets. modRate/modDepth call the SAME t3k::ui::srverbVoice0Mod*01()
    // forwarders the ChainItem NSDMI seeds from (ChainState.h:472-473 /
    // ChainState.cpp:18-19) -- a hardcoded literal would drift if the srverb
    // factory table ever moves (the ChainState.h stale-literal warning).
    // Key order mirrors presetCapture's studioreverb branch.
    t3k::presets::Preset pr;
    pr.name = "Default";
    pr.values = {
        {"studioReverbMode", 0.0},
        {"studioReverbDecay", 0.5},
        {"studioReverbPre", 0.2},
        {"studioReverbSize", 0.5},
        {"studioReverbDiffusion", 0.5},
        {"studioReverbLoCut", 0.0},
        {"studioReverbHiCut", 1.0},
        {"studioReverbTone", 0.5},
        {"studioReverbWidth", 0.5},
        {"studioReverbModRate", srverbVoice0ModRate01()},
        {"studioReverbModDepth", srverbVoice0ModDepth01()},
        {"studioReverbDuck", 0.0},
        {"studioReverbSpace", 1.0},
    };
    return {std::move(pr)};
  }
  if (kind == "fetCompressor") {
    // The 6 factory FET presets, BUILT from the engine's pinned table
    // (FetCompressor::presetName/presetForMode -- never re-hardcode the
    // Preset11 values here; the engine is the single source). Each row's
    // values mirror presetCapture's fetCompressor branch, with the fetPreset
    // LABEL led: the generic openPresetMenu apply writes row values in
    // order, so leading with fetPreset is how each factory row's onSelect
    // also writes setBlockParam(id, "fetPreset", p) -- keeping the persisted
    // factory identity in sync (the fetPreset branch only records the int
    // and pushes nothing, so leading with it is order-safe; this matches the
    // retired type-line menu's push order). Then the 11 control keys in
    // capture order: fetRatio FIRST + fetThreshold SECOND (the re-base law
    // -- Pump's 3/9 threshold is the discriminator), then attack..sat.
    // fetMode/fetDetect stay off the preset axis (the axes are independent).
    // The blurbs have no home in this table (Preset carries no help field;
    // openPresetMenu sets the shared "Built-in preset: loads this program's
    // control settings" help on every factory row) -- they ride the gallery
    // tile's preset popup only.
    std::vector<t3k::presets::Preset> out;
    for (int p = 0; p < FetCompressor::kNumPresets; ++p) {
      const auto pr = FetCompressor::presetForMode(p);
      t3k::presets::Preset row;
      row.name = juce::String(FetCompressor::presetName(p));
      row.values = {
          {"fetPreset", (double)p},
          {"fetRatio", pr.ratio},
          {"fetThreshold", pr.threshold},
          {"fetAttack", pr.attack},
          {"fetRelease", pr.release},
          {"fetSag", pr.sag},
          {"fetScHp", pr.scHp},
          {"fetScLp", pr.scLp},
          {"fetBody", pr.body},
          {"fetMid", pr.mid},
          {"fetPresence", pr.presence},
          {"fetSat", pr.sat},
      };
      out.push_back(std::move(row));
    }
    return out;
  }
  if (kind == "stress8") {
    // The Stress-8 factory set: Default (the exact fresh-insert NSDMI -- the
    // 2026-12-15 default-preset law) + five playing positions (Vocal Comp /
    // Drum Bus / Slow Opto / Nuke Limit / Grit Rhythm / Clean Lift -- six
    // named rows under Default). Names are product language only. Key order
    // mirrors presetCapture's stress8 branch (the mode axis leads). Applying
    // a row drives every value through setBlockParam; the engine's setParams
    // is stateless per call, so there is no re-seed law to order around.
    struct Stress8Preset {
      const char* name;
      double audioMode, dynamicsMode;
      double inputTrim, inputGain, threshold, attack, release, ratio;
      double detectorMode, hpf, makeup;
      double eqLowGain, eqLowFreq, eqMidGain, eqMidFreq, eqMidQ;
      double eqHighGain, eqHighFreq;
    };
    static const Stress8Preset kStress8Presets[] = {
        // Default: the EXACT fresh-insert NSDMI (the 2026-12 input redesign:
        // trim 0 dB centre, drive +14 dB, thr -18 dBFS, makeup 0, HPF Off,
        // EQ flat, 1:1; both mode axes at their first entry).
        {"Default",     0.0, 0.0, 0.5, stress8::kS8GainDefaultFace, 0.55, 0.50, 0.50, 0.0, 0.0, 0.00, 0.50,
                        0.465, 0.50, 0.500, 0.143, 0.50, 0.667},
        // Vocal Comp: 4:1 over -20 dBFS, SC HPF detection, a ~90 Hz HPF, a
        // gentle low cut + presence lift.
        {"Vocal Comp",  0.0, 0.0, 0.5, 0.00, 0.50, 0.45, 0.55, 3.0, 1.0, 0.467, 0.55,
                        0.45, 0.465, 0.500, 0.500, 0.143, 0.55, 0.667},
        // Drum Bus: 10:1 over -16 dBFS, band-emphasised detection, a ~35 Hz
        // HPF, flat EQ -- the glue position.
        {"Drum Bus",    0.0, 0.0, 0.5, 0.10, 0.60, 0.60, 0.45, 5.0, 2.0, 0.174, 0.50,
                        0.50, 0.465, 0.500, 0.500, 0.143, 0.50, 0.667},
        // Slow Opto: the 10:1 dual-stage release at its slowest, a deep
        // threshold, a touch of low lift.
        {"Slow Opto",   0.0, 0.0, 0.5, 0.00, 0.45, 0.75, 0.70, 5.0, 0.0, 0.069, 0.52,
                        0.55, 0.465, 0.500, 0.500, 0.143, 0.50, 0.667},
        // Nuke Limit: brickwall over -30 dBFS, both detector shapes, hot
        // drive -- the limiter position.
        {"Nuke Limit",  0.0, 0.0, 0.5, 0.15, 0.25, 0.20, 0.35, 7.0, 3.0, 0.252, 0.45,
                        0.50, 0.465, 0.500, 0.500, 0.143, 0.50, 0.667},
        // Grit Rhythm: 3:1 into Dist 2 with a presence peak -- the drive bus.
        {"Grit Rhythm", 1.0, 0.0, 0.5, 0.20, 0.60, 0.40, 0.50, 2.0, 0.0, 0.341, 0.50,
                        0.50, 0.465, 0.550, 0.500, 0.143, 0.50, 0.667},
        // Clean Lift: gentle 2:1 with a ~130 Hz HPF and a positive makeup --
        // the transparent lift.
        {"Clean Lift",  0.0, 0.0, 0.5, 0.00, 0.70, 0.50, 0.50, 1.0, 1.0, 0.581, 0.60,
                        0.55, 0.465, 0.500, 0.500, 0.143, 0.55, 0.667},
    };
    std::vector<t3k::presets::Preset> out;
    for (const auto& p : kStress8Presets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"stress8AudioMode", p.audioMode},
          {"stress8DynamicsMode", p.dynamicsMode},
          {"stress8InputTrim", p.inputTrim},
          {"stress8InputGain", p.inputGain},
          {"stress8Threshold", p.threshold},
          {"stress8Attack", p.attack},
          {"stress8Release", p.release},
          {"stress8Ratio", p.ratio},
          {"stress8DetectorMode", p.detectorMode},
          {"stress8Hpf", p.hpf},
          {"stress8OutputGain", p.makeup},
          {"stress8EqLowGain", p.eqLowGain},
          {"stress8EqLowFreq", p.eqLowFreq},
          {"stress8EqMidGain", p.eqMidGain},
          {"stress8EqMidFreq", p.eqMidFreq},
          {"stress8EqMidQ", p.eqMidQ},
          {"stress8EqHighGain", p.eqHighGain},
          {"stress8EqHighFreq", p.eqHighFreq},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "ampspring") {
    // The Amp Spring factory set: Default (the exact fresh-insert NSDMI --
    // the 2026-12-15 default-preset law: Surf tank, Verb mode, the quiet /
    // unity operating point) + one character row per remaining tank model
    // (Zing / Drone / Clank / Bark / Glint / Tick / Tink -- the
    // eight-model tank axis fully exercised; Default carries Surf)
    // + one Ducked row exercising
    // the Duck mix mode (the oceanReverb/springReverb one-row-per-mode
    // precedent). Names are product language only. Key order mirrors
    // presetCapture's ampspring branch (the mode axes lead). Applying a row
    // drives every value through setBlockParam; the engine's setParams is
    // stateless per call, so there is no re-seed law to order around.
    struct AmpSpringPreset {
      const char* name;
      double model, mixMode;
      double drive, hpf, lpf, preampType, predelay;  // drive = the In face
      // (bipolar -24..+24 dB, 0.5 = 0 dB); the old unipolar rows were
      // remapped affinely (f' = 0.5 + f/2) so every character keeps its
      // designed dB under the new law.
      double tension, decay, excitation, width, ducking, mid, presence, volume;
      double modRate, modDepth;  // the mod wave: every factory row keeps the
                                 // mod OFF (0/0) -- it is an additive user
                                 // control, not part of any character voice
    };
    static const AmpSpringPreset kAmpSpringPresets[] = {
        // Default: the EXACT fresh-insert NSDMI (ChainBlock.h ampSpring
        // fields): Surf tank, Verb, In centred (0 dB clean), both filters
        // Off (hpf 0 / lpf 1), Clean preamp (the factory voice), no
        // pre-delay, mid tension/decay, the factory excitation (0.35),
        // widest image, no ducking, mid bell centred (0 dB), no presence,
        // volume centred.
        {"Default",  7.0, 1.0,  0.50, 0.00, 1.00, 2.0, 0.000,
                     0.50, 0.50, 0.35, 1.00, 0.00, 0.50, 0.00, 0.50,
                     0.00, 0.00},
        // Zing: the bright, quick original voice at the neutral position
        // (the pre-Surf fresh-insert tank, kept as a character row).
        {"Zing",     0.0, 1.0,  0.50, 0.00, 1.00, 2.0, 0.000,
                     0.50, 0.50, 0.35, 1.00, 0.00, 0.50, 0.00, 0.50,
                     0.00, 0.00},
        // Drone: the dark, dense position -- a ~100 Hz HPF keeping the bottom
        // clear, an open low-pass, medium tension and decay.
        {"Drone",     1.0, 1.0,  0.50, 0.44, 0.80, 0.0, 0.050,
                     0.65, 0.45, 0.25, 1.00, 0.00, 0.50, 0.25, 0.50,
                     0.00, 0.00},
        // Clank: the ringing-mid position -- low tension, a long tail, a
        // ~2.8 kHz low-pass, no presence lift.
        {"Clank",    2.0, 1.0,  0.55, 0.00, 0.55, 0.0, 0.125,
                     0.35, 0.60, 0.15, 0.85, 0.00, 0.50, 0.00, 0.50,
                     0.00, 0.00},
        // Bark: the honky, aggressive position -- Germ preamp, In boosted
        // into the tank (+9.6 dB), a ~126 Hz HPF barking the midrange.
        {"Bark",     3.0, 1.0,  0.70, 0.50, 0.70, 1.0, 0.050,
                     0.60, 0.50, 0.35, 0.90, 0.00, 0.50, 0.35, 0.45,
                     0.00, 0.00},
        // Glint: the bright, tight, lively Zing position -- a ~88 Hz HPF
        // keeping the bottom clear, an open ~8 kHz low-pass, medium tension
        // and decay, and enough excitation for the springy tail.
        {"Glint",    4.0, 1.0,  0.575, 0.40, 0.80, 0.0, 0.050,
                     0.45, 0.45, 0.30, 0.90, 0.00, 0.50, 0.20, 0.50,
                     0.00, 0.00},
        // Tick: the light, tight Drone position -- a ~126 Hz HPF keeping the
        // bottom clear, an open ~10 kHz low-pass, higher tension, a short
        // decay (the light foot) and excitation for the spring.
        {"Tick",     5.0, 1.0,  0.50, 0.50, 0.85, 0.0, 0.025,
                     0.65, 0.35, 0.35, 1.00, 0.00, 0.50, 0.35, 0.50,
                     0.00, 0.00},
        // Tink: the bright, tight Clank position -- the ringing mid kept,
        // a ~50 Hz HPF, an open ~8 kHz low-pass for the top, loose tension,
        // a longer tail and excitation for the springy ring.
        {"Tink",    6.0, 1.0,  0.50, 0.25, 0.80, 0.0, 0.075,
                     0.40, 0.55, 0.30, 0.95, 0.00, 0.50, 0.30, 0.50,
                     0.00, 0.00},
        // Ducked: the Duck position -- a long Zing tail that drops under
        // sustained playing (65% duck depth) and blooms in the gaps.
        {"Ducked",   0.0, 2.0,  0.55, 0.20, 0.75, 0.0, 0.150,
                     0.50, 0.70, 0.20, 1.00, 0.65, 0.50, 0.15, 0.50,
                     0.00, 0.00},
    };
    std::vector<t3k::presets::Preset> out;
    for (const auto& p : kAmpSpringPresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"ampSpringModel", p.model},
          {"ampSpringMixMode", p.mixMode},
          {"ampSpringDrive", p.drive},
          {"ampSpringHpf", p.hpf},
          {"ampSpringLpf", p.lpf},
          {"ampSpringPreampType", p.preampType},
          {"ampSpringPredelay", p.predelay},
          {"ampSpringTension", p.tension},
          {"ampSpringDecay", p.decay},
          {"ampSpringExcitation", p.excitation},
          {"ampSpringWidth", p.width},
          {"ampSpringDucking", p.ducking},
          {"ampSpringMid", p.mid},
          {"ampSpringPresence", p.presence},
          {"ampSpringVolume", p.volume},
          {"ampSpringModRate", p.modRate},
          {"ampSpringModDepth", p.modDepth},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind == "eptape") {
    // The EP Tape factory set: Default (the exact fresh-insert NSDMI -- the
    // 2026-12-15 default-preset law: Echo mode, Early preamp, the 270 ms /
    // no-feedback / quiet operating point) + five character rows (Slap /
    // Dub / Loop / Worn / Colour -- the SoundOnSound + Off modes each get a
    // row, the Late preamp is exercised by Colour) + seven APPENDED character-
    // mode rows (Studio / Vintage / Worn Tape / Slapback / Dub Wash / Cosmic /
    // Punch -- one row per appended mode int, the names qualified
    // where the classic set already owns Slap / Dub / Worn). Names are
    // product language only. Key order mirrors
    // presetCapture's eptape branch (the two discrete axes lead). Every row
    // carries ALL params (the zero-seed law). Applying a row drives every
    // value through setBlockParam; the engine's setParams is stateless per
    // call, so there is no re-seed law to order around.
    struct EpTapePreset {
      const char* name;
      double mode, preampType;
      double delay, sustain, record, volume;
      double bass, treble, varispeed;
      double noise, ducking, age;
      double inGain, outGain, mix;
      double mid, wow, flutter;
      double head1, head2, head3;
    };
    static const EpTapePreset kEpTapePresets[] = {
        // Default: the EXACT fresh-insert NSDMI (ChainBlock.h eptape fields
        // via the eptape:: constants -- byte-exact by construction): Echo
        // mode, Early preamp, 270 ms, no feedback, -3 dB record, full echo
        // volume, tone centred, the 6.2 IPS factory speed, silent bed, no
        // ducking, freshly aligned tape, trims centred, half wet.
        {"Default", (double)eptape::kEpModeDefault,
                    (double)eptape::kEpPreampTypeDefault,
                    eptape::kEpDelayDefaultFace, eptape::kEpSustainDefaultFace,
                    eptape::kEpRecordDefaultFace, eptape::kEpVolumeDefaultFace,
                    eptape::kEpBassDefaultFace, eptape::kEpTrebleDefaultFace,
                    eptape::kEpVarispeedDefaultFace, eptape::kEpNoiseDefaultFace,
                    eptape::kEpDuckingDefaultFace, eptape::kEpAgeDefaultFace,
                    eptape::kEpInDefaultFace, eptape::kEpOutDefaultFace,
                    eptape::kEpMixDefaultFace, eptape::kEpMidDefaultFace,
                    eptape::kEpWowDefaultFace, eptape::kEpFlutterDefaultFace,
                    eptape::kEpHead1Default, eptape::kEpHead2Default,
                    eptape::kEpHead3Default},
        // Slap: the bright studio slapback -- ~90 ms, no feedback, the tone
        // lifted a touch, the tape fresh. Single head (the slap IS the base
        // echo; extra heads would space copies past the slap character).
        {"Slap",    0.0, 0.0,  0.054, 0.00, 0.707, 1.00,
                    0.55, 0.60, 0.26666666666666666, 0.00, 0.00, 0.85,
                    0.50, 0.50, 0.50, 0.50, 1.00, 0.25, 1.0, 0.0, 0.0},
        // Dub: the long regenerating echo -- ~600 ms, sustain past half (the
        // repeats bloom and decay), the tone darkened, a whisper of bed.
        // H1+H2: the 1.9x ensemble pair doubles the repeat spacing without
        // crowding the long tail.
        {"Dub",     0.0, 0.0,  0.400, 0.45, 0.80, 0.90,
                    0.60, 0.35, 0.22, 0.05, 0.00, 0.60,
                    0.50, 0.50, 0.50, 0.50, 1.00, 0.30, 1.0, 1.0, 0.0},
        // Loop: the SoundOnSound topology -- the wet return writes into the
        // ~20 s loop; sustain not operative (carried at the factory face).
        // Heads ride the main echo path only (the SOS loop is separate), so
        // the row carries the factory single-head routing.
        {"Loop",    2.0, 0.0,  0.230, 0.00, 0.85, 1.00,
                    0.50, 0.55, 0.26666666666666666, 0.00, 0.00, 0.70,
                    0.50, 0.50, 0.50, 0.50, 1.00, 0.25, 1.0, 0.0, 0.0},
        // Worn: the well-used machine -- a slow, draggy tape speed, dark
        // tone, a worn (wobbly) transport, the noise/hum bed up. All three
        // heads: the full ensemble spread is the worn-machine character.
        {"Worn",    0.0, 0.0,  0.180, 0.20, 0.65, 0.95,
                    0.35, 0.30, 0.12, 0.25, 0.00, 0.15,
                    0.50, 0.50, 0.50, 0.50, 1.00, 0.60, 1.0, 1.0, 1.0},
        // Colour: the Off mode -- the delay out of the circuit, the Late
        // preamp + tape colour only (the record write gated off). The heads
        // are inert there (no read); the row carries the factory routing.
        {"Colour",  1.0, 1.0,  0.174, 0.00, 0.707, 1.00,
                    0.50, 0.50, 0.26666666666666666, 0.00, 0.00, 0.90,
                    0.55, 0.50, 0.50, 0.50, 1.00, 0.25, 1.0, 0.0, 0.0},
        // --- The modes wave: one row per appended character mode (3-8). ---
        // Studio: the factory faces -- the voicing itself carries the
        // clean / modern / wideband character.
        {"Studio",  3.0, 0.0,  0.174, 0.30, 0.707, 1.00,
                    0.50, 0.50, 0.26666666666666666, 0.00, 0.00, 1.00,
                    0.50, 0.50, 0.50, 0.50, 1.00, 0.25, 1.0, 0.0, 0.0},
        // Vintage: a slightly aged, darker machine (the voicing adds the
        // wear character on top).
        {"Vintage", 4.0, 0.0,  0.174, 0.30, 0.707, 1.00,
                    0.58, 0.42, 0.26666666666666666, 0.05, 0.00, 0.75,
                    0.50, 0.50, 0.50, 0.50, 1.00, 0.30, 1.0, 0.0, 0.0},
        // Worn Tape: the damaged-tape row -- aged, dark, a lifted bed, the
        // full head ensemble (the mode's jitter/dropout/hiss voicing on top).
        {"Worn Tape", 5.0, 0.0,  0.180, 0.25, 0.65, 0.95,
                    0.55, 0.35, 0.26666666666666666, 0.20, 0.00, 0.35,
                    0.50, 0.50, 0.50, 0.50, 1.00, 0.50, 1.0, 1.0, 1.0},
        // Slapback: the tight / bright / short-throw row -- ~90 ms, no
        // feedback, the top lifted (the mode's fresh-transport voicing on
        // top; distinct from the classic Slap row's Echo-mode faces).
        {"Slapback", 6.0, 0.0,  0.054, 0.00, 0.707, 1.00,
                    0.45, 0.62, 0.26666666666666666, 0.00, 0.00, 1.00,
                    0.50, 0.50, 0.50, 0.50, 0.50, 0.25, 1.0, 0.0, 0.0},
        // Dub Wash: the deep / dark / max-feedback row -- ~600 ms, sustain
        // past half, the tone darkened (the mode's loop-gain voicing on top;
        // distinct from the classic Dub row's Echo-mode faces).
        {"Dub Wash", 7.0, 0.0,  0.400, 0.55, 0.80, 0.90,
                    0.65, 0.30, 0.22, 0.05, 0.00, 0.85,
                    0.50, 0.50, 0.50, 0.50, 1.00, 0.30, 1.0, 1.0, 0.0},
        // Cosmic: the ambient cosmic-echo row -- heavy wobble, a lifted bed,
        // the full ensemble (the mode's wow/flutter/noise voicing on top).
        {"Cosmic",  8.0, 0.0,  0.300, 0.45, 0.75, 1.00,
                    0.55, 0.45, 0.24, 0.25, 0.00, 0.60,
                    0.50, 0.50, 0.50, 0.50, 1.00, 0.60, 1.0, 1.0, 1.0},
        // Punch: the mid-forward / snappy / tight-decay row -- ~180 ms,
        // moderate feedback, the tone centred (the mode's mid bell + the
        // in-loop HF loss carry the character; the fresh tape keeps the
        // transport tight).
        {"Punch",   9.0, 0.0,  0.114, 0.35, 0.707, 1.00,
                    0.50, 0.50, 0.26666666666666666, 0.00, 0.00, 1.00,
                    0.50, 0.50, 0.50, 0.50, 1.00, 0.25, 1.0, 0.0, 0.0},
    };
    std::vector<t3k::presets::Preset> out;
    for (const auto& p : kEpTapePresets) {
      t3k::presets::Preset pr;
      pr.name = p.name;
      pr.values = {
          {"epTapeMode", p.mode},
          {"epTapePreampType", p.preampType},
          {"epTapeDelay", p.delay},
          {"epTapeSustain", p.sustain},
          {"epTapeRecord", p.record},
          {"epTapeVolume", p.volume},
          {"epTapeBass", p.bass},
          {"epTapeTreble", p.treble},
          {"epTapeVarispeed", p.varispeed},
          {"epTapeNoise", p.noise},
          {"epTapeDucking", p.ducking},
          {"epTapeAge", p.age},
          {"epTapeInGain", p.inGain},
          {"epTapeOutGain", p.outGain},
          {"epTapeMix", p.mix},
          {"epTapeMid", p.mid},
          {"epTapeWow", p.wow},
          {"epTapeFlutter", p.flutter},
          {"epTapeHead1", p.head1},
          {"epTapeHead2", p.head2},
          {"epTapeHead3", p.head3},
      };
      out.push_back(std::move(pr));
    }
    return out;
  }
  if (kind != "retroreverb") return {};
  std::vector<t3k::presets::Preset> out;
  for (const auto& p : kRetroPresets) {
    t3k::presets::Preset pr;
    pr.name = p.name;
    pr.values = {
        {"retroReverbMode", (double)p.mode},
        {"retroReverbDecay", p.decay},
        {"retroReverbPre", p.pre},
        {"retroReverbDiffusion", p.diffusion},
        {"retroReverbCrossover", p.crossover},
        {"retroReverbTreble", p.treble},
        {"retroReverbMid", p.mid},
        {"retroReverbBass", p.bass},
        {"retroReverbModRate", p.modRate},
        {"retroReverbModDepth", p.modDepth},
        {"retroReverbDirt", p.dirt},
        {"retroReverbWidth", p.width},
        {"retroReverbAlt", p.alt},
    };
    out.push_back(std::move(pr));
  }
  return out;
}

// A text-input content component for a preset name prompt (save + rename).
class PresetNameContent : public juce::Component {
public:
  PresetNameContent(const juce::String& initial, std::function<void(juce::String)> onOk)
      : onOk_(std::move(onOk)) {
    editor_.setText(initial);
    addAndMakeVisible(editor_);
    ok_.setButtonText("Save");
    ok_.onClick = [this] {
      const juce::String name = editor_.getText().trim();
      if (name.isNotEmpty()) onOk_(name);
      getTopLevelComponent()->exitModalState();
    };
    cancel_.setButtonText("Cancel");
    cancel_.onClick = [this] { getTopLevelComponent()->exitModalState(); };
    addAndMakeVisible(ok_);
    addAndMakeVisible(cancel_);
    setSize(280, 100);
  }
  void resized() override {
    editor_.setBounds(12, 12, 256, 24);
    ok_.setBounds(12, 58, 80, 28);
    cancel_.setBounds(188, 58, 80, 28);
  }
private:
  juce::TextEditor editor_;
  juce::TextButton ok_, cancel_;
  std::function<void(juce::String)> onOk_;
};
// Show a modal preset-name prompt (save + rename) via a DialogWindow.
void showPresetNameDialog(const juce::String& title, const juce::String& initial,
                          std::function<void(juce::String)> onOk) {
  auto* content = new PresetNameContent(initial, std::move(onOk));
  auto* dlg = new juce::DialogWindow(title, juce::Colour(0xff2b2b2b), false);
  dlg->setContentOwned(content, true);
  dlg->setResizeLimits(280, 136, 420, 200);
  dlg->centreWithSize(280, 136);
  dlg->setVisible(true);
  dlg->enterModalState(true, nullptr, true);
}
// A simple yes/no confirm dialog (preset delete).
class PresetConfirmContent : public juce::Component {
public:
  PresetConfirmContent(const juce::String& message, const juce::String& yesLabel,
                       std::function<void()> onYes)
      : onYes_(std::move(onYes)) {
    label_.setText(message, juce::NotificationType::dontSendNotification);
    addAndMakeVisible(label_);
    yes_.setButtonText(yesLabel);
    yes_.onClick = [this] {
      onYes_();
      getTopLevelComponent()->exitModalState();
    };
    no_.setButtonText("Cancel");
    no_.onClick = [this] { getTopLevelComponent()->exitModalState(); };
    addAndMakeVisible(yes_);
    addAndMakeVisible(no_);
    setSize(300, 100);
  }
  void resized() override {
    label_.setBounds(14, 12, 272, 40);
    yes_.setBounds(14, 60, 100, 28);
    no_.setBounds(186, 60, 100, 28);
  }
private:
  juce::Label label_;
  juce::TextButton yes_, no_;
  std::function<void()> onYes_;
};
void showPresetConfirmDialog(const juce::String& title, const juce::String& message,
                             std::function<void()> onYes,
                             const juce::String& yesLabel = "Delete") {
  auto* content = new PresetConfirmContent(message, yesLabel, std::move(onYes));
  auto* dlg = new juce::DialogWindow(title, juce::Colour(0xff2b2b2b), false);
  dlg->setContentOwned(content, true);
  dlg->setResizeLimits(300, 136, 420, 200);
  dlg->centreWithSize(300, 136);
  dlg->setVisible(true);
  dlg->enterModalState(true, nullptr, true);
}
// Two-column preset picker: factory presets in the left column, user presets
// in the right (rendered only when they exist), with a vertical divider
// between them. Reuses MenuRow for hover/click/help behaviour.
class PresetMenu : public Popover {
public:
  struct Entry {
    juce::String name;
    juce::String help;
    std::function<void()> onSelect;
  };
  PresetMenu(std::vector<Entry> factory, std::vector<Entry> user) {
    rowH_ = MenuRow::kContext.height;
    hasUser_ = !user.empty();
    for (auto& e : factory) addRow(std::move(e), factoryRows_);
    for (auto& e : user) addRow(std::move(e), userRows_);
    const int nF = (int)factoryRows_.size();
    const int nU = (int)userRows_.size();
    const int rows = juce::jmax(nF, hasUser_ ? nU : 0);
    const int w = kPad * 2 + colW_ + (hasUser_ ? colGap + colW_ : 0);
    const int h = kBorder * 2 + kPad * 2 + rows * rowH_;
    setSize(w, h);
  }
  void openAtPoint(juce::Component& context, juce::Point<int> point) {
    openAt(context, point.translated(6, 6));
  }
  void paint(juce::Graphics& g) override {
    auto box = getLocalBounds().toFloat();
    paint::fill(g, box, theme::kPanelCorner, theme::kPanelBg);
    paint::border(g, box, theme::kPanelCorner, theme::kBorder);
    if (hasUser_) {
      const int dx = kPad + colW_ + colGap / 2;
      g.setColour(theme::kBorder);
      g.drawLine(dx, kPad + 2, dx, getHeight() - kPad - 2);
    }
  }
  void resized() override {
    const int x0 = kPad;
    for (int i = 0; i < (int)factoryRows_.size(); ++i)
      factoryRows_[(size_t)i]->setBounds(x0, kPad + i * rowH_, colW_, rowH_);
    if (hasUser_) {
      const int x1 = kPad + colW_ + colGap;
      for (int i = 0; i < (int)userRows_.size(); ++i)
        userRows_[(size_t)i]->setBounds(x1, kPad + i * rowH_, colW_, rowH_);
    }
  }
private:
  void addRow(Entry e, std::vector<std::unique_ptr<MenuRow>>& out) {
    auto row = std::make_unique<MenuRow>(e.name, std::nullopt, MenuRow::kContext);
    row->setHelpText(e.help.isNotEmpty() ? e.help : help::text(help::Key::nodeMode));
    row->onClick = [this, cb = std::move(e.onSelect)] {
      close();
      if (cb) cb();
    };
    addAndMakeVisible(*row);
    out.push_back(std::move(row));
  }
  static constexpr int colW_ = 156;
  static constexpr int colGap = 10;
  static constexpr int kPad = 6;
  static constexpr int kBorder = 1;
  int rowH_ = 0;
  bool hasUser_ = false;
  std::vector<std::unique_ptr<MenuRow>> factoryRows_;
  std::vector<std::unique_ptr<MenuRow>> userRows_;
};
static std::unique_ptr<PresetMenu> s_presetMenu;
static void showPresetMenu(std::vector<PresetMenu::Entry> factory,
                           std::vector<PresetMenu::Entry> user,
                           juce::Component& anchor,
                           const juce::Point<int>& at) {
  if (auto* old = s_presetMenu.release()) {
    old->close();
    juce::MessageManager::callAsync([old] { delete old; });
  }
  s_presetMenu = std::make_unique<PresetMenu>(std::move(factory), std::move(user));
  s_presetMenu->openAtPoint(anchor, at);
}

}  // namespace

void NodeView::openPresetMenu() {
  const auto* b = model_.selectedId.empty()
                      ? nullptr
                      : services_.chain.state().findBlock(model_.selectedId);
  if (b == nullptr || !b->isEffect) return;
  const std::string kind = b->effectKind.toStdString();
  auto factory = presetFactoryTable(kind);
  if (factory.empty()) return;  // no preset support for this kind
  const std::string id = model_.selectedId;

  // Apply a preset: set every captured param on the block.
  auto apply = [this, id](const t3k::presets::Preset& p) {
    for (const auto& v : p.values)
      services_.chain.setBlockParam(id, v.param.toStdString(), v.value);
  };
  auto select = [this](const juce::String& name, bool isUser) {
    currentPresetName_ = name;
    currentPresetIsUser_ = isUser;
    updatePresetButtons();
  };

  std::vector<PresetMenu::Entry> f;
  for (const auto& p : factory) {
    PresetMenu::Entry e;
    e.name = p.name;
    e.help = "Built-in preset: loads this program's control settings";
    e.onSelect = [apply, select, p] { apply(p); select(p.name, false); };
    f.push_back(std::move(e));
  }
  std::vector<PresetMenu::Entry> u;
  for (const auto& p : t3k::presets::Store::load(juce::String(kind))) {
    PresetMenu::Entry e;
    e.name = p.name;
    e.help = "User preset: your saved control settings";
    e.onSelect = [apply, select, p] { apply(p); select(p.name, true); };
    u.push_back(std::move(e));
  }
  showPresetMenu(std::move(f), std::move(u), *strip_,
                 strip_->presetB().getLocalBounds().getTopLeft());
}

void NodeView::updatePresetButtons() {
  if (strip_ == nullptr) return;
  auto& st = *strip_;
  st.presetNameB().setButtonText(
      currentPresetName_.isNotEmpty() ? currentPresetName_ : "Default");
  st.presetNameB().setEnabled(currentPresetIsUser_);
  st.presetNameB().setAlpha(currentPresetIsUser_ ? 1.0f : theme::kDisabledOpacity);
  st.deletePresetB().setEnabled(currentPresetIsUser_);
  st.deletePresetB().setAlpha(currentPresetIsUser_ ? 1.0f : theme::kDisabledOpacity);
}

void NodeView::saveCurrentPreset() {
  const auto* b = model_.selectedId.empty()
                      ? nullptr
                      : services_.chain.state().findBlock(model_.selectedId);
  if (b == nullptr || !b->isEffect) return;
  const std::string kind = b->effectKind.toStdString();
  auto values = presetCapture(*b);
  if (values.empty()) return;
  // Default the name from the current preset: a factory preset's name +
  // " (User)", or the user preset's own name.
  const juce::String defaultName = currentPresetIsUser_
                                       ? currentPresetName_
                                       : (currentPresetName_.isNotEmpty()
                                              ? currentPresetName_ + " (User)"
                                              : "My Preset");
  showPresetNameDialog(
      "Save preset", defaultName,
      [this, kind, values](juce::String name) mutable {
        auto all = t3k::presets::Store::load(juce::String(kind));
        int idx = -1;
        for (int i = 0; i < (int)all.size(); ++i)
          if (all[i].name == name) { idx = i; break; }
        auto commit = [this, kind, all, idx, name, values] mutable {
          t3k::presets::Preset p;
          p.name = name;
          p.values = values;
          if (idx >= 0) all[idx] = std::move(p);
          else all.push_back(std::move(p));
          t3k::presets::Store::save(juce::String(kind), all);
          currentPresetName_ = name;
          currentPresetIsUser_ = true;
          updatePresetButtons();
        };
        if (idx >= 0) {
          // A user preset with this name exists: confirm before overwriting.
          // (A name matching a built-in is NOT a collision -- user presets
          // are stored independently of the factory list.)
          showPresetConfirmDialog(
              "Overwrite preset",
              "A user preset named \"" + name +
                  "\" already exists.\nOverwrite it?",
              commit, "Overwrite");
        } else {
          commit();
        }
      });
}

void NodeView::openPresetRename() {
  if (!currentPresetIsUser_) return;
  const auto* b = model_.selectedId.empty()
                      ? nullptr
                      : services_.chain.state().findBlock(model_.selectedId);
  if (b == nullptr) return;
  const std::string kind = b->effectKind.toStdString();
  const juce::String oldName = currentPresetName_;
  showPresetNameDialog(
      "Rename preset", oldName,
      [this, kind, oldName](juce::String newName) {
        auto all = t3k::presets::Store::load(juce::String(kind));
        for (auto& p : all)
          if (p.name == oldName) { p.name = newName; break; }
        t3k::presets::Store::save(juce::String(kind), all);
        currentPresetName_ = newName;
        updatePresetButtons();
      });
}

void NodeView::deleteCurrentPreset() {
  if (!currentPresetIsUser_) return;
  const auto* b = model_.selectedId.empty()
                      ? nullptr
                      : services_.chain.state().findBlock(model_.selectedId);
  if (b == nullptr) return;
  const std::string kind = b->effectKind.toStdString();
  const juce::String name = currentPresetName_;
  showPresetConfirmDialog(
      "Delete preset", "Delete \"" + name + "\"?\nThis cannot be undone.",
      [this, kind, name] {
        auto all = t3k::presets::Store::load(juce::String(kind));
        all.erase(std::remove_if(all.begin(), all.end(),
                                 [&](const t3k::presets::Preset& p) {
                                   return p.name == name;
                                 }),
                  all.end());
        t3k::presets::Store::save(juce::String(kind), all);
        currentPresetName_ = "Default";
        currentPresetIsUser_ = false;
        updatePresetButtons();
      });
}


// Menu opener for the strip's type line (multi-type reverb modes + the
// NAM Amp tone-stack library).
void NodeView::openTypeMenu() {
  const auto* b = model_.selectedId.empty()
                      ? nullptr
                      : services_.chain.state().findBlock(model_.selectedId);
  if (b == nullptr) return;
  const std::string id = model_.selectedId;
  if (b->isNamAmp) {
    // The full tone-stack dropdown: every amp circuit in the library,
    // in library order; the current one is marked.
    std::vector<ContextMenu::Item> items;
    for (int t = 0; t < AmpHeadToneStack::numToneStacks(); ++t) {
      const auto& ts = AmpHeadToneStack::toneStack(t);
      items.push_back({juce::String(ts.name), std::nullopt, help::Key::nodeMode,
                       [this, id, t] {
                         services_.chain.setBlockParam(id, "ampToneStackStyle",
                                                       (double)t);
                       },
                       false, nullptr, juce::String(ts.name)});
    }
    showStripMenu(std::move(items),
                 strip_->modeB().getLocalBounds().getBottomLeft(), 3, 156);
    return;
  }
  // (The fetCompressor type-line preset menu was retired: the factory
  // presets ride the shared preset bar -- presetFactoryTable's
  // fetCompressor rows -- and typeB_ stays hidden for FET, asserted in
  // refreshModeLine's first-chain fet branch.)
  if (b->effectKind != "reverb") return;
  const int m = juce::jlimit(0, Reverb::kNumModes - 1, b->reverbMode);
  const int n = Reverb::numTypes(m);
  if (n < 2) return;
  std::vector<ContextMenu::Item> items;
  for (int t = 0; t < n; ++t)
    items.push_back({juce::String(reverbTypeName(m, t)), std::nullopt,
                     help::Key::nodeMode,
                     [this, id, m, t] {
                       services_.chain.setBlockParam(
                           id, "reverbType" + juce::String(m), (double)t);
                     },
                     false,
                     nullptr,
                     reverbTypeBlurb(m, t)});
  showStripMenu(std::move(items), strip_->typeB().getLocalBounds().getTopLeft());
}

bool NodeView::stripShown() const {
  return strip_ != nullptr && strip_->isVisible();
}

// TileShot probes (m00896/m00806: strip-vs-gallery parity captures).
void NodeView::selectBlockForShot(const std::string& blockId) {
  model_.select(blockId);
  syncStrip();
  for (auto& c : cells_) c->repaint();
}

juce::StringArray NodeView::stripKnobLabelsForShot() const {
  juce::StringArray out;
  if (strip_ == nullptr || !strip_->isVisible()) return out;
  for (auto* k : strip_->knobs()) out.add(k->knobLabel());
  return out;
}

std::vector<juce::String> NodeView::stripKnobRectsForE2E(
    juce::Component* frame) const {
  std::vector<juce::String> out;
  if (strip_ == nullptr || !strip_->isVisible() || frame == nullptr) return out;
  const auto& knobs = strip_->knobs();
  const auto& values = strip_->values();
  for (size_t i = 0; i < knobs.size(); ++i) {
    if (!knobs[i]->isVisible()) continue;  // hidden tap buttons ride too
    const auto wb = frame->getLocalArea(knobs[i], knobs[i]->getBounds());
    const juce::String v = i < values.size() ? values[i] : juce::String();
    out.emplace_back(juce::String(knobs[i]->knobLabel()) + ";" +
                     juce::String(wb.getX()) + ";" + juce::String(wb.getY()) +
                     ";" + juce::String(wb.getWidth()) + ";" +
                     juce::String(wb.getHeight()) + ";" + v);
  }
  return out;
}

juce::Point<int> NodeView::cellCentreForShot(int cellIndex) const {
  if (cellIndex < 0 || cellIndex >= (int)cells_.size()) return juce::Point<int>{0, 0};
  return cells_[cellIndex]->getBounds().getCentre();
}

juce::String NodeView::dragStateForShot() const {
  // m01463: the testbed asserts the mid-drag INDICATORS are live — the
  // light-alpha clone (ghost_) and the computed drop target (g_dropTarget).
  if (dragCell_ == nullptr) return "idle";
  return juce::String("active ghost=") + juce::String(ghost_ != nullptr ? "true" : "false") +
         " target=" + juce::String(g_dropTarget) + " from=" +
         juce::String(dragFromCell_);
}

juce::String NodeView::convIrLabelForShot() const {
  if (strip_ == nullptr || !strip_->isVisible()) return "";
  auto& c = strip_->convIr();
  return juce::String(c.isVisible() ? "visible" : "hidden") + "|" + c.getText();
}

juce::String NodeView::ghostStateForShot() const {
  if (ghost_ == nullptr) return "none";
  const auto b = ghost_->getBounds();
  return juce::String("x=") + juce::String(b.getX()) + " y=" + juce::String(b.getY()) +
         " w=" + juce::String(b.getWidth()) + " h=" + juce::String(b.getHeight()) +
         " grab=(" + juce::String((int)grabOffset_.x) + "," +
         juce::String((int)grabOffset_.y) + ")";
}

const std::vector<ChainItem>& NodeView::laneForShot() const {
  return Model::laneOf(services_.chain.state());
}

juce::String NodeView::gridForE2E() const {
  // The view's centre in WINDOW coords so the script can recover the
  // grid's frame origin (it reports rowX_/rowY_/cellW_ view-local).
  const auto wc = getTopLevelComponent()->getLocalBounds().getCentre() -
                  getLocalBounds().getCentre();
  return juce::String("rowX=") + juce::String(rowX_) + " rowY=" + juce::String(rowY_) +
         " cellW=" + juce::String(cellW_) + " viewH=" + juce::String(getHeight()) +
         " viewW=" + juce::String(getWidth()) + " cx=" + juce::String((int)(wc.x)) +
         " cy=" + juce::String((int)(wc.y));
}

std::vector<juce::Point<int>> NodeView::cellCentresForE2E(juce::Component* frame) const {
  std::vector<juce::Point<int>> out;
  if (frame == nullptr) return out;
  // ALL visible cells, grid-slot order (fillCellsFrom maps lane[i] onto
  // cells_[i] occupied-first): c[i] is the centre of grid SLOT i, invariant
  // to which block sits there — so the e2e script can both read a block's
  // live position (c[0] = slot 0) AND target an EMPTY slot (c[5]/c[9] are
  // pressable: deepestAt hit-tests the real component under the cursor,
  // independent of this list). Empty slots render as dashed +/ghost cells.
  for (const auto& c : cells_) {
    if (c == nullptr || !c->isVisible()) continue;
    // getLocalArea(frame, cell, cellBounds): cell-local -> frame-local,
    // depth-proof (the cell's immediate parent is an inner lane container).
    out.push_back(frame->getLocalArea(c.get(), c->getLocalBounds()).getCentre());
  }
  return out;
}

void NodeView::beginDragFromShot(int fromCell, int toCell) {
  // m01463 screenshot path: drive a REAL drag (the same path a mouse
  // gesture uses) and hold the pointer over `toCell` so the clone ghost +
  // drop target + displacement cascade are all live for a snapshot.
  if (fromCell < 0 || fromCell >= (int)cells_.size() || toCell < 0 ||
      toCell >= (int)cells_.size())
    return;
  beginCellDrag(*cells_[fromCell], cells_[fromCell]->getLocalBounds().getCentre());
  // cellDragMove expects VIEW-local coordinates. Cells are direct children
  // of the view (NodeView::resized), so getBounds() IS view-local — no
  // conversion (the real path's e.eventComponent conversion collapses to
  // this for direct children — NodeView.cpp:237). Aim just left of the cell
  // centre: the slot math floors via roundToInt, and the exact centre of an
  // 84 px cell lands on the .5 boundary of the next slot.
  const auto cb = cells_[toCell]->getBounds();
  juce::Point<float> toView = cb.getTopLeft().toFloat() +
                              juce::Point<float>(cb.getWidth() * 0.4f, cb.getHeight() * 0.5f);
  cellDragMove(*cells_[fromCell], toView);
  repaint();
}

void NodeView::openModeMenuForShot() { openModeMenu(); }

void NodeView::openTypeMenuForShot() { openTypeMenu(); }

void NodeView::openAddMenuForShot(int cellIndex, int submenuIndex) {
  if (cellIndex < 0 || cellIndex >= (int)cells_.size()) return;
  cells_[cellIndex]->openMenuForShot(submenuIndex);
}

void NodeView::endDragFromShot() { cancelDrag(); }
// m05916-3 shot probe: the right-click-during-drag cancel path (same one
// NodeCell::mouseDown takes for a real popup press).
void NodeView::cancelDragFromShot() { cancelDrag(); }

void NodeView::hideStrip() {
  // The X (left of power) is the strip's ONLY close: clear the selection and
  // the strip follows. Turning a knob must never close it (refresh() now keeps
  // the selection across revisions).
  if (!model_.selectedId.empty()) model_.clearSelection(model_.selectedId);
  syncStrip();
  for (auto& c : cells_) c->repaint();
}

void NodeView::pullConvPreview(NodeStrip& st, const ChainItem& b) {
  // IR identity line above the waveform: the gallery tile's readout format
  // (name; real engine seconds + mono/stereo; file-missing warning). The
  // file's own name is not the truth for length, so the engine seconds win.
  const juce::String secondsText = (b.convSeconds > 0.0005)
      ? juce::String(b.convSeconds, 2) + juce::String(" s")
      : juce::String();
  const juce::String irTypeText =
      (b.convIrChannels == 1)
          ? juce::String(" Mono")
      : (b.convIrChannels == 2)
          ? juce::String(" Stereo")
          : juce::String();
  if (b.convIrLoaded && b.convIrName.isNotEmpty())
    st.convIr().setText(b.convIrName + juce::String(juce::CharPointer_UTF8 (" \u00B7 ")) +
                            secondsText + irTypeText,
                        juce::dontSendNotification);
  else if (b.convIrName.isNotEmpty())
    st.convIr().setText(juce::String(juce::CharPointer_UTF8 ("IR FILE MISSING \u2014 ")) +
                            b.convIrName,
                        juce::dontSendNotification);
  else
    st.convIr().setText(juce::String(), juce::dontSendNotification);
  // The filename line sits above the waveform — convIr_ starts hidden at
  // construction and pullConvPreview is the only place that reveals it
  // (m04356: the gallery tile shows "NAME · 4.98 s Stereo"; the strip must
  // match, not just set the text on an invisible label).
  st.convIr().setVisible(true);
  const auto v = services_.chain.convPreview(b.blockId);
  const auto* obj = v.getDynamicObject();
  if (obj == nullptr) {
    st.convPlot().clearEnvelope();
    st.convPlot().setFades((float)b.convFadeIn, (float)b.convFadeOut,
                           KernelPlot::fadeExponent(b.convInCurve),
                           KernelPlot::fadeExponent(b.convOutCurve));
    st.convPlot().setVisible(true);  // flat plot + Load IR visible (batch-3 item 6)
    st.repaint();
    return;
  }
  std::vector<float> envL, envR;
  const auto lVar = obj->getProperty("envL");
  const auto rVar = obj->getProperty("envR");
  if (lVar.isArray()) envL.reserve(lVar.size());
  if (rVar.isArray()) envR.reserve(rVar.size());
  for (int i = 0; i < lVar.size(); ++i) envL.push_back((float)lVar[i]);
  for (int i = 0; i < rVar.size(); ++i) envR.push_back((float)rVar[i]);
  const double sr = juce::jmax(1.0, (double)obj->getProperty("sampleRate"));
  st.convPlot().setEnvelope(envL, envR,
                            (double)juce::jmax(
                                1, (int)obj->getProperty("length")) / sr);
  st.convPlot().setVisibleSeconds(2.0);  // compact preview: first 2s (m02801)
  st.convPlot().setFades((float)b.convFadeIn, (float)b.convFadeOut,
                         KernelPlot::fadeExponent(b.convInCurve),
                         KernelPlot::fadeExponent(b.convOutCurve));
  st.convPlot().setVisible(true);
  st.repaint();
}

void NodeView::startConvIrLoader(const std::string& blockId) {
  if (blockId.empty() || convIrChooser_ != nullptr) return;  // re-entry guard
  convIrChooser_ = std::make_unique<juce::FileChooser>(
      "Load IR", juce::File{}, juce::String("*.wav;*.wave;*.aiff;*.aif"));
  const int token = ++g_irLoaderSeq;
  convIrChooser_->launchAsync(
      juce::FileBrowserComponent::openMode |
          juce::FileBrowserComponent::canSelectFiles,
      [this, token, target = blockId](const juce::FileChooser& chooser) {
        // Stale launch (a later chooser superseded us): ignore it.
        if (token != g_irLoaderSeq) return;
        juce::MessageManager::callAsync([this, token] {
          if (token == g_irLoaderSeq) convIrChooser_.reset();
        });
        const auto results = chooser.getResults();
        if (results.isEmpty()) return;
        const juce::var res =
            services_.chain.loadConvIr(target, results.getReference(0));
        const juce::String error = res["error"].toString();
        if (error.isNotEmpty()) {
          services_.toast.show(error);
          return;
        }
        const juce::String name = res["irName"].toString();
        services_.toast.show(
            name.isEmpty() ? juce::String("IR loaded") : name + juce::String(" loaded"));
        refresh();
      });
}

void NodeView::startNamLoader(const std::string& blockId, juce::Component& from) {
  if (blockId.empty()) return;
  // The OS picker + load is the shared LocalFiles service (the same path the
  // tile menu's "Load File" row uses): it opens the chooser, loads the pick
  // into the block, and toasts errors. "*.nam" only: this button loads a NAM
  // model, and an IR pick aimed at a NAM Amp block is refused by the engine's
  // species guard anyway — don't offer what cannot load.
  services_.localFiles.pick(blockId, LocalFiles::Kind::file, from, juce::String("*.nam"));
}

void NodeView::toggleNamEqPos(const std::string& blockId) {
  if (blockId.empty()) return;
  const auto* b = services_.chain.state().findBlock(blockId);
  if (b == nullptr || !b->isNamAmp) return;
  services_.chain.setBlockParam(blockId, "ampToneStackPre",
                                b->ampToneStackPre ? 0.0 : 1.0);
}
void NodeView::stripEqToggle() {
  const std::string id = g_lastStripBlockId;
  const auto* b = services_.chain.state().findBlock(id);
  if (b == nullptr || !b->isNamAmp) return;
  services_.chain.setBlockParam(id, "ampGraphicEqOn",
                                b->ampGraphicEqOn > 0.5 ? 0.0 : 1.0);
}

// ------------------------------------------------------------------ cabinet strip (user m02510)
// The strip's IR / align / export buttons are kind-aware: the same button
// loads a conv IR, a cabinet IR slot, a NAM preset, or toggles the cabinet
// phase-align. Each dispatch looks up the current block's kind at click time.

void NodeView::stripPrimaryIrLoad() {
  const std::string id = g_lastStripBlockId;
  const auto* b = services_.chain.state().findBlock(id);
  if (b == nullptr) return;
  if (b->effectKind == "cabinet") startCabinetIrLoader(id, 0);
  else if (b->effectKind == "convolution") startConvIrLoader(id);
}
void NodeView::stripSecondaryIrLoad() {
  // Resolve through the strip's own selection (the openTypeMenu pattern), not
  // the file-static g_lastStripBlockId: the loader must never aim at a block
  // the strip is no longer showing.
  const std::string id = model_.selectedId;
  const auto* b = services_.chain.state().findBlock(id);
  if (b == nullptr) return;
  if (b->effectKind == "cabinet") startCabinetIrLoader(id, 1);
  else if (b->isNamAmp) startNamLoader(id, strip_->loadNam());
}
void NodeView::stripAlignToggle() {
  const std::string id = g_lastStripBlockId;
  const auto* b = services_.chain.state().findBlock(id);
  if (b == nullptr) return;
  if (b->effectKind == "cabinet") toggleCabinetAlign(id);
  else if (b->isNamAmp) toggleNamEqPos(id);
}
void NodeView::stripExport() {
  const std::string id = g_lastStripBlockId;
  const auto* b = services_.chain.state().findBlock(id);
  if (b == nullptr) return;
  if (b->effectKind == "cabinet") startCabinetExportLoader(id);
  else if (b->effectKind == "convolution") startConvExportLoader(id);
}

// Studio ReVerb strip: the Tight/Normal/Lush space-size selector on the
// mode line. Cycles the 0/1/2 param through the chain (the engine re-tunes
// its decay/pre ranges + the wet/size/diffusion scales on the next
// setParams).
void NodeView::stripSpaceToggle() {
  const std::string id = g_lastStripBlockId;
  const auto* b = services_.chain.state().findBlock(id);
  if (b == nullptr || b->effectKind != "studioreverb") return;
  const int cur = juce::jlimit(0, 2, (int)std::round(b->studioReverbSpace));
  services_.chain.setBlockParam(id, "studioReverbSpace", (double)((cur + 1) % 3));
}


// Feeds the cabinet's two waveform previews + IR name lines from the
// per-slot kernel envelopes (the gallery tile does the same via
// pullCabinetPreview; the strip carries its own KernelPlot pair).
void NodeView::pullCabinetPreview(NodeStrip& st, const ChainItem& b) {
  // The "\u00b7" middle dot + "\u2014" em-dash are multi-byte UTF-8 in the
  // source; a bare juce::String(const char*) decodes them as Latin-1 and shows
  // mojibake ("Â·"), so wrap them in CharPointer_UTF8 (the conv path does the
  // same, m03344).
  const juce::String dot = juce::String(juce::CharPointer_UTF8(" \u00b7 "));
  const juce::String nameA = (b.cabIrLoadedA && b.cabIrNameA.isNotEmpty())
      ? b.cabIrNameA + dot + juce::String(b.cabSecondsA, 2) + juce::String(" s")
      : (b.cabIrLoadedA ? b.cabIrNameA : juce::String(juce::CharPointer_UTF8("IR 1 \u2014 none loaded")));
  st.convIr().setText(nameA, juce::dontSendNotification);
  st.convIr().setVisible(true);
  const juce::String nameB = (b.cabIrLoadedB && b.cabIrNameB.isNotEmpty())
      ? b.cabIrNameB + dot + juce::String(b.cabSecondsB, 2) + juce::String(" s")
      : (b.cabIrLoadedB ? b.cabIrNameB : juce::String(juce::CharPointer_UTF8("IR 2 \u2014 none loaded")));
  st.cabIrB().setText(nameB, juce::dontSendNotification);
  st.cabIrB().setVisible(true);
  const auto v = services_.chain.cabinetPreview(b.blockId);
  const auto* obj = v.getDynamicObject();
  if (obj == nullptr) {
    st.convPlot().clearEnvelope();
    st.cabPlotB().clearEnvelope();
    st.convPlot().setVisible(true);
    st.cabPlotB().setVisible(true);
    st.repaint();
    return;
  }
  auto feed = [&](KernelPlot& plot, const juce::String& tag) {
    std::vector<float> envL, envR;
    const auto lVar = obj->getProperty("envL" + tag);
    const auto rVar = obj->getProperty("envR" + tag);
    for (int i = 0; i < lVar.size(); ++i) envL.push_back((float)lVar[i]);
    for (int i = 0; i < rVar.size(); ++i) envR.push_back((float)rVar[i]);
    const double sr = juce::jmax(1.0, (double)obj->getProperty("sampleRate" + tag));
    plot.setEnvelope(envL, envR,
                     (double)juce::jmax(1, (int)obj->getProperty("length" + tag)) / sr);
  };
  feed(st.convPlot(), "A");
  feed(st.cabPlotB(), "B");
  st.convPlot().setVisible(true);
  st.cabPlotB().setVisible(true);
  st.repaint();
}

void NodeView::startCabinetIrLoader(const std::string& blockId, int slot) {
  if (blockId.empty() || convIrChooser_ != nullptr) return;  // re-entry guard
  convIrChooser_ = std::make_unique<juce::FileChooser>(
      slot == 0 ? "Load IR 1" : "Load IR 2", juce::File{},
      juce::String("*.wav;*.wave;*.aiff;*.aif"));
  const int token = ++g_irLoaderSeq;
  convIrChooser_->launchAsync(
      juce::FileBrowserComponent::openMode |
          juce::FileBrowserComponent::canSelectFiles,
      [this, token, target = blockId, slot](const juce::FileChooser& chooser) {
        if (token != g_irLoaderSeq) return;
        juce::MessageManager::callAsync([this, token] {
          if (token == g_irLoaderSeq) convIrChooser_.reset();
        });
        const auto results = chooser.getResults();
        if (results.isEmpty()) return;
        const juce::var res =
            services_.chain.loadCabinetIr(target, slot, results.getReference(0));
        const juce::String error = res["error"].toString();
        if (error.isNotEmpty()) {
          services_.toast.show(error);
          return;
        }
        const juce::String name = res["irName"].toString();
        services_.toast.show(name.isEmpty() ? juce::String("IR loaded")
                                            : name + juce::String(" loaded"));
        refresh();
      });
}

void NodeView::toggleCabinetAlign(const std::string& blockId) {
  if (blockId.empty()) return;
  const auto* b = services_.chain.state().findBlock(blockId);
  if (b == nullptr) return;
  services_.chain.setBlockParam(blockId, "cabAutoAlign",
                                b->cabAutoAlign ? 0.0 : 1.0);
}

void NodeView::startCabinetExportLoader(const std::string& blockId) {
  if (blockId.empty() || convExportChooser_ != nullptr) return;  // re-entry
  const auto* b = services_.chain.state().findBlock(blockId);
  if (b == nullptr || (!b->cabIrLoadedA && !b->cabIrLoadedB)) {
    services_.toast.show("No IR loaded in this block");
    return;
  }
  const juce::String base =
      b->cabIrNameA.isNotEmpty() ? b->cabIrNameA + juce::String("_blend_exported")
                                 : juce::String("cabinet_blend_exported");
  const juce::File def =
      juce::File::getSpecialLocation(juce::File::userHomeDirectory)
          .getChildFile("Music").getChildFile(base).getChildFile("untitled.wav");
  convExportChooser_ = std::make_unique<juce::FileChooser>(
      "Export IR", def, "*.wav");
  const int token = ++g_irLoaderSeq;
  convExportChooser_->launchAsync(
      juce::FileBrowserComponent::saveMode |
          juce::FileBrowserComponent::canSelectFiles,
      [this, token, target = blockId](const juce::FileChooser& chooser) {
        if (token != g_irLoaderSeq) return;
        juce::MessageManager::callAsync([this, token] {
          if (token == g_irLoaderSeq) convExportChooser_.reset();
        });
        const auto results = chooser.getResults();
        if (results.isEmpty()) return;
        const juce::File dest = results.getReference(0);
        // bits=0 / rate=0 = auto: export at the source IR's bit depth +
        // sample rate (the same law the conv export uses, user m01947).
        const juce::var res =
            services_.chain.exportCabinetIr(target, dest, 0, 0.0);
        const juce::String error = res["error"].toString();
        if (error.isNotEmpty()) {
          services_.toast.show("Export failed: " + error);
          return;
        }
        services_.toast.show("IR exported: " + dest.getFileName());
      });
}

juce::String NodeView::convStripStateForE2E() const {
  // e2e probe: the conv strip's face-chrome state, one line, pipe-joined
  // (the save-file dialog can't be driven headless, so the export GUARD
  // toast is what the e2e layer pins):
  //   "no-strip" | "<loadIrVis>:<exportVis>|<toast>|<convIr>"
  if (strip_ == nullptr || !strip_->isVisible()) return "no-strip";
  // The knob LABELS pin the Dwell rename (m04334 item 1): a second
  // pipe-joined section, comma-joined, so a label regression (back to
  // "In") is caught by the e2e text assert, not just a human screenshot.
  juce::String labels;
  for (auto* k : strip_->knobs()) {
    if (labels.isNotEmpty()) labels << ",";
    labels << k->knobLabel();
  }
  const auto& load = strip_->loadIr();
  const auto& exp = strip_->settingsExport();
  return juce::String(load.isVisible() ? 1 : 0) + ":"
         + juce::String(exp.isVisible() ? 1 : 0) + "|"
         + services_.toast.message() + "|"
         + convIrLabelForShot() + "|"
         + labels + "|"
         + juce::String(load.getX()) + "," + juce::String(exp.getX());
}

std::vector<Knob*> NodeView::g_emptyKnobs;

std::vector<Knob*>& NodeView::knobsForE2E() {
  return strip_ != nullptr ? strip_->knobs() : g_emptyKnobs;
}

juce::String NodeView::convCurveBandStateForE2E() const {
  if (strip_ == nullptr || !strip_->isVisible()) return "none";
  // "none" = not a conv strip; "closed" = conv strip, no band up;
  // "in"/"out" = that band is parented into the overlay.
  const auto* b = model_.selectedId.empty()
                      ? nullptr
                      : services_.chain.state().findBlock(model_.selectedId);
  if (b == nullptr || b->effectKind != "convolution") return "none";
  if (curveInBand_ != nullptr && curveInBand_->isOpen()) return "in";
  if (curveOutBand_ != nullptr && curveOutBand_->isOpen()) return "out";
  return "closed";
}

void NodeView::startConvExportLoader(const std::string& blockId) {
  if (blockId.empty() || convExportChooser_ != nullptr) return;  // re-entry
  const auto* b = services_.chain.state().findBlock(blockId);
  if (b == nullptr || !b->convIrLoaded) {
    services_.toast.show("No IR loaded in this block");
    return;
  }
  const juce::String base =
      b->convIrName.isNotEmpty() ? b->convIrName + "_exported_48k24"
                                  : "untitled_exported_48k24";
  const juce::File def =
      juce::File::getSpecialLocation(juce::File::userHomeDirectory)
          .getChildFile("Music").getChildFile(base).getChildFile("untitled.wav");
  convExportChooser_ = std::make_unique<juce::FileChooser>(
      "Export IR", def, "*.wav");
  const int token = ++g_irLoaderSeq;
  convExportChooser_->launchAsync(
      juce::FileBrowserComponent::saveMode |
          juce::FileBrowserComponent::canSelectFiles,
      [this, token, target = blockId](const juce::FileChooser& chooser) {
        // Stale launch (a later chooser superseded us): ignore it.
        if (token != g_irLoaderSeq) return;
        juce::MessageManager::callAsync([this, token] {
          if (token == g_irLoaderSeq) convExportChooser_.reset();
        });
        const auto results = chooser.getResults();
        if (results.isEmpty()) return;
        const juce::File dest = results.getReference(0);
        const juce::var res =
            services_.chain.exportConvIr(target, dest, 24, 48000.0);
        const juce::String error = res["error"].toString();
        if (error.isNotEmpty()) {
          services_.toast.show("Export failed: " + error);
          return;
        }
        services_.toast.show("IR exported: " + dest.getFileName());
      });
}

}  // namespace t3k::ui::nodeview
