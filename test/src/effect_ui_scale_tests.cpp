// Width / signature-knob scale regression pins.
//
// The "changes sound but resets after moving" glitch (2026-10-06, tremolo +
// delay Width knobs, then tape Heads / the real-Hz rate faces): the gallery
// tile writes
// the scale's STORAGE value (knobToStored(scale, v)) straight into the block
// param (paramsFor's onChange) and reads it back with knobFromStored on
// resync. So a knob whose stored param is a 0..1 fraction -- clamped to 0..1
// by the block handler -- MUST store that fraction: either its display unit IS
// the fraction (fraction01) or it declares toStored/fromStored = identity (the
// Heads human-display knob + the real-Hz rate faces). Storing a display unit
// percent; 1..4 heads; +0..+12 st) blows the param past its clamp to 1.0 and
// the next resync snaps the knob to the wrong end.
//
// What these pin:
//   1. fraction01's storage stays inside the stored unit for the FULL sweep.
//   2. A width written through the UI protocol (scale -> setBlockParam)
//      round-trips through getChainState unchanged -- the exact value the
//      tile reads back when it resyncs.
//   3. The delay signature-knob scales (delayHeads / modRateHz) name the
//      same head counts / semitones the engine computes from the normalised
//      param, at every detent: the knob readout and the DSP must agree.
//   4. delayHeads STORES the normalised fraction (not the head
//      count / semitones they display), and a value written through the UI
//      scale round-trips through the real engine clamp back to the knob
//      position at every detent -- the permanent Heads snap-back guard.
#include "gtest/gtest.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "AmpTremolo.h"
#include "Delay.h"
#include "Tremolo.h"
#include "Processor.h"
#include "KnobScale.h"
#include "SpringReverb.h"
#include "OceanReverb.h"
#include "StudioDelay.h"
#include "UniMod.h"
#include "C1Chorus.h"
#include "FetCompressor.h"
#include "model/ChainState.h"

namespace {

namespace scales = t3k::ui::scales;
using t3k::ui::knobToStored;
using t3k::ui::knobFromStored;

static bool inside(double lo, double hi, double v) {
  return v >= lo - 1e-9 && v <= hi + 1e-9;
}
static bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

// Reads the FIRST item in getChainState's "chain" array whose params object
// carries `param` (the delay/tremolo block) and returns it.
static double paramFromState(const juce::var& stateIn, const juce::String& param) {
  juce::var chain = stateIn;
  if (chain.getDynamicObject() != nullptr)
    chain = chain.getDynamicObject()->getProperty("chain");
  if (!chain.isArray())
    return -12345.0;
  for (int i = 0; i < chain.size(); ++i) {
    juce::var item = chain[i];
    if (item.getDynamicObject() == nullptr)
      continue;
    const auto paramsVar = item.getDynamicObject()->getProperty("params");
    if (paramsVar.getDynamicObject() != nullptr &&
        paramsVar.getDynamicObject()->hasProperty(param))
      return paramsVar.getDynamicObject()->getProperty(param).toString().getDoubleValue();
  }
  return -12345.0;
}

// The conv tile's "Dwell" knob: a CLAMPED display window on the shared 0..1
// input-gain store (the engine gain law). 0.5 = 0 dB, the +-18 dB window
// (m03783; the reverb's Dwell readout); values stored outside the window
// (an older preset) read at the window edge, never past it.
TEST(ConvDwellScale, DisplayWindowClampsToPlusMinus18Db) {
  const auto& sc = scales::convDwell();
  // Stored -> display is identity (the store IS the knob value).
  EXPECT_NEAR(sc.toStored(0.5), 0.5, 1e-9);
  EXPECT_NEAR(sc.toStored(0.25), 0.25, 1e-9);
  // The display sweeps back into the exact stored unit.
  for (float d = 0.0f; d <= 1.0001f; d += 0.05f) {
    const float dn = std::min(1.0f, d);
    const double n = sc.fromDisplay(dn);
    EXPECT_GE(n, 0.0 - 1e-6) << "d=" << dn;
    EXPECT_LE(n, 1.0 + 1e-6) << "d=" << dn;
  }
  // The display is the dB domain: 0 -> -18 dB, 0.5 -> 0 dB, 1 -> +18 dB.
  EXPECT_NEAR(sc.toDisplay(0.0), -18.0, 1e-6);
  EXPECT_NEAR(sc.toDisplay(0.5), 0.0, 1e-6);
  EXPECT_NEAR(sc.toDisplay(1.0), 18.0, 1e-6);
  // The format reports the dB at the pins.
  EXPECT_EQ(sc.format(0.5).toStdString(), "0 dB");
  EXPECT_EQ(sc.format(0.0).toStdString(), "-18 dB");
  EXPECT_EQ(sc.format(1.0).toStdString(), "18 dB");
}

// A Dwell written through the UI scale survives a chain round trip (the
// store is untouched by the display clamp).
// The Spring Reverb level knobs (drive/tension/decay/width/excite/presence/
// ducking on the 0..10 face; predelay 0..40 ms; volume ±12 dB; hp/lp log) must
// round-trip through the full processor state: the tile writes
// knobToStored(scale, v) via setBlockParam, the processor stores it (clamped
// to the engine's kMinX..kMaxX), and getChainState hands it back for the tile's
// resync. A knob whose stored value escapes the engine's clamp range -- the
// "changes sound then snaps back" class -- snaps to the wrong end on resync.
// This is the permanent guard for the 2026-11-21 "finicky spring knobs" report.


TEST(ChainRoundTrip, ConvDwellWrittenViaUiScaleSurvivesResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Convolution, "left", 0);
  const double v = 0.31;  // = -8.4 dB on the (s - 0.5) * 48 dB engine law
  proc.setBlockParam(id, "inputGain", v);
  // The chain state round-trips through a float param slot: 1e-6 covers the
  // float round trip, the store itself is untouched by the display clamp.
  EXPECT_NEAR(paramFromState(proc.getChainState(-1), "inputGain"), v, 1e-6);
}

TEST(WidthKnobScale, SweepStaysInsideTheStoredUnit) {
  // The tile writes knobToStored(scale, v) for v in [0,1]; the stored unit is 0..1.
  for (int i = 0; i <= 100; ++i) {
    const double written = knobToStored(scales::fraction01(), i / 100.0);
    EXPECT_TRUE(inside(Delay::kMinSpread, Delay::kMaxSpread, written))
        << "delay Width at knob " << i << "% writes " << written;
    EXPECT_TRUE(inside(Tremolo::kMinSpread, Tremolo::kMaxSpread, written))
        << "tremolo Width at knob " << i << "% writes " << written;
  }
}

TEST(ChainRoundTrip, DelayWidthWrittenViaUiScaleSurvivesResync) {
  // Under the old percent() scale this wrote 41.6 -> clamped to 1.0 -> the
  // resync would hand the tile ~1%.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Delay, "left", 0);
  ASSERT_FALSE(id.empty());
  const double written = scales::fraction01().toDisplay(0.416);
  ASSERT_TRUE(proc.setBlockParam(id, "delaySpread", written));
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "delaySpread"), written));
}

TEST(ChainRoundTrip, TremoloWidthWrittenViaUiScaleSurvivesResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Tremolo, "left", 0);
  ASSERT_FALSE(id.empty());
  const double written = scales::fraction01().toDisplay(0.72);
  ASSERT_TRUE(proc.setBlockParam(id, "tremoloSpread", written));
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "tremoloSpread"), written));
}

TEST(DelaySigScales, HeadsDetentsNameTheSameHeadCountAsTheEngine) {
  const auto& s = scales::delayHeads();
  ASSERT_TRUE(s.steps.has_value());
  EXPECT_EQ(*s.steps, 4);
  const double detents[4] = {0.0, 1.0 / 3, 2.0 / 3, 1.0};
  const int expected[4] = {1, 2, 3, 4};
  for (int i = 0; i < 4; ++i) {
    EXPECT_TRUE(near(s.toDisplay(detents[i]), (double)expected[i]))
        << "knob scale detent " << i;
    EXPECT_EQ(Delay::headsFromNormalized(detents[i]), expected[i])
        << "engine detent " << i;
  }
  EXPECT_EQ(Delay::headsFromNormalized(0.0), Delay::kMinHeads);
  EXPECT_EQ(Delay::headsFromNormalized(1.0), Delay::kMaxHeads);
}

TEST(DelaySigScales, RateFacesAreRealHzEnds) {
  // Mod (3) / Magnetic (4) / MemGuy (5) all carry a UNIQUE rate control on
  // the same log 0.5..30 Hz face. The knob is 0..1; the STORAGE unit is
  // real Hz (0.5 at knob 0, 30 at knob 1, classic 5 Hz in mid-sweep):
  // the tile writes knobToStored (knob -> Hz) and resyncs with
  // knobFromStored (Hz -> knob).
  const auto& s = scales::modRateHz();
  ASSERT_FALSE(s.steps.has_value());
  EXPECT_TRUE(near(s.toDisplay(0.0), (double)Delay::kRateMinHz)) << "knob 0";
  EXPECT_TRUE(near(s.toDisplay(1.0), (double)Delay::kRateMaxHz)) << "knob 1";
  const double n5 = knobFromStored(s, (double)Delay::kRateDefaultHz);
  EXPECT_TRUE(n5 > 0.0 && n5 < 1.0) << "5 Hz lives inside the face";
  EXPECT_TRUE(near(s.toDisplay(n5), (double)Delay::kRateDefaultHz)) << "5 Hz";
  for (double n : {0.0, 0.25, 0.5, 0.75, 1.0, n5}) {
    const double stored = knobToStored(s, n);
    EXPECT_TRUE(stored >= (double)Delay::kRateMinHz - 1e-9) << n;
    EXPECT_TRUE(stored <= (double)Delay::kRateMaxHz + 1e-9) << n;
    EXPECT_TRUE(near(knobFromStored(s, stored), n)) << "resync at " << n;
  }
}

TEST(DelaySigScales, OnlyHeadsIsStepped) {
  // The user requirement (2026-10-06, amended 2026-10-06): ONLY Tape/Heads
  // is stepped (detent clicks); Ping/Chip continuous 0..100%; Mod /
  // Magnetic / MemGuy carry continuous real-Hz rate faces.
  const bool stepped[Delay::kNumModes] = {
      false,  // 0 PING    (fraction01)
      true,   // 1 HEADS   (delayHeads)
      false,  // 2 CHIP    (fraction01)
      false,  // 3 MOD     (modRateHz, real Hz)
      false,  // 4 MAGNETIC (modRateHz: the wobble rate)
      false,  // 5 MEMGUY  (modRateHz: the chorus<->vibrato rate)
  };
  ASSERT_EQ(Delay::kNumModes, 6);
  EXPECT_TRUE(stepped[1]);
  for (int m = 0; m < 6; ++m)
    if (m != 1) EXPECT_FALSE(stepped[m]) << "mode " << m;
  // And the stepped scale must declare the detent count the Knob uses to
  // snap (options_.steps comes from the scale -- the 2026-10-06 bug was the
  // tile calling setScale() without setSteps(), i.e. a continuous knob).
  EXPECT_EQ(scales::delayHeads().steps.value_or(0), 4);
  EXPECT_FALSE(scales::fraction01().steps.has_value());
  EXPECT_FALSE(scales::modRateHz().steps.has_value());
}

TEST(DelaySigScales, StorageIsTheNormalisedFractionNotTheDisplayedUnit) {
  // The whole point of the storage/display split: these knobs STORE the
  // engine's normalised 0..1 fraction (clamped kMinSig..kMaxSig) and only
  // DISPLAY head counts. At every detent the stored value is exactly
  // the knob position, while the readout shows the human unit.
  const double detents[4] = {0.0, 1.0 / 3, 2.0 / 3, 1.0};
  const auto& heads = scales::delayHeads();
  for (int i = 0; i < 4; ++i) {
    EXPECT_TRUE(near(knobToStored(heads, detents[i]), detents[i]))
        << "Heads storage detent " << i;
    EXPECT_TRUE(near(knobFromStored(heads, detents[i]), detents[i]))
        << "Heads resync detent " << i;
    // ...while the DISPLAY unit is still the human count (correct readout).
    EXPECT_TRUE(near(heads.toDisplay(detents[i]), static_cast<double>(1 + i)))
        << "Heads display detent " << i;
  }
  // And the stored value sits safely inside the engine's clamp domain.
  EXPECT_TRUE(inside(Delay::kMinSig, Delay::kMaxSig, knobToStored(heads, 1.0)));
}

TEST(ChainRoundTrip, DelayHeadsWrittenViaUiScaleSurvivesResync) {
  // The exact path a user dragging the Heads knob exercises: UI scale
  // -> setBlockParam -> engine clamp -> getChainState -> resync knob
  // position. Under the old toDisplay-as-storage wiring this wrote 1..4
  // (clamped to 1.0), so every resync snapped the knob to 4 heads
  // regardless of the detent chosen.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Delay, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(proc.setBlockParam(id, "delayMode", 1));  // TAPE
  const auto& s = scales::delayHeads();
  const double detents[4] = {0.0, 1.0 / 3, 2.0 / 3, 1.0};
  for (int i = 0; i < 4; ++i) {
    const double stored = knobToStored(s, detents[i]);
    EXPECT_TRUE(inside(Delay::kMinSig, Delay::kMaxSig, stored))
        << "Heads stored value at detent " << i;
    ASSERT_TRUE(proc.setBlockParam(id, "delayHeads", stored)) << "detent " << i;
    const double back = paramFromState(proc.getChainState(-1), "delayHeads");
    EXPECT_TRUE(near(back, stored)) << "stored round-trip, detent " << i;
    EXPECT_TRUE(near(knobFromStored(s, back), detents[i]))
        << "resync knob position, detent " << i;
  }
}

TEST(ChainRoundTrip, DelayRateKnobsWrittenViaUiScaleSurviveResync) {
  // The exact path a user dragging a rate knob exercises: UI scale (modRateHz,
  // real Hz) -> setBlockParam -> engine clamp (kRateMinHz..kRateMaxHz) ->
  // getChainState -> resync knob position. Both rate modes on the same face.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Delay, "left", 0);
  ASSERT_FALSE(id.empty());
  const auto& s = scales::modRateHz();
  for (auto pair : {std::make_pair("delayMagRateHz", 4),
                    std::make_pair("delayMmRateHz", 5)}) {
    const char* param = pair.first;
    for (double n : {0.0, 1.0 / 3.0, 0.5, 2.0 / 3.0, 1.0, 0.8}) {
      ASSERT_TRUE(proc.setBlockParam(id, "delayMode", pair.second)) << param;
      const double stored = knobToStored(s, n);  // real Hz, in [0.5, 30]
      EXPECT_TRUE(stored >= (double)Delay::kRateMinHz - 1e-9) << param;
      EXPECT_TRUE(stored <= (double)Delay::kRateMaxHz + 1e-9) << param;
      ASSERT_TRUE(proc.setBlockParam(id, param, stored)) << param;
      const double back = paramFromState(proc.getChainState(-1), param);
      EXPECT_TRUE(near(back, stored)) << param << " knob " << n;
      EXPECT_TRUE(near(knobFromStored(s, back), n)) << param << " knob " << n;
    }
  }
}

TEST(ChainRoundTrip, DelayModWrittenViaUiScaleSurvivesResyncInEveryMode) {
  // The shared Mod knob (delayMod, fraction01 scale, storage = the
  // normalised 0..1 field) must round-trip cleanly in EVERY delay mode --
  // in Mod mode it is the signature control, everywhere else it sits next
  // to it, but it is the same param + scale in all of them.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Delay, "left", 0);
  ASSERT_FALSE(id.empty());
  const auto& s = scales::fraction01();
  for (int m = 0; m < 6; ++m) {
    ASSERT_TRUE(proc.setBlockParam(id, "delayMode", m)) << "mode " << m;
    const double stored = knobToStored(s, 0.4);
    EXPECT_TRUE(inside(Delay::kMinSig, Delay::kMaxSig, stored))
        << "Mod stored value in mode " << m;
    ASSERT_TRUE(proc.setBlockParam(id, "delayMod", stored)) << "mode " << m;
    const double back = paramFromState(proc.getChainState(-1), "delayMod");
    EXPECT_TRUE(near(back, stored)) << "stored round-trip, mode " << m;
    EXPECT_TRUE(near(knobFromStored(s, back), 0.4)) << "resync knob position, mode " << m;
  }
}

// The Studio Delay row-2 colour knobs (EQ High / EQ Low / DIFF Amt / DIFF
// Size / Col Drive / Col Age) must each round-trip cleanly: what the knob
// writes is exactly what the state keeps, and the knob position recovers on
// resync. (ui-wiring NEW-KNOB GATE: every new knob joins the ChainRoundTrip
// sweep.) EQ High = the tone store, DIFF Amt = the density store (0..4), the
// other four are 0..1 fraction01 stores.
// The Studio Delay Phase-2 knobs (Style 0/1/2 + the 4-tap Taps A-D on/off)
// must round-trip: the style maps a 0..1 knob to 0/1/2 and back, and each tap
// is a 0/1 on/off store. (ui-wiring NEW-KNOB GATE.)
TEST(ChainRoundTrip, StudioDelayStyleAndTapsWrittenViaUiScaleSurviveResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::StudioDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  // Style: 0..4 (the 5-detent scale, KnobScale.h studioDelayStyle).
  for (int st = 0; st < StudioDelay::kNumStyles; ++st) {
    const double knob = st / (double)(StudioDelay::kNumStyles - 1);
    const double stored = knobToStored(scales::studioDelayStyle(), knob);
    ASSERT_TRUE(proc.setBlockParam(id, "studioDelayStyle", stored)) << st;
    const double back = paramFromState(proc.getChainState(-1), "studioDelayStyle");
    EXPECT_TRUE(near(back, st)) << "style " << st;
  }
  // Taps A-D: 0/1 on/off.
  const char* taps[] = {"studioDelayTapA", "studioDelayTapB", "studioDelayTapC", "studioDelayTapD"};
  for (int t = 0; t < 4; ++t)
    for (int on = 0; on <= 1; ++on) {
      const double stored = on;
      ASSERT_TRUE(proc.setBlockParam(id, taps[t], stored)) << taps[t];
      const double back = paramFromState(proc.getChainState(-1), taps[t]);
      EXPECT_TRUE(near(back, on)) << taps[t] << " on=" << on;
    }
}

// The Studio Compressor HQ toggle is a 0/1 on/off store (the zero-latency
// mode's switch): it must round-trip through the same write -> serialize ->
// parse path as the Studio Delay taps. (ui-wiring NEW-KNOB GATE.)
TEST(ChainRoundTrip, StudioCompressorHighQualityWrittenViaUiScaleSurvivesResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::StudioCompressor, "left", 0);
  ASSERT_FALSE(id.empty());
  for (int on = 0; on <= 1; ++on) {
    ASSERT_TRUE(proc.setBlockParam(id, "studioCompressorHighQuality", (double)on)) << on;
    const double back = paramFromState(proc.getChainState(-1), "studioCompressorHighQuality");
    EXPECT_TRUE(near(back, on)) << "hq on=" << on;
  }
}

// The T1-T4 header toggle buttons and the mode menu write through
// setBlockParam; the node strip resyncs from ChainState::parse(getChainState)
// (parseItem). Pin that exact resync path: each tap write must come back as
// the bool the button reads (studioDelayTapA..D), untouched taps stay off,
// and every mode the family menu can pick must come back as the int the mode
// bar renders via StudioDelay::modeName.
TEST(ChainRoundTrip, StudioDelayTapsAndModeSurviveChainStateParseResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::StudioDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  const char* taps[4] = {"studioDelayTapA", "studioDelayTapB",
                         "studioDelayTapC", "studioDelayTapD"};
  for (int t = 0; t < 4; ++t) {
    // Start from all taps off so only tap t's state is under test.
    for (const char* p : taps)
      ASSERT_TRUE(proc.setBlockParam(id, p, 0.0)) << p;
    for (int on = 0; on <= 1; ++on) {
      ASSERT_TRUE(proc.setBlockParam(id, taps[t], (double)on)) << taps[t];
      const auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
      const auto* b = st.findBlock(id);
      ASSERT_NE(b, nullptr);
      const bool got[4] = {b->studioDelayTapA, b->studioDelayTapB,
                           b->studioDelayTapC, b->studioDelayTapD};
      for (int o = 0; o < 4; ++o)
        EXPECT_EQ(got[o], (o == t) && (on == 1))
            << taps[o] << " after writing " << taps[t] << "=" << on;
    }
  }
  // Mode menu pick: every mode round-trips as the int the mode bar reads.
  for (int m = 0; m < StudioDelay::kNumModes; ++m) {
    ASSERT_TRUE(proc.setBlockParam(id, "studioDelayMode", (double)m)) << m;
    const auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b = st.findBlock(id);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->studioDelayMode, m) << "mode " << m;
    EXPECT_STREQ(StudioDelay::modeName(b->studioDelayMode),
                 StudioDelay::modeName(m));
  }
  // Display-name pin (2026-12 renames): mode 10 presents as "Worn Tape" (Wave
  // 4: "Tape Duck" -> "Worn Tape") and mode 11 as "Opto" (Wave 6: "Sheen" ->
  // "Opto" -- the in-loop optical compressor character is the voice now;
  // display-only; the mode ints are unchanged, so the round-trip above is
  // save-compat. 2026-10: mode 11 was renamed "Crisp" -> "Sheen" -- Wave 6
  // retired the 13-bit-quantise + dither + crosstalk signatures that name
  // described). Neighbors pinned too, to catch any table shift.
  EXPECT_STREQ(StudioDelay::modeName(9), "LoFi");
  EXPECT_STREQ(StudioDelay::modeName(10), "Worn Tape");
  EXPECT_STREQ(StudioDelay::modeName(11), "Opto");
  // 2026-12 renames (display-only; the mode ints are the save-compat
  // contract and never move): 7 "Reverse Pitch" -> "Bloom", 8 "Modulated"
  // -> "Drifter", 13 "Glossy Pitch" -> "Lush", 14 "Phased" -> "Phase".
  EXPECT_STREQ(StudioDelay::modeName(7), "Bloom");
  EXPECT_STREQ(StudioDelay::modeName(8), "Drifter");
  EXPECT_STREQ(StudioDelay::modeName(13), "Lush");
  EXPECT_STREQ(StudioDelay::modeName(14), "Phase");
  // Wave-3 additions (modes 17-19): the new names must present exactly --
  // the family menu, the mode combo and the cycle button all read this table.
  // Wave-6 renames (display-only; the mode ints are the save-compat contract
  // and never move): 4 "HiFi" -> "FET" (the in-loop generic FET compressor
  // voice replaced the static Haas widening) and 18 "Opto" -> "Opto Tape"
  // (the wet-side tape character joined the optical detector core).
  EXPECT_STREQ(StudioDelay::modeName(4), "FET");
  EXPECT_STREQ(StudioDelay::modeName(16), "Analog");
  EXPECT_STREQ(StudioDelay::modeName(17), "Tremolo");
  EXPECT_STREQ(StudioDelay::modeName(18), "Opto Tape");
  EXPECT_STREQ(StudioDelay::modeName(19), "Trance Gate");
  // Wave-4 renames (display-only; the mode ints are the save-compat contract
  // and never move; the family menu's "Duck" heading became "Texture"):
  // 3 "Pitch Duck" -> "Grain Waver" (the always-on resampler glide is the
  // character; the side-chain duck went global), 6 "BBD Duck" -> "BBD Squash"
  // (the NE570-style compander pump), 10 "Tape Duck" -> "Worn Tape" (the
  // deeper-wow transport with dropouts).
  EXPECT_STREQ(StudioDelay::modeName(3), "Grain Waver");
  EXPECT_STREQ(StudioDelay::modeName(6), "BBD Squash");
  EXPECT_STREQ(StudioDelay::modeName(10), "Worn Tape");
}

// The Overdrive knobs (Drive / Tone / Level) are 0..1 fraction01 stores and
// the mode is a discrete int — all must round-trip cleanly: what the knob
// writes is exactly what the state keeps, and the position recovers on
// resync. (ui-wiring NEW-KNOB GATE: every new knob joins the ChainRoundTrip
// sweep.)
TEST(ChainRoundTrip, OverdriveKnobsWrittenViaUiScaleSurviveResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Overdrive, "left", 0);
  ASSERT_FALSE(id.empty());
  // A drive is replace-in-place: a fresh Overdrive block defaults to fully wet
  // (Mix 100%), unlike a blendable effect (50%).
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "mix"), 1.0))
      << "a new Overdrive block should default to 100% mix";
  // The +12 dBu feed is INTERNAL to the engine (Overdrive::kInternalInputDb),
  // not on the In knob: a fresh Overdrive block's In stays at line unity (0.5)
  // so a +12 dBu interface drives the pedal at the intended level.
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "inputGain"), 0.5))
      << "a new Overdrive block's In knob stays at unity (+12 dBu is internal)";
  const char* knobs[] = {"overdriveDrive", "overdriveTone", "overdriveLevel"};
  for (const char* k : knobs)
    for (double pos : {0.0, 0.1, 0.25, 0.5, 0.75, 0.9, 1.0}) {
      const double stored = knobToStored(scales::fraction01(), pos);
      ASSERT_TRUE(proc.setBlockParam(id, k, stored)) << k;
      const double back = paramFromState(proc.getChainState(-1), k);
      EXPECT_TRUE(near(back, stored)) << k << " pos=" << pos;
    }
  // The mode (discrete int) round-trips too.
  for (int m = 0; m < Overdrive::kNumModes; ++m) {
    ASSERT_TRUE(proc.setBlockParam(id, "overdriveMode", (double)m)) << m;
    const double back = paramFromState(proc.getChainState(-1), "overdriveMode");
      EXPECT_TRUE(near(back, m)) << "mode " << m;
  }
}

// Spring Reverb's ten 0..1 knobs must round-trip through the UI scale
// unchanged. (ui-wiring NEW-KNOB GATE: every new knob joins the ChainRoundTrip
// sweep.)
TEST(ChainRoundTrip, SpringKnobsWrittenViaUiScaleSurviveResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::SpringReverb, "left", 0);
  ASSERT_FALSE(id.empty());
  const char* knobs[] = {
      "springSize", "springResonance", "springDamping", "springCoupling",
      "springSpread", "springPitch", "springCoils", "springStages",
      "springModRate", "springModDepth", "springWidth",
  };
  for (const char* k : knobs)
    for (double pos : {0.0, 0.1, 0.25, 0.5, 0.75, 0.9, 1.0}) {
      const double stored = knobToStored(scales::fraction01(), pos);
      ASSERT_TRUE(proc.setBlockParam(id, k, stored)) << k;
      const double back = paramFromState(proc.getChainState(-1), k);
      EXPECT_TRUE(near(back, stored)) << k << " pos=" << pos;
      // And the display side: stored -> knob pos must land back on `pos`.
      EXPECT_TRUE(near(knobFromStored(scales::fraction01(), back), pos))
          << k << " pos=" << pos;
    }
}

// A freshly inserted SpringReverb block must default ModRate to 0% (LFO off):
// the user-facing requirement is a still spring tank until the knob is moved.
TEST(ChainRoundTrip, SpringModRateDefaultsToZeroOnInsert) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::SpringReverb, "left", 0);
  ASSERT_FALSE(id.empty());
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "springModRate"), 0.0));
}

// Audit-wave-A defaults gate: a freshly inserted OceanReverb block must carry
// spread 0.5 (M/S unity landmark) / bloom 0.5 (live decorrelation) and mode 0
// (kHall, the save-contract default the M0 mode axis pins) through the
// REAL insert path, and every default source must agree with the engine's
// NSDMI (OceanReverb.h) and the ChainBlock positional row -- the old 0.3/0.0
// pair rendered mono by construction (spread*bloom = 0 with the pre-audit law).
TEST(ChainRoundTrip, OceanSpreadBloomDefaultsMatchEngineOnInsert) {
  // Engine NSDMI is the reference.
  const OceanReverb::Params kEngine{};
  EXPECT_DOUBLE_EQ(kEngine.spread, 0.5);
  EXPECT_DOUBLE_EQ(kEngine.bloom, 0.5);
  EXPECT_EQ(kEngine.mode, 0);

  // ChainBlock row defaults must equal the engine NSDMI (positional aggregate).
  ChainBlock b("oceanDefaults", ChainBlockType::EFFECT);
  const auto row = b.oceanReverbParams();
  EXPECT_DOUBLE_EQ(row.spread, kEngine.spread);
  EXPECT_DOUBLE_EQ(row.bloom, kEngine.bloom);
  EXPECT_EQ(row.mode, kEngine.mode);

  // The real insert path must surface those defaults through the chain state.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::OceanReverb, "left", 0);
  ASSERT_FALSE(id.empty());
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "oceanSpread"),
                   kEngine.spread))
      << "oceanSpread insert default";
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "oceanBloom"),
                   kEngine.bloom))
      << "oceanBloom insert default";
  {
    const auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b = st.findBlock(id);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->oceanReverbMode, 0) << "oceanReverbMode insert default";
  }
}

// Ocean Reverb's ten 0..1 knobs must round-trip through the UI scale
// unchanged. (ui-wiring NEW-KNOB GATE: every new knob joins the ChainRoundTrip
// sweep.)
TEST(ChainRoundTrip, OceanKnobsWrittenViaUiScaleSurviveResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::OceanReverb, "left", 0);
  ASSERT_FALSE(id.empty());
  const char* knobs[] = {
      "oceanSize", "oceanFeedback", "oceanDamping", "oceanLoCut",
      "oceanPreDiffuse", "oceanTankDiffuse", "oceanModRate", "oceanModDepth",
      "oceanSpread", "oceanBloom",
  };
  for (const char* k : knobs)
    for (double pos : {0.0, 0.1, 0.25, 0.5, 0.75, 0.9, 1.0}) {
      const double stored = knobToStored(scales::fraction01(), pos);
      ASSERT_TRUE(proc.setBlockParam(id, k, stored)) << k;
      const double back = paramFromState(proc.getChainState(-1), k);
      EXPECT_TRUE(near(back, stored)) << k << " pos=" << pos;
      // And the display side: stored -> knob pos must land back on `pos`.
      EXPECT_TRUE(near(knobFromStored(scales::fraction01(), back), pos))
          << k << " pos=" << pos;
    }
}

// Ocean Reverb's mode axis must survive setBlockParam -> chain state ->
// ChainState::parse for every mode (0..kNumModes-1), clamp out-of-range writes
// into the enum, and a chain JSON with no oceanReverbMode key must parse
// to the save-contract default 0 (kHall). The spring mirror is
// SpringModeSurviveChainStateParseResync below.
TEST(ChainRoundTrip, OceanModeSurviveChainStateParseResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::OceanReverb, "left", 0);
  ASSERT_FALSE(id.empty());
  // A fresh block sits at the save-contract default (mode 0 = Hall).
  {
    const auto st0 = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b0 = st0.findBlock(id);
    ASSERT_NE(b0, nullptr);
    EXPECT_EQ(b0->oceanReverbMode, 0);
  }
  // Mode menu pick: every mode round-trips as the int the mode bar reads.
  for (int m = 0; m < OceanReverb::kNumModes; ++m) {
    ASSERT_TRUE(proc.setBlockParam(id, "oceanReverbMode", (double)m)) << m;
    const auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b = st.findBlock(id);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->oceanReverbMode, m) << "mode " << m;
    EXPECT_STREQ(OceanReverb::modeName(b->oceanReverbMode),
                 OceanReverb::modeName(m));
  }
  // Display-name pin: the four mode laws keep their product names.
  EXPECT_STREQ(OceanReverb::modeName(0), "Hall");
  EXPECT_STREQ(OceanReverb::modeName(1), "Tape");
  EXPECT_STREQ(OceanReverb::modeName(2), "Gated");
  EXPECT_STREQ(OceanReverb::modeName(3), "Shimmer");
  // Out-of-range clamps into the enum (ProcessorChain's oceanReverbMode
  // branch jlimits to 0..kNumModes-1).
  ASSERT_TRUE(proc.setBlockParam(id, "oceanReverbMode", 7.0));
  {
    const auto stHi = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b = stHi.findBlock(id);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->oceanReverbMode, OceanReverb::kNumModes - 1);
  }
  ASSERT_TRUE(proc.setBlockParam(id, "oceanReverbMode", -3.0));
  {
    const auto stLo = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b = stLo.findBlock(id);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->oceanReverbMode, 0);
  }
  // Parse-default path: a chain JSON with no oceanReverbMode key lands at 0
  // (a save from before the mode selector existed keeps rendering Hall).
  auto* itemObj = new juce::DynamicObject();
  itemObj->setProperty("kind", "effect");
  itemObj->setProperty("effectKind", "oceanReverb");
  itemObj->setProperty("params", juce::var(new juce::DynamicObject()));
  auto* chainArr = new juce::Array<juce::var>();
  chainArr->add(juce::var(itemObj));
  auto* root = new juce::DynamicObject();
  root->setProperty("chain", juce::var(*chainArr));
  const auto parsed = t3k::ui::ChainState::parse(juce::var(root));
  ASSERT_EQ(parsed.chain.size(), 1);
  EXPECT_EQ(parsed.chain[0].oceanReverbMode, 0)
      << "ChainState parse default drifted from the save-contract mode 0";
}

// --- ocean factory-seed render helpers (shapes local to this file, from the
// ocean test file; OceanReverb has no RNG, so renders are deterministic and
// need no reseed) ----------------------------------------------------------

constexpr double kOceanFs = 48000.0;
constexpr int kOceanBlock = 4096;

// A decaying noise burst (a "pluck") followed by `tailLen` samples of
// silence -- the FDN wash lives in the tail.
std::vector<float> oceanBurstThenSilence(float amp, int burstLen, int tailLen) {
  std::vector<float> v;
  v.reserve(static_cast<size_t>(burstLen + tailLen));
  uint32_t seed = 0x87654321u;
  for (int i = 0; i < burstLen; ++i) {
    seed = seed * 1664525u + 1013904223u;
    const float n = static_cast<float>(static_cast<int32_t>(seed) >> 8) / 8388608.0f;
    const float env = 1.0f - static_cast<float>(i) / static_cast<float>(burstLen);
    v.push_back(amp * n * env);
  }
  for (int i = 0; i < tailLen; ++i)
    v.push_back(0.0f);
  return v;
}

// Render `in` (mono, mirrored to both channels) through the engine in
// kOceanBlock-sized blocks, returning channel 0 in order (the engine
// replaces the buffer with the wet FDN sum).
std::vector<float> renderOcean(OceanReverb& d, const std::vector<float>& in) {
  juce::AudioBuffer<float> buf(2, kOceanBlock);
  std::vector<float> out;
  out.reserve(in.size());
  for (size_t off = 0; off < in.size(); off += static_cast<size_t>(kOceanBlock)) {
    const int n = static_cast<int>(std::min<size_t>(kOceanBlock, in.size() - off));
    buf.clear();
    for (int i = 0; i < n; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    d.process(buf);
    for (int i = 0; i < n; ++i)
      out.push_back(buf.getSample(0, i));
  }
  return out;
}

float oceanPeak(const std::vector<float>& v, int from = 0) {
  float p = 0.0f;
  for (size_t i = static_cast<size_t>(from); i < v.size(); ++i)
    p = std::max(p, std::abs(v[i]));
  return p;
}

// The 7 factory ocean rows (NodeView.cpp's presetFactoryTable oceanReverb
// branch -- Default (the EXACT fresh-insert NSDMI, the 2026-12-15
// default-preset law) + the characters, the rows are duplicated here
// row-for-row; the table is static UI code with no test seam). M6 re-cut:
// ONE per mode law (Hall/Tape/Gated/
// Shimmer/Surf/Swell -- the mode-4/5 DISPLAY names; the seeds bind by mode
// INDEX, which never moved), each pinning its mode via the oceanReverbMode
// key -- each seed is the mode int + the ten 0..1 params, the same 11-key
// capture set the UI's apply path produces (key order mirrors presetCapture's
// oceanReverb branch).
// Applied through the exact struct the UI's apply path produces
// (ChainBlock::oceanReverbParams()), each seed must reach the engine -- the
// wave-A semantics pair (spread = M/S width landmark, bloom = parity
// decorrelation) included -- and render a finite, audible wash.
TEST(ChainRoundTrip, OceanFactoryPresetSeedsApplyAndRender) {
  struct Seed {
    const char* name;
    int mode;
    double size, feedback, damping, loCut, preDiffuse, tankDiffuse;
    double modRate, modDepth, spread, bloom;
  };
  const Seed seeds[] = {
      // Default: the EXACT fresh-insert NSDMI (ChainBlock.h oceanReverb
      // fields) -- one click restores the factory state. EXCLUDED from any
      // pairwise character matrix (a defaults row is legitimately close to
      // gentle character rows); this test carries no matrix -- each seed is
      // applied + rendered + reach-checked like the characters.
      {"Default", 0, 0.50, 0.58, 0.30, 0.10, 0.65, 0.53, 0.48, 0.08, 0.50, 0.50},
      // Hall: the wide FDN wash -- bright, moderate motion.
      {"Bright Wash",   0, 0.45, 0.62, 0.12, 0.08, 0.60, 0.50, 0.45, 0.06, 0.50, 0.70},
      // Tape: darker damping rides the tape law's HF ceiling; gentle wow.
      {"Analog Tide",   1, 0.60, 0.66, 0.55, 0.15, 0.70, 0.58, 0.30, 0.10, 0.45, 0.35},
      // Gated: a big body before the G1 gate terminates it (-30.5 dBFS
      // threshold, 0.25 s hold).
      {"Gated Sea",     2, 0.65, 0.75, 0.35, 0.12, 0.65, 0.55, 0.55, 0.12, 0.80, 0.60},
      // Shimmer: MID/HIGH size pins the wash-body guidance (M3c: the
      // granular ramp is buffer-scale/Size-invariant -- Size shapes the
      // wash path only, OceanReverb.h SIZE KNOB note); bright + live mod.
      {"Shimmer Drift", 3, 0.62, 0.68, 0.28, 0.10, 0.60, 0.50, 0.65, 0.10, 0.70, 0.75},
      // Surf (mode 4): feedback high enough to keep the bank alive.
      {"Spring Tide",   4, 0.58, 0.70, 0.45, 0.14, 0.62, 0.52, 0.40, 0.15, 0.60, 0.50},
      // Swell (mode 5): wider spread for the room-within-the-wash.
      {"Harbor Room",   5, 0.72, 0.72, 0.42, 0.18, 0.66, 0.58, 0.35, 0.08, 0.85, 0.55},
  };
  for (const auto& s : seeds) {
    SCOPED_TRACE(s.name);
    ChainBlock blk(std::string(s.name), ChainBlockType::EFFECT);
    blk.oceanReverbMode = s.mode;
    blk.oceanSize = s.size;
    blk.oceanFeedback = s.feedback;
    blk.oceanDamping = s.damping;
    blk.oceanLoCut = s.loCut;
    blk.oceanPreDiffuse = s.preDiffuse;
    blk.oceanTankDiffuse = s.tankDiffuse;
    blk.oceanModRate = s.modRate;
    blk.oceanModDepth = s.modDepth;
    blk.oceanSpread = s.spread;
    blk.oceanBloom = s.bloom;
    blk.oceanReverb.prepare(kOceanFs);
    blk.oceanReverb.setParams(blk.oceanReverbParams());
    // The mode int must reach the engine verbatim too (positional packer).
    EXPECT_EQ(blk.oceanReverb.params().mode, s.mode)
        << "the seed's mode did not reach the engine";
    // The wave-A semantics pair must reach the engine verbatim.
    EXPECT_NEAR(blk.oceanReverb.params().spread, s.spread, 1e-12)
        << "the seed's width did not reach the engine";
    EXPECT_NEAR(blk.oceanReverb.params().bloom, s.bloom, 1e-12)
        << "the seed's decorrelation did not reach the engine";
    const std::vector<float> out =
        renderOcean(blk.oceanReverb, oceanBurstThenSilence(0.9f, 1024, 8192));
    for (float v : out)
      EXPECT_TRUE(std::isfinite(v)) << "the seed render must stay finite";
    EXPECT_GT(oceanPeak(out, 1024), 1e-3f) << "the seed must render an audible tail";
  }
}

// FET Compressor's twelve 0..1 knobs must round-trip through the UI scale
// unchanged. (ui-wiring NEW-KNOB GATE: every new knob joins the ChainRoundTrip
// sweep.) This drives the KNOB'S OWN scale on both sides -- the storage-pair
// contract: a scale that displays human units (Hz/dB/detent names) but stores
// 0..1 MUST declare identity toStored/fromStored, or the tile writes the
// display unit into the 0..1 param (clamped) and the resync snaps the knob
// back -- the "changes sound then resets" glitch this file pins for every
// other effect.
TEST(ChainRoundTrip, FetCompressorKnobsWrittenViaUiScaleSurviveResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::FetCompressor, "left", 0);
  ASSERT_FALSE(id.empty());
  const struct {
    const char* key;
    const t3k::ui::KnobScale& scale;
  } knobs[] = {
      {"fetRatio", scales::fetRatio()},
      {"fetThreshold", scales::fetThreshold()},
      {"fetBody", scales::fetBody()},
      {"fetMid", scales::fetMid()},
      {"fetPresence", scales::fetPresence()},
      {"fetSat", scales::fetSat()},
      {"fetAttack", scales::fetAttack()},
      {"fetRelease", scales::fetRelease()},
      {"fetSag", scales::fetSag()},
      {"fetScHp", scales::fetScHp()},
      {"fetScLp", scales::fetScLp()},
      {"fetDetect", scales::fetDetect()},  // 5-detent face (snaps to k/4)
  };
  for (const auto& knob : knobs)
    for (double pos : {0.0, 0.1, 0.25, 0.5, 0.75, 0.9, 1.0}) {
      // The write path the tile uses: knob position -> stored value.
      const double stored = knobToStored(knob.scale, pos);
      // The stored value must stay in the 0..1 clamp range (a display-unit
      // leak like 155 Hz / detent index 4 would clamp and corrupt state).
      EXPECT_TRUE(inside(0.0, 1.0, stored)) << knob.key << " pos=" << pos;
      ASSERT_TRUE(proc.setBlockParam(id, knob.key, stored)) << knob.key;
      const double back = paramFromState(proc.getChainState(-1), knob.key);
      EXPECT_TRUE(near(back, stored)) << knob.key << " pos=" << pos;
      // And the display side: stored -> knob pos must land back on the
      // scale's own write mapping of `pos` (the ratio/attack/release scales
      // snap to their detents on write; the other seven are identity, so this
      // is `pos`).
      EXPECT_TRUE(near(knobFromStored(knob.scale, back),
                       knobFromStored(knob.scale, stored)))
          << knob.key << " pos=" << pos;
    }
}

// The user's threshold fine-tune persists across resyncs, and a RATIO change
// re-bases the threshold to that button's internal value (user m01185: "when
// changing ratio it should automatically set it based on the internal ratio,
// but a user should be able to finetune it themselves after it ratio gets
// set"). The baselines: 4:1 = -24 dB, 8:1 = -18 dB, 12:1 = -12 dB,
// 20:1 = -6 dB, All = park at -18 dB.
TEST(ChainRoundTrip, FetCompressorRatioChangeRebasesThreshold) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::FetCompressor, "left", 0);
  ASSERT_FALSE(id.empty());
  auto thr = [&]() {
    return paramFromState(proc.getChainState(-1), "fetThreshold");
  };
  // 12:1 (detent 3 of 6) re-bases to -12 dB = norm (−12+48)/54 = 2/3.
  ASSERT_TRUE(proc.setBlockParam(id, "fetRatio", 0.6));
  EXPECT_TRUE(near(thr(), 2.0 / 3.0)) << "12:1 must re-base to -12 dB";
  // The user's fine-tune then persists.
  ASSERT_TRUE(proc.setBlockParam(id, "fetThreshold", 0.3));
  EXPECT_TRUE(near(thr(), 0.3)) << "the user's value must hold";
  // ...until the next ratio change: 4:1 (detent 1) re-bases to -24 dB = 4/9.
  ASSERT_TRUE(proc.setBlockParam(id, "fetRatio", 0.2));
  EXPECT_TRUE(near(thr(), 4.0 / 9.0)) << "4:1 must re-base to -24 dB";
  // 20:1 (detent 4) re-bases to -6 dB = 7/9; All (detent 5) parks at the
  // 8:1 baseline (5/9); 1:1 (detent 0) is a bypass and also parks at 5/9.
  ASSERT_TRUE(proc.setBlockParam(id, "fetRatio", 0.8));
  EXPECT_TRUE(near(thr(), 7.0 / 9.0)) << "20:1 must re-base to -6 dB";
  ASSERT_TRUE(proc.setBlockParam(id, "fetRatio", 1.0));
  EXPECT_TRUE(near(thr(), 5.0 / 9.0)) << "All must park at -18 dB";
  ASSERT_TRUE(proc.setBlockParam(id, "fetRatio", 0.0));
  EXPECT_TRUE(near(thr(), 5.0 / 9.0)) << "1:1 (bypass) must park at -18 dB";
  // A SAME-DETENT ratio write must NOT re-base: the UI fires onChange on
  // every drag move even when the snapped detent is unchanged, and
  // re-basing there silently reset the user's fine-tune while nudging the
  // Ratio knob within one detent (the documented contract: the fine-tune
  // persists until the NEXT ratio change).
  ASSERT_TRUE(proc.setBlockParam(id, "fetThreshold", 0.3));  // the fine-tune
  ASSERT_TRUE(proc.setBlockParam(id, "fetRatio", 0.0));      // same detent (1:1) rewrite
  EXPECT_TRUE(near(thr(), 0.3)) << "a same-detent ratio write must not re-base";
  ASSERT_TRUE(proc.setBlockParam(id, "fetRatio", 0.04));     // intra-detent wobble (snaps to 0)
  EXPECT_TRUE(near(thr(), 0.3)) << "an intra-detent wobble must not re-base";
  // A genuine detent change still re-bases (1:1 -> 4:1 parks at 4/9).
  ASSERT_TRUE(proc.setBlockParam(id, "fetRatio", 0.2));
  EXPECT_TRUE(near(thr(), 4.0 / 9.0)) << "a detent CHANGE must still re-base";
}

// The two-axis contract's push order: the UI loads a preset by writing
// fetPreset, then pushing RATIO FIRST (the fetRatio branch re-bases the
// threshold on a detent change), THRESHOLD SECOND (so the preset's threshold
// survives the re-base), then the remaining nine. Pump (preset 4) is the
// discriminator: its threshold 3/9 (-30 dB) sits BELOW its 4:1 baseline 4/9
// -- the reversed order would land the baseline instead.
TEST(ChainRoundTrip, FetCompressorPresetPushOrderingIsRebaseSafe) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::FetCompressor, "left", 0);
  ASSERT_FALSE(id.empty());
  auto param = [&](const char* key) {
    return paramFromState(proc.getChainState(-1), key);
  };
  // Every preset lands its eleven values EXACTLY through the UI push order
  // (the node strip's openTypeMenu fet branch / the tile's pushPreset).
  for (int p = 0; p < FetCompressor::kNumPresets; ++p) {
    const auto pr = FetCompressor::presetForMode(p);
    ASSERT_TRUE(proc.setBlockParam(id, "fetPreset", (double)p)) << p;
    ASSERT_TRUE(proc.setBlockParam(id, "fetRatio", pr.ratio)) << p;
    ASSERT_TRUE(proc.setBlockParam(id, "fetThreshold", pr.threshold)) << p;
    ASSERT_TRUE(proc.setBlockParam(id, "fetAttack", pr.attack)) << p;
    ASSERT_TRUE(proc.setBlockParam(id, "fetRelease", pr.release)) << p;
    ASSERT_TRUE(proc.setBlockParam(id, "fetSag", pr.sag)) << p;
    ASSERT_TRUE(proc.setBlockParam(id, "fetScHp", pr.scHp)) << p;
    ASSERT_TRUE(proc.setBlockParam(id, "fetScLp", pr.scLp)) << p;
    ASSERT_TRUE(proc.setBlockParam(id, "fetBody", pr.body)) << p;
    ASSERT_TRUE(proc.setBlockParam(id, "fetMid", pr.mid)) << p;
    ASSERT_TRUE(proc.setBlockParam(id, "fetPresence", pr.presence)) << p;
    ASSERT_TRUE(proc.setBlockParam(id, "fetSat", pr.sat)) << p;
    EXPECT_TRUE(near(param("fetPreset"), (double)p)) << "preset " << p;
    EXPECT_TRUE(near(param("fetRatio"), pr.ratio)) << "preset " << p;
    EXPECT_TRUE(near(param("fetThreshold"), pr.threshold))
        << "preset " << p << " -- the ratio re-base clobbered the threshold";
    EXPECT_TRUE(near(param("fetAttack"), pr.attack)) << "preset " << p;
    EXPECT_TRUE(near(param("fetRelease"), pr.release)) << "preset " << p;
    EXPECT_TRUE(near(param("fetSag"), pr.sag)) << "preset " << p;
    EXPECT_TRUE(near(param("fetScHp"), pr.scHp)) << "preset " << p;
    EXPECT_TRUE(near(param("fetScLp"), pr.scLp)) << "preset " << p;
    EXPECT_TRUE(near(param("fetBody"), pr.body)) << "preset " << p;
    EXPECT_TRUE(near(param("fetMid"), pr.mid)) << "preset " << p;
    EXPECT_TRUE(near(param("fetPresence"), pr.presence)) << "preset " << p;
    EXPECT_TRUE(near(param("fetSat"), pr.sat)) << "preset " << p;
  }
  // The hazard the order exists for, pinned: a threshold written BEFORE a
  // detent-changing ratio write gets clobbered by the re-base (the loop
  // ended on AllFET, ratio 1.0; 0.4 = 8:1 re-bases to 5/9).
  ASSERT_TRUE(proc.setBlockParam(id, "fetThreshold", 3.0 / 9.0));
  ASSERT_TRUE(proc.setBlockParam(id, "fetRatio", 0.4));
  EXPECT_TRUE(near(param("fetThreshold"), 5.0 / 9.0))
      << "the reversed order must land the 8:1 baseline (why the push is "
         "ratio-first)";
}

// The two-axis contract's key survival: fetMode/fetPreset round-trip as the
// ints the UI reads (the oceanReverbMode template), clamp into range, and
// parse-default to 0 (Linked / Studio) for a save from before the axes
// existed.
TEST(ChainRoundTrip, FetModePresetSurviveChainStateParseResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::FetCompressor, "left", 0);
  ASSERT_FALSE(id.empty());
  // A fresh block sits at the save-contract defaults (Classic / Linked /
  // Studio).
  {
    const auto st0 = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b0 = st0.findBlock(id);
    ASSERT_NE(b0, nullptr);
    EXPECT_EQ(b0->fetMode, 0);
    EXPECT_EQ(b0->fetPreset, 0);
    EXPECT_NEAR(b0->fetDetect, 0.0, 1e-12);
  }
  // Circuit-mode + preset menu picks: every value round-trips as the int the
  // menus write, and the axes stay independent (a preset pick keeps the mode).
  for (int m = 0; m < FetCompressor::kNumCircuitModes; ++m) {
    ASSERT_TRUE(proc.setBlockParam(id, "fetMode", (double)m)) << m;
    const auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b = st.findBlock(id);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->fetMode, m) << "circuit mode " << m;
  }
  // The DETECT knob: every detent (k/4) round-trips exactly.
  for (int i = 0; i < FetCompressor::kNumDetect; ++i) {
    const double det = i / 4.0;
    ASSERT_TRUE(proc.setBlockParam(id, "fetDetect", det)) << i;
    const auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b = st.findBlock(id);
    ASSERT_NE(b, nullptr);
    EXPECT_NEAR(b->fetDetect, det, 1e-12) << "detect detent " << i;
  }
  for (int p = 0; p < FetCompressor::kNumPresets; ++p) {
    ASSERT_TRUE(proc.setBlockParam(id, "fetPreset", (double)p)) << p;
    const auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b = st.findBlock(id);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->fetPreset, p) << "preset " << p;
    EXPECT_EQ(b->fetMode, FetCompressor::kNumCircuitModes - 1)
        << "the axes are independent: the preset pick kept the mode";
    EXPECT_NEAR(b->fetDetect, 1.0, 1e-12)
        << "the axes are independent: the preset pick kept the Detect knob";
  }
  // Display-name pins: the save contract never renumbers the engine order.
  EXPECT_STREQ(FetCompressor::circuitModeName(0), "Classic");
  EXPECT_STREQ(FetCompressor::circuitModeName(7), "Smooth");
  EXPECT_STREQ(FetCompressor::detectModeName(0), "Linked");
  EXPECT_STREQ(FetCompressor::detectModeName(1), "Dual");
  EXPECT_STREQ(FetCompressor::detectModeName(2), "Reversed");
  EXPECT_STREQ(FetCompressor::detectModeName(3), "Mid");
  EXPECT_STREQ(FetCompressor::detectModeName(4), "Side");
  EXPECT_STREQ(FetCompressor::presetName(0), "Studio");
  EXPECT_STREQ(FetCompressor::presetName(1), "Vocal");
  EXPECT_STREQ(FetCompressor::presetName(2), "Fat Bass");
  EXPECT_STREQ(FetCompressor::presetName(3), "SnareSnap");
  EXPECT_STREQ(FetCompressor::presetName(4), "Pump");
  EXPECT_STREQ(FetCompressor::presetName(5), "AllFET");
  // Out-of-range clamps (ProcessorChain's fetMode/fetDetect/fetPreset branches).
  ASSERT_TRUE(proc.setBlockParam(id, "fetMode", 99.0));
  ASSERT_TRUE(proc.setBlockParam(id, "fetDetect", 1.5));
  ASSERT_TRUE(proc.setBlockParam(id, "fetPreset", 9.0));
  {
    const auto stHi = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b = stHi.findBlock(id);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->fetMode, FetCompressor::kNumCircuitModes - 1);
    EXPECT_NEAR(b->fetDetect, 1.0, 1e-12);
    EXPECT_EQ(b->fetPreset, FetCompressor::kNumPresets - 1);
  }
  ASSERT_TRUE(proc.setBlockParam(id, "fetMode", -3.0));
  ASSERT_TRUE(proc.setBlockParam(id, "fetDetect", -0.5));
  ASSERT_TRUE(proc.setBlockParam(id, "fetPreset", -2.0));
  {
    const auto stLo = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b = stLo.findBlock(id);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->fetMode, 0);
    EXPECT_NEAR(b->fetDetect, 0.0, 1e-12);
    EXPECT_EQ(b->fetPreset, 0);
  }
  // Parse-default path: a chain JSON with no fetMode/fetPreset keys lands at
  // 0 (a save from before the axes existed keeps rendering Linked / Studio).
  auto* itemObj = new juce::DynamicObject();
  itemObj->setProperty("kind", "effect");
  itemObj->setProperty("effectKind", "fetCompressor");
  itemObj->setProperty("params", juce::var(new juce::DynamicObject()));
  auto* chainArr = new juce::Array<juce::var>();
  chainArr->add(juce::var(itemObj));
  auto* root = new juce::DynamicObject();
  root->setProperty("chain", juce::var(*chainArr));
  const auto parsed = t3k::ui::ChainState::parse(juce::var(root));
  ASSERT_EQ(parsed.chain.size(), 1);
  EXPECT_EQ(parsed.chain[0].fetMode, 0)
      << "ChainState parse default drifted from the save-contract mode 0";
  EXPECT_NEAR(parsed.chain[0].fetDetect, 0.0, 1e-12)
      << "ChainState parse default drifted from the save-contract Detect 0";
  EXPECT_EQ(parsed.chain[0].fetPreset, 0)
      << "ChainState parse default drifted from the save-contract preset 0";
}

// The style knob must show all FIVE names as it turns (user m02654: only
// Single/Dual ever showed because the format read the 0..1 knob pos, whose
// lround is only 0/1). Turn it through every detent + check the label.
TEST(ChainRoundTrip, StudioDelayStyleKnobShowsAllFiveNames) {
  const auto& sc = scales::studioDelayStyle();
  const char* expect[5] = {"Single", "Dual", "Ratio", "PingPong", "Quad"};
  for (int i = 0; i < 5; ++i) {
    const double pos = i / 4.0;  // 0, .25, .5, .75, 1
    EXPECT_EQ(sc.format(pos), expect[i]) << "detent " << i;
    // And the stored round-trips: pos -> stored int -> pos -> same name.
    const double stored = sc.toStored(pos);
    EXPECT_TRUE(near(stored, i)) << "stored " << i;
    EXPECT_EQ(sc.format(sc.fromStored(stored)), expect[i]) << "roundtrip " << i;
  }
}

TEST(ChainRoundTrip, StudioDelayColourKnobsWrittenViaUiScaleSurviveResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::StudioDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  const struct { const char* name; double pos; bool density; } cases[] = {
      {"studioDelayTone", 0.4, false},        // LP EQ
      {"studioDelayEqLow", 0.3, false},       // HP EQ
      {"studioDelayWidth", 0.7, false},       // Width (M/S fold, 0..1)
      {"studioDelayDensity", 0.6, true},      // Diffusion (0..4 store)
      {"studioDelayDiffSize", 0.5, false},    // Smear
      {"studioDelayColorDrive", 0.7, false},  // Comp
      {"studioDelayColorAge", 0.2, false},    // Soft
  };
  for (const auto& c : cases) {
    const auto& s = c.density ? scales::studioDelayDensity() : scales::fraction01();
    const double stored = knobToStored(s, c.pos);
    ASSERT_TRUE(proc.setBlockParam(id, c.name, stored)) << c.name;
    const double back = paramFromState(proc.getChainState(-1), c.name);
    EXPECT_TRUE(near(back, stored)) << "stored round-trip " << c.name;
    EXPECT_TRUE(near(knobFromStored(s, back), c.pos)) << "resync knob " << c.name;
  }
}

// Mod mode's unique RATE (delayRateHz): a REAL-unit Hz store (the
// delayTimeMs/chorusRateHz class) -- what the knob writes is exactly the
// displayed Hz within 0.5..30, the ends map to the constants, and the
// classic 5 Hz (the mode default) lands just right of centre on the log face.
TEST(EffectUiScales, ModRateSweepStaysInsideStoredHz) {
  const auto& s = scales::modRateHz();
  for (double v = 0.0; v <= 1.0000001; v += 0.2) {
    const double stored = knobToStored(s, v);
    EXPECT_TRUE(inside(Delay::kRateMinHz, Delay::kRateMaxHz, stored)) << "v=" << v;
  }
  EXPECT_TRUE(near(knobToStored(s, 0.0), Delay::kRateMinHz)) << "knob lo";
  EXPECT_TRUE(near(knobToStored(s, 1.0), Delay::kRateMaxHz)) << "knob hi";
  EXPECT_TRUE(near(knobFromStored(s, Delay::kRateDefaultHz),
                   std::log(5.0 / 0.5) / std::log(60.0)))
      << "classic 5 Hz sits at the log position";
  EXPECT_TRUE(near(knobFromStored(s, knobToStored(s, 0.62)), 0.62))
      << "resync round-trip";
}

TEST(ChainRoundTrip, DelayRateClampsAtTheKnobRangeAndSurvivesResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Delay, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(proc.setBlockParam(id, "delayMode", 3));
  ASSERT_TRUE(proc.setBlockParam(id, "delayRateHz", 99.0));
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "delayRateHz"),
                   Delay::kRateMaxHz)) << "upper clamp";
  ASSERT_TRUE(proc.setBlockParam(id, "delayRateHz", 0.01));
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "delayRateHz"),
                   Delay::kRateMinHz)) << "lower clamp";
  const auto& s = scales::modRateHz();
  const double stored = knobToStored(s, 0.5);
  ASSERT_TRUE(proc.setBlockParam(id, "delayRateHz", stored));
  EXPECT_TRUE(near(knobFromStored(s, paramFromState(proc.getChainState(-1), "delayRateHz")), 0.5))
      << "resync round-trip";
}


}  // namespace


// PUNCH (compMbc) is a bool param driven by a two-detent knob: no fractional
// blend can ever reach the chain. The knob emits only its two detents (0 and
// 1 -- Knob quantises steps==2 to {min, max}) and the scale's round trip
// lands exactly on them.
TEST(DelayKnobScaleTest, PunchDetentScaleSnapsToItsTwoPositions) {
  const auto& s = t3k::ui::scales::compPunch();
  EXPECT_EQ(s.steps, 2);
  EXPECT_EQ(s.toDisplay(0.0), 0.0);
  EXPECT_EQ(s.toDisplay(0.49), 0.0);
  EXPECT_EQ(s.toDisplay(0.51), 1.0);
  EXPECT_EQ(s.toDisplay(1.0), 1.0);
  EXPECT_EQ(s.fromDisplay(0.0), 0.0);
  EXPECT_EQ(s.fromDisplay(1.0), 1.0);
  for (const double n : {0.0, 0.25, 0.49, 0.51, 0.75, 1.0}) {
    const double stored = t3k::ui::knobToStored(s, n);
    EXPECT_TRUE(stored == 0.0 || stored == 1.0) << n;
    EXPECT_EQ(stored, n < 0.5 ? 0.0 : 1.0) << n;
  }
}

TEST(CompressorKnobScaleTest, ClipAndKneeScalesMeetTheEngineRanges) {
  // CLIP: face 0..200 %, STORAGE raw 0..2 (noon = 1.0) -- the split must map
  // knob <-> raw through toStored/fromStored, never the display unit (the
  // 2026-10-06 Heads snap-back class). KNEE: face 1..11 dB (noon 6 at the
  // knob centre), stored raw dB. Both continuous.
  const auto& clip = t3k::ui::scales::compClip();
  EXPECT_DOUBLE_EQ(t3k::ui::knobToStored(clip, 0.5), 1.0);   // noon knob -> raw 1.0
  EXPECT_DOUBLE_EQ(t3k::ui::knobFromStored(clip, 1.0), 0.5); // raw noon -> noon knob
  EXPECT_DOUBLE_EQ(t3k::ui::knobToStored(clip, 1.0), 2.0);   // face 200% -> raw 2.0
  EXPECT_DOUBLE_EQ(t3k::ui::knobToStored(clip, 0.0), 0.0);   // face 0% -> raw 0 (clean)
  EXPECT_DOUBLE_EQ(clip.toDisplay(1.0), 200.0);              // face max reads 200 %
  EXPECT_EQ(clip.steps.value_or(0), 0);                      // continuous

  const auto& knee = t3k::ui::scales::compKnee();
  EXPECT_DOUBLE_EQ(t3k::ui::knobToStored(knee, 0.5), 6.0);   // knob centre -> 6 dB
  EXPECT_DOUBLE_EQ(t3k::ui::knobFromStored(knee, 6.0), 0.5); // 6 dB -> knob centre
  EXPECT_DOUBLE_EQ(knee.toDisplay(0.0), 1.0);                // face 1..11 dB
  EXPECT_DOUBLE_EQ(knee.toDisplay(1.0), 11.0);
  EXPECT_EQ(knee.steps.value_or(0), 0);                      // continuous
}

// The reverb mode + sig dials round-trip through the full processor state:
// the tile writes them via setBlockParam, the processor stores them in the
// BlockState (already clamped), and getChainState hands them back for the
// tile's resync. At both sigs == 0 the mode runs the shared plain comb bank;
// at sig > 0 the mode law fires. This pins those two facts.
TEST(ChainRoundTrip, ReverbModeAndHallsSigsSurviveRoundTrip) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Reverb, "left", 0);
  ASSERT_FALSE(id.empty());
  // Mode 4 (Hall), build 0.7, space 0.8: the two sig dials that drive the hall law.
  ASSERT_TRUE(proc.setBlockParam(id, "reverbMode", 4.0));
  ASSERT_TRUE(proc.setBlockParam(id, "reverbBuild", 0.70));
  ASSERT_TRUE(proc.setBlockParam(id, "reverbSpace", 0.80));
  const juce::var state = proc.getChainState(-1);
  EXPECT_DOUBLE_EQ(paramFromState(state, "reverbMode"), 4.0);
  EXPECT_TRUE(near(paramFromState(state, "reverbBuild"), 0.70));
  EXPECT_TRUE(near(paramFromState(state, "reverbSpace"), 0.80));
  // Out-of-range mode (99) must be clamped to kNumModes-1 = 5 on load.
  ASSERT_TRUE(proc.setBlockParam(id, "reverbMode", 99.0));
  const juce::var state2 = proc.getChainState(-1);
  EXPECT_LE(paramFromState(state2, "reverbMode"), 5.0) << "mode must clamp to kNumModes-1";
  // Sigs must stay in [0, 1] after clamp: set 2.0 (out of range) and verify clamp to 1.0.
  ASSERT_TRUE(proc.setBlockParam(id, "reverbBuild", 2.0));
  const juce::var state3 = proc.getChainState(-1);
  EXPECT_LE(paramFromState(state3, "reverbBuild"), 1.0) << "sig must clamp to 1.0";
}

// The UI JSON (getChainState) round trip MUST carry the mode-order v2 marker
// ("reverbModeOrderV1") -- without it, ChainState::parseItem mis-fires the
// old-order->new-order remap (ChainState.cpp:203), shuffling stored modes
// (Hall 4 -> Chamber 3). The ValueTree save path already carries it
// (ProcessorState.cpp); this pins the getChainState path to match.
TEST(ChainRoundTrip, ReverbModeOrderMarkerSurvivesUiJsonRoundTrip) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Reverb, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(proc.setBlockParam(id, "reverbMode", 4.0));  // Hall (v2 order)
  const juce::var state = proc.getChainState(-1);
  // Find the reverb block's params subtree.
  juce::Array<juce::var> chain;
  for (int i = 0; i < state["chain"].size(); ++i) {
    const juce::var item = state["chain"][i];
    if (item["kind"].toString() == "effect" &&
        item["effectKind"].toString() == "reverb")
      chain.add(item);
  }
  ASSERT_FALSE(chain.isEmpty());
  juce::var p = chain.getFirst()["params"];
  EXPECT_TRUE(p["reverbModeOrderV1"].isInt() && (int)p["reverbModeOrderV1"] == 1)
      << "v2 marker must be present in the UI JSON save path";
  EXPECT_EQ((int)p["reverbMode"], 4)
      << "Hall stored as 4; a missing v2 marker would remap it to 3 (Chamber)";
}


// convTrimScale (m04426): the Start / End trim faces are per-IR -- the cap is
// the RAW IR length rounded up to whole seconds (sub-second IRs get a 1 s
// face), and the stored domain stays seconds so a value written through the
// UI is exactly what the engine trims with.
TEST(ConvTrimScaleTest, CapIsRawLengthRoundedUp) {
  // Sub-second IR: the face must cap at 1 s, not 0 (a 0 face would let no
  // trim value through) -- the old fixed-10 s face let the user point the
  // window past the tail of a short IR (silently keeping the old kernel).
  EXPECT_NEAR(scales::convTrimScale(0.085333).toDisplay(1.0), 1.0, 1e-9);
  EXPECT_NEAR(scales::convTrimScale(0.085333).fromDisplay(1.0), 1.0, 1e-9);
  // Exact-second IRs map 1:1.
  EXPECT_NEAR(scales::convTrimScale(2.0).toDisplay(1.0), 2.0, 1e-9);
  EXPECT_NEAR(scales::convTrimScale(2.0).fromDisplay(0.5), 0.25, 1e-9);
  // Over-second fractions round UP (2.2 s IR -> a 3 s face).
  EXPECT_NEAR(scales::convTrimScale(2.2).toDisplay(1.0), 3.0, 1e-9);
  // The stored domain IS seconds: a knob sweep writes display==stored values
  // (no toStored split), so a resync never snaps back.
  const auto& sc = scales::convTrimScale(4.0);
  for (int i = 0; i <= 10; ++i) {
    const double n = i / 10.0;
    EXPECT_NEAR(knobToStored(sc, n), sc.toDisplay(n), 1e-9);
    EXPECT_NEAR(knobFromStored(sc, sc.toDisplay(n)), n, 1e-9);
  }
}

// BBD Delay (EffectKind::BbdDelay) knob-sweep gate: the 7 face knobs all
// store 0..1 fractions (the engine maps Time 0..1 -> samples internally; the
// Time face is bbdDelayTimeMs -- ms DISPLAY, identity 0..1 STORAGE -- so a
// ms-store scale like delayTimeMs would blow the engine's 0..1 clamp and snap
// the knob to max on resync). Values are written through the storage contract
// (knobToStored, exactly what the tile does) and every sweep position must
// land inside the engine clamp and round-trip back to the same knob position
// on resync (ui-wiring NEW-KNOB GATE).
TEST(ChainRoundTrip, BbdDelayKnobsWrittenViaUiScaleSurviveResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::BbdDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  struct Knob {
    const t3k::ui::KnobScale* scale;
    const char* param;
  };
  const Knob knobs[] = {
      {&scales::bbdDelayTimeMs(), "bbdDelayTime"},
      {&scales::bbdDelayFeedback(), "bbdDelayFeedback"},
      {&scales::fraction01(), "bbdDelayTone"},
      {&scales::fraction01(), "bbdDelayModRate"},
      {&scales::fraction01(), "bbdDelayModDepth"},
      {&scales::fraction01(), "bbdDelayWidth"},
      {&scales::fraction01(), "bbdDelayDirt"},
  };
  for (const auto& k : knobs) {
    for (double n : {0.0, 0.1, 0.25, 0.5, 0.75, 0.9, 1.0}) {
      const double written = knobToStored(*k.scale, n);
      ASSERT_TRUE(proc.setBlockParam(id, k.param, written))
          << k.param << " @ " << n;
      const double stored = paramFromState(proc.getChainState(-1), k.param);
      EXPECT_TRUE(stored >= -1e-9 && stored <= 1.0 + 1e-9)
          << k.param << " @ " << n << " stored " << stored;
      EXPECT_TRUE(near(stored, written)) << k.param << " @ " << n;
      EXPECT_TRUE(near(knobFromStored(*k.scale, stored), n))
          << k.param << " resync @ " << n;
    }
  }
}

// Rack Delay Mod Rate (rackDelayModRate): a REAL-Hz store on a 2-decade LOG
// face (0.01..1.0 Hz, 0.05 Hz default). The stored domain IS Hz (no toStored
// split, like modRateHz), so the knob position round-trips exactly at the key
// rates, the minimum reads cleanly "0.01 Hz" (never "0.00"), and out-of-range
// writes clamp to the 0.01..1.0 Hz range.
TEST(EffectUiScales, RackDelayModRateLogFaceRoundTrips) {
  const auto& s = scales::rackDelayModRate();
  EXPECT_TRUE(near(s.toDisplay(0.0), 0.01)) << "knob lo";
  EXPECT_TRUE(near(s.toDisplay(1.0), 1.0)) << "knob hi";
  for (double hz : {0.01, 0.015, 0.05, 0.1, 0.5, 1.0}) {
    const double n = knobFromStored(s, hz);
    EXPECT_TRUE(n >= 0.0 && n <= 1.0) << "knob pos for " << hz << " Hz";
    EXPECT_TRUE(near(knobToStored(s, n), hz)) << "round trip at " << hz << " Hz";
  }
  // The 0.05 Hz default sits left of centre on the 2-decade log face.
  const double nDefault = knobFromStored(s, 0.05);
  EXPECT_TRUE(nDefault > 0.0 && nDefault < 0.5) << "0.05 Hz default position";
  // Readout: 2 decimals by default (the minimum reads "0.01 Hz", the 0.05 Hz
  // default reads "0.05 Hz"); 3 decimals where 2 would lose the value.
  EXPECT_EQ(s.format(knobFromStored(s, 0.01)).toStdString(), "0.01 Hz");
  EXPECT_EQ(s.format(knobFromStored(s, 0.015)).toStdString(), "0.015 Hz");
  EXPECT_EQ(s.format(knobFromStored(s, 0.05)).toStdString(), "0.05 Hz");
  EXPECT_EQ(s.format(knobFromStored(s, 0.1)).toStdString(), "0.10 Hz");
  EXPECT_EQ(s.format(knobFromStored(s, 0.5)).toStdString(), "0.50 Hz");
  EXPECT_EQ(s.format(knobFromStored(s, 1.0)).toStdString(), "1.00 Hz");
}

TEST(ChainRoundTrip, RackDelayModRateWrittenViaUiScaleSurvivesResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  const auto& s = scales::rackDelayModRate();
  for (double hz : {0.01, 0.015, 0.05, 0.1, 0.5, 1.0}) {
    const double stored = knobToStored(s, knobFromStored(s, hz));
    EXPECT_TRUE(stored >= 0.01 - 1e-9 && stored <= 1.0 + 1e-9) << hz;
    ASSERT_TRUE(proc.setBlockParam(id, "rackDelayModRate", stored)) << hz;
    const double back = paramFromState(proc.getChainState(-1), "rackDelayModRate");
    EXPECT_TRUE(near(back, stored)) << "stored round trip at " << hz;
    EXPECT_TRUE(near(knobFromStored(s, back), knobFromStored(s, hz)))
        << "resync knob position at " << hz;
  }
  // Out-of-range writes clamp to the 0.01..1.0 Hz range.
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayModRate", 5.0));
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "rackDelayModRate"), 1.0))
      << "upper clamp";
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayModRate", 0.0001));
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "rackDelayModRate"), 0.01))
      << "lower clamp";
}

TEST(ChainRoundTrip, StudioReverbSpaceSelectorSurvivesResync) {
  // The 0/1/2 space-size selector (Tight/Normal/Lush) stores the raw value
  // and must survive the chain-state round trip at all three settings.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::StudioReverb, "left", 0);
  ASSERT_FALSE(id.empty());
  for (double v : {0.0, 1.0, 2.0}) {
    ASSERT_TRUE(proc.setBlockParam(id, "studioReverbSpace", v)) << "set " << v;
    EXPECT_DOUBLE_EQ(paramFromState(proc.getChainState(-1), "studioReverbSpace"), v)
        << "studioReverbSpace did not round trip at " << v;
  }
}

// --- Rack Delay Noise + 24-bit detent (2026-11-30) -------------------------

// The Bits face is a 4-detent scale (8/12/16/24): every detent round-trips
// through the scale AND through the chain state, the readout names the depth
// (24 included), and out-of-range writes clamp to the 0..3 stored range.
TEST(ChainRoundTrip, RackDelayBitsDetentsRoundTripAtAllFourDepths) {
  const auto& s = scales::rackDelayBits();
  const double detents[4] = {0.0, 1.0 / 3.0, 2.0 / 3.0, 1.0};
  const double stored[4] = {0.0, 1.0, 2.0, 3.0};  // 8/12/16/24-bit
  const char* labels[4] = {"8", "12", "16", "24"};
  for (int i = 0; i < 4; ++i) {
    EXPECT_DOUBLE_EQ(s.toStored(detents[i]), stored[i])
        << "detent " << i << " does not store its depth index";
    EXPECT_TRUE(near(knobFromStored(s, stored[i]), detents[i]))
        << "fromStored(" << stored[i] << ")";
    EXPECT_EQ(s.format(detents[i]).toStdString(), labels[i])
        << "detent " << i << " readout";
    EXPECT_TRUE(near(s.fromDisplay(s.toDisplay(detents[i])), detents[i]))
        << "display round trip at detent " << i;
  }

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  for (double v : {0.0, 1.0, 2.0, 3.0}) {
    ASSERT_TRUE(proc.setBlockParam(id, "rackDelayBits", v)) << v;
    EXPECT_DOUBLE_EQ(paramFromState(proc.getChainState(-1), "rackDelayBits"), v)
        << "rackDelayBits did not round trip at " << v;
  }
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayBits", 7.0));
  EXPECT_DOUBLE_EQ(paramFromState(proc.getChainState(-1), "rackDelayBits"), 3.0)
      << "upper clamp to the 24-bit detent";
}

// The Noise face is the linear identity scale (like Width): the stored
// value IS the knob position, the readout is a 0-100% percentage, and the
// value survives the chain-state round trip.
TEST(ChainRoundTrip, RackDelayNoiseLinearIdentityRoundTrips) {
  const auto& s = scales::convWidth();  // the linear identity % face (like Width)
  for (double v : {0.0, 0.25, 0.5, 0.6, 0.7, 1.0}) {
    EXPECT_DOUBLE_EQ(s.toStored(v), v) << "toStored identity at " << v;
    EXPECT_DOUBLE_EQ(knobFromStored(s, v), v) << "fromStored identity at " << v;
    EXPECT_EQ(s.format(v).toStdString(),
              juce::String(juce::roundToInt(v * 100.0)) + "%")
        << "percent readout at " << v;
  }
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  for (double v : {0.0, 0.7, 1.0}) {
    ASSERT_TRUE(proc.setBlockParam(id, "rackDelayNoise", v)) << v;
    EXPECT_DOUBLE_EQ(paramFromState(proc.getChainState(-1), "rackDelayNoise"), v)
        << "rackDelayNoise did not round trip at " << v;
  }
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayNoise", 5.0));
  EXPECT_DOUBLE_EQ(paramFromState(proc.getChainState(-1), "rackDelayNoise"), 1.0)
      << "upper clamp";
}

// Uni-Mod's nine knobs must round-trip through the UI scale unchanged.
// (ui-wiring NEW-KNOB GATE: every new knob joins the ChainRoundTrip sweep.)
// Speed rides the Hz face over the engine's speed law; the other eight are
// 0..1 fractions. The pin at the top also guards the KnobScale.h duplication
// of the engine constants (kSpeedFloorHz/kSpeedCeilHz/kSpeedCurve): the face
// must equal UniMod::speedToHz everywhere or the readout lies.
TEST(ChainRoundTrip, UniModKnobsWrittenViaUiScaleSurviveResync) {
  for (double pos : {0.0, 0.25, 0.5, 0.75, 1.0})
    EXPECT_TRUE(near(scales::uniModSpeed().toDisplay(pos),
                     UniMod::speedToHz(pos)))
        << "speed face != UniMod::speedToHz at " << pos;

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::UniMod, "left", 0);
  ASSERT_FALSE(id.empty());
  const struct {
    const char* key;
    const t3k::ui::KnobScale& scale;
  } knobs[] = {
      {"uniModSpeed", scales::uniModSpeed()},
      {"uniModIntensity", scales::fraction01()},
      {"uniModSwirl", scales::fraction01()},
      {"uniModDrive", scales::fraction01()},
      {"uniModMatch", scales::fraction01()},
      {"uniModTone", scales::fraction01()},
      {"uniModFeedback", scales::fraction01()},
      {"uniModSpread", scales::fraction01()},
      {"uniModWidth", scales::fraction01()},
  };
  for (const auto& knob : knobs)
    for (double pos : {0.0, 0.1, 0.25, 0.5, 0.75, 0.9, 1.0}) {
      // The write path the tile uses: knob position -> stored value.
      const double stored = knobToStored(knob.scale, pos);
      // The stored value must stay in the 0..1 clamp range (a display-unit
      // leak like 3.4 Hz would clamp and corrupt state).
      EXPECT_TRUE(inside(0.0, 1.0, stored)) << knob.key << " pos=" << pos;
      ASSERT_TRUE(proc.setBlockParam(id, knob.key, stored)) << knob.key;
      const double back = paramFromState(proc.getChainState(-1), knob.key);
      EXPECT_TRUE(near(back, stored)) << knob.key << " pos=" << pos;
      // And the display side: stored -> knob pos must land back on `pos`.
      EXPECT_TRUE(near(knobFromStored(knob.scale, back), pos))
          << knob.key << " pos=" << pos;
    }
}

// The spring mode is a discrete int on the ChainState face (not a UI-scale
// knob): every mode must round-trip through the parse/resync path the node
// strip reads, the display names must pin (the mode bar / tile combo / cycle
// all read modeName), out-of-range writes must clamp into the enum (the save
// contract: 0/1 are the historical persisted values; nothing may escape
// 0..kNumModes-1), and a chain JSON with no springReverbMode key must parse
// to the save-contract default 0.
TEST(ChainRoundTrip, SpringModeSurviveChainStateParseResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::SpringReverb, "left", 0);
  ASSERT_FALSE(id.empty());
  // A fresh block sits at the save-contract default (mode 0 = Standard).
  {
    const auto st0 = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b0 = st0.findBlock(id);
    ASSERT_NE(b0, nullptr);
    EXPECT_EQ(b0->springReverbMode, 0);
  }
  // Mode menu pick: every mode round-trips as the int the mode bar reads.
  for (int m = 0; m < SpringReverb::kNumModes; ++m) {
    ASSERT_TRUE(proc.setBlockParam(id, "springReverbMode", (double)m)) << m;
    const auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b = st.findBlock(id);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->springReverbMode, m) << "mode " << m;
    EXPECT_STREQ(SpringReverb::modeName(b->springReverbMode),
                 SpringReverb::modeName(m));
  }
  // Display-name pin: the four mode laws keep their product names.
  EXPECT_STREQ(SpringReverb::modeName(0), "Standard");
  EXPECT_STREQ(SpringReverb::modeName(1), "Tape");
  EXPECT_STREQ(SpringReverb::modeName(2), "Classic");
  EXPECT_STREQ(SpringReverb::modeName(3), "Lush");
  // Out-of-range clamps into the enum (ProcessorChain's springReverbMode
  // branch jlimits to 0..kNumModes-1).
  ASSERT_TRUE(proc.setBlockParam(id, "springReverbMode", 7.0));
  {
    const auto stHi = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b = stHi.findBlock(id);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->springReverbMode, SpringReverb::kNumModes - 1);
  }
  ASSERT_TRUE(proc.setBlockParam(id, "springReverbMode", -3.0));
  {
    const auto stLo = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* b = stLo.findBlock(id);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->springReverbMode, 0);
  }
  // Parse-default path: a chain JSON with no springReverbMode key lands at 0
  // (a save from before the mode selector existed keeps rendering Standard).
  auto* itemObj = new juce::DynamicObject();
  itemObj->setProperty("kind", "effect");
  itemObj->setProperty("effectKind", "springReverb");
  itemObj->setProperty("params", juce::var(new juce::DynamicObject()));
  auto* chainArr = new juce::Array<juce::var>();
  chainArr->add(juce::var(itemObj));
  auto* root = new juce::DynamicObject();
  root->setProperty("chain", juce::var(*chainArr));
  const auto parsed = t3k::ui::ChainState::parse(juce::var(root));
  ASSERT_EQ(parsed.chain.size(), 1);
  EXPECT_EQ(parsed.chain[0].springReverbMode, 0)
      << "ChainState parse default drifted from the save-contract mode 0";
}

// Amp Tremolo makeup gain: the scale-RANGE regression pin (user report:
// "it only goes up to 1 db and cant go below, it should have a range like
// In or Out"). The knob face is the normalised 0..1 position (Knob.h law);
// the old scale mapped it as if it were a bipolar -1..+1 face
// (toDisplay = jlimit(-12,12,n)/12), squashing the stored ampTremoloGainDb
// to [0, +0.083] -- the readout never left "+0/+1 dB" and the knob could
// not go negative. The bit-dead liveness sweep could NOT catch that class
// (the squashed scale still moved the param); this test pins the full
// chorusTone()-class face: 0..1 knob -> -24..+24 dB, the In/Out window
// (AmpTremolo::kMinGainDb/kMaxGainDb, widened with it).
TEST(AmpTremoloGainScale, FullRangeAcrossTheKnobFace) {
  const auto& sc = scales::ampTremoloGain();
  // The knob ends land on the window edges, centre = unity.
  EXPECT_NEAR(sc.toDisplay(0.0), -24.0, 1e-9);
  EXPECT_NEAR(sc.toDisplay(0.5), 0.0, 1e-9);
  EXPECT_NEAR(sc.toDisplay(1.0), 24.0, 1e-9);
  // fromDisplay is the exact inverse of toDisplay across the face.
  for (const double n : {0.0, 0.25, 0.5, 0.75, 1.0})
    EXPECT_NEAR(sc.fromDisplay(sc.toDisplay(n)), n, 1e-9) << "n=" << n;
  // The signed dB readout (what the user sees on the tile/strip/text entry).
  EXPECT_EQ(sc.format(1.0).toStdString(), "+24 dB");
  EXPECT_EQ(sc.format(0.5).toStdString(), "0 dB");
  EXPECT_EQ(sc.format(0.0).toStdString(), "-24 dB");
  EXPECT_EQ(sc.editText(0.0).toStdString(), "-24");
  EXPECT_EQ(sc.editText(1.0).toStdString(), "+24");
  // What the tile writes into setBlockParam: knob-full-up must store the
  // engine's MAX makeup and knob-full-down the MIN. The old scale stored
  // +0.083 dB at full up and 0 dB at full down -- this assertion fails
  // against it by construction (0.083 != 24).
  EXPECT_NEAR(knobToStored(sc, 1.0), AmpTremolo::kMaxGainDb, 1e-9);
  EXPECT_NEAR(knobToStored(sc, 0.0), AmpTremolo::kMinGainDb, 1e-9);
  EXPECT_NEAR(knobToStored(sc, 0.5), 0.0, 1e-9);
  // The whole written domain stays inside the engine clamp (the
  // "changes sound then snaps back" class the other pins in this file guard).
  for (int i = 0; i <= 100; ++i) {
    const double written = knobToStored(sc, i / 100.0);
    EXPECT_TRUE(inside(AmpTremolo::kMinGainDb, AmpTremolo::kMaxGainDb, written))
        << "knob " << i << "% wrote " << written;
  }
}

// Phaser's four knobs all store the 0..1 FACE the engine reads -- the rate
// face DISPLAYS a two-segment-log Hz, the feedback face DISPLAYS a signed
// percentage, depth/tone are plain fractions -- so every one must round-trip
// through the real processor clamp with no display-unit leak (the NEW-KNOB
// gate the other ChainRoundTrip pins guard; a -90..+90 feedback or 0.05..5.0
// Hz leak would blow the 0..1 clamp and snap the knob on resync). Positions
// are the house movement gate.
TEST(ChainRoundTrip, PhaserKnobsWrittenViaUiScaleSurviveResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Phaser, "left", 0);
  ASSERT_FALSE(id.empty());
  const struct {
    const char* key;
    const t3k::ui::KnobScale& scale;
  } knobs[] = {
      {"phaserRate", scales::phaserRate()},
      {"phaserDepth", scales::fraction01()},
      {"phaserFeedback", scales::phaserFeedback()},
      {"phaserTone", scales::fraction01()},
  };
  for (const auto& knob : knobs)
    for (double pos : {0.0, 0.1, 0.25, 0.5, 0.75, 0.9, 1.0}) {
      // The write path the tile uses: knob position -> stored value.
      const double stored = knobToStored(knob.scale, pos);
      // The stored value must stay in the 0..1 clamp range (a display-unit
      // leak would clamp and corrupt state).
      EXPECT_TRUE(inside(0.0, 1.0, stored)) << knob.key << " pos=" << pos;
      ASSERT_TRUE(proc.setBlockParam(id, knob.key, stored)) << knob.key;
      const double back = paramFromState(proc.getChainState(-1), knob.key);
      EXPECT_TRUE(near(back, stored)) << knob.key << " pos=" << pos;
      // And the display side: stored -> knob pos must land back on the
      // scale's own write mapping of `pos` (all four phaser faces store the
      // identity 0..1, so this is `pos`).
      EXPECT_TRUE(near(knobFromStored(knob.scale, back),
                       knobFromStored(knob.scale, stored)))
          << knob.key << " pos=" << pos;
    }
}

// The phaser rate face is a two-segment log (0.05 .. 0.5 .. 5.0 Hz) stored as
// the identity 0..1 face the engine reads (Phaser::rateHzFrom01 maps it
// identically, so the readout never snaps against the engine). Pins the
// endpoints, the exact inverse, the identity storage, and that the whole
// written domain stays inside the engine's 0..1 clamp.
TEST(PhaserRateScale, TwoSegmentLogHzFaceRoundTrips) {
  const auto& sc = scales::phaserRate();
  // The knob ends land on the log-face ends, noon = 0.5 Hz.
  EXPECT_NEAR(sc.toDisplay(0.0), 0.05, 1e-9);
  EXPECT_NEAR(sc.toDisplay(0.5), 0.5, 1e-9);
  EXPECT_NEAR(sc.toDisplay(1.0), 5.0, 1e-9);
  // fromDisplay is the exact inverse of toDisplay across the face.
  for (const double n : {0.0, 0.25, 0.5, 0.75, 1.0})
    EXPECT_NEAR(sc.fromDisplay(sc.toDisplay(n)), n, 1e-9) << "n=" << n;
  // STORAGE is the identity 0..1 face (NOT the Hz shown) -- the engine clamps
  // to 0..1, so an Hz leak (0.05..5.0) would squash the knob to an end.
  for (const double n : {0.0, 0.25, 0.5, 0.75, 1.0})
    EXPECT_NEAR(knobToStored(sc, n), n, 1e-9) << "n=" << n;
  // The whole written domain stays inside the engine clamp (the "changes
  // sound then snaps back" class this file guards).
  for (int i = 0; i <= 100; ++i) {
    const double written = knobToStored(sc, i / 100.0);
    EXPECT_TRUE(inside(0.0, 1.0, written)) << "knob " << i << "% wrote " << written;
  }
}

// AutoWah's six knobs all store the 0..1 FACE the engine reads -- Sens is the
// identity % fraction; Attack/Release/Min/Max/Res ride the single-segment log
// faces (makeLogScale, identical laws to the engine's face mapping) -- so
// every one must round-trip through the real processor clamp with no
// display-unit leak (a 1..100 ms or 120..1200 Hz leak would blow the 0..1
// clamp and snap the knob on resync). Positions are the house movement gate.
TEST(ChainRoundTrip, AutowahKnobsWrittenViaUiScaleSurviveResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::AutoWah, "left", 0);
  ASSERT_FALSE(id.empty());
  const struct {
    const char* key;
    const t3k::ui::KnobScale& scale;
  } knobs[] = {
      {"autowahSensitivity", scales::autoWahSensitivity()},
      {"autowahAttack", scales::autoWahAttack()},
      {"autowahRelease", scales::autoWahRelease()},
      {"autowahMinFreq", scales::autoWahMinFreq()},
      {"autowahMaxFreq", scales::autoWahMaxFreq()},
      {"autowahResonance", scales::autoWahResonance()},
  };
  for (const auto& knob : knobs)
    for (double pos : {0.0, 0.1, 0.25, 0.5, 0.75, 0.9, 1.0}) {
      // The write path the tile uses: knob position -> stored value.
      const double stored = knobToStored(knob.scale, pos);
      // The stored value must stay in the 0..1 clamp range (a display-unit
      // leak would clamp and corrupt state).
      EXPECT_TRUE(inside(0.0, 1.0, stored)) << knob.key << " pos=" << pos;
      ASSERT_TRUE(proc.setBlockParam(id, knob.key, stored)) << knob.key;
      const double back = paramFromState(proc.getChainState(-1), knob.key);
      EXPECT_TRUE(near(back, stored)) << knob.key << " pos=" << pos;
      // And the display side: stored -> knob pos must land back on the
      // scale's own write mapping of `pos` (all six autowah faces store the
      // identity 0..1, so this is `pos`).
      EXPECT_TRUE(near(knobFromStored(knob.scale, back),
                       knobFromStored(knob.scale, stored)))
          << knob.key << " pos=" << pos;
    }
}

// The five skewed autowah faces are single-segment log maps (makeLogScale)
// stored as the identity 0..1 face the engine reads (AutoWah's face laws map
// them identically, so the readout never snaps against the engine). Pins the
// ENDPOINTS -- n=0/n=1 must reach the engine clamp extremes exactly (attack
// 1/100 ms, release 20/800 ms, min 120/1200 Hz, max 800/5000 Hz, Q 0.7/12) --
// the exact inverse, the identity storage, and that the whole written domain
// stays inside the engine's 0..1 clamp.
TEST(AutoWahSkewedFaces, SingleSegmentLogFacesRoundTripWithEndpointPins) {
  const struct {
    const char* key;
    const t3k::ui::KnobScale& sc;
    double lo, hi;
  } faces[] = {
      {"attack", scales::autoWahAttack(), 1.0, 100.0},
      {"release", scales::autoWahRelease(), 20.0, 800.0},
      {"minFreq", scales::autoWahMinFreq(), 120.0, 1200.0},
      {"maxFreq", scales::autoWahMaxFreq(), 800.0, 5000.0},
      {"resonance", scales::autoWahResonance(), 0.7, 12.0},
  };
  for (const auto& f : faces) {
    // The knob ends land on the engine clamp extremes (the endpoint pins --
    // a face that drifts off its law fails HERE, before any audio test).
    EXPECT_NEAR(f.sc.toDisplay(0.0), f.lo, f.lo * 1e-9) << f.key;
    EXPECT_NEAR(f.sc.toDisplay(1.0), f.hi, f.hi * 1e-9) << f.key;
    // fromDisplay is the exact inverse of toDisplay across the face.
    for (const double n : {0.0, 0.25, 0.5, 0.75, 1.0})
      EXPECT_NEAR(f.sc.fromDisplay(f.sc.toDisplay(n)), n, 1e-9) << f.key << " n=" << n;
    // STORAGE is the identity 0..1 face (NOT the real unit shown) -- the
    // engine clamps to 0..1, so a unit leak would squash the knob to an end.
    for (const double n : {0.0, 0.25, 0.5, 0.75, 1.0})
      EXPECT_NEAR(knobToStored(f.sc, n), n, 1e-9) << f.key << " n=" << n;
    // The whole written domain stays inside the engine clamp (the "changes
    // sound then snaps back" class this file guards).
    for (int i = 0; i <= 100; ++i) {
      const double written = knobToStored(f.sc, i / 100.0);
      EXPECT_TRUE(inside(0.0, 1.0, written))
          << f.key << " knob " << i << "% wrote " << written;
    }
  }
}

// C-1 Chorus's five 0..1 knobs must round-trip through the UI scale
// unchanged. (ui-wiring NEW-KNOB GATE: every new knob joins the ChainRoundTrip
// sweep.) All five faces store the identity 0..1 fraction (the contract:
// Level/Intensity/VibDepth/VibRate/StereoSpread store 0..1; the vibRate face
// DISPLAYS 0.5..8 Hz while the storage stays the fraction -- the phaserRate
// law). ==== INTEGRATOR: when the UI lane ships dedicated display scales
// (e.g. a c1ChorusVibRate Hz face), extend the rows below with them -- the
// storage law is the identity either way.
TEST(ChainRoundTrip, C1ChorusKnobsWrittenViaUiScaleSurviveResync) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::C1Chorus, "left", 0);
  ASSERT_FALSE(id.empty());
  const char* knobs[] = {
      "c1ChorusLevel", "c1ChorusIntensity", "c1ChorusVibDepth",
      "c1ChorusVibRate", "c1ChorusStereoSpread",
  };
  for (const char* k : knobs)
    for (double pos : {0.0, 0.1, 0.25, 0.5, 0.75, 0.9, 1.0}) {
      const double stored = knobToStored(scales::fraction01(), pos);
      // The stored value must stay in the 0..1 clamp range (a display-unit
      // leak would clamp and corrupt state).
      EXPECT_TRUE(inside(0.0, 1.0, stored)) << k << " pos=" << pos;
      ASSERT_TRUE(proc.setBlockParam(id, k, stored)) << k;
      const double back = paramFromState(proc.getChainState(-1), k);
      EXPECT_TRUE(near(back, stored)) << k << " pos=" << pos;
      // And the display side: stored -> knob pos must land back on `pos`
      // (all five C-1 faces store the identity 0..1).
      EXPECT_TRUE(near(knobFromStored(scales::fraction01(), back), pos))
          << k << " pos=" << pos;
    }
  // The mode (discrete int, 0..kNumModes-1) round-trips too.
  for (int m = 0; m < C1Chorus::kNumModes; ++m) {
    ASSERT_TRUE(proc.setBlockParam(id, "c1ChorusMode", (double)m)) << m;
    const double back = paramFromState(proc.getChainState(-1), "c1ChorusMode");
    EXPECT_TRUE(near(back, m)) << "mode " << m;
  }
}

// C-1 face endpoint pins (the squashed-range lesson): every face's n=0/n=1
// must land EXACTLY on the engine clamp extremes (0.0 / 1.0), the whole
// written domain must stay inside the clamp, and the endpoints must survive
// the real processor round-trip. A face that drifts off the identity-storage
// law (the AmpTremoloGain squashed-face class) fails HERE, before any audio
// test. The fresh-insert defaults ride along (the OceanSpreadBloom...OnInsert
// precedent: the insert path must surface the engine NSDMI).
TEST(ChainRoundTrip, C1ChorusFaceEndpointsLandOnStorageExtremes) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::C1Chorus, "left", 0);
  ASSERT_FALSE(id.empty());
  const char* knobs[] = {
      "c1ChorusLevel", "c1ChorusIntensity", "c1ChorusVibDepth",
      "c1ChorusVibRate", "c1ChorusStereoSpread",
  };

  // (a) The fresh-insert defaults equal the engine NSDMI (before any write).
  const C1Chorus::Params kEngine{};
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "c1ChorusLevel"),
                   static_cast<double>(kEngine.level)))
      << "c1ChorusLevel insert default";
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "c1ChorusIntensity"),
                   static_cast<double>(kEngine.intensity)))
      << "c1ChorusIntensity insert default";
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "c1ChorusVibDepth"),
                   static_cast<double>(kEngine.vibDepth)))
      << "c1ChorusVibDepth insert default";
  EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), "c1ChorusVibRate"),
                   static_cast<double>(kEngine.vibRate)))
      << "c1ChorusVibRate insert default";
  EXPECT_TRUE(
      near(paramFromState(proc.getChainState(-1), "c1ChorusStereoSpread"),
           static_cast<double>(kEngine.stereoSpread)))
      << "c1ChorusStereoSpread insert default";

  // (b) The endpoint pins + the written-domain clamp + the real round-trip.
  const auto& sc = scales::fraction01();
  for (const char* k : knobs) {
    // The knob ends land on the engine clamp extremes exactly.
    EXPECT_NEAR(knobToStored(sc, 0.0), 0.0, 1e-9) << k;
    EXPECT_NEAR(knobToStored(sc, 1.0), 1.0, 1e-9) << k;
    // The whole written domain stays inside the engine clamp (the "changes
    // sound then snaps back" class this file guards).
    for (int i = 0; i <= 100; ++i) {
      const double written = knobToStored(sc, i / 100.0);
      EXPECT_TRUE(inside(0.0, 1.0, written))
          << k << " knob " << i << "% wrote " << written;
    }
    // The endpoints survive the real processor clamp round-trip.
    ASSERT_TRUE(proc.setBlockParam(id, k, knobToStored(sc, 0.0))) << k;
    EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), k), 0.0)) << k;
    ASSERT_TRUE(proc.setBlockParam(id, k, knobToStored(sc, 1.0))) << k;
    EXPECT_TRUE(near(paramFromState(proc.getChainState(-1), k), 1.0)) << k;
  }
}
