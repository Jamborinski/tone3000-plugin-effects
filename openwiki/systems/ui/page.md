---
type: "Reference"
title: "Gallery page & help"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-2967745298cd95aee61b0fdb
    resource: repo://plugin/src/effects/studio_delay/StudioDelay.cpp
  - id: openwiki-source-e57b45326a18fab8a4fe2253
    resource: repo://plugin/ui/core/Help.cpp
  - id: openwiki-source-9af7ea122a661abb63161219
    resource: repo://plugin/ui/core/Help.h
  - id: openwiki-source-d806f0d9a2546c7efd4d27ac
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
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

## Help system

**De-novo help strings** (Help.cpp/Help.h) — brand-free by law
(the de-branding passes rewrote them; provenance kept only where
academic). **Per-knob help keys** — e.g. Studio Delay's Stereo Offset
got its own key (`studioDelayStereoOffset`) when the width knob was
added.

## Tile greying tracks engine truth

Tile greying (the `syncStudioDelayDuck`-class pattern) **must track the
engine's grey-out truth** — such greying was REMOVED when Duck went
global (a knob that is live in every mode must never be greyed in the
tile).
