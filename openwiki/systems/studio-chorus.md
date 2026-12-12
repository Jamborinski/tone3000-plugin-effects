---
type: "Reference"
title: "Studio Chorus"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T19:16:20.376Z
sources:
  - id: openwiki-source-448b86c03d63a1d21ea5a1a9
    resource: repo://plugin/include/effects/chorus/StudioChorus.h
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-f86508f43b660a411b21ae42
    resource: repo://test/src/studio_chorus_tests.cpp
---

# Studio Chorus

`EffectKind::StudioChorus` — the modulated-delay stereo chorus with
**10 distinct topologies**. Engine:
`plugin/include/effects/chorus/StudioChorus.h`.

## Topologies & the display-only rename precedent

Ten topologies, selected by an internal mode int. **Mode 6 displays
"Flutter" while its int stays unchanged** — the display-only rename
precedent (the same law that lets mode renames ship without touching
persisted ints or presets).

## Knob faces

Rate / Tone / Delay / HPF use **log-scale faces** over their stored
normalised params.

## UI

- Node strip **2×7** (`studioChorusStrip`).
- Mode menu: **3-column family** layout with **Flutter at the Studio FX
  bottom** position.
- The **preset-loader mode combo** lives in EffectTile (gallery face).

## Tests

**40 TESTs** in `test/src/studio_chorus_tests.cpp`.
