---
type: "Reference"
title: "Node View"
description: "Node-view strip layouts, mode menus, the preset-bar reveal law (two refreshModeLine chains), layoutStripKnobs bar shifts, tapeEcho's row-2 toggle wrap, the AmpTremolo and FET Compressor strip integrations — with the real-app capture verification standard."
tags: [node-view, strip-layout, mode-menu, preset-bar, nodeview]
openwiki_generated: true
generated: { by: "unknown", at: "2026-12-18T19:13:48.701Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-18T19:13:48.701Z
sources:
  - id: openwiki-source-6f913a0b436598a64ba8b5e5
    resource: repo://plugin/include/effects/amptremolo/AmpTremolo.h
  - id: openwiki-source-a8540157acb6ebd19a0b793f
    resource: repo://plugin/src/effects/studiocompressor/StudioCompressor.cpp
  - id: openwiki-source-2cc0983ddb88288e69accf75
    resource: repo://plugin/ui/core/KnobScale.h
  - id: openwiki-source-91b4ff9757dfba3f149ba6d5
    resource: repo://plugin/ui/testbed/SelfTests.cpp
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-258d4da2ad020fdc40f98700
    resource: repo://plugin/ui/views/nodeview/NodeView.h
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
| RackReverb / RackDelay | **18-knob 2×9** (`srStrip` band condition must include the effect kind — family: springReverb / oceanReverb / fetCompressor / studioCompressor / tapeEcho / rackDelay / rackreverb, NodeView.cpp:1693-1702) |
| Studio Chorus | **2×7** (12 knobs in 2 rows of 7 — `scStrip` :1720-1723) |
| June Chorus | **7×2** (14 knobs in 2 rows of 7 — `juneChorusStrip` band :1705-1711, layout branch :3756; M1/M2 tap toggles) |
| BbdChorus | **14 knobs in 2 rows of 7** (`bbdChorusStrip` band :1713-1722, layout branch :3777; the 2nd row In/Regen/Width/AA/LPF/LPFQ/Out needs its height budgeted or the strip clips it) |
| BbdDelay / TapeEcho | **6-col** — for TapeEcho the 6-col is the GALLERY face (9 effect cells, Noise rides the strip); its node strip rides the `srStrip` family (:1687-1689) |
| FET Compressor | **15 knobs** (3 trio + 12 effect — the 5-detent Detect knob is the 12th, 2026-12-18), n≥12 / perRow=8 branch (comment :3126) |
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
(Digital/Motion/Analog/Texture — menu construction ~:4694-4740, the
span table at :4734-4737). Other per-kind 4-column family menus: the 20-mode
menu (:4722), RackDelay (:4750) / TapeEcho (:4775) 9-mode, June (:4852), BbdChorus
(:4903); AmpTremolo's 3-style single column rides the shared modeTable
(:4574-4579). **Display-only — mode ints never move**
(the save-compat contract).

## Header latches & tap rows

- Header latches (Vint/24k) use the **writeInv complement pattern**;
  param-contract pins lock write-vs-lit coherence (**DspTests excludes
  GUI sources** — these pins live in the UI test tier).
- Tap-button rows are **highlight-only house style** (plain labels,
  lit/unlit); `layoutStripKnobs` must position **EVERY** tap button
  (the UniMod 4-button overflow-wrap lesson).

## Preset bar architecture + the reveal law (2026-12-15)

Every preset-capable kind shows four header buttons — Presets (menu),
preset name, Save, Delete (`presetB`/`presetNameB`/`savePresetB`/
`deletePresetB`) — hidden by default (no-leak rule: a strip must never
keep another kind's bar visible).

**The reveal law:** `refreshModeLine` (NodeView.cpp:1804) runs TWO
if-chains over the kind. The second chain's list (:2810-2813 —
retroreverb, studioreverb, rackreverb, studioChorus, springReverb,
oceanReverb, **ampTremolo**, uniMod, vibrato, phaser, autowah, rackDelay,
**fetCompressor** — the list grows with each preset wave; locate by
symbol) reveals the preset bar; kinds with their own
reveal branch (tapeEcho, :2192-2201, `updatePresetButtons()` at :2201)
reveal it there. Historical squash law: a kind-branch reveal in the FIRST
chain was re-hidden by the second chain's final `else`; the fix removed
that hide — new kinds either join the second-chain list or get their own
branch.

**layoutStripKnobs bar shifts** (the bar eats header space, so knob rows
move down): rackreverb +2×44+6; juneChorus +2×44+6, bbdChorus +44+6,
bbdDelay +3×44+6 (:3384-3389).

**tapeEcho row-2 toggle wrap:** the PP strip toggle stays REMOVED
(commit `e88b6ab0`, product call), but the five routing toggles wrapped
to header row 2 (y=45, 44×18 cells, :3411-3416 + :3560-3566) per the
user's product decision.

**Verification standard (law):** preset-bar visibility is verified via
**real-app `UiTestbed --capture` under xvfb** — TileShot strip PNGs do
NOT paint preset buttons for ANY kind (including shipped references), so
they are not evidence. The pins (SelfTests.cpp, anchors move with pin
additions — locate by test name: AmpTremoloStripShowsPresetBar :5936,
JuneChorus :5997, BbdChorus :6043, C1Chorus :6086, Vibrato :6161,
Phaser :6195, AutoWah :6230, **FetCompressorStripShowsPresetBar :6267**
+ FetCompressorFactoryMenu :6345, TapeEcho :6555, BbdDelay :6608) were
each proven to FAIL pre-fix.

## FET Compressor strip (2026-12-18)

- **Three-axis integration** (engine detail: [compressor](../compressor.md)):
  the mode line carries the ACTIVE CIRCUIT mode name
  (`FetCompressor::circuitModeName(b.fetMode)`; the mode button's menu
  picks it via the modeTable's fetCompressor entry, kNumCircuitModes=8 —
  the table is the CIRCUIT axis only); the DETECT knob is the strip's 12th
  effect knob (`scales::fetDetect()`, KnobScale.h:1184 — 5 detents,
  storage snaps to k/4 = the engine's quantiser);
  `fetPreset` rides the shared preset bar (the factory rows are built from
  `FetCompressor::presetName/presetForMode` — the engine is the single
  source).
- **Header:** the GR meter joins the mode line (the studioCompressor
  pattern — repointed at THIS block's store id); the type button stays
  HIDDEN (the retired type-line preset menu left no other reader of
  fetPreset on the strip); the bar takes the header row UNSHIFTED (FET
  carries no header toggles) and the GR meter right-aligns past it.
- **Preset-bar pins:** `FetCompressorStripShowsPresetBar` (reveal + the
  unshifted 15-knob grid) and `FetCompressorFactoryMenu` (the six factory
  rows + a Pump pick landing re-base-safe) — SelfTests.cpp:6267/:6345.
- Engine/system detail: [compressor](../compressor.md),
  [presets-persistence](../presets-persistence.md).

## AmpTremolo strip (2026-12-15)

- **Style rides the mode menu, not a knob:** the modeTable entry
  (NodeView.cpp:4574-4579) names the three styles via
  `scales::ampTremoloStyle().format(m/(kNumStyles-1))` and rides
  `openModeMenu` (:4594).
- **No entry re-seed:** the engine crossfades style switches
  (`kStyleCrossfadeS = 0.070`, AmpTremolo.h:112), so there is no latch and
  no ProcessorChain mode-setter re-seed interaction — the menu pick goes
  straight to the style param.
- **Preset bar** rides the second-chain reveal list (:2810-2813) with an
  UNSHIFTED knob bar (no header toggles on this strip).
- **Regression net:** the five SelfTests visibility pins above.

## Parked (known, deliberate) — re-derived 2026-12-15

- ~~`modeCombo_`/`modeCycle_` bounds missing~~ — RESOLVED: neither member
  exists in NodeView.cpp/NodeView.h anymore (0 grep hits).
- ~~Gallery tile faces lack `resized()`~~ — RESOLVED:
  `EffectTile::resized()` exists (EffectTile.cpp:2614).
- Phantom-column quirk in the shared row-1 chain: status UNKNOWN — no
  code marker found; do not "fix" against approved goldens without
  re-derivation.
