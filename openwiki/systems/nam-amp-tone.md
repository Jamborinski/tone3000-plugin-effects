---
type: "Reference"
title: "NAM engine & amp tone"
description: "NAM integration and the amp/capture workflow: .nam/.wav/.IR local and catalog loading, baked-latency/polarity compensation, load robustness, the local-load routing guards (species guard, swapTone EFFECT reject, picker filter, species-aware gear gate), and the amphead power-tone law."
tags: [nam, tone-loading, routing-guards, amphead, ir]
openwiki_generated: true
generated: { by: "pi", at: "2026-12-15T15:22:43.102Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-15T15:22:43.102Z
sources:
  - id: openwiki-source-467ec9851958d7f76fab3f7e
    resource: repo://plugin/CMakeLists.txt
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-7972e348eb71f7e41c3dfcdf
    resource: repo://plugin/include/NamEngine.h
  - id: openwiki-source-732fd101392931455320572e
    resource: repo://plugin/include/Processor.h
  - id: openwiki-source-5948a9eee91b376c2007a1e7
    resource: repo://plugin/src/effects/amphead/AmpHeadPowerTone.cpp
  - id: openwiki-source-44860b873f7c76816588a971
    resource: repo://plugin/src/NamEngine.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-8a517d0ba4e262c409b9866c
    resource: repo://plugin/src/ProcessorModelLoader.cpp
  - id: openwiki-source-c96a47e9af78c77dd61f45e1
    resource: repo://plugin/ui/services/LocalFiles.cpp
  - id: openwiki-source-043c28895cdfdf2ef3d113e7
    resource: repo://plugin/ui/services/LocalFiles.h
  - id: openwiki-source-e2510e2713f2cff0caa61099
    resource: repo://plugin/ui/services/ToneIdentity.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-23775c3de52f3ab95a13cb8b
    resource: repo://README.md
  - id: openwiki-source-e66bd5793d4ef634d4a6836a
    resource: repo://test/files/testamp-c1.nam
  - id: openwiki-source-27a62e488cc23ba43dba759d
    resource: repo://test/files/testamp-c2.nam
  - id: openwiki-source-837634a5d74ac9caf5504416
    resource: repo://test/src/amphead_power_tone_tests.cpp
  - id: openwiki-source-3d2ae1878982614a2c857f42
    resource: repo://test/src/local_load_tests.cpp
  - id: openwiki-source-7a66794872a797721d38dd57
    resource: repo://test/src/nam_baked_latency_tests.cpp
  - id: openwiki-source-44ec5e6927af15bc1050df5d
    resource: repo://tools/tonestack-models/all-models.txt
---

# NAM engine & amp tone

Neural Amp Modeler integration and the amp/capture workflow: how `.nam`
captures load, where they sit in a chain, the baked-latency/polarity
compensation applied at load, load-robustness machinery, the local-load
routing guards, the amphead power-tone law, and the in-tree dependency
policy that keeps them working. Tonestack fidelity details live on the
dedicated [amphead-tonestack](amphead-tonestack.md) page.

## What the product does (README)

TONE 3000 loads **Neural Amp Modeler (NAM) captures** and **impulse
responses (IRs)** straight from the catalog (`+` search, filters, verified
creators, OAuth 2.0 + PKCE sign-in) or local files (drag a `.nam` — A2
architecture — an IR `.wav`, or a folder; no account needed). Multiple NAM
and IR blocks form the signal chain in lanes, with per-block EQ and
gain/mix, drag-to-reorder, dual chains in stereo mode with branching and
merging, undo/redo, and presets (README.md:4,13,20-21,23).

## In-tree dependencies are load-bearing

NAM processing comes from **NeuralAmpModelerCore**, resampling from
**AudioDSPTools** — both vendored in-tree under `plugin/`
(`plugin/NeuralAmpModelerCore/`, `plugin/AudioDSPTools/`), hand-populated.
The NAM core's own CMake project is deliberately NOT added as a
subdirectory; the build wires its sources directly (`NAM_SRC`,
plugin/CMakeLists.txt:109, include dirs :130-132; AudioDSPTools include
dirs :619-620). The `Dependencies` trees are NOT disposable: nothing in CI
repopulates them, so the build consumes exactly what's in-tree.

## Loading: the file is ground truth

`plugin/src/ProcessorModelLoader.cpp`:

- The input channel count comes from the **actual IR/model file as
  loaded** (`reader->numChannels`, :369-375 and :1089) — the `.meta` sidecar is
  metadata only (2026-11-24 fix).
- NAM model JSON is read for shape detection
  (`nam::a2::is_a2_shape(modelJson["config"], &channels)`,
  :142) and `metadata.gear_type` for the UI glyph (:189-196) — never
  overriding what the audio file actually contains.

## Local-load routing guards (2026-12-15)

The bug class these guards close (user report): a `.wav` picked through a
NAM block's own "Load NAM..." dialog silently retyped the block into a
speaker/IR block. The **classification law**: NAM-vs-IR is decided
ENTIRELY by file extension at stash time — the first stashed URL is tested
with `model_url.endsWithIgnoreCase(".nam")`
(`plugin/src/ProcessorModelLoader.cpp:581`) — which names the tone JSON's
`format` field. There is no `EffectKind` "NAM": tone targets are
`ChainBlockType::{NAM, NAM_AMP, IR, INSERT, EFFECT}`
(`plugin/include/ChainBlock.h:54`).

1. **Species guard** (`finishLocalToneLoad`,
   `plugin/src/ProcessorModelLoader.cpp:582-596`): when the stash names a
   non-`.nam` file and the target is `NAM_AMP`, the load is REFUSED with
   the toast "NAM Amp block — choose a .nam model file" and the block is
   left untouched. The folder route funnels through the same check, so a
   wav-majority folder aimed at a NAM Amp block fails identically. Plain
   tone tiles keep the documented swap-in-place contract in BOTH
   directions (a NAM file into a NAM Amp block stays NAM Amp; an IR into a
   plain NAM tile still swaps — `DropOnExistingToneBlockSwapsInPlace`,
   `test/src/local_load_tests.cpp:82`).
2. **`swapTone` never retypes EFFECT blocks**
   (`plugin/src/ProcessorChain.cpp:1094-1108`): a swap into an
   INSERT/EFFECT target returns false, and callers fall through to
   `loadTone` — the tone still lands, as its own new block (the documented
   behaviour for a stale/absent target too). An effect's identity IS its
   kind.
3. **Picker filter**: `LocalFiles::pick` takes an optional `fileFilter`
   (`plugin/ui/services/LocalFiles.h:30-34`, default `"*.nam;*.wav"`;
   plumbed at `plugin/ui/services/LocalFiles.cpp:20,35,42` — folder
   selection keeps `"*"`, the species guard covers the folder route). The
   strip's "Load NAM..." passes `"*.nam"` only (`NodeView::startNamLoader`,
   `plugin/ui/views/nodeview/NodeView.cpp:5816-5823`; dispatch `:5861`).
4. **Species-aware gear gate**: the ToneIdentity content-hash inference
   never crosses a named species disagreement — a "nam" block never adopts
   speaker-side gears (cab/space), an "ir" block never wears a capture-side
   gear (`plugin/ui/services/ToneIdentity.cpp:15-45`; "outboard" and
   "experimental" name no species and stay allowed on both sides).

**Known residual:** `beginAudition` (`plugin/src/ProcessorChain.cpp:1148`+)
still retone-guards nothing on the separate audition path — tracked in the
backlog (EFFECT-target guard for audition).

**Pins** (`test/src/local_load_tests.cpp`, each proven to FAIL against the
pre-fix state before counting as evidence): T1
`NamFileIntoNamAmpBlockStaysNam` (`:519`), T2
`WaveFileIntoNamAmpBlockRefused` (`:540`), T3 `EffectBlockNeverRetoned`
(`:568`), T4 `FolderMajorityMismatchRefused` (`:610`).

## Baked-latency & polarity compensation (Q-F1)

About a third of the validated model catalog starts late (≥8 samples;
median 13 amp-only) and about half reads polarity-inverted at the peak —
every dry blend below 100% Mix and every parallel/hardware-sum rig combed
against the late captures. The catalog-validated measurement recipe lives
in `plugin/docs/model-latency.md`; the pipeline consuming it
(commit bc74d218 + polish a651d485):

- **Probe** — after the post-load output-sanity gate, the NAM branch runs
  the doc's linear-sweep probe through the engine's own `process()` path at
  the chain rate (`NamEngine::runLatencyProbe`, plugin/src/NamEngine.cpp:140-183;
  loader-thread only; the engine is left reset and prewarmed exactly as the
  sanity burst does).
- **Gate** — apply only when `measured && peakRatio >= 2.0 && !ambiguous`
  (ambiguous ≡ lobeRatio < 1.1; `NamEngine::latencyProbePassesGate`,
  plugin/include/NamEngine.h:131-144). Gated-out ⇒ `latencySamples == 0`
  and NOTHING is applied (no delay, no polarity flip).
- **Application** — runtime-only `ChainBlock.latencySamples` /
  `polarityInverted` (plugin/include/ChainBlock.h:373-399): the dry path is
  compensated through a ring delay line that glides toward the measurement at
  ≤1 frame/frame (`reprepareDryDelayLine`, plugin/src/Processor.cpp:791); the
  wet term is negated exactly (`*-1.0`) when inverted and unambiguous. These
  fields are **never serialized** — state blobs are untouched — and restore
  re-derives the measurement by re-running the probe.
- **PDC** — `updateLatency()` adds the baked-latency chain term with a
  chain→host sample-rate conversion (plugin/src/Processor.cpp:451-479, helper
  `namBakedLatencyChainSamples` :488), woken
  by `triggerAsyncUpdate()` on every apply path — including block power
  toggles (plugin/src/ProcessorChain.cpp:3600-3604), so the reported latency
  never goes stale on enable/disable.
- **Tests** — `test/src/nam_baked_latency_tests.cpp` (9 tests): gate
  discrimination, catalog ground truth through the real engine path, engine
  state untouched, injected-measurement dry delay, gated-out applies nothing,
  bit-identity at zero latency, exact wet negation, restore re-derivation,
  reported-latency term.

## Load robustness

- **Output sanity gate** — a short burst after load rejects NaN/empty models
  before adoption (plugin/src/ProcessorModelLoader.cpp:998-1010).
- **Stale-failure supersede guard** — `markBlockLoadFailed` carries a
  revision bump so a stale failed fetch can never stomp a newer loaded
  model (plugin/src/ProcessorChain.cpp:1507-1516); success paths clear
  `loadFailed` (:305, :1205, :1319, :1547).
- **RT-processing failure → retryable state** — a block whose RT processing
  fails drains to a retryable state with the loading-dots UI affordance
  instead of a permanent spinner.
- **Atomics** — `hostSampleRate` / `maxBlockSize` are `std::atomic`
  (plugin/include/Processor.h:1570, :1747): loader-thread writes vs RT reads.
- **Single-phase early-out** — `process()` skips the per-voice generic phase
  bookkeeping when there is exactly 1 voice and 1 phase
  (`singlePhaseWalk`, plugin/src/NamEngine.cpp:284-294), with a test seam to
  force the generic walk for bit-identity verification.

## Power-tone law (amphead block)

The power-tone knobs follow a **bipolar law around noon** (knob 5 = flat
neutral; spec spc-1796756051529-13710): below 5 cuts, above 5 boosts, scaled
by `(5-p)/5` / `(p-5)/5` up to the archetype's ~6-8.5 dB range
(plugin/src/effects/amphead/AmpHeadPowerTone.cpp:89-99). **Density is the
low-frequency mirror of Presence**; the gentle fixed 45 Hz Q0.707 sub-bass
roll-off is engaged by **DENSITY ALONE** (:141). Guarded by
`test/src/amphead_power_tone_tests.cpp`: noon flat identity passthrough,
left-half attenuates, right-half boosts, roll-off engaged by Density
boost-side only, Presence shelf boosts highs not lows, re-prepare clears
delay-line states (:99-280).

## Tone-stack model data (KEEP state)

`tools/tonestack-models/` (all-models.txt + per-brand directories) carries
**published-model strings** from the upstream generator. These are
documented **KEEP state** per the de-branding rulings — they are data
provenance, not wiki prose, and regeneration must stay byte-identical (the
brand-free wiki law keeps the directory names out of this page). The
fidelity pipeline that consumes closed-form circuit models (ratio fitting,
exact-factor stripping, stability gates, raw fallback, noon transparency,
the direction guard) is documented on the
[amphead-tonestack](amphead-tonestack.md) page. The block also offers a
per-circuit **Fitted/Static voicing mode** (spec spc-1796771454993-89799):
Fitted (the default — absent state migrates to it) is that exact pipeline;
Static is a simplified three-band generalized voicing derived from the same
circuit models with an asymmetric per-side pot law (separate below-/above-
noon gains per band), with its own guards — details on the
[amphead-tonestack](amphead-tonestack.md) page.

## Test fixtures

`test/files/testamp-c1.nam` / `test/files/testamp-c2.nam` — the
**neutral-named** capture fixtures (renamed from their former brand names
during the de-branding pass; all test references updated in lockstep).
