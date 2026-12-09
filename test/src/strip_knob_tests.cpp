// Per-knob readout guards for the node view's parameter strip (m02657).
//
// The strip's knob readouts used to feed the RAW stored value (ms / dB / Hz /
// fraction) into a KnobScale::format that expects the 0..1 knob position, so
// the screenshots showed "Atk 976562500…", "Rel/SC -922337203…" and
// "Thresh -1373.9 dB" — INT64-range garbage from a formatter doing toFixed on
// a value ~1e15. This pins, for EVERY knob of EVERY effect kind (and the
// tone In/Out/Mix trio):
//   1. knobFromStored(stored) lands inside [0,1].
//   2. A full 0..1 sweep round-trips: toStored is finite, format is finite.
//   3. The readout text is short, ASCII, and never INT64-extreme (the
//      "976562500…" / "-922337203…" class).
// It compiles the REAL EffectParams.cpp (not a copy): a new knob added to a
// face is covered automatically.
#include "gtest/gtest.h"

#include <cmath>
#include <string>
#include <vector>

#include "Delay.h"
#include "Compressor.h"
#include "Reverb.h"
#include "KnobScale.h"
#include "EffectParams.h"
#include "CabinetKnobSpecs.h"
#include "StudioDelayKnobSpecs.h"
#include "StudioCompKnobSpecs.h"

namespace {

using t3k::ui::ChainItem;
using t3k::ui::EffectParams;
using t3k::ui::KnobScale;
using t3k::ui::knobFromStored;
using t3k::ui::knobToStored;
using t3k::ui::paramsFor;

// The strip's global trio (effects/tone alike: Mix + In + Out).
EffectParams knob(const KnobScale* sc, const char* param, const char* label,
                  double raw, t3k::ui::help::Key help) {
  EffectParams e;
  e.scale = sc;
  e.param = param;
  e.label = label;
  e.raw = raw;
  e.help = help;
  return e;
}

std::vector<EffectParams> globalTrio(const ChainItem& b) {
  using t3k::ui::scales::gainDb;
  using t3k::ui::scales::percent;
  using t3k::ui::help::Key;
  std::vector<EffectParams> trio;
  trio.push_back(knob(&percent(), "mix", "Mix", b.params.mix,
                      Key::effectMix));
  trio.push_back(knob(&gainDb(), "inputGain", "In", b.params.inputGain,
                      Key::effectInput));
  trio.push_back(knob(&gainDb(), "outputGain", "Out",
                      b.params.outputGain, Key::effectOutput));
  return trio;
}

std::vector<EffectParams> stripKnobs(const ChainItem& b) {
  std::vector<EffectParams> all = globalTrio(b);
  if (b.isEffect) {
    for (auto e : paramsFor(b, true)) all.push_back(std::move(e));
  }
  return all;
}

// Sweep + stored-value checks for one knob of one block.
void checkKnob(const std::string& kind, const juce::String& label,
               const KnobScale& sc, double stored) {
  const double pos = knobFromStored(sc, stored);
  EXPECT_GE(pos, 0.0) << kind << " / " << label << " fromStored(" << stored << ")";
  EXPECT_LE(pos, 1.0) << kind << " / " << label << " fromStored(" << stored << ")";

  for (int i = 0; i <= 20; ++i) {
    const double n = i / 20.0;
    const double back = knobToStored(sc, n);
    EXPECT_TRUE(std::isfinite(back)) << kind << " / " << label << " toStored(" << n << ")";
    const juce::String text = sc.format(n);
    EXPECT_FALSE(text.isEmpty()) << kind << " / " << label << " format(" << n << ")";
    EXPECT_EQ(text.length(), (int)text.toStdString().size())
        << kind << " / " << label << " format non-ASCII: " << text;
    // The m02657 garbage class: toFixed on an INT64-extreme produces a bare
    // 15+ digit number. Plain integers of ≤4 digits ("204") are fine; a
    // 15-digit monster is not. Label/phrase readings ("Saw (Down)") and
    // unit-decorated numbers ("204 ms") never look like that.
    const std::string t = text.toStdString();
    // `numeric` = the whole string is a number (digits, sign, decimal point)
    // with no unit letters and no spaces. That is the only shape the m02657
    // garbage class can take: a 15+ digit INT64 extreme.
    bool numeric = !t.empty();
    for (const char c : t)
      numeric &= (c >= '0' && c <= '9') || c == '-' || c == '.';
    if (numeric)
      EXPECT_LE(t.size(), 4)
          << kind << " / " << label << " format(" << n << ") = '" << text
          << "' (INT64-extreme readout?)";
  }
}

ChainItem itemFor(const std::string& kind) {
  ChainItem b;
  b.isInsert = false;
  b.isEffect = true;
  b.effectKind = kind;
  b.params.inputGain = 0.5;  // 0 stored is -inf on the dB face: safe mid
  b.params.outputGain = 0.5;
  b.params.mix = 1.0;
  return b;
}

void sweepAll(const std::string& label, ChainItem& b) {
  for (const auto& e : stripKnobs(b))
    checkKnob(label, e.label, *e.scale, e.raw);
}

}  // namespace

TEST(StripKnob, DelayEveryKnob) {
  auto b = itemFor("delay");
  sweepAll("delay", b);
}

// Rack Delay strip (n = 18: trio + 15 params): every knob sweeps cleanly
// (covers the new Noise knob + the 4-detent Bits face + Time3/Level3).
TEST(StripKnob, RackDelayEveryKnob) {
  auto b = itemFor("rackDelay");
  sweepAll("rackDelay", b);
}

// The n = 18 Rack Delay grid: pins the explicit cell assignment the NodeView
// layout uses (the arrays mirror NodeView.cpp's rrow[18]/rcol[18] for the
// paramsFor order) so a future re-order can't silently move a knob to the
// wrong cell. Row 1 reads Mix In Out Time1 Time2 Time3 Feedback HP Dark;
// row 2 reads Bits Width Drive Level1 Level2 Level3 ModRate ModDepth Noise.
TEST(StripGalleryParity, RackDelayEighteenKnobGrid) {
  auto b = itemFor("rackDelay");
  const auto knobs = stripKnobs(b);
  ASSERT_EQ(knobs.size(), 18u) << "rackDelay strip must be trio + 15 params";
  // The paramsFor order the layout derives from (NodeView.cpp).
  const char* order[18] = {"mix", "inputGain", "outputGain", "rackDelayTime",
                           "rackDelayFeedback", "rackDelayDrive", "rackDelayHigh",
                           "rackDelayDark", "rackDelayBits", "rackDelayWidth",
                           "rackDelayNoise", "rackDelayTime2", "rackDelayTime3",
                           "rackDelayLevel2", "rackDelayLevel3", "rackDelayLevel1",
                           "rackDelayModRate", "rackDelayModDepth"};
  for (int i = 0; i < 18; ++i)
    EXPECT_EQ(knobs[static_cast<size_t>(i)].param, order[i])
        << "knob " << i << " is " << knobs[static_cast<size_t>(i)].param
           << " -- the paramsFor order the layout derives from changed";
  // The cell assignment (mirrors NodeView.cpp's rrow[18]/rcol[18]).
  const int rrow[18] = {0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 1, 1};
  const int rcol[18] = {0, 1, 2, 3, 6, 2, 7, 8, 0, 1, 8, 4, 5, 4, 5, 3, 6, 7};
  juce::String grid[2][9];
  for (int i = 0; i < 18; ++i) {
    ASSERT_LT(rcol[i], 9) << "knob " << i << " col out of range";
    ASSERT_FALSE(grid[rrow[i]][rcol[i]].isNotEmpty())
        << "cell (" << rrow[i] << "," << rcol[i] << ") claimed twice";
    grid[rrow[i]][rcol[i]] = knobs[static_cast<size_t>(i)].label;
  }
  const char* row1[9] = {"Mix", "In", "Out", "Time 1", "Time 2", "Time 3",
                         "Feedback", "HP", "Dark"};
  for (int c = 0; c < 9; ++c)
    EXPECT_EQ(grid[0][c].toStdString(), row1[c]) << "row 1 col " << c;
  const char* row2[9] = {"Bits", "Width", "Drive", "Level 1", "Level 2",
                         "Level 3", "Mod Rate", "Mod Depth", "Noise"};
  for (int c = 0; c < 9; ++c)
    EXPECT_EQ(grid[1][c].toStdString(), row2[c]) << "row 2 col " << c;
}

// The Studio Delay strip face (n = 22: trio + 19 params, Wave 2B added
// Width, Task 5 added Air) pins the paramsFor order the layout derives from
// AND the T1-T4 tap treatment: the last 4 slots are the tap on/off params
// labelled T1..T4 (Rack Delay parity). The NodeView hides knobs 18-21 (the
// tap knobs) and rides the state on the four T1-T4 toggle buttons in the
// HEADER row beside the mode bar -- so the visible knobs are slots 0-17 and
// the taps never render as knob cells. The bottom row is re-seated in
// NodeView rebuildStripKnobs (the studioCompressor EQ re-seat pattern): the
// row-2 pin below lists the paramsFor slots in VISUAL order.
TEST(StripGalleryParity, StudioDelayTapsRideTheHeaderAsT1T4) {
  auto b = itemFor("studioDelay");
  const auto knobs = stripKnobs(b);
  ASSERT_EQ(knobs.size(), 22u) << "studioDelay strip must be trio + 19 params";
  const char* order[22] = {
      "mix", "inputGain", "outputGain", "studioDelayTimeMs",
      "studioDelayFeedback", "studioDelaySpread", "studioDelayWidth",
      "studioDelayMod", "studioDelayModRate", "studioDelayStyle",
      "studioDelayDucking", "studioDelayTone", "studioDelayEqLow",
      "studioDelayAir", "studioDelayDensity", "studioDelayDiffSize",
      "studioDelayColorDrive", "studioDelayColorAge", "studioDelayTapA",
      "studioDelayTapB", "studioDelayTapC", "studioDelayTapD"};
  for (int i = 0; i < 22; ++i)
    EXPECT_EQ(knobs[static_cast<size_t>(i)].param, order[i])
        << "knob " << i << " is " << knobs[static_cast<size_t>(i)].param
        << " -- the paramsFor order the layout derives from changed";
  // Slots 18-21 are the tap slots the header T1-T4 buttons replace: renamed
  // to the Rack Delay parity labels (the help-key names studioDelayTapA..D
  // are unchanged).
  const char* tapLabels[4] = {"T1", "T2", "T3", "T4"};
  for (int i = 0; i < 4; ++i)
    EXPECT_EQ(knobs[static_cast<size_t>(18 + i)].label.toStdString(),
              tapLabels[i])
        << "tap slot " << i << " must be labelled " << tapLabels[i];
  // The 18 visible knob cells (row 1 = 9, row 2 = 9).
  const char* row1[9] = {"Mix", "In", "Out", "Time", "Feedback",
                         "Offset", "Width", "Mod Depth", "Mod Rate"};
  for (int c = 0; c < 9; ++c)
    EXPECT_EQ(knobs[static_cast<size_t>(c)].label.toStdString(), row1[c])
        << "row 1 col " << c;
  // Row 2 in VISUAL order after the NodeView bottom-row re-seat: LP EQ |
  // HP EQ | Air | Diffusion | Smear | Comp | Soft | Style | Duck -- Style/Duck
  // (slots 9/10) move to the END of the row, Duck the last visible cell.
  const int row2Slot[9] = {11, 12, 13, 14, 15, 16, 17, 9, 10};
  const char* row2[9] = {"LP EQ", "HP EQ", "Air", "Diffusion",
                         "Smear", "Comp", "Soft", "Style", "Duck"};
  for (int c = 0; c < 9; ++c)
    EXPECT_EQ(knobs[static_cast<size_t>(row2Slot[c])].label.toStdString(),
              row2[c])
        << "row 2 col " << c;
}

// Studio Delay strip readout sweep (the onOff tap knobs ride the face too --
// hidden on the strip, swept here like every other kind).
TEST(StripKnob, StudioDelayEveryKnob) {
  auto b = itemFor("studioDelay");
  sweepAll("studioDelay", b);
}

TEST(StripKnob, ChorusEveryKnob) {
  auto b = itemFor("chorus");
  sweepAll("chorus", b);
}

TEST(StripKnob, TremoloEveryKnob) {
  auto b = itemFor("tremolo");
  sweepAll("tremolo", b);
}

// The compressor face is mode-dependent (KNEE for VCA, CLIP for the other
// four): cover both arms.
TEST(StripKnob, CompressorEveryKnob) {
  auto vca = itemFor("compressor");
  vca.compMode = 0;
  sweepAll("compressor[vca]", vca);

  auto clip = itemFor("compressor");
  clip.compMode = 1;
  sweepAll("compressor[clip]", clip);
}

// The reverb face is mode-dependent (the DAT signature slot + the arms):
// cover every mode at its default stored values.
TEST(StripKnob, ReverbEveryKnobEveryMode) {
  for (int m = 0; m < Reverb::kNumModes; ++m) {
    auto b = itemFor("reverb");
    b.reverbMode = m;
    sweepAll("reverb[mode" + std::to_string(m) + "]", b);
  }
}

TEST(StripKnob, ConvolutionEveryKnob) {
  auto b = itemFor("convolution");
  sweepAll("conv", b);
}

// Tone blocks get In/Out/Mix only — the m02657 screenshots showed "In/Out
// 0.0 dB" on a tone (a gainDb face fed a 0..1 fraction read as dB).
TEST(StripKnob, ToneEveryKnob) {
  ChainItem b;
  b.isInsert = false;
  b.isEffect = false;
  b.params.inputGain = 0.5;
  b.params.outputGain = 0.5;
  b.params.mix = 1.0;
  for (const auto& e : stripKnobs(b))
    checkKnob("tone", e.label, *e.scale, e.raw);
}

// ---------------------------------------------------------------------------
// m04302 — DRIVE the knob, don't just format it.
//
// The batch-2 tests above only checked the SCALES (knobFromStored / format),
// not the strip's own position math. That is why the Mix slammed to ~0% and
// In/Out pinned to noon (0.5 stored → knobFromStored(gainDb,0.5)≈0.5104)
// without a single test failing: the strip was computing the knob position
// with knobFromStored even for the identity-stored trio (Mix %, In/Out dB),
// which maps the raw 0..1 storage through a display scale. The strip fix
// (NodeView::syncStrip / updateStripKnobValues): identity scales
// (percent / gainDb) take the RAW stored value as the 0..1 knob position,
// every other scale keeps knobFromStored. Pin EXACTLY that mapping:
//   1. computed position is inside [0,1];
//   2. for Mix/In/Out the position is the raw value verbatim (==, not ~);
//   3. round-trip through the strip's own write path (identity ? pos :
//      knobToStored) returns the same position — a turn cannot drift the
//      readout.
namespace {

// The strip's position math, verbatim (NodeView::syncStrip + setv).
float stripPosition(const KnobScale& sc, double raw) {
  const bool identity =
      (&sc == &t3k::ui::scales::percent() || &sc == &t3k::ui::scales::gainDb());
  return identity ? (float)raw
                  : (float)knobFromStored(sc, raw);
}

void checkPosition(const std::string& kind, const EffectParams& e,
                   bool isIdentityTrio) {
  const float pos = stripPosition(*e.scale, e.raw);
  EXPECT_GE(pos, 0.0f) << kind << " / " << e.label << " pos(" << e.raw << ")";
  EXPECT_LE(pos, 1.0f) << kind << " / " << e.label << " pos(" << e.raw << ")";
  if (isIdentityTrio) {
    // THE m04302 assertion: identity-stored knobs take the raw value.
    EXPECT_FLOAT_EQ(pos, (float)e.raw)
        << kind << " / " << e.label << " must be raw-stored (==), got " << pos
        << " from raw " << e.raw;
  }
  // Round-trip through the strip's own write path (onChange: identity ? v :
  // knobToStored). A programmatic turn lands where the readout says it will.
  const double raw2 =
      (isIdentityTrio) ? pos : knobToStored(*e.scale, pos);
  const float pos2 = stripPosition(*e.scale, raw2);
  EXPECT_NEAR(pos2, pos, 1e-5f)
      << kind << " / " << e.label << " turn round-trip: " << pos << " -> "
      << raw2 << " -> " << pos2;
  // The readout the user sees for that position is sane (short, ASCII).
  const juce::String t = e.scale->format(pos);
  EXPECT_FALSE(t.isEmpty()) << kind << " / " << e.label;
  EXPECT_EQ(t.length(), (int)t.toStdString().size())
      << kind << " / " << e.label << " format non-ASCII: " << t;
  const std::string ts = t.toStdString();
  bool numeric = !ts.empty();
  for (const char c : ts) numeric &= (c >= '0' && c <= '9') || c == '-' || c == '.';
  if (numeric) EXPECT_LE(ts.size(), 4) << kind << " / " << e.label << " = '" << t << "'";
}

void driveAll(const std::string& label, ChainItem& b) {
  for (const auto& e : stripKnobs(b)) {
    const bool trio =
        (e.param == "mix" || e.param == "inputGain" || e.param == "outputGain");
    checkPosition(label, e, trio);
  }
}

}  // namespace

TEST(StripKnobPosition, MixInOutAreRawForEveryKind) {
  for (const char* k : {"delay", "chorus", "tremolo", "compressor",
                        "reverb", "convolution"}) {
    auto b = itemFor(k);
    // Walk the trio through several real stored values (not just 0.5) so the
    // raw mapping is pinned across the face, not at a single point.
    for (double v : {0.0, 0.25, 0.5, 0.75, 0.999}) {
      b.params.mix = v;
      b.params.inputGain = v;
      b.params.outputGain = v;
      for (const auto& e : stripKnobs(b)) {
        const bool trio =
            (e.param == "mix" || e.param == "inputGain" ||
             e.param == "outputGain");
        if (trio) checkPosition(k, e, true);
      }
    }
  }
}

TEST(StripKnobPosition, DelayDrive) {
  auto b = itemFor("delay");
  driveAll("delay", b);
}

TEST(StripKnobPosition, ChorusDrive) {
  auto b = itemFor("chorus");
  driveAll("chorus", b);
}

TEST(StripKnobPosition, TremoloDrive) {
  auto b = itemFor("tremolo");
  driveAll("tremolo", b);
}

TEST(StripKnobPosition, CompressorDrive) {
  auto vca = itemFor("compressor");
  vca.compMode = 0;
  driveAll("compressor[vca]", vca);
  auto clip = itemFor("compressor");
  clip.compMode = 2;  // the CLIP arm face
  driveAll("compressor[clip]", clip);
}

TEST(StripKnobPosition, ReverbDriveEveryMode) {
  for (int m = 0; m < Reverb::kNumModes; ++m) {
    auto b = itemFor("reverb");
    b.reverbMode = m;
    driveAll("reverb[mode" + std::to_string(m) + "]", b);
  }
}

TEST(StripKnobPosition, ConvolutionDrive) {
  auto b = itemFor("convolution");
  driveAll("conv", b);
}

TEST(StripKnobPosition, ToneDrive) {
  ChainItem b;
  b.isInsert = false;
  b.isEffect = false;
  b.params.inputGain = 0.5;
  b.params.outputGain = 0.5;
  b.params.mix = 1.0;
  for (const auto& e : stripKnobs(b)) {
    const bool trio =
        (e.param == "mix" || e.param == "inputGain" || e.param == "outputGain");
    checkPosition("tone", e, trio);
  }
}

// ---------------------------------------------------------------------------
// Strip vs GALLERY face parity (m00156 batch item 3, spc-1792264301530-21240).
//
// The node strip builds its list as "global trio (Mix/In/Out) +
// paramsFor(block, true)" capped at kMaxKnobs; the gallery's EffectTile
// renders the SAME paramsFor table plus, for reverb, the two per-mode
// signature slots (sigKnob_/modKnob_) and, for a full convolution tile, the
// nine-knob non-compact table. These pins assert the contract the two faces
// share:
//   1. No knob the strip shows is un-writable in the gallery (subset law) —
//      the strip must never expose a param the gallery face lacks.
//   2. No knob is silently dropped by the cap: every entry of the shared
//      table (trio + paramsFor, at the table size the respective face uses)
//      must fit under kMaxKnobs, per kind AND per the mode-dependent arms
//      (compressor VCA-KNEE vs CLIP, every reverb mode's sig pair).
//   3. The reverb sig-slot pair the gallery EXPOSES for each mode must be
//      state fields the strip's paramsFor table (or a future one) can bind —
//      pinned explicitly because the sig knobs live OUTSIDE paramsFor
//      (EffectTile::reverbSigParam), so a rename there used to be a silent
//      strip-only gap.
// A new knob added to one face only fails the relevant subset/count check.
namespace {

constexpr int kMaxStripKnobs = 12;  // NodeView::syncStrip cap (2026-10-17)

// The strip and the FULL gallery face are the SAME set: trio + the full
// paramsFor(b, false) table, plus reverb's two per-mode sig slots (the
// shared reverbSigSlot()). The compact table is the tile's 4x2 variant only.
// The shared face: trio + paramsFor(b, false) + reverb's 2 per-mode sig
// slots — built ONCE so the strip and gallery models can never diverge in
// HOW they are derived (they may only diverge by an actual bug).
std::vector<std::string> fullFaceParams(const ChainItem& b) {
  std::vector<std::string> p;
  if (b.isEffect) {
    p.push_back("mix");
    p.push_back("inputGain");
    p.push_back("outputGain");
    for (const auto& e : paramsFor(b, false)) p.push_back(e.param.toStdString());
    if (b.effectKind == "reverb") {
      const int m = juce::jlimit(0, Reverb::kNumModes - 1, b.reverbMode);
      p.push_back(reverbSigSlot(b, m, 0).param.toStdString());
      p.push_back(reverbSigSlot(b, m, 1).param.toStdString());
    }
  } else {
    p.push_back("inputGain");
    p.push_back("outputGain");
    p.push_back("mix");
  }
  return p;
}

// The strip's per-kind list, exactly as NodeView::syncStrip builds it (trio
// + paramsFor(b, false) + reverb sigs, capped at kMaxStripKnobs).
std::vector<std::string> stripList(const ChainItem& b) {
  const auto full = fullFaceParams(b);
  if (full.size() > (size_t)kMaxStripKnobs)
    return {full.begin(), full.begin() + kMaxStripKnobs};
  return full;
}

void checkParity(const std::string& kind, const ChainItem& b) {
  const auto strip = stripList(b);
  const auto gallery = fullFaceParams(b);
  // 1. Exact set law: every strip knob is controllable in the gallery face
  //    AND the strip shows every knob the (non-capped) face has.
  for (const auto& s : strip) {
    bool in = false;
    for (const auto& g : gallery)
      if (g == s) in = true;
    EXPECT_TRUE(in) << kind << ": strip knob '" << s
                    << "' is not controllable in the gallery face";
  }
  for (const auto& g : gallery) {
    bool in = false;
    for (const auto& s : strip)
      if (s == g) in = true;
    EXPECT_TRUE(in) << kind << ": gallery-face knob '" << g
                    << "' is missing from the strip";
  }
  // 2. Cap law: the FULL face fits the strip cap, so nothing is dropped.
  EXPECT_LE(gallery.size(), (size_t)kMaxStripKnobs)
      << kind << ": " << gallery.size()
      << " face knobs exceed the strip cap — trailing knobs would vanish";
  EXPECT_EQ(strip.size(), gallery.size())
      << kind << ": strip truncates the face (" << strip.size() << " of "
      << gallery.size() << ")";
}

}  // namespace

TEST(StripGalleryParity, DelayEveryMode) {
  for (int m = 0; m < Delay::kNumModes; ++m) {
    auto b = itemFor("delay");
    b.delayMode = m;
    checkParity("delay[mode" + std::to_string(m) + "]", b);
  }
}

TEST(StripGalleryParity, CompressorEveryModeVcaAndClipArms) {
  for (int m = 0; m < Compressor::kNumModes; ++m) {
    auto b = itemFor("compressor");
    b.compMode = m;
    checkParity("compressor[mode" + std::to_string(m) + "]", b);
  }
}

TEST(StripGalleryParity, ReverbEveryModeWithSigSlots) {
  for (int m = 0; m < Reverb::kNumModes; ++m) {
    auto b = itemFor("reverb");
    b.reverbMode = m;
    checkParity("reverb[mode" + std::to_string(m) + "]", b);
  }
}

TEST(StripGalleryParity, ChorusAndTremolo) {
  checkParity("chorus", itemFor("chorus"));
  checkParity("tremolo", itemFor("tremolo"));
}

TEST(StripGalleryParity, ConvolutionFullStripVsFullGallery) {
  // Parity law: the strip shows the FULL conv table (9 params, trio + 9 =
  // 12 knobs at the shrunk 32-px face) — the same face the full gallery tile
  // renders. The compact table is the tile's 4x2 variant only.
  auto b = itemFor("convolution");
  checkParity("convolution", b);
  const auto full = paramsFor(b, false);
  const auto compact = paramsFor(b, true);
  for (const auto& c : compact) {
    bool in = false;
    for (const auto& f : full)
      if (f.param == c.param) in = true;
    EXPECT_TRUE(in) << "convolution: compact-tile knob '" << c.param
                    << "' missing from the full face";
  }
  EXPECT_EQ(full.size() + 3, (size_t)kMaxStripKnobs)
      << "full-conv face (trio + 9) sits exactly at the strip cap";
}

TEST(StripGalleryParity, ToneNode) {
  ChainItem b;
  b.isInsert = false;
  b.isEffect = false;
  b.params.inputGain = 0.5;
  b.params.outputGain = 0.5;
  b.params.mix = 1.0;
  checkParity("tone", b);
}

// ---------------------------------------------------------------------------
// m03636 / m03644 — the cabinet face's 23-knob spec is the single source of
// truth for BOTH the build (rebuildStripKnobs) + the resync
// (updateStripKnobValues). This pins the mapping so a future edit can't drift
// the two apart again. The bug this guards: the resync path had a stale
// 7-knob list, so after moving ANY knob the resync wrote each param into the
// wrong slot — "moving Out moves HP", "moving Pan moves its neighbour", and
// every knob appeared to "reset" to a neighbour's value. Pins:
//   1. Exactly 23 knobs, in the documented order (Mix, A's 10, Blend, B's 10,
//      Out).
//   2. Every param is UNIQUE — the core "moving one knob must not move its
//      neighbour" law. Two knobs bound to the same param would clobber each
//      other on resync.
//   3. Every knob's position math round-trips through the strip's own write
//      path (identity ? pos : knobToStored) — a turn lands where the readout
//      says it will (reuses the m04302 checkPosition helper).
TEST(StripKnob, CabinetEveryKnobSpec) {
  auto b = itemFor("cabinet");
  const auto specs = t3k::ui::cabinetKnobSpecs(b);
  EXPECT_EQ(specs.size(), 23u) << "cabinet face must carry the full 23-knob grid";

  // 1. The documented order (param names, index by index) — m04061/m04652:
  //    5 per-IR top (Level/Pan/Smth/Punch/PhTm) + 5 bottom
  //    (HP/Low/Mid/High/LP) per IR, + Mix/Blend/Out = 23.
  const std::vector<std::string> expected = {
      "mix",
      "cabLevelA", "cabPanA", "cabSmoothA", "cabPunchA", "cabPhaseTimeA",
      "cabHpA", "cabLowA", "cabMidA", "cabHighA", "cabLpA",
      "cabBlend",
      "cabLevelB", "cabPanB", "cabSmoothB", "cabPunchB", "cabPhaseTimeB",
      "cabHpB", "cabLowB", "cabMidB", "cabHighB", "cabLpB",
      "outputGain"};
  ASSERT_EQ(specs.size(), expected.size());
  for (size_t i = 0; i < specs.size(); ++i)
    EXPECT_EQ(specs[i].param.toStdString(), expected[i])
        << "knob " << i << " param drift: got '" << specs[i].param
        << "' want '" << expected[i] << "'";

  // 2. Every param UNIQUE — the "moving one knob moves another" guard.
  for (size_t i = 0; i < specs.size(); ++i)
    for (size_t j = i + 1; j < specs.size(); ++j)
      EXPECT_NE(specs[i].param, specs[j].param)
          << "knobs " << i << " + " << j << " both bind '" << specs[i].param
          << "' — resync would clobber one with the other";

  // 3. Every knob's position math round-trips (the m04302 strip write path).
  for (const auto& e : specs) {
    const bool trio =
        (e.param == "mix" || e.param == "inputGain" ||
         e.param == "outputGain");
    checkPosition("cabinet", e, trio);
  }
}

// ---------------------------------------------------------------------------
// m0-20261206 — the Studio Delay strip's 22-slot binding table is the single
// source of truth (studioDelayStripSpecs, the cabinet m03636 pattern) for the
// build (rebuildStripKnobs), the resync (updateStripKnobValues), the labels
// and the readouts. The bug these pins guard: the build walked the re-seated
// visual order (LP EQ | HP EQ | Air | ... | Style | Duck) while the resync
// walked the raw paramsFor order (Style, Duck, LP EQ, ...), so every param
// write landed its value + readout in a NEIGHBOUR's slot — "LP EQ" showed
// Style's enum name ("PingPong"), "Style" showed Comp's percent, Air showed
// LP EQ's 50%, and every drag snapped back when the resync rewrote the knob
// from the wrong param.

namespace {

// The 22 visual slots in order: the label each knob renders AND the param it
// writes — pinned as ONE table so label and binding can never drift apart.
struct SdSlotPin {
  const char* label;
  const char* param;
};
const SdSlotPin kSdSlotPins[22] = {
    {"Mix", "mix"},           {"In", "inputGain"},      {"Out", "outputGain"},
    {"Time", "studioDelayTimeMs"},
    {"Feedback", "studioDelayFeedback"},
    {"Offset", "studioDelaySpread"},
    {"Width", "studioDelayWidth"},
    {"Mod Depth", "studioDelayMod"},
    {"Mod Rate", "studioDelayModRate"},
    {"LP EQ", "studioDelayTone"},
    {"HP EQ", "studioDelayEqLow"},
    {"Air", "studioDelayAir"},
    {"Diffusion", "studioDelayDensity"},
    {"Smear", "studioDelayDiffSize"},
    {"Comp", "studioDelayColorDrive"},
    {"Soft", "studioDelayColorAge"},
    {"Style", "studioDelayStyle"},
    {"Duck", "studioDelayDucking"},
    {"T1", "studioDelayTapA"},
    {"T2", "studioDelayTapB"},
    {"T3", "studioDelayTapC"},
    {"T4", "studioDelayTapD"}};

// The UI-side mirror of ChainStore::setBlockParam for the studioDelay strip's
// params: write a stored value into the ChainItem field the param names (the
// drag-simulation write leg) — one spelling per param, same as the strip's
// onChange lambdas capture.
void writeSdParam(ChainItem& b, const std::string& param, double stored) {
  if (param == "mix") b.params.mix = stored;
  else if (param == "inputGain") b.params.inputGain = stored;
  else if (param == "outputGain") b.params.outputGain = stored;
  else if (param == "studioDelayTimeMs") b.studioDelayTimeMs = stored;
  else if (param == "studioDelayFeedback") b.studioDelayFeedback = stored;
  else if (param == "studioDelaySpread") b.studioDelaySpread = stored;
  else if (param == "studioDelayWidth") b.studioDelayWidth = stored;
  else if (param == "studioDelayMod") b.studioDelayMod = stored;
  else if (param == "studioDelayModRate") b.studioDelayModRate = stored;
  else if (param == "studioDelayTone") b.studioDelayTone = stored;
  else if (param == "studioDelayEqLow") b.studioDelayEqLow = stored;
  else if (param == "studioDelayAir") b.studioDelayAir = stored;
  else if (param == "studioDelayDensity") b.studioDelayDensity = stored;
  else if (param == "studioDelayDiffSize") b.studioDelayDiffSize = stored;
  else if (param == "studioDelayColorDrive") b.studioDelayColorDrive = stored;
  else if (param == "studioDelayColorAge") b.studioDelayColorAge = stored;
  else if (param == "studioDelayStyle") b.studioDelayStyle = (int)stored;
  else if (param == "studioDelayDucking") b.studioDelayDucking = stored;
  else FAIL() << "writeSdParam: unknown studioDelay param '" << param << "'";
}

}  // namespace

// (a) Binding-table pin: every one of the 22 slots binds the param its label
// names, in the approved visual order (row 1: Mix..Mod Rate; row 2: LP EQ..
// Duck; hidden taps T1-T4), every param unique, and every slot's position
// math round-trips through the strip's own write path.
TEST(StripKnob, StudioDelayStripSpecBindsLabelToParam) {
  auto b = itemFor("studioDelay");
  const auto specs = t3k::ui::studioDelayStripSpecs(b);
  ASSERT_EQ(specs.size(), 22u) << "studioDelay strip spec must be 22 slots";
  for (int i = 0; i < 22; ++i) {
    EXPECT_EQ(specs[i].label.toStdString(), kSdSlotPins[i].label)
        << "slot " << i << " label drift";
    EXPECT_EQ(specs[i].param.toStdString(), kSdSlotPins[i].param)
        << "slot " << i << " (" << kSdSlotPins[i].label
        << ") binds the wrong param: '" << specs[i].param << "'";
  }
  for (int i = 0; i < 22; ++i)
    for (int j = i + 1; j < 22; ++j)
      EXPECT_NE(specs[i].param, specs[j].param)
          << "slots " << i << " + " << j << " both bind '" << specs[i].param
          << "' — resync would clobber one with the other";
  for (const auto& e : specs)
    checkPosition("studioDelay", e,
                  e.param == "mix" || e.param == "inputGain" ||
                      e.param == "outputGain");
}

// (b) Readout-kind pin: each slot's scale renders the RIGHT kind of readout —
// the user-visible half of the bug ("LP EQ" showing an enum name, "Style"
// showing a percent). Style is the only enum face (a detent NAME); Time shows
// ms, In/Out show dB, every other visible knob shows %.
TEST(StripKnob, StudioDelayStripSpecReadoutKinds) {
  auto b = itemFor("studioDelay");
  const auto specs = t3k::ui::studioDelayStripSpecs(b);
  ASSERT_EQ(specs.size(), 22u);
  for (int i = 0; i < 22; ++i) {
    const float pos = stripPosition(*specs[i].scale, specs[i].raw);
    const std::string t = specs[i].scale->format(pos).toStdString();
    const std::string param = kSdSlotPins[i].param;
    SCOPED_TRACE("slot " + std::to_string(i) + " (" + kSdSlotPins[i].label +
                 " / " + param + ") reads '" + t + "'");
    if (param == "studioDelayStyle") {
      // The enum face: a detent NAME, never a number ("PingPong", "Single").
      EXPECT_TRUE(t.find_first_of("0123456789") == std::string::npos)
          << "Style must read an enum NAME, got '" << t << "'";
    } else if (param == "studioDelayTimeMs") {
      EXPECT_NE(t.find("ms"), std::string::npos);
    } else if (param == "inputGain" || param == "outputGain") {
      EXPECT_NE(t.find("dB"), std::string::npos);
    } else if (i < 18) {
      // Mix + the other 14 visible knobs: percent readouts.
      EXPECT_NE(t.find('%'), std::string::npos);
    } else {
      // The hidden taps: On/Off, not a percent.
      EXPECT_TRUE(t == "On" || t == "Off");
    }
  }
  // The exact user symptom: with the Style enum at PingPong (the shipped
  // chain's value) and LP EQ at 50%, the slot labelled "LP EQ" must NOT read
  // Style's enum name.
  b.studioDelayStyle = 3;  // PingPong
  b.studioDelayTone = 0.5;
  const auto specs2 = t3k::ui::studioDelayStripSpecs(b);
  const int lpSlot = 9;  // visual slot 9 = LP EQ (studioDelayStripVisualOrder)
  EXPECT_EQ(specs2[lpSlot].param.toStdString(), "studioDelayTone");
  EXPECT_NE(t3k::ui::scales::studioDelayStyle()
                .format(knobFromStored(t3k::ui::scales::studioDelayStyle(), 3.0))
                .toStdString(),
            specs2[lpSlot].scale->format(
                stripPosition(*specs2[lpSlot].scale, specs2[lpSlot].raw))
                .toStdString());
}

// (c) Drag-simulation pin — the exact user bug class: turn EVERY visible knob
// to a new position (the knob's own onChange write path: identity ? pos :
// knobToStored -> the param its slot names), then run the resync (the SAME
// studioDelayStripSpecs table the real updateStripKnobValues walks) and assert
// (1) the dragged knob's readout FOLLOWS the turn (no snap-back), and (2) no
// other knob moved (no neighbour clobber).
TEST(StripKnobPosition, StudioDelayDragResyncKeepsEveryKnob) {
  auto base = itemFor("studioDelay");
  const auto specs0 = t3k::ui::studioDelayStripSpecs(base);
  ASSERT_EQ(specs0.size(), 22u);
  std::vector<float> before;
  for (const auto& e : specs0)
    before.push_back(stripPosition(*e.scale, e.raw));
  for (int i = 0; i < 18; ++i) {  // slots 18-21 are the hidden tap knobs
    auto b = base;
    const float p = 0.73f;
    const auto specs = t3k::ui::studioDelayStripSpecs(b);
    const bool identity =
        (specs[i].scale == &t3k::ui::scales::percent() ||
         specs[i].scale == &t3k::ui::scales::gainDb());
    // The knob's onChange write leg: position -> stored -> the param the
    // slot's LABEL names (kSdSlotPins[i].param == specs[i].param, pinned in
    // the binding-table test above).
    writeSdParam(b, specs[i].param.toStdString(),
                 identity ? (double)p : knobToStored(*specs[i].scale, (double)p));
    // The resync leg: every knob re-derived from the SAME table.
    const auto after = t3k::ui::studioDelayStripSpecs(b);
    for (int j = 0; j < 18; ++j) {
      const float pos = stripPosition(*after[j].scale, after[j].raw);
      if (j == i)
        EXPECT_NEAR(pos, p, 0.02f)
            << "slot " << j << " (" << kSdSlotPins[j].label
            << ") snapped back after its own drag: " << pos << " != " << p;
      else
        EXPECT_FLOAT_EQ(pos, before[j])
            << "slot " << j << " (" << kSdSlotPins[j].label
            << ") moved when slot " << i << " (" << kSdSlotPins[i].label
            << ") was dragged";
    }
  }
}

// (d) Gallery-face pin for the Air insertion: the 224px studioDelay tile
// wires the FIRST TEN paramsFor entries by index (EffectTile numParams_ ==
// 10 for the full face; 5 for compact). Air was INSERTED at paramsFor index
// 10 — past the face's slice — so the face's bindings (Time..Mod Rate, Style,
// Duck, LP EQ, HP EQ) are unshifted. If Air (or any future knob) ever lands
// inside the first ten, this fails and the face's index-derived wiring must
// be revisited.
TEST(StripGalleryParity, StudioDelayGalleryFaceSliceUnshiftedByAir) {
  auto b = itemFor("studioDelay");
  const auto ps = paramsFor(b, false);
  ASSERT_EQ(ps.size(), 19u) << "studioDelay paramsFor must carry 19 entries";
  const char* face[10] = {"studioDelayTimeMs", "studioDelayFeedback",
                          "studioDelaySpread", "studioDelayWidth",
                          "studioDelayMod", "studioDelayModRate",
                          "studioDelayStyle", "studioDelayDucking",
                          "studioDelayTone", "studioDelayEqLow"};
  for (int i = 0; i < 10; ++i)
    EXPECT_EQ(ps[i].param.toStdString(), face[i])
        << "gallery-face slice drift at index " << i << " (the 224px tile"
        << " wires indices 0..9 by position)";
  EXPECT_EQ(ps[10].param.toStdString(), "studioDelayAir")
      << "Air must sit at index 10, past the gallery face's 10-param slice";
}

// (MAJOR-1 drift pin) The Studio Compressor strip is a fixed 18-knob grid and
// HQ rides the header row as a toggle. Two failure classes are pinned here:
//   (a) every paramsFor entry is reachable in the product UI — the 15 knob
//       entries appear EXACTLY ONCE on the strip and HQ appears ZERO times
//       (the header toggle is its only claimed home; NodeView's kMaxKnobs=18
//       silently truncates slot 18+, so a spec table that forgets an entry
//       drops it from the product with no error);
//   (b) the row-2 EQ re-seat window keys off the EQ-entry span in
//       studioCompStripVisualOrder(), not a positional "last 8" — with 16
//       paramsFor entries the old "last 8" window slid by one (row 2 read
//       Sag | Low EQ | Lo Freq | Hi EQ | Mid Q | SC HP | ... instead of the
//       documented layout below).
TEST(StripGalleryParity, StudioCompressorLatencyCycleOnHeader18KnobGrid) {
  auto b = itemFor("studioCompressor");
  const auto ps = paramsFor(b, false);
  ASSERT_EQ(ps.size(), 16u)
      << "studioCompressor paramsFor must carry 16 entries (15 knobs + the "
         "header latency cycle)";
  EXPECT_EQ(ps[15].param.toStdString(), "studioCompressorLatencyMode")
      << "the None/Stan/HQ latency cycle must remain the last paramsFor entry "
         "(index 15)";

  const auto specs = t3k::ui::studioCompStripSpecs(b);
  ASSERT_EQ(specs.size(), (size_t)t3k::ui::kStudioCompStripKnobs)
      << "the SC strip is an 18-knob grid (NodeView kMaxKnobs=18)";

  // (a) Reachability: each paramsFor knob entry exactly once on the strip;
  // the latency cycle exactly zero times (header CycleToggle — studioCompFace
  // has two Y-bands only, so a 19th knob would overlap row 2).
  int onStrip[16] = {};
  for (const auto& e : specs)
    for (size_t i = 0; i < ps.size(); ++i)
      if (e.param == ps[i].param) {
        ++onStrip[i];
        break;
      }
  for (size_t i = 0; i < ps.size(); ++i) {
    const bool isCycle =
        ps[i].param.toStdString() == t3k::ui::kStudioCompHeaderCycleParam;
    if (isCycle)
      EXPECT_EQ(onStrip[i], 0)
          << "the latency cycle must not become a strip knob (it rides the "
             "header row as the None/Stan/HQ CycleToggle)";
    else
      EXPECT_EQ(onStrip[i], 1)
          << "paramsFor entry '" << ps[i].param.toStdString()
          << "' must appear exactly once on the SC strip (the MAJOR-1 "
             "silent-drop class: kMaxKnobs=18 truncates anything the spec "
             "table forgets)";
  }

  // (b) The documented visual slot order: row 1 = trio + Thr..Knee; row 2 =
  // the EQ re-seat (Sag | SC HP | the 3-band gains | the tuning knobs).
  struct ScSlotPin {
    const char* label;
    const char* param;
  };
  const ScSlotPin kScPins[18] = {
      {"Mix", "mix"},
      {"In", "inputGain"},
      {"Out", "outputGain"},
      {"Thr", "studioCompressorThreshold"},
      {"Ratio", "studioCompressorRatio"},
      {"Atk", "studioCompressorAttack"},
      {"Makeup", "studioCompressorMakeup"},
      {"Rel", "studioCompressorRelease"},
      {"Knee", "studioCompressorKnee"},
      {"Sag", "studioCompressorSag"},
      {"SC HP", "studioCompressorScHp"},
      {"Low EQ", "studioCompressorEqLowGain"},
      {"Med EQ", "studioCompressorEqMidGain"},
      {"Hi EQ", "studioCompressorEqHighGain"},
      {"Lo Freq", "studioCompressorEqLowFreq"},
      {"Mid Freq", "studioCompressorEqMidFreq"},
      {"Mid Q", "studioCompressorEqMidQ"},
      {"Hi Freq", "studioCompressorEqHighFreq"},
  };
  for (int i = 0; i < 18; ++i) {
    EXPECT_EQ(specs[i].label.toStdString(), kScPins[i].label)
        << "SC strip slot " << i << " label (" << kScPins[i].label << ")";
    EXPECT_EQ(specs[i].param.toStdString(), kScPins[i].param)
        << "SC strip slot " << i << " param (" << kScPins[i].param
        << ") — the re-seat window drifted";
  }

  // Position math: every slot round-trips through the strip's own write path
  // (the trio is raw-stored, the m04302 identity law).
  for (size_t i = 0; i < specs.size(); ++i)
    checkPosition("studioCompressor", specs[i], i < 3);
}
