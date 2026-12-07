---
type: "Reference"
title: "Node View"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-fd75a3058aa51eb11f055ab2
    resource: repo://plugin/ui/views/nodeview/StudioDelayKnobSpecs.h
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
| RackReverb / RackDelay | **18-knob 2×9** (`srStrip` band condition must include the effect kind) |
| Studio Chorus | **2×7** |
| June Chorus | **7×2** (M1/M2 tap toggles) |
| BbdDelay / TapeEcho | **6-col** |
| compact variants | **4-col** |

All via `resized()` variants; snapshot harness: **`TileShot --dump
--size`**.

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
