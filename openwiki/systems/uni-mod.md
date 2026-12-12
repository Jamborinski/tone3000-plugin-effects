---
type: "Reference"
title: "UniMod"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T19:16:20.376Z
sources:
  - id: openwiki-source-e4365ca02a1b8951032d1dbc
    resource: repo://plugin/include/effects/unimod/UniMod.h
  - id: openwiki-source-2901ea56ec500847a7febc71
    resource: repo://plugin/ui/core/AudioIcons.h
  - id: openwiki-source-b32de023cc88008ae01fd3d9
    resource: repo://plugin/ui/views/gallery/AddTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-55bd89f0f26c0e7600b5552b
    resource: repo://test/src/uni_mod_drama_probe.cpp
  - id: openwiki-source-e64abcf08d0a00570997e629
    resource: repo://test/src/uni_mod_tests.cpp
---

# UniMod

`EffectKind::UniMod` — the **clean-room grey-box ensemble-style opto
phase modulation**. Engine: `plugin/include/effects/unimod/UniMod.h`.
Clean-room: no vendor references in prose anywhere in the tree (the
character description "ensemble/opto phase" is the house wording).

## Tests

**30 TESTs** in `test/src/uni_mod_tests.cpp` + **8 TESTs** in the
drama probe `test/src/uni_mod_drama_probe.cpp`.

## The Drama retune history (load-bearing decisions)

- **Chain peak ceiling −2.25 dBFS** — the old −3.0 was a
  destructive-null accident (nulling against a specific phase), not a
  real ceiling; retuned after the Drama fix.
- **Write-tau 80 ms** mod-click decision (the modulation write time
  constant chosen to keep clicks out).
- **Phase effects don't transfer the house click-index / 6-sigma
  metrics** — UniMod is guarded instead by **amplitude-invariance +
  no-impulse** guards (the metrics family simply doesn't apply to
  phase modulation).
- **Bit-identity gating via constant selection**: Fat = off renders
  compare bit-identical (render-compare harness).

## The Fat toggle (display-only rename precedent)

The `uniModBig` toggle **displays "Fat"** — the persisted identifier
stays `uniModBig` (display-only rename law: UI text moves, save keys
never do).

## UI

- Node strip **2×6** + a **Chor/Vib/Div-2/Fat tap row** (the 4-button
  overflow-wrap case that taught the layoutStripKnobs "position EVERY
  tap button" lesson).
- **Modulation category** in AddMenu; icons `research/icons/uni-mod.svg`
  + node variant.
