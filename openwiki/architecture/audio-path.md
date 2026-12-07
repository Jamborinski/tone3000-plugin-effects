---
type: "Reference"
title: "Audio path: chain domain, lanes, block types"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-8037e2358a2c4f9b2c722a11
    resource: repo://AGENTS.md
  - id: openwiki-source-7bffef5a8b4bf505c090b70d
    resource: repo://docs/agents/dsp-invariants.md
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-1b69ab64c1d4a1a653d87502
    resource: repo://plugin/include/ChainDomain.h
  - id: openwiki-source-bf96acd1df7b85a128b0bb8a
    resource: repo://plugin/include/effects/compressor/Compressor.h
  - id: openwiki-source-5723f435df85327cb6794590
    resource: repo://plugin/include/effects/wave/Wave.h
  - id: openwiki-source-732fd101392931455320572e
    resource: repo://plugin/include/Processor.h
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-e592877ce1adba0c2539910f
    resource: repo://plugin/ui/NativeUi.cmake
---

# Audio path: chain domain, lanes, block types

TONE3000 processes a user-built chain of blocks (NAM models, impulse
responses, inserts, and effects) in two parallel lanes — left and right —
at a fixed internal chain rate. Everything below the host boundary runs in
the chain domain; the host's own sample rate only matters at the edges.

## Chain domain and resampling

The chain runs at a fixed **48 kHz base rate**: `kChainBaseSampleRate =
48000.0` in `plugin/include/ChainDomain.h`. The processor's effective chain
rate is that base times the current oversampling factor
(`TONE3000Processor::chainSampleRate`), and the host sample rate is
re-sampled at the chain boundary with a Lanczos-12 resampler. All per-mode
effect DSP therefore sees 48 kHz (or the oversampled rate) regardless of
what the host runs at.

The oversampler is min-phase with factor-1 passthrough: changing the factor
never silently shifts phase beyond what the declared PDC covers.

## Lanes and block types

Each lane is a sequence of `ChainBlock`s of four kinds — **Nam** (neural amp
model), **IR** (impulse response), **Insert**, and **Effect** — each tagged
with its `ChainSide`. `plugin/src/ProcessorChain.cpp` builds and processes
the lanes; `plugin/include/ChainBlock.h` defines the block types and the
per-effect param funnels.

## Zero latency is a hard invariant

Zero-latency (PDC) applies to **all effects and all ports regardless of
license** — no look-ahead anywhere in the audio path, and no oversampling
introduced as a side effect of a port. Wet fades are 25 ms and are an
*audibility* mechanism (splices), not a *latency* mechanism: no block ever
buffers ahead of the host frame.

## Engine layout: host headers + include-at-end bodies

Effect engines live per-effect under `plugin/include/effects/`. Each is a
HOST class header that pulls in its per-mode engine bodies via `#include` at
the file end — for example `effects/compressor/Compressor.h` includes the
`compressor/{vca,tube,opto,fet,varimu}/` law bodies, and
`effects/studioreverb/StudioReverb.h` pulls in `engine/SREngineCore` plus
the config tables. `plugin/ui/NativeUi.cmake` adds ALL per-effect dirs to
the include path so `ChainBlock.h`'s bare engine includes resolve in the UI
build too.

## The restore-funnel law

`prepare(sampleRate)` is idempotent and must NOT reset engine state. The
processor restore path runs `setParams` THEN
`prepareBlockForChainRate->prepare()` — so a `prepare()` that resets
shape/phase/level/gate state would silently return restored state to
defaults. Every engine follows this (documented per engine, e.g. Wave's
`prepare` must not reset `shape_`/`phase_`/`level_`/`mode_`/`gate_`), and
state-save-restore tests pin it.

## House DSP rules that shape the path

- The wet-path one-pole smoothing tau is **banned from feedback-loop
  feeds** (loop-gain drift protection).
- Every feedback loop must stay **below unity at small signal** in every
  mode of every effect.
- Regression pins must be demonstrated to fail against pre-fix code — a pin
  that never saw red is not evidence.

## Params flow

Params are positional engine aggregates mirrored in `ChainBlock`
(`ChainBlock::<effect>Params()` funnels must match each engine's `Params`
field order exactly — a mismatched order silently mis-wires every knob).
UI faces read and write through `paramsFor()` against the same aggregates.
The full wiring pipeline, face conversions, and persisted-state
compatibility rules are documented on the
<!-- openwiki: broken internal link [/openwiki/architecture/param-chain-wiring.md] link "/openwiki/architecture/param-chain-wiring.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
[param & chain wiring](/openwiki/architecture/param-chain-wiring.md) page.
