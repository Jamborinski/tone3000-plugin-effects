---
type: "Reference"
title: "Gallery page & help"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-12T19:16:20.376Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T19:16:20.376Z
sources:
  - id: openwiki-source-2967745298cd95aee61b0fdb
    resource: repo://plugin/src/effects/studio_delay/StudioDelay.cpp
  - id: openwiki-source-e57b45326a18fab8a4fe2253
    resource: repo://plugin/ui/core/Help.cpp
  - id: openwiki-source-9af7ea122a661abb63161219
    resource: repo://plugin/ui/core/Help.h
  - id: openwiki-source-2cc0983ddb88288e69accf75
    resource: repo://plugin/ui/core/KnobScale.h
  - id: openwiki-source-91b4ff9757dfba3f149ba6d5
    resource: repo://plugin/ui/testbed/SelfTests.cpp
  - id: openwiki-source-d806f0d9a2546c7efd4d27ac
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-09eb1e1b1a7ba24f59d68de1
    resource: repo://plugin/ui/views/gallery/EffectTile.h
---

# Gallery page & help

The gallery tile faces, mode combos, knob faces, and help strings —
`plugin/ui/views/gallery/EffectParams.cpp` +
`plugin/ui/views/gallery/EffectTile.cpp` + `plugin/ui/core/Help.{h,cpp}`.

## Knob faces (EffectParams.cpp)

- **Log-scale faces** (Rate/Tone/Delay/HPF over stored normalised
  params — the Studio Chorus law).
- **Gain scales** via `scales::gainDb`.
- **fraction01 faces** for fraction-valued params (e.g. the Studio
  Delay repeat filters, which are fractions, not Hz — the honest face).

## EffectTile

Renders per-effect faces from the **engine's display data**:

- **Mode names are dynamic via `modeName()`** — renames need NO tile
  edits (the display-only rename law; mode ints never move).
- Mode combos per effect; **3-state space cycle** (StudioReverb).
- Faces: **15-knob** (RackReverb), **10-knob** (TapeEcho), 2-row strips.

## CycleToggle strip band & the title law

- **Strip band:** cycle strips sit in the tile's `y=44` band — clip strip
  3 cells × 26px + 4px gap + supply strip 3 cells × 20px + 3px origin =
  145px, inside the 218px band. The drive face's knob row is 4 columns;
  its pot-knob labels use the house **tight-label notch (12px)** through
  the existing `knob()` notch mechanism so a face never mixes type sizes
  and labels keep edge clearance.
- **Known cosmetic edge case (house norm):** the compact tile's
  "Presence" label clips ~2.3px past the tile edge; spacing cannot fix it
  within the 4-column law without breaking adjacent clearance, and no
  preview or golden covers the compact tile — noted, not fixed.
- **Title law:** gallery titles come from ONE function,
  `t3k::ui::tileTitleForKind()` (`EffectTile.h/.cpp`). An inline title
  ternary with a fallback is banned — the old ternary ended in `"Chorus"`
  and silently mis-titled every kind without an entry (Imperator,
  Timotheos, Tape Echo, Studio Reverb, Studio Chorus, June Chorus,
  BBD Chorus all fell through until the map was completed). A SelfTests
  pin asserts **every registered kind names itself** (non-empty, not the
  fallback), so a new kind without a title entry fails the suite.

## Help system

**De-novo help strings** (Help.cpp/Help.h) — brand-free by law
(the de-branding passes rewrote them; provenance kept only where
academic). **Per-knob help keys** — e.g. Studio Delay's Stereo Offset
got its own key (`studioDelayWidth`, Help.cpp:370 — "0 = mono (L == R),
0.5 = native stereo, 1 = extended (2x side gain)") when the width knob
was added, and the JuneChorus widener added `juneChorusC1Enable` /
`juneChorusC2Enable` for the M1/M2 toggles (Help.h:56).

## Tile greying tracks engine truth

Tile greying (the `syncStudioDelayDuck`-class pattern) **must track the
engine's grey-out truth** — such greying was REMOVED when Duck went
global (a knob that is live in every mode must never be greyed in the
tile).
