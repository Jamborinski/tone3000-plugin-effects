---
type: "Reference"
title: "Rack ReVerb"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-5186bd24a441e7b192a3ced3
    resource: repo://plugin/src/effects/rackreverb/RackReverb.cpp
  - id: openwiki-source-3fd56d4ac6cdcd53aebd94bb
    resource: repo://plugin/src/effects/rackreverb/reverbbuffer.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-e978ad510517ea8df9f682c9
    resource: repo://test/src/rack_reverb_tests.cpp
  - id: openwiki-source-d4bd04f9a0c0694509e3ef11
    resource: repo://THIRD-PARTY-NOTICES.md
---

# Rack ReVerb

`EffectKind::RackReverb` — the 21-mode algorithmic rack reverb built on
the vendored wet-reverb core. Engine:
`plugin/src/effects/rackreverb/RackReverb.cpp` + `reverbbuffer.cpp`.

## Core & attribution

**21 modes** run on a **24 kHz / 12-bit vendored wet-reverb core**
(`reverbbuffer`, extended in-tree). The core's origin attribution ships
in `THIRD-PARTY-NOTICES.md` (kept MIT block, verbatim: Ronald Klarenbeek).
The "Yonie" string may appear in the codebase **ONLY** as that MIT
attribution name — everywhere else it was genericized (the buffer's
namespace is now `wetverbbuf`). The 140-plate family de-branding pass
dropped the vendor name from RackReverb.cpp comments (7 sites) while
keeping the measurement provenance.

## Noise & determinism pins

- `NoiseKnobOffGeneratesNoNoise` — seed-invariance pin: with the noise
  knob off, output must not vary with RNG seed.
- 28 TESTs in `test/src/rack_reverb_tests.cpp`, including
  `Header24kClickFlipsRate48WithLitAndLatchCoherence`.

## UI

- **15-knob face** + mode combo; node strip is an **18-knob 2×9**
  (the `srStrip` band condition in NodeView.cpp includes `rackreverb`).
- Mode menu: **8-family column** — Room / Plate / Modal Plate / Chamber /
  Hall / Cathedral / Ambience / Spring.
- **24k + Vint header buttons** follow the house latch patterns: the
  `writeInv` complement pattern and the Vint hi-fi-first law (the
  vintage character is the lit/default state).
