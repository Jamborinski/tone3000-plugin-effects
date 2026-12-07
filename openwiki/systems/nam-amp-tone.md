---
type: "Reference"
title: "NAM engine & amp tone"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-467ec9851958d7f76fab3f7e
    resource: repo://plugin/CMakeLists.txt
  - id: openwiki-source-8a517d0ba4e262c409b9866c
    resource: repo://plugin/src/ProcessorModelLoader.cpp
  - id: openwiki-source-23775c3de52f3ab95a13cb8b
    resource: repo://README.md
  - id: openwiki-source-e66bd5793d4ef634d4a6836a
    resource: repo://test/files/testamp-c1.nam
  - id: openwiki-source-27a62e488cc23ba43dba759d
    resource: repo://test/files/testamp-c2.nam
  - id: openwiki-source-44ec5e6927af15bc1050df5d
    resource: repo://tools/tonestack-models/all-models.txt
---

# NAM engine & amp tone

Neural Amp Modeler integration and the amp/capture workflow: how `.nam`
captures load, where they sit in a chain, and the in-tree dependency
policy that keeps them working.

## What the product does (README)

TONE 3000 loads **Neural Amp Modeler (NAM) captures** and **impulse
responses (IRs)** straight from the catalog (`+` search) or local files —
drag a `.nam` file (A2 architecture) or an IR into the board. Multiple NAM
and IR blocks form the signal chain in lanes, with per-block EQ and the
full preset/undo machinery (README.md:4,13,19,23,25).

## In-tree dependencies are load-bearing

NAM processing comes from **NeuralAmpModelerCore**, resampling from
**AudioDSPTools** — both vendored in-tree under `plugin/`
(`plugin/NeuralAmpModelerCore/`, `plugin/AudioDSPTools/`), hand-populated.
The `Dependencies` trees are NOT disposable: nothing in CI repopulates
them, so the build is expected to consume exactly what's in-tree.

## Loading: the file is ground truth

`plugin/src/ProcessorModelLoader.cpp`:

- The input channel count comes from the **actual IR/model file as
  loaded** (`reader->numChannels`, :326-332) — the `.meta` sidecar is
  metadata only (2026-11-24 fix).
- NAM model JSON is read for shape detection
  (`is_a2_shape(modelJson["config"], &channels)`, :104-106) and
  `metadata.gear_type` for the UI glyph (:153-161) — never overriding
  what the audio file actually contains.

## Tone-stack model data (KEEP state)

`tools/tonestack-models/` (all-models.txt + per-brand directories) carries
**published-model strings** from the upstream generator. These are
documented **KEEP state** per the de-branding rulings — they are data
provenance, not wiki prose, and regeneration must stay byte-identical
(the brand-free wiki law keeps the directory names out of this page).

## Test fixtures

`test/files/testamp-c1.nam` / `test/files/testamp-c2.nam` — the
**neutral-named** capture fixtures (renamed from their former brand names
during the de-branding pass; all test references updated in lockstep).
