---
type: "Reference"
title: "Spring, Ocean & Retro reverb families"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-e467a1da613bf4f0e1f37915
    resource: repo://plugin/include/effects/retroreverb/xl/concert48.hpp
  - id: openwiki-source-0863da961afe27f7704110e8
    resource: repo://plugin/src/effects/oceanreverb/OceanReverb.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
---

# Spring, Ocean & Retro reverb families

The remaining reverb kinds beyond the Rack ReVerb's 21 modes:
**SpringReverb**, **OceanReverb**, and **RetroReverb XL** — each with its
own load-bearing law.

## OceanReverb — the FDN write law

FDN line delays are written **EVERY sample**:
`fdnLines[i].baseDelay = base[i]*curSize`. Leaving `baseDelay` at 0
collapses the lines to ~1 sample and **kills the Size knob** — pinned by
the `SizeChangesResponse` guard. Any future FDN work must keep the
per-sample base-delay assignment.

## Program names: internal OK, vendor not

Program names are **internal designations** (`dark_hall`, `rich_plate`,
…) — fine to keep. **Vendor references are not** (de-branding law): the
140-plate pass and its predecessors dropped vendor names from comments
and UI strings while keeping measurement provenance.

## RetroReverb XL

**22 programs** (`XL::Programs` + `set_native_controls` in
`plugin/include/effects/retroreverb/xl/concert48.hpp`). The level
mechanics are two distinct trims:

1. **`levelFol` loop-stability trim INSIDE the loop** — caps like
   dark_hall 0.98, rich_plate 0.88 keep the feedback network stable.
2. **post-engine `wet_gain` output trim** — rich_plate 2.0,
   resonant_chords 0.25, multiband_delay 1.37, chamber 1.29, small_room
   1.18.

**The wet gain never touches loop gain** — the two trims must stay
separate. **Retune rule:** any program retune must re-verify the chain
peak ceiling + the budget pins.

## SpringReverb

A **standalone EffectKind** — a measurement-IR spring block re-added
2026-11-21 after the earlier algorithmic tank was removed. Budget: the
spring ceiling is **2× the reverb ceiling** budget (registration in
`plugin/src/ProcessorChain.cpp`).
