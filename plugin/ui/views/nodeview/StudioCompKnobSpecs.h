// The Studio Compressor strip's 18 knobs — SINGLE SOURCE OF TRUTH for the
// strip's visual slot order (the cabinet m03636 / studioDelay m0-20261206
// pattern).
//
// Both NodeView::rebuildStripKnobs (build) and NodeView::updateStripKnobValues
// (resync) iterate THIS table, so the build order and the resync order cannot
// drift apart. The bug this guards (2026-12 review MAJOR-1): paramsFor grew a
// 16th entry (HQ) while the strip still built "trio + ALL paramsFor" and
// truncated at kMaxKnobs=18 — HQ never rendered (the strip was its only
// claimed UI home), and the positional "last 8" EQ re-seat window slid by
// one, so row 2 read Sag | Low EQ | Lo Freq | Hi EQ | Mid Q | SC HP | ...
// instead of the documented order.
//
// HQ is NOT a strip knob: it rides the header row as a toggle button (the
// rackReverb 24k/Vint pattern — NodeView::refreshModeLine), because
// studioCompFace maps rows into two Y-bands only, so a 19th knob would
// overlap row 2. kStudioCompHeaderToggleParam names the one paramsFor entry
// the table deliberately excludes; strip_knob_tests.cpp pins that every
// OTHER paramsFor entry appears here exactly once.
//
// Visual layout (2 rows of 9, the studioCompFace branch in layoutStripKnobs):
// row 1 = Mix | In | Out | Thr | Ratio | Atk | Makeup | Rel | Knee;
// row 2 = Sag | SC HP | Low EQ | Med EQ | Hi EQ | Lo Freq | Mid Freq | Mid Q
//         | Hi Freq (the EQ re-seat: gains grouped, then the tuning knobs).
//
// The param/scale/label/help payloads come from paramsFor (the gallery face's
// table — unchanged; the 224px tile still wires its first nine); THIS table
// only defines the strip's visual PERMUTATION of them plus the trio prepend,
// so there is exactly one place where a slot maps to a param.
#pragma once

#include <vector>

#include "views/gallery/EffectParams.h"  // EffectParams + paramsFor + ChainState

namespace t3k::ui {

// The strip's knob count (trio + the 15 paramsFor knobs; NodeView's
// kMaxKnobs for studioCompressor must stay >= this).
constexpr int kStudioCompStripKnobs = 18;

// The one paramsFor entry that is NOT a strip knob — it rides the header row
// as the None/Stan/HQ latency CycleToggle strip (NodeView::refreshModeLine
// builds it from st.scLatencyToggle(), the imperator Clip/Supply pattern).
inline constexpr const char* kStudioCompHeaderCycleParam =
    "studioCompressorLatencyMode";

// The paramsFor index (0-based) each visual strip slot 3..17 reads from;
// -1 = the trio slots 0..2. The latency cycle (paramsFor index 15) is
// referenced by NO slot — that exclusion IS the header-cycle contract. This
// permutation is the strip's row-2 re-seat; the gallery face keeps the
// paramsFor order.
inline const int* studioCompStripVisualOrder() {
  static const int order[kStudioCompStripKnobs] = {
      -1, -1, -1,                         // 0-2: Mix / In / Out (trio)
      0, 1, 2, 3, 4, 5,                   // Thr, Ratio, Atk, Makeup, Rel, Knee
      6, 9, 7, 12, 8, 10, 11, 13, 14};    // Sag, SC HP, Low EQ, Med EQ, Hi EQ,
                                          // Lo Freq, Mid Freq, Mid Q, Hi Freq
  return order;
}

// The strip's full 18-slot binding table in VISUAL slot order: trio +
// paramsFor entries permuted by studioCompStripVisualOrder() (the latency
// cycle excluded — see kStudioCompHeaderCycleParam). Consumed by the strip
// build (rebuildStripKnobs), the resync (updateStripKnobValues), and the
// parity pin (strip_knob_tests.cpp).
inline std::vector<EffectParams> studioCompStripSpecs(const ChainItem& b) {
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
  const int* order = studioCompStripVisualOrder();
  for (int slot = 3; slot < kStudioCompStripKnobs; ++slot) {
    const int src = order[slot];
    if (src >= 0 && src < (int)rest.size()) s.push_back(rest[src]);
  }
  return s;
}

}  // namespace t3k::ui