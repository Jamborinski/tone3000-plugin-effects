// The Studio Delay strip's 22 knobs — SINGLE SOURCE OF TRUTH for the strip's
// visual slot order (the cabinet m03636/m03644 pattern).
//
// Both NodeView::rebuildStripKnobs (builds the knobs: label + scale + the
// param each knob's onChange writes) and NodeView::updateStripKnobValues
// (resyncs their values + readouts after every param change) iterate THIS
// table, so the build order and the resync order cannot drift apart. The bug
// this guards (2026-12-06 Windows build): the build walked the re-seated
// bottom-row order (LP EQ | HP EQ | Air | Diffusion | Smear | Comp | Soft |
// Style | Duck) while the resync walked the raw paramsFor order (Style, Duck,
// LP EQ, ...), so every param write landed its value + readout in a
// NEIGHBOUR's slot — "LP EQ" showed Style's enum name ("PingPong"), "Style"
// showed Comp's percent, and every drag snapped back when the resync
// rewrote the knob from the wrong param.
//
// Visual layout (user m02102/m02210; Wave 4 re-seat): row 1 = Mix | In | Out
// | Time | Feedback | Offset | Width | Mod Depth | Mod Rate; row 2 = LP EQ |
// HP EQ | Air | Diffusion | Smear | Comp | Soft | Style | Duck; slots 18-21
// are the T1-T4 taps — hidden knobs whose state rides the header toggle
// buttons (the Rack Delay pattern).
//
// The param/scale/label/help payloads come from paramsFor (the gallery face's
// table — unchanged, the face still wires its first ten); THIS table only
// defines the strip's visual PERMUTATION of them plus the trio prepend, so
// there is exactly one place where a slot maps to a param.
#pragma once

#include <vector>

#include "views/gallery/EffectParams.h"  // EffectParams + paramsFor + ChainState

namespace t3k::ui {

// The strip's knob count (trio + the 19 paramsFor entries: 15 knobs + 4 taps).
constexpr int kStudioDelayStripKnobs = 22;
// (Wave 4: the kStudioDelayDuckSlot grey-out constant is GONE -- Duck is a
// global knob now (StudioDelay.cpp useDuck_ excludes only Trance Gate 19),
// so no mode disables it and the slot index had no remaining users.)
// The first tap slot (18..21 = T1..T4): hidden knobs, replaced by the header
// toggle buttons; the resync blanks their readouts.
constexpr int kStudioDelayTapSlot0 = 18;

// The paramsFor index (0-based, AFTER the trio prepend) each visual strip
// slot 3..21 reads from; -1 = the trio slots 0..2. This permutation IS the
// strip's bottom-row re-seat — the gallery face keeps the paramsFor order.
inline const int* studioDelayStripVisualOrder() {
  static const int order[kStudioDelayStripKnobs] = {
      -1, -1, -1,                             // 0-2: Mix / In / Out (trio)
      0, 1, 2, 3, 4, 5,                       // Time, Feedback, Offset, Width,
                                              // Mod Depth, Mod Rate
      8, 9, 10, 11, 12, 13, 14, 6, 7,         // LP EQ, HP EQ, Air, Diffusion,
                                              // Smear, Comp, Soft, Style, Duck
      15, 16, 17, 18};                        // T1-T4 (hidden header toggles)
  return order;
}

// The strip's full 22-slot binding table in VISUAL slot order: trio +
// paramsFor entries permuted by studioDelayStripVisualOrder(). Consumed by
// the strip build (rebuildStripKnobs), the resync (updateStripKnobValues),
// and the binding/readout regression pins (strip_knob_tests.cpp).
inline std::vector<EffectParams> studioDelayStripSpecs(const ChainItem& b) {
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
  // The trio (identity-stored: the raw 0..1 value IS the knob position, the
  // m04302 law) — the strip prepends it, paramsFor does not carry it.
  add(&scales::percent(), "mix", "Mix", b.params.mix, help::Key::effectMix);
  add(&scales::gainDb(), "inputGain", "In", b.params.inputGain,
      help::Key::effectInput);
  add(&scales::gainDb(), "outputGain", "Out", b.params.outputGain,
      help::Key::effectOutput);
  const auto rest = paramsFor(b, false);
  const int* order = studioDelayStripVisualOrder();
  for (int slot = 3; slot < kStudioDelayStripKnobs; ++slot) {
    const int src = order[slot];
    if (src >= 0 && src < (int)rest.size()) s.push_back(rest[src]);
  }
  return s;
}

}  // namespace t3k::ui