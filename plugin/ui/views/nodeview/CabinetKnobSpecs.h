// The cabinet strip's 23 knobs — SINGLE SOURCE OF TRUTH (m03636 / m03644,
// reverted to the 10-knob-per-IR spec m02628 from the m03705 5-knob
// simplification, user m04061).
//
// Both NodeView::rebuildStripKnobs (builds the knobs) and
// NodeView::updateStripKnobValues (resyncs their values after every param
// change) iterate THIS list, so the build order and the resync order can no
// longer drift apart. A stale resync list was writing each param into the
// wrong knob slot on resync — moving "Out" landed its value in the HP-A slot,
// moving "Pan" clobbered its neighbour, and every knob "reset" to the wrong
// neighbour's value after a move. The cabinet face does NOT go through
// paramsFor (it carries the full per-IR grid), so this shared spec is the one
// place that order is defined.
//
// Per-IR controls (user m04061/m04652): 10 =
//   Top row (5):   Level (±24 dB) / Pan / Smooth / Punch / PhaseTime (0-3 ms
//                  delay, the reference's "Phase Time", user-approved latency
//                  exception m04652; 0 = true bypass = zero added latency).
//   Bottom row (5): HP / Low / Mid / High / LP (the separate high- + low-pass
//                  + the 3-band EQ).
// Center (between the two IR groups): Blend (top) + Out (bottom). Mix stays
// far-left as the block's wet/dry.
//
// Order: Mix, [A top 5], [A bottom 5], Blend, [B top 5], [B bottom 5], Out —
// each IR's 10 pots sit in two rows of 5 under its preview. Per-IR param
// names (cab*{A,B}) are the persisted identity; the readout scales must match
// the engine's stored domain so a knob's value round-trips.
#pragma once

#include <vector>

#include "views/gallery/EffectParams.h"  // EffectParams + KnobScale + Help + ChainState

namespace t3k::ui {

inline std::vector<EffectParams> cabinetKnobSpecs(const ChainItem& b) {
  std::vector<EffectParams> s;
  auto add = [&](const KnobScale* scale, const char* param, const char* label,
                 double raw, help::Key hk) {
    EffectParams e;
    e.scale = scale;
    e.param = param;
    e.label = label;
    e.raw = raw;
    e.help = hk;
    s.push_back(std::move(e));
  };
  add(&scales::percent(), "mix", "Mix", b.params.mix, help::Key::effectMix);
  // Slot A top row (under the IR-1 preview): Level / Pan / Smooth / Punch / Phase.
  add(&scales::convGain(), "cabLevelA", "Level", b.cabLevelA,
      help::Key::cabLevelA);
  add(&scales::fraction01(), "cabPanA", "Pan", b.cabPanA,
      help::Key::cabPanA);
  add(&scales::fraction01(), "cabSmoothA", "Smth", b.cabSmoothA,
      help::Key::cabSmoothA);
  add(&scales::fraction01(), "cabPunchA", "Punch", b.cabPunchA,
      help::Key::cabPunchA);
  // PhaseTime: 0..3 ms delay (the reference's "Phase Time", user-approved
  // latency exception m04652); 0 = true bypass = zero added latency.
  add(&scales::phaseMs(), "cabPhaseTimeA", "Offset", b.cabPhaseTimeA,
      help::Key::cabPhaseTimeA);
  // Slot A bottom row: HP / Low / Mid / High / LP.
  add(&scales::fraction01(), "cabHpA", "HP", b.cabHpA,
      help::Key::cabHpA);
  add(&scales::fraction01(), "cabLowA", "Low", b.cabLowA,
      help::Key::cabLowA);
  add(&scales::fraction01(), "cabMidA", "Mid", b.cabMidA,
      help::Key::cabMidA);
  add(&scales::fraction01(), "cabHighA", "High", b.cabHighA,
      help::Key::cabHighA);
  add(&scales::fraction01(), "cabLpA", "LP", b.cabLpA,
      help::Key::cabLpA);
  // Center column (top).
  add(&scales::fraction01(), "cabBlend", "Blend", b.cabBlend,
      help::Key::cabBlend);
  // Slot B top row (under the IR-2 preview): Level / Pan / Smooth / Punch / Phase.
  add(&scales::convGain(), "cabLevelB", "Level", b.cabLevelB,
      help::Key::cabLevelB);
  add(&scales::fraction01(), "cabPanB", "Pan", b.cabPanB,
      help::Key::cabPanB);
  add(&scales::fraction01(), "cabSmoothB", "Smth", b.cabSmoothB,
      help::Key::cabSmoothB);
  add(&scales::fraction01(), "cabPunchB", "Punch", b.cabPunchB,
      help::Key::cabPunchB);
  add(&scales::phaseMs(), "cabPhaseTimeB", "Offset", b.cabPhaseTimeB,
      help::Key::cabPhaseTimeB);
  // Slot B bottom row: HP / Low / Mid / High / LP.
  add(&scales::fraction01(), "cabHpB", "HP", b.cabHpB,
      help::Key::cabHpB);
  add(&scales::fraction01(), "cabLowB", "Low", b.cabLowB,
      help::Key::cabLowB);
  add(&scales::fraction01(), "cabMidB", "Mid", b.cabMidB,
      help::Key::cabMidB);
  add(&scales::fraction01(), "cabHighB", "High", b.cabHighB,
      help::Key::cabHighB);
  add(&scales::fraction01(), "cabLpB", "LP", b.cabLpB,
      help::Key::cabLpB);
  // Overall output (the block's shared outputGain, identity-stored dB).
  add(&scales::gainDb(), "outputGain", "Out", b.params.outputGain,
      help::Key::effectOutput);
  return s;
}

}  // namespace t3k::ui
