// The per-kind effect param table (declared in EffectParams.h). Hoisted
// verbatim from EffectTile.cpp's anonymous namespace (2026-10-17, node-view
// ticket) so the tile face and the node strip share one table and can never
// drift apart.
#include "EffectParams.h"

#include "effects/reverb/Reverb.h"

namespace t3k::ui {

// The reverb mode sig slots (hoisted verbatim from EffectTile's anonymous
// namespace on 2026-10-17 so the tile face and the node strip bind the SAME
// per-mode pair and can never drift apart: Plate = Air/Early, Spring =
// Springs/Sag, Room = Early/Air, Chamber = Volley/Bass, Hall = Build/Space,
// Digital = Density/Shape). All stored 0..1; Springs is the single stepped
// sig (1..6); Digital slot 1 = the 5-detent Shape.
// (plugin/docs/reverb-modes.md.)
const char* reverbSigParam(int mode, int localSlot) {
  static const char* p[Reverb::kNumModes][2] = {
      {"reverbAir", "reverbEarly"},  {"reverbSprings", "reverbSag"},  // 2026-10-17 PLT: sig A (row 1) = Air, sig B (row 2) = Early (Bright/Bloom off the face)
      {"reverbEarly", "reverbAir"},   {"reverbVolley", "reverbBass"},
      {"reverbBuild", "reverbSpace"}, {"reverbDensity", "reverbWave"}};
  return p[juce::jlimit(0, Reverb::kNumModes - 1, mode)][localSlot ? 1 : 0];
}
const char* reverbSigLabel(int mode, int localSlot) {
  static const char* n[Reverb::kNumModes][2] = {
      {"Air", "Early"},     {"Springs", "Sag"}, {"Early", "Air"},
      {"Volley", "Bass"}, {"Build", "Space"}, {"Density", "Shape"}};
  return n[juce::jlimit(0, Reverb::kNumModes - 1, mode)][localSlot ? 1 : 0];
}
const KnobScale* reverbSigScaleForMode(int mode, int localSlot) {
  const int m = juce::jlimit(0, Reverb::kNumModes - 1, mode);
  if (m == 1 && !localSlot)
    return &scales::springs();  // the only stepped sig (Springs 1..6, mode 1)
  if (m == 5 && localSlot)
    return &scales::reverbWave();  // R2: Digital Sig B is now the 5-detent Shape
  return &scales::fraction01();
}
help::Key reverbSigHelp(int mode, int localSlot) {
  static const help::Key k[Reverb::kNumModes][2] = {
      {help::Key::reverbAir, help::Key::reverbEarly},
      {help::Key::reverbSprings, help::Key::reverbSag},
      {help::Key::reverbEarly, help::Key::reverbAir},
      {help::Key::reverbVolley, help::Key::reverbBass},
      {help::Key::reverbBuild, help::Key::reverbSpace},
      {help::Key::reverbDensity, help::Key::reverbShape}};
  return k[juce::jlimit(0, Reverb::kNumModes - 1, mode)][localSlot ? 1 : 0];
}
// The mode's Sig A/B raw (0..1) block-field value for the display.
double reverbSigRaw(const ChainItem& b, int mode, int localSlot) {
  const int m = juce::jlimit(0, Reverb::kNumModes - 1, mode);
  const int s = localSlot ? 1 : 0;
  switch (m) {
    case 0: return s ? b.reverbEarly : b.reverbAir;     break;  // 2026-10-17 PLT face: slot0 (sigKnob_, row 1) = Air, slot1 (modKnob_, row 2) = Early
    case 1: return s ? b.reverbSag : b.reverbSprings;  break;
    case 2: return s ? b.reverbAir : b.reverbEarly;    break;
    case 3: return s ? b.reverbBass : b.reverbVolley;  break;
    case 4: return s ? b.reverbSpace : b.reverbBuild;  break;
    default: return s ? (double)b.reverbWave : b.reverbDensity; break;
  }
}
EffectParams reverbSigSlot(const ChainItem& b, int mode, int localSlot) {
  const int m = juce::jlimit(0, Reverb::kNumModes - 1, mode);
  return {reverbSigScaleForMode(m, localSlot), reverbSigParam(m, localSlot),
          reverbSigLabel(m, localSlot), reverbSigRaw(b, m, localSlot),
          reverbSigHelp(m, localSlot)};
}

std::vector<EffectParams> paramsFor(const ChainItem& b, bool compact) {
  const juce::String k = b.effectKind;
  if (k == "delay")
    return {
        {&scales::delayTimeMs(), "delayTimeMs", "Time", b.delayTimeMs, help::Key::effectTime},
        {&scales::delayBpm(), "delayBpm", "BPM", b.delayBpm, help::Key::effectBpm},
        {&scales::subdivision(), "delaySubdivision", "Div", (double)b.delaySubdivision,
         help::Key::effectSubdivision},
        {&scales::delayFeedback(), "delayFeedback", "Fb", b.delayFeedback,
         help::Key::effectFeedback},
        {&scales::fraction01(), "delaySpread", "Width", b.delaySpread,
         help::Key::delaySpread},  // stored 0..1: percent() (x100) wrote max and
                                   // snapped back on resync -- the reset glitch
        // Damp is PARKED (2026-10-06): engine + state stay intact (ProcessorChain
        // "delayDamping" handler); this slot can hold it again.
    };
  if (k == "studioDelay")
    return {
        // Node-view strip order (user m02210: group the related knobs together;
        // Wave 2B renames + the new Width knob): core (Time/Feedback/Offset/
        // Width/Mod Depth/Mod Rate), then Style/Duck, the EQ pair (LP EQ/
        // HP EQ), Air, the diffusion pair (Diffusion/Smear), the colour pair
        // (Comp/Soft) and the T1-T4 taps (on/off). The Mix/In/Out trio is
        // prepended by the strip; the T1-T4 taps render as header-row toggle
        // buttons (Rack Delay parity). This list keeps the GALLERY FACE's
        // order (the 224px face wires the first ten: Time..Mod Rate + Style,
        // Duck, LP EQ, HP EQ -- Air and the pairs stay strip-only); the strip
        // re-seats its bottom row in NodeView rebuildStripKnobs (the
        // studioCompressor EQ re-seat pattern): LP EQ | HP EQ | Air |
        // Diffusion | Smear | Comp | Soft | Style | Duck (9 visible).
        {&scales::delayTimeMs(), "studioDelayTimeMs", "Time", b.studioDelayTimeMs,
         help::Key::effectTime},
        {&scales::delayFeedback(), "studioDelayFeedback", "Feedback",
         b.studioDelayFeedback, help::Key::effectFeedback},
        {&scales::fraction01(), "studioDelaySpread", "Offset",
         b.studioDelaySpread, help::Key::studioDelaySpread},
        // The M/S width fold (scheme (a): 0 = mono, 0.5 = native, 1 =
        // extended) -- the house Width knob, linear % face like Rack Delay's.
        {&scales::convWidth(), "studioDelayWidth", "Width", b.studioDelayWidth,
         help::Key::studioDelayWidth},
        {&scales::fraction01(), "studioDelayMod", "Mod Depth", b.studioDelayMod,
         help::Key::studioDelayMod},
        {&scales::fraction01(), "studioDelayModRate", "Mod Rate",
         b.studioDelayModRate, help::Key::studioDelayModRate},
        {&scales::studioDelayStyle(), "studioDelayStyle", "Style",
         (double)b.studioDelayStyle, help::Key::studioDelayStyle},
        {&scales::fraction01(), "studioDelayDucking", "Duck", b.studioDelayDucking,
         help::Key::studioDelayDucking},
        // The EQ pair (rep-path filters: low-pass + 100 Hz high-pass blends).
        {&scales::fraction01(), "studioDelayTone", "LP EQ", b.studioDelayTone,
         help::Key::studioDelayTone},
        {&scales::fraction01(), "studioDelayEqLow", "HP EQ", b.studioDelayEqLow,
         help::Key::studioDelayEqLow},
        // Air: the wet-side high-shelf sparkle on the repeats (strip-only,
        // like the pairs below -- the gallery face has no wired slot for it;
        // it sits past the face's ten-param slice).
        {&scales::fraction01(), "studioDelayAir", "Air", b.studioDelayAir,
         help::Key::studioDelayAir},
        // The diffusion pair.
        {&scales::studioDelayDensity(), "studioDelayDensity", "Diffusion",
         b.studioDelayDensity, help::Key::studioDelayDensity},
        {&scales::fraction01(), "studioDelayDiffSize", "Smear",
         b.studioDelayDiffSize, help::Key::studioDelayDiffSize},
        // The colour pair.
        {&scales::fraction01(), "studioDelayColorDrive", "Comp",
         b.studioDelayColorDrive, help::Key::studioDelayColorDrive},
        {&scales::fraction01(), "studioDelayColorAge", "Soft",
         b.studioDelayColorAge, help::Key::studioDelayColorAge},
        // The T1-T4 taps: on/off toggles, not a percentage (user m02210;
        // renamed from "Tap A"-"Tap D" for Rack Delay parity).
        {&scales::onOff(), "studioDelayTapA", "T1", b.studioDelayTapA ? 1.0 : 0.0,
         help::Key::studioDelayTapA},
        {&scales::onOff(), "studioDelayTapB", "T2", b.studioDelayTapB ? 1.0 : 0.0,
         help::Key::studioDelayTapB},
        {&scales::onOff(), "studioDelayTapC", "T3", b.studioDelayTapC ? 1.0 : 0.0,
         help::Key::studioDelayTapC},
        {&scales::onOff(), "studioDelayTapD", "T4", b.studioDelayTapD ? 1.0 : 0.0,
         help::Key::studioDelayTapD},
    };
  if (k == "bbdDelay")
    return {
        // 8-knob face (mode stays off the face; the engine maps the stored
        // 0..1 fraction to samples internally). Time shows the SAME ms the
        // engine delays by (bbdDelayTimeMs, identity 0..1 storage) -- not
        // fraction01 (%), and not delayTimeMs whose ms store would blow the
        // engine's 0..1 clamp and snap the knob back on resync).
        {&scales::bbdDelayTimeMs(), "bbdDelayTime", "Time", b.bbdDelayTime,
         help::Key::effectTime},
        {&scales::bbdDelayFeedback(), "bbdDelayFeedback", "Feedback", b.bbdDelayFeedback,
         help::Key::effectFeedback},
        {&scales::fraction01(), "bbdDelayTone", "Tone", b.bbdDelayTone,
         help::Key::bbdDelayTone},
        {&scales::fraction01(), "bbdDelayModRate", "ModRate", b.bbdDelayModRate,
         help::Key::bbdDelayModRate},
        {&scales::fraction01(), "bbdDelayModDepth", "Mod", b.bbdDelayModDepth,
         help::Key::bbdDelayModDepth},
        {&scales::fraction01(), "bbdDelayWidth", "Spread", b.bbdDelayWidth,
         help::Key::bbdDelayWidth},
        {&scales::fraction01(), "bbdDelayGrain", "Grain", b.bbdDelayGrain,
         help::Key::bbdDelayGrain},
        {&scales::fraction01(), "bbdDelayDirt", "Dirt", b.bbdDelayDirt,
         help::Key::bbdDelayDirt},
    };
  if (k == "tapeEcho")
    return {
        // 10-knob face (mode stays off the face; the engine maps the stored
        // values to samples/Hz/gains internally). All 0..1 fraction knobs
        // except Age, which stores the 0/1/2 int (New/Used/Old) on the
        // 3-detent tapeEchoAge scale. Noise is the 10th param: on the full
        // tile it rides the node strip (the 6-col face has 9 effect cells).
        {&scales::tapeEchoRateMs(), "tapeEchoRate", "Time", b.tapeEchoRate,
         help::Key::tapeEchoRate},
        {&scales::fraction01(), "tapeEchoIntensity", "Feedback", b.tapeEchoIntensity,
         help::Key::tapeEchoIntensity},
        {&scales::fraction01(), "tapeEchoInput", "Drive", b.tapeEchoInput,
         help::Key::tapeEchoInput},
        {&scales::fraction01(), "tapeEchoBass", "Bass", b.tapeEchoBass,
         help::Key::tapeEchoBass},
        {&scales::fraction01(), "tapeEchoTreble", "Treble", b.tapeEchoTreble,
         help::Key::tapeEchoTreble},
        {&scales::fraction01(), "tapeEchoEchoLevel", "Echo", b.tapeEchoEchoLevel,
         help::Key::tapeEchoEchoLevel},
        {&scales::fraction01(), "tapeEchoReverbLevel", "Rev", b.tapeEchoReverbLevel,
         help::Key::tapeEchoReverbLevel},
        // Spring tank Dark/Diffuse are hidden from the face (2026-11-29: the
        // spring is tuned enough); the params stay in the machinery (state,
        // gates, DSP mapping) at their 0.65/0.60 defaults.
        {&scales::fraction01(), "tapeEchoWow", "Wow", b.tapeEchoWow,
         help::Key::tapeEchoWow},
        {&scales::tapeEchoDetune(), "tapeEchoDetune", "Detune", b.tapeEchoDetune,
         help::Key::tapeEchoDetune},
        {&scales::tapeEchoAge(), "tapeEchoAge", "Age", b.tapeEchoAge,
         help::Key::tapeEchoAge},
        {&scales::fraction01(), "tapeEchoNoise", "Noise", b.tapeEchoNoise,
         help::Key::tapeEchoNoise},
        {&scales::fraction01(), "tapeEchoDwell", "Dwell", b.tapeEchoDwell,
         help::Key::tapeEchoDwell},
        // E Pan / R Pan: the echo + spring-return balance knobs. Face-off
        // (numParams_ caps the tile at 10); they ride the node strip.
        {&scales::fraction01(), "tapeEchoEchoPan", "E Pan", b.tapeEchoEchoPan,
         help::Key::tapeEchoEchoPan},
        {&scales::fraction01(), "tapeEchoReverbPan", "R Pan", b.tapeEchoReverbPan,
         help::Key::tapeEchoReverbPan},
        {&scales::convWidth(), "tapeEchoWidth", "Width", b.tapeEchoWidth,
         help::Key::tapeEchoWidth},
    };
  if (k == "studioChorus")
    return {
        // 10-knob face (see StudioChorus.h): 0..1 fraction knobs, except
        // Rate/Tone/Delay/HPF which ride the log scales (studioChorusRate/
        // Tone/Delay/Hpf). List order: Rate/Depth/Offset/Width/Color/Tone/
        // Input/Output/Delay/HPF/Pan. Pan is face-off (numParams_ caps the
        // full tile at 10, so it rides the node strip -- the tapeEcho pan
        // pattern).
        {&scales::studioChorusRate(), "studioChorusRate", "Rate", b.studioChorusRate,
         help::Key::studioChorusRate},
        {&scales::fraction01(), "studioChorusDepth", "Depth", b.studioChorusDepth,
         help::Key::studioChorusDepth},
        {&scales::fraction01(), "studioChorusOffset", "Offset", b.studioChorusOffset,
         help::Key::studioChorusOffset},
        {&scales::fraction01(), "studioChorusWidth", "Width", b.studioChorusWidth,
         help::Key::studioChorusWidth},
        {&scales::fraction01(), "studioChorusColor", "Color", b.studioChorusColor,
         help::Key::studioChorusColor},
        {&scales::studioChorusTone(), "studioChorusTone", "Tone", b.studioChorusTone,
         help::Key::studioChorusTone},
        {&scales::fraction01(), "studioChorusInput", "Input", b.studioChorusInput,
         help::Key::studioChorusInput},
        {&scales::fraction01(), "studioChorusOutput", "Output", b.studioChorusOutput,
         help::Key::studioChorusOutput},
        {&scales::studioChorusDelay(), "studioChorusDelay", "Delay", b.studioChorusDelay,
         help::Key::studioChorusDelay},
        {&scales::studioChorusHpf(), "studioChorusHpf", "HPF", b.studioChorusHpf,
         help::Key::studioChorusHpf},
        // Pan: face-off (numParams_ caps the tile at 10); it rides the node strip.
        {&scales::fraction01(), "studioChorusPan", "Pan", b.studioChorusPan,
         help::Key::studioChorusPan},
    };
  if (k == "uniMod")
    return {
        // 9-knob face (see UniMod.h): Speed rides the Hz face over the
        // engine's speed law; the other eight are 0..1 fractions. Mode and
        // Div 2 are tile-face toggles, not knobs. List order matches the
        // Params struct order (positional funnel safety).
        {&scales::uniModSpeed(), "uniModSpeed", "Speed", b.uniModSpeed,
         help::Key::uniModSpeed},
        {&scales::fraction01(), "uniModIntensity", "Intensity", b.uniModIntensity,
         help::Key::uniModIntensity},
        {&scales::fraction01(), "uniModSwirl", "Swirl", b.uniModSwirl,
         help::Key::uniModSwirl},
        {&scales::fraction01(), "uniModDrive", "Drive", b.uniModDrive,
         help::Key::uniModDrive},
        {&scales::fraction01(), "uniModMatch", "Match", b.uniModMatch,
         help::Key::uniModMatch},
        {&scales::fraction01(), "uniModTone", "Tone", b.uniModTone,
         help::Key::uniModTone},
        {&scales::fraction01(), "uniModFeedback", "Feedback", b.uniModFeedback,
         help::Key::uniModFeedback},
        {&scales::fraction01(), "uniModSpread", "Spread", b.uniModSpread,
         help::Key::uniModSpread},
        {&scales::fraction01(), "uniModWidth", "Width", b.uniModWidth,
         help::Key::uniModWidth},
    };
  if (k == "vibrato")
    return {
        // 6-knob face (see Vibrato.h): Rate rides the two-segment log Hz law
        // (0.1..1.6..10, noon 1.6); Time rides the 2..14 ms face; the other
        // four are 0..1 fractions (Depth/Spread/Tone/Feedback). Mode rides
        // the node strip's mode line + family menu (no gallery toggle in v1).
        // List order matches the strip-grid order; the funnel is keyed by
        // param name, not position.
        {&scales::vibratoRate(), "vibratoRate", "Rate", b.vibratoRate,
         help::Key::vibratoRate},
        {&scales::fraction01(), "vibratoDepth", "Depth", b.vibratoDepth,
         help::Key::vibratoDepth},
        {&scales::vibratoTime(), "vibratoTime", "Time", b.vibratoTime,
         help::Key::vibratoTime},
        {&scales::fraction01(), "vibratoSpread", "Spread", b.vibratoSpread,
         help::Key::vibratoSpread},
        {&scales::vibratoTone(), "vibratoTone", "Tone", b.vibratoTone,
         help::Key::vibratoTone},
        {&scales::fraction01(), "vibratoFeedback", "Feedback", b.vibratoFeedback,
         help::Key::vibratoFeedback},
    };
  if (k == "phaser")
    return {
        // 4-knob face (see Phaser.h): Rate rides the two-segment log Hz law
        // (0.05..0.5..5.0, noon 0.5); Feedback rides the BIPOLAR face (noon =
        // purest notches, up = resonance, down = peak/inversion); Depth + Tone
        // are 0..1 fractions. Mode rides the node strip's mode line + family
        // menu (no gallery toggle in v1). List order matches the strip-grid
        // order; the funnel is keyed by param name, not position.
        {&scales::phaserRate(), "phaserRate", "Rate", b.phaserRate,
         help::Key::phaserRate},
        {&scales::fraction01(), "phaserDepth", "Depth", b.phaserDepth,
         help::Key::phaserDepth},
        {&scales::phaserFeedback(), "phaserFeedback", "Feedback", b.phaserFeedback,
         help::Key::phaserFeedback},
        {&scales::fraction01(), "phaserTone", "Tone", b.phaserTone,
         help::Key::phaserTone},
    };
  if (k == "autowah")
    return {
        // 6-knob face (see AutoWah.h): Sensitivity rides the identity %
        // fraction; Attack/Release/Min/Max/Resonance ride the single-segment
        // log faces (makeLogScale -- identical laws to the engine's face
        // mapping, so the readout never snaps). Mode + Direction ride the
        // node strip (mode line + header toggle); no gallery toggles in v1.
        // List order matches the strip-grid order; the funnel is keyed by
        // param name, not position.
        {&scales::autoWahSensitivity(), "autowahSensitivity", "Sens",
         b.autoWahSensitivity, help::Key::autowahSensitivity},
        {&scales::autoWahAttack(), "autowahAttack", "Attack", b.autoWahAttack,
         help::Key::autowahAttack},
        {&scales::autoWahRelease(), "autowahRelease", "Release", b.autoWahRelease,
         help::Key::autowahRelease},
        {&scales::autoWahMinFreq(), "autowahMinFreq", "Min", b.autoWahMinFreq,
         help::Key::autowahMinFreq},
        {&scales::autoWahMaxFreq(), "autowahMaxFreq", "Max", b.autoWahMaxFreq,
         help::Key::autowahMaxFreq},
        {&scales::autoWahResonance(), "autowahResonance", "Res", b.autoWahResonance,
         help::Key::autowahResonance},
    };
  if (k == "juneChorus")
    return {
        // Dual-voice studio chorus (see JuneChorus.h): per-voice rate/time/tone
        // + per-voice levels (all 0..1) + the shared controls
        // (depth/feedback/width). The M1/M2 enable toggles ride the tile face,
        // not as knobs. Width is the house M/S side-gain on the 2ch WET
        // (0 = mono, 0.5 = stock, 1 = extended): the averaged input drives two
        // anti-phase voice pairs and width scales the side (see JuneChorus.h).
        {&scales::fraction01(), "juneChorusC1Rate", "M1 Rate", b.juneChorusC1Rate,
         help::Key::juneChorusC1Rate},
        {&scales::fraction01(), "juneChorusC2Rate", "M2 Rate", b.juneChorusC2Rate,
         help::Key::juneChorusC2Rate},
        {&scales::fraction01(), "juneChorusC1Time", "M1 Time", b.juneChorusC1Time,
         help::Key::juneChorusC1Time},
        {&scales::fraction01(), "juneChorusC2Time", "M2 Time", b.juneChorusC2Time,
         help::Key::juneChorusC2Time},
        {&scales::fraction01(), "juneChorusC1Tone", "M1 Tone", b.juneChorusC1Tone,
         help::Key::juneChorusC1Tone},
        {&scales::fraction01(), "juneChorusC2Tone", "M2 Tone", b.juneChorusC2Tone,
         help::Key::juneChorusC2Tone},
        {&scales::fraction01(), "juneChorusC1Level", "M1 lvl", b.juneChorusC1Level,
         help::Key::juneChorusC1Level},
        {&scales::fraction01(), "juneChorusC2Level", "M2 lvl", b.juneChorusC2Level,
         help::Key::juneChorusC2Level},
        {&scales::fraction01(), "juneChorusDepth", "Depth", b.juneChorusDepth,
         help::Key::juneChorusDepth},
        {&scales::fraction01(), "juneChorusFeedback", "Fb", b.juneChorusFeedback,
         help::Key::juneChorusFeedback},
        {&scales::fraction01(), "juneChorusWidth", "Width", b.juneChorusWidth,
         help::Key::juneChorusWidth},
    };
  if (k == "bbdChorus")
    return {
        // BBD chorus (see BbdChorus.h): all 0..1 fraction knobs; the engine
        // maps to real units (4-100 ms line, 5 detent stages/wave, 0.01-2 Hz
        // + 2-10 Hz LFO rates, 5-22 kHz AA, 500 Hz-20 kHz output LPF).
        // Face order: 7x2 grid, row1 Delay..Regen, row2 AA..Wave. The shared
        // rail mix_ is the blend, so bbdChorusMix stays state/preset-settable
        // but is NOT a face knob (June Chorus pattern).
        // Order MUST match EffectTile.cpp's knobAt(i)->setBounds position map
        // (NOT the visual left-to-right order): the knobs bind by param index
        // to knob components that are placed at fixed positions, so a mismatch
        // makes a knob's live value diverge from its committed value (it
        // "resets" on release). Map: 0 Delay,1 Fast,2 Slow,3 Depth,4 Detune,
        // 5 LPF,6 Regen,7 AA,8 Stages,9 Clarity,10 Wave. Width+LpfQ are
        // node-strip only (no face slot).
        {&scales::fraction01(), "bbdChorusDelay", "Delay", b.bbdChorusDelay,
         help::Key::bbdChorusDelay},
        {&scales::fraction01(), "bbdChorusFastRate", "Fast", b.bbdChorusFastRate,
         help::Key::bbdChorusFastRate},
        {&scales::fraction01(), "bbdChorusSlowRate", "Slow", b.bbdChorusSlowRate,
         help::Key::bbdChorusSlowRate},
        {&scales::fraction01(), "bbdChorusDepth", "Depth", b.bbdChorusDepth,
         help::Key::bbdChorusDepth},
        {&scales::fraction01(), "bbdChorusDetune", "Detune", b.bbdChorusDetune,
         help::Key::bbdChorusDetune},
        {&scales::fraction01(), "bbdChorusLpfFreq", "LPF", b.bbdChorusLpfFreq,
         help::Key::bbdChorusLpfFreq},
        {&scales::fraction01(), "bbdChorusRegen", "Regen", b.bbdChorusRegen,
         help::Key::bbdChorusRegen},
        {&scales::fraction01(), "bbdChorusAA", "AA", b.bbdChorusAA,
         help::Key::bbdChorusAA},
        {&scales::bbdStages(), "bbdChorusStages", "Stages", b.bbdChorusStages,
         help::Key::bbdChorusStages},
        {&scales::fraction01(), "bbdChorusClarity", "Clarity", b.bbdChorusClarity,
         help::Key::bbdChorusClarity},
        {&scales::bbdWave(), "bbdChorusWave", "Wave", b.bbdChorusWave,
         help::Key::bbdChorusWave},
    };
  if (k == "c1Chorus")
    return {
        // C-1 Chorus (see C1Chorus.h): a classic 512-stage BBD chorus
        // ensemble -- gain / intensity / vibrato depth / vibrato rate (the
        // 0.5..8 Hz face) + the continuous Stereo Spread knob (the
        // spc-1797562717247 wave replaced the On/Off detent; scales::c1Spread,
        // identity 0..1). All stored 0..1; the engine maps to real units.
        // The shared rail mix_ is the blend, so the block Mix is NOT a face
        // knob (the bbdChorus pattern).
        // Order MUST match EffectTile.cpp's knobAt(i)->setBounds position map
        // (the bbdChorus :371-377 comment law): 0 Gain, 1 Intensity,
        // 2 Vib Depth, 3 Vib Rate, 4 Stereo Spread. The node strip carries
        // the same five as knobs 3-7 (c1ChorusStripSpecs -- the tapA toggle
        // is gone), plus the trio.
        {&scales::fraction01(), "c1ChorusLevel", "Gain", b.c1ChorusLevel,
         help::Key::c1ChorusLevel},
        {&scales::fraction01(), "c1ChorusIntensity", "Intensity",
         b.c1ChorusIntensity, help::Key::c1ChorusIntensity},
        {&scales::fraction01(), "c1ChorusVibDepth", "Vib Depth",
         b.c1ChorusVibDepth, help::Key::c1ChorusVibDepth},
        {&scales::c1VibRateHz(), "c1ChorusVibRate", "Vib Rate",
         b.c1ChorusVibRate, help::Key::c1ChorusVibRate},
        {&scales::c1Spread(), "c1ChorusStereoSpread", "Spread",
         b.c1ChorusStereoSpread, help::Key::c1ChorusStereoSpread},
    };
  if (k == "rackDelay")
    return {
        // 80s studio rack delay (see RackDelay.h): a single continuous 20-400
        // ms time, feedback, drive, the HP/Dark hardware filter pair, the
        // 8/12/16/24-bit A/D depth and the Noise dither-floor blend.
        // 100% wet send/parallel, no dry path.
        {&scales::rackDelayTime(), "rackDelayTime", "Time 1", b.rackDelayTime,
         help::Key::rackDelayTime},
        {&scales::fraction01(), "rackDelayFeedback", "Feedback", b.rackDelayFeedback,
         help::Key::rackDelayFeedback},
        {&scales::rackDelayDrive(), "rackDelayDrive", "Drive", b.rackDelayDrive,
         help::Key::rackDelayDrive},
        {&scales::rackDelayHigh(), "rackDelayHigh", "HP", b.rackDelayHigh,
         help::Key::rackDelayHigh},
        {&scales::rackDelayDark(), "rackDelayDark", "Dark", b.rackDelayDark,
         help::Key::rackDelayDark},
        {&scales::rackDelayBits(), "rackDelayBits", "Bits", b.rackDelayBits,
         help::Key::rackDelayBits},
        {&scales::convWidth(), "rackDelayWidth", "Width", b.rackDelayWidth,
         help::Key::rackDelayWidth},
        {&scales::convWidth(), "rackDelayNoise", "Noise", b.rackDelayNoise,
         help::Key::rackDelayNoise},
        {&scales::rackDelayTime(), "rackDelayTime2", "Time 2", b.rackDelayTime2,
         help::Key::rackDelayTime2},
        {&scales::rackDelayTime(), "rackDelayTime3", "Time 3", b.rackDelayTime3,
         help::Key::rackDelayTime3},
        {&scales::convWidth(), "rackDelayLevel2", "Level 2", b.rackDelayLevel2,
         help::Key::rackDelayLevel2},
        {&scales::convWidth(), "rackDelayLevel3", "Level 3", b.rackDelayLevel3,
         help::Key::rackDelayLevel3},
        {&scales::convWidth(), "rackDelayLevel1", "Level 1", b.rackDelayLevel1,
         help::Key::rackDelayLevel1},
        {&scales::rackDelayModRate(), "rackDelayModRate", "Mod Rate", b.rackDelayModRate,
         help::Key::rackDelayModRate},
        {&scales::fraction01(), "rackDelayModDepth", "Mod Depth", b.rackDelayModDepth,
         help::Key::rackDelayModDepth},
    };
  if (k == "overdrive")
    return {
        // 9-pedal drive multimeter (see Overdrive.h): the shared sub-engine
        // is selected by the mode combo; Drive/Tone are the two effect knobs
        // (all 0..1, percent display). Output level is the base block's
        // "Out" knob (±24 dB) — no separate Level knob.
        {&scales::fraction01(), "overdriveDrive", "Drive", b.overdriveDrive,
         help::Key::overdriveDrive},
        {&scales::fraction01(), "overdriveTone", "Tone", b.overdriveTone,
         help::Key::overdriveTone},
    };
  if (k == "imperator")
    return {
        // Single-channel dual-stage overdrive (see Imperator.h): Drive into
        // the asymmetric soft rails, passive Tone/Presence network and
        // audio-taper Volume (stores the taper gain). Mix is the base block's
        // Mix knob (block defaults fully wet). Clip (Open|Soft|Hard) and
        // Supply (9V|12V|18V) ride the tile header as CycleToggle cycle
        // strips (EffectTile.cpp wiring, the echoBoost exclusion pattern) --
        // they are NOT face knobs, so they stay off this list.
        {&scales::fraction01(), "imperatorDrive", "Drive", b.imperatorDrive,
         help::Key::imperatorDrive},
        {&scales::imperatorPot(), "imperatorTone", "Tone", b.imperatorTone,
         help::Key::imperatorTone},
        {&scales::imperatorPot(), "imperatorPresence", "Presence", b.imperatorPresence,
         help::Key::imperatorPresence},
        {&scales::imperatorVolume(), "imperatorVolume", "Volume", b.imperatorVolume,
         help::Key::imperatorVolume},
    };
  if (k == "timotheos")
    return {
        // Transparent overdrive (see Timotheos.h): Drive/Bass/Tone/Level on
        // the 0..10 pot face (identity storage; the engine owns the taper and
        // the cut laws). Bass and Tone are CUT controls by design. Mix is the
        // base block's Mix knob (block defaults fully wet). Clip
        // (Open|Soft|Hard) and Supply (9V|12V|18V) ride the tile header as
        // CycleToggle cycle strips (EffectTile.cpp wiring, the echoBoost
        // exclusion pattern) -- they are NOT face knobs, so they stay off
        // this list.
        {&scales::timotheosPot(), "timotheosDrive", "Drive", b.timotheosDrive,
         help::Key::timotheosDrive},
        {&scales::timotheosPot(), "timotheosBass", "Bass", b.timotheosBass,
         help::Key::timotheosBass},
        {&scales::timotheosPot(), "timotheosTone", "Tone", b.timotheosTone,
         help::Key::timotheosTone},
        {&scales::timotheosPot(), "timotheosLevel", "Level", b.timotheosLevel,
         help::Key::timotheosLevel},
    };
  if (k == "echoBoost")
    return {
        // Single-JFET clean boost (see EchoBoost.h): Volume on the identity
        // dial (the engine owns the non-monotonic bridged law) + the +/-12 dB
        // In/Out trims. Mix is the base block's Mix knob (block defaults fully
        // wet). Tone (Dark|Mid|Brt) and Style (Vint|Mod|Hifi) ride the tile
        // header as CycleToggle cycle strips and Link as a 0/1 toggle button
        // (EffectTile.cpp wiring, the tapeTog* exclusion pattern) -- they are
        // NOT face knobs, so they stay off this list.
        {&scales::echoBoostVolume(), "echoBoostVolume", "Volume", b.echoBoostVolume,
         help::Key::echoBoostVolume},
        {&scales::echoBoostTrim(), "echoBoostInputTrim", "In Trim", b.echoBoostInputTrim,
         help::Key::echoBoostInputTrim},
        {&scales::echoBoostTrim(), "echoBoostOutputTrim", "Out Trim", b.echoBoostOutputTrim,
         help::Key::echoBoostOutputTrim},
    };
  if (k == "retroreverb")
    return {
        // 6-program modelled retro reverb (see RetroReverb.h). The mode
        // combo (header-left, like the other effects) selects the program;
        // these are the two rows of controls (all 0..1, percent display).
        // The Mix/In/Out trio is the base block's strip head.
        {&scales::fraction01(), "retroReverbDecay", "Decay", b.retroReverbDecay,
         help::Key::retroReverbDecay},
        {&scales::fraction01(), "retroReverbPre", "Pre", b.retroReverbPre,
         help::Key::retroReverbPre},
        {&scales::fraction01(), "retroReverbDiffusion", "Diffuse", b.retroReverbDiffusion,
         help::Key::retroReverbDiffusion},
        {&scales::fraction01(), "retroReverbCrossover", "XOver", b.retroReverbCrossover,
         help::Key::retroReverbCrossover},
        {&scales::fraction01(), "retroReverbTreble", "Treble", b.retroReverbTreble,
         help::Key::retroReverbTreble},
        {&scales::fraction01(), "retroReverbMid", "Mid", b.retroReverbMid,
         help::Key::retroReverbMid},
        {&scales::fraction01(), "retroReverbBass", "Bass", b.retroReverbBass,
         help::Key::retroReverbBass},
        {&scales::fraction01(), "retroReverbModRate", "ModRate", b.retroReverbModRate,
         help::Key::retroReverbModRate},
        {&scales::fraction01(), "retroReverbModDepth", "ModDepth", b.retroReverbModDepth,
         help::Key::retroReverbModDepth},
        {&scales::fraction01(), "retroReverbDirt", "Dirt", b.retroReverbDirt,
         help::Key::retroReverbDirt},
        {&scales::fraction01(), "retroReverbWidth", "Width", b.retroReverbWidth,
         help::Key::retroReverbWidth},
        // Alt: the 0/1 alternate-voicing toggle (the studioDelay T1-T4
        // onOff pattern). XL modes 6..27 only -- the engine ignores it on the
        // base programs until the base wave lands.
        {&scales::onOff(), "retroReverbAlt", "Alt", b.retroReverbAlt,
         help::Key::retroReverbAlt},
    };
  if (k == "rackreverb")
    return {
        // 80s studio-rack reverb (see RackReverb.h): the 5-preset mode (header-
        // left) is a preset loader; these are the rows of controls it re-seeds
        // and the character knobs (bits/noise/dark/hp/drive/width/mod) adjust
        // on top. 100% wet send/parallel, no dry path.
        {&scales::rackReverbDecay(), "rackReverbDecay", "Decay", b.rackReverbDecay,
         help::Key::rackReverbDecay},
        {&scales::rackReverbDamp(), "rackReverbDamp", "Damp", b.rackReverbDamp,
         help::Key::rackReverbDamp},
        {&scales::rackReverbPre(), "rackReverbPre", "Pre", b.rackReverbPre,
         help::Key::rackReverbPre},
        {&scales::rackReverbDiffuse(), "rackReverbDiffuse", "Diffuse", b.rackReverbDiffuse,
         help::Key::rackReverbDiffuse},
        {&scales::fraction01(), "rackReverbEarly", "Early", b.rackReverbEarly,
         help::Key::rackReverbEarly},
        {&scales::fraction01(), "rackReverbLate", "Late", b.rackReverbLate,
         help::Key::rackReverbLate},
        {&scales::rackReverbSize(), "rackReverbSize", "Size", b.rackReverbSize,
         help::Key::rackReverbSize},
        {&scales::rackReverbHp(), "rackReverbHp", "HP", b.rackReverbHp,
         help::Key::rackReverbHp},
        {&scales::rackReverbDark(), "rackReverbDark", "Dark", b.rackReverbDark,
         help::Key::rackReverbDark},
        {&scales::rackDelayDrive(), "rackReverbDrive", "Drive", b.rackReverbDrive,
         help::Key::rackReverbDrive},
        {&scales::rackDelayBits(), "rackReverbBits", "Bits", b.rackReverbBits,
         help::Key::rackReverbBits},
        {&scales::convWidth(), "rackReverbNoise", "Noise", b.rackReverbNoise,
         help::Key::rackReverbNoise},
        {&scales::convWidth(), "rackReverbWidth", "Width", b.rackReverbWidth,
         help::Key::rackReverbWidth},
        {&scales::rackDelayModRate(), "rackReverbModRate", "Mod Rate", b.rackReverbModRate,
         help::Key::rackReverbModRate},
        {&scales::fraction01(), "rackReverbModDepth", "Mod Depth", b.rackReverbModDepth,
         help::Key::rackReverbModDepth},
    };
  if (k == "studioCompressor")
    return {
        // 8-character studio compressor (see StudioCompressor.h). The mode
        // combo (header-left, like the other effects) selects the character;
        // these are the rows of controls. The Thr/Ratio/Atk/Rel readouts show
        // the CURRENT mode's native domain (dB, detent names, ms) via the
        // mode-aware scales in KnobScale.h — not a generic %.
        {&scales::scThreshold(b.studioCompressorMode), "studioCompressorThreshold", "Thr", b.studioCompressorThreshold,
         help::Key::studioCompressorThreshold},
        {&scales::scRatio(b.studioCompressorMode), "studioCompressorRatio", "Ratio", b.studioCompressorRatio,
         help::Key::studioCompressorRatio},
        {&scales::scAttack(b.studioCompressorMode), "studioCompressorAttack", "Atk", b.studioCompressorAttack,
         help::Key::studioCompressorAttack},
        {&scales::fraction01(), "studioCompressorMakeup", "Makeup", b.studioCompressorMakeup,
         help::Key::studioCompressorMakeup},
        {&scales::scRelease(b.studioCompressorMode), "studioCompressorRelease", "Rel", b.studioCompressorRelease,
         help::Key::studioCompressorRelease},
        {&scales::fraction01(), "studioCompressorKnee", "Knee", b.studioCompressorKnee,
         help::Key::studioCompressorKnee},
        // SAG REPLACES Drive in the UI (2026-11-28): the chain keeps the Drive
        // param (default, unused by the UI); the knob slot shows the level
        // droop as 0..100%.
        {&scales::fraction01(), "studioCompressorSag", "Sag", b.studioCompressorSag,
         help::Key::studioCompressorSag},
        // SC HP + 3-band post-EQ (see StudioCompressor.h). Order = the face
        // slot order: the first 9 entries bind to the gallery tile's 9 knob
        // cells (A-G + sig/mod); the next 6 (SC HP, Lo Freq, Mid Freq, Med
        // EQ, Mid Q, Hi Freq) are node-strip-only -- the 224px tile has no
        // third row, so the strip (2x9) is their home (the strip's row-2
        // visual order is the studioCompStripSpecs permutation, not this
        // order; review MAJOR-1).
        {&scales::eqGainDb(), "studioCompressorEqLowGain", "Low EQ", b.studioCompressorEqLowGain,
         help::Key::studioCompressorEqLowGain},
        {&scales::eqGainDb(), "studioCompressorEqHighGain", "Hi EQ", b.studioCompressorEqHighGain,
         help::Key::studioCompressorEqHighGain},
        {&scales::scHpHz(), "studioCompressorScHp", "SC HP", b.studioCompressorScHp,
         help::Key::studioCompressorScHp},
        {&scales::eqLowFreqHz(), "studioCompressorEqLowFreq", "Lo Freq", b.studioCompressorEqLowFreq,
         help::Key::studioCompressorEqLowFreq},
        {&scales::eqMidFreqHz(), "studioCompressorEqMidFreq", "Mid Freq", b.studioCompressorEqMidFreq,
         help::Key::studioCompressorEqMidFreq},
        {&scales::eqGainDb(), "studioCompressorEqMidGain", "Med EQ", b.studioCompressorEqMidGain,
         help::Key::studioCompressorEqMidGain},
        {&scales::eqMidQ(), "studioCompressorEqMidQ", "Mid Q", b.studioCompressorEqMidQ,
         help::Key::studioCompressorEqMidQ},
        {&scales::eqHighFreqHz(), "studioCompressorEqHighFreq", "Hi Freq", b.studioCompressorEqHighFreq,
         help::Key::studioCompressorEqHighFreq},
        // The None/Stan/HQ latency cycle rides the node strip's HEADER row as
        // a CycleToggle strip (entry 16, the imperator Clip/Supply pattern)
        // -- NOT a strip knob: the 2x9 studioCompFace has two Y-bands only
        // (review MAJOR-1), so the strip's knob table
        // (studioCompStripSpecs) deliberately excludes this entry.
        // 0 = None (zero-latency), 1 = Stan (default: near-zero AA),
        // 2 = HQ (the classic oversampled path) -- the engine's latency mode.
        {&scales::scLatencyMode(), "studioCompressorLatencyMode", "Mode",
         b.studioCompressorLatencyMode, help::Key::studioCompressorLatencyMode},
    };
  if (k == "stress8")
    return {
        // Stress-8 stereo compressor (see Stress8DSP.h). The 2026-12 input
        // redesign split the input side: In (the trim, applied FIRST,
        // -24..+24 dB, 0 dB at the centre) + Gain (the drive, 0..+30 dB,
        // factory default +14 dB -- a normalized operating point, the
        // defaults render unity), then Thr / Ratio / Atk / Rel / Makeup /
        // HPF / the three EQ gains / Detector, then the four EQ tuning knobs
        // (strip-only, the studioCompressor pattern). The COLOR and DYNAMICS
        // axes ride the header's two-axis mode selector (the Color column --
        // Clean / Dist 2 / Dist 3 / Grit / Transformer / Class A -- and the
        // Dynamics column -- Feed / FET / Program / Lift / AtMod), and the
        // stereo Link control left the product (the engine links the stereo
        // detector by default). The readouts show each control's
        // native domain (dB, ms, Hz, detent names) via the Stress-8 + shared
        // EQ scales in KnobScale.h -- not a generic %. Block Mix rides the
        // standard block-level blend (effectMix), so there is no stress8 mix
        // entry here. The tile face binds the FIRST eleven entries (the
        // Detector + the four EQ tuning knobs are node-strip-only).
        {&scales::gainDb(), "stress8InputTrim", "In", b.stress8InputTrim,
         help::Key::stress8InputTrim},
        {&scales::stress8InputGain(), "stress8InputGain", "Gain", b.stress8InputGain,
         help::Key::stress8InputGain},
        {&scales::stress8Threshold(), "stress8Threshold", "Thr", b.stress8Threshold,
         help::Key::stress8Threshold},
        {&scales::stress8Ratio(), "stress8Ratio", "Ratio", static_cast<double>(b.stress8Ratio),
         help::Key::stress8Ratio},
        {&scales::stress8Attack(), "stress8Attack", "Atk", b.stress8Attack,
         help::Key::stress8Attack},
        {&scales::stress8Release(), "stress8Release", "Rel", b.stress8Release,
         help::Key::stress8Release},
        {&scales::gainDb(), "stress8OutputGain", "Makeup", b.stress8OutputGain,
         help::Key::stress8OutputGain},
        {&scales::stress8Hpf(), "stress8Hpf", "HPF", b.stress8Hpf,
         help::Key::stress8Hpf},
        // The gallery row packs three EQ cells side by side at the 7-col
        // face's 30-px pitch, so the gain labels take the shortest form that
        // stays collision-free even at the adaptive fit's 10-px floor (the
        // "Lo EQ" family intersects its neighbours there); the node strip's
        // roomier rows carry "Low EQ" etc.
        {&scales::eqGainDb(), "stress8EqLowGain", "Low", b.stress8EqLowGain,
         help::Key::stress8EqLowGain},
        {&scales::eqGainDb(), "stress8EqMidGain", "Med", b.stress8EqMidGain,
         help::Key::stress8EqMidGain},
        {&scales::eqGainDb(), "stress8EqHighGain", "Hi", b.stress8EqHighGain,
         help::Key::stress8EqHighGain},
        {&scales::stress8DetectorMode(), "stress8DetectorMode", "Detector", static_cast<double>(b.stress8DetectorMode),
         help::Key::stress8DetectorMode},
        {&scales::eqLowFreqHz(), "stress8EqLowFreq", "Lo Freq", b.stress8EqLowFreq,
         help::Key::stress8EqLowFreq},
        {&scales::eqMidFreqHz(), "stress8EqMidFreq", "Mid Freq", b.stress8EqMidFreq,
         help::Key::stress8EqMidFreq},
        {&scales::eqMidQ(), "stress8EqMidQ", "Mid Q", b.stress8EqMidQ,
         help::Key::stress8EqMidQ},
        {&scales::eqHighFreqHz(), "stress8EqHighFreq", "Hi Freq", b.stress8EqHighFreq,
         help::Key::stress8EqHighFreq},
    };
  if (k == "ampspring")
    return {
        // Amp Spring stereo spring reverb (see AmpSpringDSP.h / the shared
        // AmpSpringRanges.h law table). Every continuous face is stored 0..1
        // and displayed through the ampspring:: table laws in KnobScale.h (the
        // identity storage contract: the block param IS the face). The TANK
        // (six tank models) and MIX (Pre / Verb / Duck) axes ride the
        // header's two-axis mode selector, so they are not entries here. The
        // preamp HPF/LPF pair sits after the core controls (the stress-8
        // filters-later pattern). The Preamp cycle is NOT an entry here (the
        // imperator Clip/Supply header-cycle pattern): it rides the tile
        // header's + the node strip's CycleToggle strips, and the sweep
        // probes it through the kind's toggleParam. The tile face binds ALL
        // FOURTEEN entries (the 8x2 face -- the In control-rework layout);
        // the entry order below IS the tile slot order (EffectTile::knobAt:
        // A-E, sig, mod, F-L). Block Mix rides the standard block-level
        // blend (effectMix), so there is no ampSpring mix entry here.
        // "Dwell" not "In"/"Drive" (the display rename): the knob drives the
        // SPRING TANK (the wet path) only -- the dry passthrough never rides
        // driveGain_, so a block-wide "In" was a misnomer (the reverb-only
        // Dwell copy precedent, EffectTile's conv/reverb relabel). The house
        // bipolar law (-24..+24 dB, centre 0 dB) never moved; the internal
        // key ampSpringDrive never moved (save contract).
        {&scales::asDriveDb(), "ampSpringDrive", "Dwell", b.ampSpringDrive,
         help::Key::ampSpringDrive},
        // "Tens" not "Tension": the 8-col face's 27-px column pitch kept the
        // full word touching its "Decay" neighbour even at the 10-px label-fit
        // floor (the tile-face abbreviation law: Pre/Intens/Pres/Duck/Vol).
        // "Intens" not "Intensity" (the mod wave's display rename: the knob
        // is the input STRIKE strength -- the internal key ampSpringExcitation
        // and the engine law never moved): the 9-char full word cannot clear
        // the 27-px pitch at any floor; "Intens" matches the abbreviation law.
        {&scales::asTension(), "ampSpringTension", "Tens", b.ampSpringTension,
         help::Key::ampSpringTension},
        {&scales::asDecay(), "ampSpringDecay", "Decay", b.ampSpringDecay,
         help::Key::ampSpringDecay},
        {&scales::asPredelayMs(), "ampSpringPredelay", "Pre", b.ampSpringPredelay,
         help::Key::ampSpringPredelay},
        {&scales::asExcitation(), "ampSpringExcitation", "Intens", b.ampSpringExcitation,
         help::Key::ampSpringExcitation},
        {&scales::asWidth(), "ampSpringWidth", "Width", b.ampSpringWidth,
         help::Key::ampSpringWidth},
        {&scales::asDucking(), "ampSpringDucking", "Duck", b.ampSpringDucking,
         help::Key::ampSpringDucking},
        {&scales::asVolumeDb(), "ampSpringVolume", "Vol", b.ampSpringVolume,
         help::Key::ampSpringVolume},
        {&scales::asHpf(), "ampSpringHpf", "HPF", b.ampSpringHpf,
         help::Key::ampSpringHpf},
        {&scales::asMidDb(), "ampSpringMid", "Mid", b.ampSpringMid,
         help::Key::ampSpringMid},
        {&scales::asPresenceDb(), "ampSpringPresence", "Pres", b.ampSpringPresence,
         help::Key::ampSpringPresence},
        {&scales::asLpf(), "ampSpringLpf", "LPF", b.ampSpringLpf,
         help::Key::ampSpringLpf},
        // The MODULATOR (the mod wave): the control rework moved both onto
        // the tile's bottom row (the 8x2 face); they ride the node strip and
        // the sweep as before. Both default OFF. Tile labels "Rate"/"Depth"
        // (the tile-face abbreviation law -- the 27-px pitch cannot clear the
        // 7-char ModRate/ModDepth words at the 10-px label-fit floor: they
        // collided with each other and clipped the tile's right edge); the
        // strip carries the full names.
        {&scales::asModRateHz(), "ampSpringModRate", "Rate", b.ampSpringModRate,
         help::Key::ampSpringModRate},
        {&scales::asModDepthMs(), "ampSpringModDepth", "Depth", b.ampSpringModDepth,
         help::Key::ampSpringModDepth},
    };
  if (k == "eptape")
    return {
        // EP Tape stereo tape echo (see EpTapeDSP.h / the shared
        // EpTapeRanges.h law table). Every continuous face is stored 0..1
        // and displayed through the eptape:: table laws in KnobScale.h (the
        // identity storage contract: the block param IS the face). The MODE
        // (Echo / Preamp + the appended character voicings Studio / Vintage /
        // Worn / Slap / Dub / Cosmic / Punch -- the engine's SoundOnSound slot
        // is hidden from the UI) and PREAMP (Early / Late / FET / Tube / Clean /
        // Grit / Modern / Fat / Air) axes ride the header's mode selector
        // + the node strip's family menu, so they are not entries here. Entry
        // order IS the tile slot order (EffectTile::knobAt: A-E, sig, mod,
        // F-L): the tile face binds ALL FOURTEEN entries (numParams_ = 14 on
        // the 8x2 face -- row 1 = Mix | In | Out | Time | Fdbk | Rec | Vol |
        // Wow, row 2 = Bass | Mid | Treb | Speed | Noise | Duck | Age |
        // Flutter; the 2026-12 8+8 wave). The tile keeps the
        // generic Out rail + the block Mix and SUPPRESSES the generic In rail
        // (the engine's In knob IS the input stage -- the AmpSpring law), so
        // there are no duplicate Input/Output pairs on the face. The 2026-12
        // UI tweak wave REMOVED the engine's Out Trim + Engine Mix strip knobs
        // (the engine pins its mix fully wet -- the block Mix owns the blend);
        // their state carriers stay pinned at the default faces. The strip
        // face (eptapeStripSpecs in NodeView.cpp) carries all sixteen.
        {&scales::epInDb(), "epTapeInGain", "In", b.epTapeInGain,
         help::Key::epTapeInGain},
        {&scales::epDelayMs(), "epTapeDelay", "Time", b.epTapeDelay,
         help::Key::epTapeDelay},
        // "Fdbk" not "Feedback" / "Vol" not "Volume" (the tile-face
        // abbreviation law: the 7-col face's 30-px column pitch cannot clear
        // the full words at the label-fit floor -- the AmpSpring "Tens" /
        // "Intens" precedent). The strip carries the full name ("Feedback",
        // the 2026-12 display rename of Sustain -- the epTapeSustain param key
        // and the 0..10 engine law never move; the readout is 0-100 %).
        {&scales::epSustain(), "epTapeSustain", "Fdbk", b.epTapeSustain,
         help::Key::epTapeSustain},
        {&scales::epRecord(), "epTapeRecord", "Rec", b.epTapeRecord,
         help::Key::epTapeRecord},
        {&scales::epEchoVolume(), "epTapeVolume", "Vol", b.epTapeVolume,
         help::Key::epTapeVolume},
        {&scales::epWow(), "epTapeWow", "Wow", b.epTapeWow,
         help::Key::epTapeWow},
        {&scales::epBassDb(), "epTapeBass", "Bass", b.epTapeBass,
         help::Key::epTapeBass},
        {&scales::epMidDb(), "epTapeMid", "Mid", b.epTapeMid,
         help::Key::epTapeMid},
        {&scales::epTrebleDb(), "epTapeTreble", "Treb", b.epTapeTreble,
         help::Key::epTapeTreble},
        {&scales::epVarispeedIps(), "epTapeVarispeed", "Speed", b.epTapeVarispeed,
         help::Key::epTapeVarispeed},
        {&scales::epNoise(), "epTapeNoise", "Noise", b.epTapeNoise,
         help::Key::epTapeNoise},
        {&scales::epDucking(), "epTapeDucking", "Duck", b.epTapeDucking,
         help::Key::epTapeDucking},
        {&scales::epAge(), "epTapeAge", "Age", b.epTapeAge, help::Key::epTapeAge},
        {&scales::epFlutter(), "epTapeFlutter", "Flut", b.epTapeFlutter,
         help::Key::epTapeFlutter},
    };
  if (k == "studioreverb")
    return {
        // 25-voice modelled studio reverb (see StudioReverb.h). The mode
        // combo (header-left, like the other effects) selects the voice;
        // these are the two rows of controls (all 0..1, percent display).
        // The Mix/In/Out trio is the base block's strip head.
        {&scales::fraction01(), "studioReverbDecay", "Decay", b.studioReverbDecay,
         help::Key::studioReverbDecay},
        {&scales::fraction01(), "studioReverbPre", "Pre", b.studioReverbPre,
         help::Key::studioReverbPre},
        {&scales::fraction01(), "studioReverbSize", "Size", b.studioReverbSize,
         help::Key::studioReverbSize},
        {&scales::fraction01(), "studioReverbDiffusion", "Diffuse", b.studioReverbDiffusion,
         help::Key::studioReverbDiffusion},
        {&scales::fraction01(), "studioReverbLoCut", "LoCut", b.studioReverbLoCut,
         help::Key::studioReverbLoCut},
        {&scales::fraction01(), "studioReverbHiCut", "HiCut", b.studioReverbHiCut,
         help::Key::studioReverbHiCut},
        {&scales::fraction01(), "studioReverbTone", "Tone", b.studioReverbTone,
         help::Key::studioReverbTone},
        {&scales::fraction01(), "studioReverbWidth", "Spread", b.studioReverbWidth,
         help::Key::studioReverbWidth},
        {&scales::fraction01(), "studioReverbModRate", "ModRate", b.studioReverbModRate,
         help::Key::studioReverbModRate},
        {&scales::fraction01(), "studioReverbModDepth", "ModDepth", b.studioReverbModDepth,
         help::Key::studioReverbModDepth},
        {&scales::fraction01(), "studioReverbDuck", "Duck", b.studioReverbDuck,
         help::Key::studioReverbDuck},
    };
  if (k == "springReverb")
    return {
        // Multi-coil mechanical spring reverb (see SpringReverb.h). All ten
        // knobs are stored 0..1 (fraction01); the engine derives real units
        // internally. The Mix/In/Out trio is the base block's strip head.
        {&scales::fraction01(), "springSize", "Size", b.springSize,
         help::Key::springSize},
        {&scales::fraction01(), "springResonance", "Resonance", b.springResonance,
         help::Key::springResonance},
        {&scales::fraction01(), "springDamping", "Damp", b.springDamping,
         help::Key::springDamping},
        {&scales::fraction01(), "springCoupling", "Couple", b.springCoupling,
         help::Key::springCoupling},
        {&scales::fraction01(), "springSpread", "Spread", b.springSpread,
         help::Key::springSpread},
        {&scales::fraction01(), "springPitch", "Pitch", b.springPitch,
         help::Key::springPitch},
        {&scales::fraction01(), "springCoils", "Coils", b.springCoils,
         help::Key::springCoils},
        {&scales::fraction01(), "springStages", "Stages", b.springStages,
         help::Key::springStages},
        {&scales::fraction01(), "springModRate", "ModRate", b.springModRate,
         help::Key::springModRate},
        {&scales::fraction01(), "springWidth", "Width", b.springWidth,
         help::Key::springWidth},
        {&scales::fraction01(), "springModDepth", "ModDepth", b.springModDepth,
         help::Key::springModDepth},
    };
  if (k == "oceanReverb")
    return {
        // 16-line active FDN ocean reverb (16 allocated; see OceanReverb.h).
        // All ten knobs are stored 0..1 (fraction01); the engine derives real
        // units internally. The Mix/In/Out trio is the base block's strip head.
        // Dedicated help::Key::ocean* copy -- the generic effect* keys read as
        // chorus/delay/plate and misdescribed these FDN controls.
        {&scales::fraction01(), "oceanSize", "Size", b.oceanSize,
         help::Key::oceanSize},
        {&scales::fraction01(), "oceanFeedback", "Feedback", b.oceanFeedback,
         help::Key::oceanFeedback},
        {&scales::fraction01(), "oceanDamping", "Damp", b.oceanDamping,
         help::Key::oceanDamping},
        {&scales::fraction01(), "oceanLoCut", "LoCut", b.oceanLoCut,
         help::Key::oceanLoCut},
        {&scales::fraction01(), "oceanPreDiffuse", "PreDiff", b.oceanPreDiffuse,
         help::Key::oceanPreDiffuse},
        {&scales::fraction01(), "oceanTankDiffuse", "TankDiff", b.oceanTankDiffuse,
         help::Key::oceanTankDiffuse},
        {&scales::fraction01(), "oceanModRate", "ModRate", b.oceanModRate,
         help::Key::oceanModRate},
        {&scales::fraction01(), "oceanModDepth", "ModDepth", b.oceanModDepth,
         help::Key::oceanModDepth},
        // Wave A: oceanSpread IS the M/S width control -- labelled "Width"
        // (the springWidth precedent); the persisted id stays "oceanSpread"
        // (display-only rename, PresetStore's values-never-touched law).
        {&scales::fraction01(), "oceanSpread", "Width", b.oceanSpread,
         help::Key::oceanSpread},
        {&scales::fraction01(), "oceanBloom", "Bloom", b.oceanBloom,
         help::Key::oceanBloom},
    };
  if (k == "fetCompressor")
    return {
        // FET feedback compressor (see FetCompressor.h). All
        // fifteen knobs are stored 0..1; the engine quantises the detents
        // (ratio / attack / release / detect) and derives real units
        // internally. Order maps to tile slots A,B,C,D,E,sig,mod,F,G,H on
        // the 7-col full face (numParams_ = 10 wires the first ten params;
        // Sag/Sat are strip-only):
        //   row 1: Mix Ratio Thr Atk Rel Mid Detect
        //   row 2: In  Pres  SC HP SC LP Body [empty] Out
        // Sag + Sat ride the node strip only. A ratio change re-bases B
        // (Threshold) to the button's internal value; the user's fine-tune
        // persists until the next ratio change.
        {&scales::fetRatio(), "fetRatio", "Ratio", b.fetRatio,
         help::Key::fetRatio},
        {&scales::fetThreshold(), "fetThreshold", "Thr", b.fetThreshold,
         help::Key::fetThreshold},
        {&scales::fetAttack(), "fetAttack", "Atk", b.fetAttack,
         help::Key::fetAttack},
        {&scales::fetRelease(), "fetRelease", "Rel", b.fetRelease,
         help::Key::fetRelease},
        {&scales::fetBody(), "fetBody", "Body", b.fetBody,
         help::Key::fetBody},
        {&scales::fetMid(), "fetMid", "Mid", b.fetMid,
         help::Key::fetMid},
        {&scales::fetPresence(), "fetPresence", "Pres", b.fetPresence,
         help::Key::fetPresence},
        {&scales::fetScHp(), "fetScHp", "SC HP", b.fetScHp,
         help::Key::fetScHp},
        {&scales::fetScLp(), "fetScLp", "SC LP", b.fetScLp,
         help::Key::fetScLp},
        // Detect: the 5-detent detector-topology knob (the engine's
        // detectModeName order; the scale snaps writes to k/4, exactly the
        // engine's detectIndexFromNorm quantiser).
        {&scales::fetDetect(), "fetDetect", "Detect", b.fetDetect,
         help::Key::fetDetect},
        {&scales::fetSag(), "fetSag", "Sag", b.fetSag,
         help::Key::fetSag},
        {&scales::fetSat(), "fetSat", "Sat", b.fetSat,
         help::Key::fetSat},
    };
  if (k == "tremolo")
    return {
        {&scales::tremoloRate(), "tremoloRateHz", "Rate", b.tremoloRateHz, help::Key::tremoloRate},
        {&scales::tremoloDepth(), "tremoloDepth", "Depth", b.tremoloDepth,
         help::Key::tremoloDepth},
        {&scales::chorusTone(), "tremoloTone", "Tone", b.tremoloTone,
         help::Key::tremoloTone},
        {&scales::tremoloLfo(), "tremoloWave", "Shape", (double)b.tremoloWave,
         help::Key::tremoloLfo},
        {&scales::fraction01(), "tremoloSpread", "Width", b.tremoloSpread,
         help::Key::tremoloSpread},  // stored 0..1: percent() (x100) wrote max and
                                     // snapped back on resync -- the reset glitch
    };
  if (k == "ampTremolo")
    // Style is NOT a face knob: it rides the node strip's mode line + menu
    // (the bbdChorus pattern -- NodeView modeTable/modeBlurb), so the face
    // carries Rate/Depth/Gain + the Mix/In/Out trio only.
    return {
        {&scales::ampTremoloRate(), "ampTremoloRateHz", "Rate", b.ampTremoloRateHz,
         help::Key::tremoloRate},
        {&scales::ampTremoloDepth(), "ampTremoloDepth", "Depth", b.ampTremoloDepth,
         help::Key::tremoloDepth},
        {&scales::ampTremoloGain(), "ampTremoloGainDb", "Gain", b.ampTremoloGainDb,
         help::Key::effectOutput},
    };
  if (k == "volume")
    return {
        {&scales::gainDb(), "volume", "Volume", b.volume, help::Key::volume},
    };
  if (k == "wave")
    return {
        {&scales::waveLevel(), "waveLevel", "Output", b.waveLevel, help::Key::waveLevel},
        {&scales::waveShape(), "waveShape", "Shape", (double)b.waveShape,
         help::Key::waveShape},
        {&scales::waveMode(), "waveMode", "Mode", (double)b.waveMode,
         help::Key::waveMode},
        {&scales::waveBurstRate(), "waveBurstRate", "Rate", b.waveBurstRate,
         help::Key::waveBurstRate},
        {&scales::waveBurstMs(), "waveBurstMs", "Len", b.waveBurstMs,
         help::Key::waveBurstMs},
        // Mode/Rate/Len (the 2026-11-21 Burst wave) are node-strip-only: the
        // wave FACE stays Output|Shape (user m08349); the tile gates them out
        // via numParams_=2 (EffectTile.cpp), the strip picks all five up here.
    };
  if (k == "compressor")
    return {
        {&scales::compRatio(), "compRatio", "Ratio", b.compRatio, help::Key::compRatio},
        {&scales::compAttack(), "compAttackMs", "Atk", b.compAttackMs,
         help::Key::compAttack},
        {&scales::compRelease(), "compReleaseMs", "Rel", b.compReleaseMs,
         help::Key::compRelease},
        // 5x2 face: Tone sits right of Release; Thresh + SC take row 2, and
        // the slot right of SC is the mode-dependent signature control:
        // KNEE for VCA, CLIP for the other four. syncCompSig() rebinds the
        // knob (scale/label/param/value) on every mode change and at build.
        // PUNCH is the header toggle.
        {&scales::compTone(), "compToneDb", "Tone", b.compToneDb, help::Key::compTone},
        {&scales::compThreshold(), "compThresholdDb", "Thresh", b.compThresholdDb, help::Key::compThreshold},
        {&scales::compScHp(), "compScHpHz", "SC", b.compScHpHz,
         help::Key::compScHp},
        (b.compMode == 0)
            ? EffectParams{&scales::compKnee(), "compKnee", "KNEE", b.compKnee,
                           help::Key::compKnee}
            : EffectParams{&scales::compClip(), "compClip", "CLIP", b.compClip,
                           help::Key::compClip},
    };
  if (k == "reverb")
    return {
        {&scales::reverbDecay(), "reverbDecayMs", "Decay", b.reverbDecayMs, help::Key::reverbDecay},
        {&scales::reverbPre(), "reverbPreMs", "Pre", b.reverbPreMs, help::Key::reverbPre},
        {&scales::reverbTone(), "reverbTone", "Tone", b.reverbTone, help::Key::reverbTone},
        {&scales::reverbSize(), "reverbSize", "Size", b.reverbSize, help::Key::reverbSize},
        {&scales::reverbWidth(), "reverbWidth", "Width", b.reverbWidth, help::Key::reverbWidth},
        // T-DAT-001 wave 3 (2026-10-17): the DAT Mod IS the shared post-wet
        // chorus layer (processSharedModSmear) -- params_.sharedMod, the
        // user-approved old-engine law (out = wet + amt*chorus, 6 incoherent
        // voices, tau-smoothed writes). The earlier in-loop LFO read
        // params_.mod and killed the wet (a tau there lowpassed the loop
        // itself); that path was removed. Same 0..1 scale + help key as
        // before (describes the Mod knob either way).
        {&scales::reverbSharedMod(), "reverbSharedMod", "Mod", b.reverbSharedMod, help::Key::reverbSharedMod},
        // 2026-10-17 PLT face v2: 7 base params (Decay, Pre, Tone, Size, Width,
        // Mod, LoCut) + 2 sig slots (Air/Early, bound via reverbSigParam).
        // Space dropped this round (engine-pinned at its 0.7 default) — LoCut
        // keeps its slot (knobF_ via knobAt) and gets its own gentle-then-
        // ramped taper (subtle over most of the sweep, ramps up near the top).
        {&scales::loCutTaper(), "reverbLoCut", "LoCut", b.reverbLoCut, help::Key::reverbLoCut},
    };
  if (k == "convolution") {
    // Full 7x2 surface: 12 knobs = the fixed Mix/Dwell/Out trio + these nine,
    // in slot order (A..E, sig, mod, F, G) matching the face rows:
    //   row 1: Mix  Dwell  Dry  Time  Pre  Start  End
    //   row 2: Width Mod  Out  F In  F Out
    // Start/End join the face (their old settings-view home is gone);
    // InCrv/OutCrv moved out of the face into the F In / F Out right-click
    // curve bands. "Dry" is the DRY-path level; the shared In knob is
    // re-labelled "Dwell" on the conv tile (wet input gain, +-18 dB window).
    const std::vector<EffectParams> full = {
        {&scales::convGain(), "convDry", "Dry", b.convDry, help::Key::convDry},
        {&scales::convPitch(), "convPitch", "Time", b.convPitch, help::Key::convPitch},
        {&scales::convPre(), "convPreMs", "Pre", b.convPreMs, help::Key::convPre},
        {&scales::convTrimScale(b.convRawSeconds), "convStartS", "Start",
         b.convStartS, help::Key::convStartS},
        {&scales::convTrimScale(b.convRawSeconds), "convEndS", "End",
         b.convEndS, help::Key::convEndS},
        {&scales::convWidth(), "convWidth", "Width", b.convWidth, help::Key::convWidth},
        {&scales::convMod(), "convMod", "Mod", b.convMod, help::Key::convMod},
        {&scales::convFade(), "convFadeIn", "F In", b.convFadeIn, help::Key::convFadeIn},
        {&scales::convFade(), "convFadeOut", "F Out", b.convFadeOut, help::Key::convFadeOut},
    };
    if (compact) {
      // 4x2: Time/Pre/Mod over Dwell/Width.
      const int sel[5] = {1, 2, 6, 0, 5};
      std::vector<EffectParams> c;
      for (int j = 0; j < 5; ++j) c.push_back(full[sel[j]]);
      return c;
    }
    return full;
  }
  if (k == "cabinet") {
    // Two-IR cabinet (user m02628, reverted m04061): Blend crossfades A->B;
    // per-IR Level (±24 dB) + Pan + Smooth + Punch + Phase (-180/0/+180, live)
    // + HP/Low/Mid/High/LP (the separate high- + low-pass + the 3-band EQ).
    // The two IR load buttons + the per-IR previews live on the tile face
    // (EffectTile), not as knobs. The node strip shows the full per-IR grid.
    const std::vector<EffectParams> full = {
        {&scales::fraction01(), "cabBlend", "Blend", b.cabBlend, help::Key::cabBlend},
        {&scales::convGain(), "cabLevelA", "Level A", b.cabLevelA, help::Key::cabLevelA},
        {&scales::convGain(), "cabLevelB", "Level B", b.cabLevelB, help::Key::cabLevelB},
        {&scales::fraction01(), "cabPanA", "Pan A", b.cabPanA, help::Key::cabPanA},
        {&scales::fraction01(), "cabPanB", "Pan B", b.cabPanB, help::Key::cabPanB},
        {&scales::phaseMs(), "cabPhaseTimeA", "PhTm A", b.cabPhaseTimeA,
         help::Key::cabPhaseTimeA},
    };
    if (compact) {
      // 4x2: Blend / Level A / Pan A over the shared trio.
      const int sel[3] = {0, 1, 3};
      std::vector<EffectParams> c;
      for (int j = 0; j < 3; ++j) c.push_back(full[sel[j]]);
      return c;
    }
    return full;
  }
  if (k == "namamp") {
    // NAM Amp strip face: the amp control chain around the loaded model
    // (effects/amphead/). Nine knobs + the In/Out/Mix trio = the strip's 12
    // cell cap, exactly: Voice/Amp/Pre are the model-side controls, the 3
    // tone-stack bands are the selectable amp EQ, the three low graphic-EQ
    // bands are the post-model EQ's low end. The upper graphic-EQ bands
    // (3k/10k), the Lo/Hi cuts and the enhancer stay in the state (handlers
    // in ProcessorChain.cpp) and will get a dedicated surface — they don't
    // fit the strip face.
    return {
        {&scales::ampFilterMode(), "ampFilterMode", "Voice", (double)b.ampFilterMode,
         help::Key::ampVoice},
        {&scales::ampToneStackStyle(), "ampToneStackStyle", "Amp",
         (double)b.ampToneStackStyle, help::Key::ampModel},
        {&scales::ampToneStackPre(), "ampToneStackPre", "Pre",
         b.ampToneStackPre ? 1.0 : 0.0, help::Key::ampPre},
        {&scales::ampToneStackBand(), "ampToneStackBass", "Bass", b.ampToneStackBass,
         help::Key::ampToneBass},
        {&scales::ampToneStackBand(), "ampToneStackMid", "Mid", b.ampToneStackMid,
         help::Key::ampToneMid},
        {&scales::ampToneStackBand(), "ampToneStackTreb", "Treb", b.ampToneStackTreb,
         help::Key::ampToneTreb},
        {&scales::ampEqDb(), "ampGraphicEqB0", "100", b.ampGraphicEqB0, help::Key::ampEq100},
        {&scales::ampEqDb(), "ampGraphicEqB1", "300", b.ampGraphicEqB1, help::Key::ampEq300},
        {&scales::ampEqDb(), "ampGraphicEqB2", "1k", b.ampGraphicEqB2, help::Key::ampEq1k},
    };
  }
  return {
      {&scales::chorusRateHz(), "chorusRateHz", "Rate", b.chorusRateHz, help::Key::effectRate},
      {&scales::chorusDepthMs(), "chorusDepthMs", "Depth", b.chorusDepthMs,
       help::Key::effectDepth},
      {&scales::chorusTone(), "chorusTone", "Tone", b.chorusTone,
       help::Key::effectTone},
      {&scales::chorusWave(), "chorusWave", "Shape", (double)b.chorusWave,
       help::Key::effectWave},
      {&scales::chorusSpread(), "chorusSpread", "Width", b.chorusSpread,
       help::Key::effectSpread},
  };
}

}  // namespace t3k::ui
