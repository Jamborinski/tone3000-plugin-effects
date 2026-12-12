---
type: "Reference"
title: "Node View"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-12T19:16:20.376Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T19:16:20.376Z
sources:
  - id: openwiki-source-a8540157acb6ebd19a0b793f
    resource: repo://plugin/src/effects/studiocompressor/StudioCompressor.cpp
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-e98c442748e0eb2d6b06ec02
    resource: repo://plugin/ui/views/nodeview/StudioCompKnobSpecs.h
  - id: openwiki-source-fd75a3058aa51eb11f055ab2
    resource: repo://plugin/ui/views/nodeview/StudioDelayKnobSpecs.h
  - id: openwiki-source-19dc573516a3d0a6143b2e26
    resource: repo://plugin/ui/widgets/CycleToggle.h
  - id: openwiki-source-1243cc9274cb003e5c53134c
    resource: repo://plugin/ui/widgets/GrMeter.h
  - id: openwiki-source-a9b10161f0531edad6c09d8e
    resource: repo://test/src/strip_knob_tests.cpp
---

# Node View

The node-view strips, mode menus, and layout system —
`plugin/ui/views/nodeview/NodeView.cpp` +
`plugin/ui/views/nodeview/StudioDelayKnobSpecs.h`.

**Primary interface (law):** the node view is the **primary/main
interface** for block controls; the gallery tile is a **legacy view,
still supported**. Verify control work in the node strip, per
`.pi/agents.md`.

## The single-source strip spec pattern (law)

Each strip's **knob specs, visual order, and tap-slot constants live in
ONE spec header** consumed by build / value-resync / grey-out /
tap-hide (`StudioDelayKnobSpecs.h` is the model:
`studioDelayStripSpecs()`, `studioDelayStripVisualOrder()`,
`kStudioDelayTapSlot0`).

**The bottom-row reset bug lesson:** a value-resync path that walked the
RAW `paramsFor` order without the strip's re-seat made bottom-row knobs
read/snap wrong values (readouts off by 1-2 slots, drag snap-back).
**Resync must re-seat through the spec, never walk raw params order.**
When Duck went global, its slot constant was REMOVED with the rest of
the dead code — specs track live controls only.

## Strip layouts

| Effect | Layout |
|---|---|
| Studio Delay | **21 slots, perRow 11** |
| RackReverb / RackDelay | **18-knob 2×9** (`srStrip` band condition must include the effect kind — family: springReverb / oceanReverb / fetCompressor / studioCompressor / tapeEcho / rackDelay / rackreverb, NodeView.cpp:1586-1593) |
| Studio Chorus | **2×7** (12 knobs in 2 rows of 7 — `scStrip` :1610-1615) |
| June Chorus | **7×2** (14 knobs in 2 rows of 7 — `juneChorusStrip` :1596-1602; M1/M2 tap toggles) |
| BbdChorus | **14 knobs in 2 rows of 7** (`bbdChorusStrip` :1604-1609; the 2nd row In/Regen/Width/AA/LPF/LPFQ/Out needs its height budgeted or the strip clips it) |
| BbdDelay / TapeEcho | **6-col** — for TapeEcho the 6-col is the GALLERY face (9 effect cells, Noise rides the strip); its node strip rides the `srStrip` family (:1591) |
| FET Compressor | **14 knobs** (3 trio + 11 effect), n≥12 / perRow=8 branch (:2506) |
| Studio Compressor | **18-knob 2×9** via StudioCompKnobSpecs (`kStudioCompStripKnobs = 18` :40); header mode line carries the None/Stan/HQ CycleToggle + right-aligned GR meter bar (no overlap at 920 px) |
| compact variants | **4-col** |

All via `resized()` variants; snapshot harness: **`TileShot --dump
--size`**.

## CycleToggle strips on the node header

Cycle controls (Clip / Supply / Link style) ride the **node header as
hidden children**: placed in the header row right of the mode bar at
`y=23 h=22`, with the supply strip wrapping to `y=45 h=18` only on narrow
widths. Lifecycle is **hidden-by-default** with an explicit show/hide on
selection change — the EchoBoost wiring is the no-leak precedent (a strip
must never stay visible on a node that does not own it).

**Swap-table invariant:** the clip-cell mapping lives in ONE mirrored pair
of tables (`EffectTile.cpp kTimotheosClipStored` / the `NodeView.cpp`
mirror), and the **mode line routes through the same tables** — the header
mode line reads `"Clip · Supply"` (e.g. `"Hard · 9V"`) with the lit cell on
the *display* position, so tile, strip, and mode line can never disagree
for a permuted storage order (Timotheos: display Open/Soft/Hard = stored
1/2/0).

**Visibility-filter law:** selftest child walks over strip containers must
filter by `isVisible()` — strips ride as hidden children on the node
strip, so unfiltered counts abort fixtures early (this silently skipped
two tests behind an early-return guard before the filter landed).

## Mode menus

Family-column menus: **RackReverb 8 families / 21 modes**, **Studio
Chorus 3 columns**, **Studio Delay 4 family headings**
(Digital/Motion/Analog/Texture). **Display-only — mode ints never move**
(the save-compat contract).

## Header latches & tap rows

- Header latches (Vint/24k) use the **writeInv complement pattern**;
  param-contract pins lock write-vs-lit coherence (**DspTests excludes
  GUI sources** — these pins live in the UI test tier).
- Tap-button rows are **highlight-only house style** (plain labels,
  lit/unlit); `layoutStripKnobs` must position **EVERY** tap button
  (the UniMod 4-button overflow-wrap lesson).

## Parked (known, deliberate)

- `modeCombo_`/`modeCycle_` bounds missing.
- Phantom-column quirk in the shared row-1 chain (fixing it invalidates
  approved goldens).
- Gallery tile faces lack `resized()`.
