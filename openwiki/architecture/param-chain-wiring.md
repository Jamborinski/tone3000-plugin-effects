---
type: "Reference"
title: "Param & chain wiring"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-12T19:16:20.376Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T19:16:20.376Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-20ccbc7b2e0e740ecdc75d17
    resource: repo://plugin/include/effects/studio_delay/StudioDelay.h
  - id: openwiki-source-1525051f7e2a0d83c4f05eaa
    resource: repo://plugin/include/effects/studiocompressor/ScModeRanges.h
  - id: openwiki-source-d7453f8d409b0c39705afc9a
    resource: repo://plugin/include/effects/studiocompressor/StudioCompressor.h
  - id: openwiki-source-a8540157acb6ebd19a0b793f
    resource: repo://plugin/src/effects/studiocompressor/StudioCompressor.cpp
  - id: openwiki-source-bd7cb93005bcd0c5f2a4130f
    resource: repo://plugin/src/effects/timotheos/Timotheos.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-d806f0d9a2546c7efd4d27ac
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-e98c442748e0eb2d6b06ec02
    resource: repo://plugin/ui/views/nodeview/StudioCompKnobSpecs.h
  - id: openwiki-source-fd75a3058aa51eb11f055ab2
    resource: repo://plugin/ui/views/nodeview/StudioDelayKnobSpecs.h
  - id: openwiki-source-a9b10161f0531edad6c09d8e
    resource: repo://test/src/strip_knob_tests.cpp
  - id: openwiki-source-8989d36d5c041a51b5fe50d9
    resource: repo://test/src/studio_compressor_tests.cpp
---

# Param & chain wiring

How a knob's value travels from the UI into an effect engine — and how old
projects keep loading after knobs, modes, or effects get renamed.

## Positional aggregates: the funnel mirror law

Every engine exposes a positional `Params` aggregate (a plain struct of
normalized floats). The chain layer mirrors it in `ChainBlock`:
`ChainBlock::<effect>Params()` funnels in `plugin/include/ChainBlock.h`
must match each engine's field order **exactly** — the mapping is by
position, not by name, so a mismatched order silently mis-wires every knob
(no compile error, no runtime error, just wrong values). UI faces read and
write through `paramsFor()` against the same aggregates
(`plugin/ui/views/gallery/EffectParams.cpp` and the node views both consume
them). Engine-internal fields that must not become user-facing axes stay
non-positional on purpose: `ChainBlock::springReverbParams()` deliberately
omits `tapeClamps` and the tank-window sample counts, letting the
aggregate's NSDMI defaults (false / 0/0) apply, so `springReverbMode`
stays the single user-facing mode axis.

## The dual-key fallback for renames

Persisted state (presets, projects, session restore) stores parameters by
name. Renaming a parameter must not orphan old projects, so the state layer
uses a dual-key fallback:
`getProperty(newName, getProperty(oldName, default))` — e.g. the
`fetSag` knob falls back to the legacy `fetTimeWarp` name
(`plugin/src/ProcessorState.cpp`). New name wins when present; old projects
load unchanged; no migration pass is needed.

## Mode ints are the save-compat contract

Effect modes are stored as plain ints. Those ints **never move** — renames
are display-only, through each engine's `modeName()` table. Studio Delay's
20 modes demonstrate the discipline: mode 7 is "Bloom", 8 "Drifter",
11 "Opto", 13 "Lush", 18 "Opto Tape", and so on, but the ints behind them
have stayed fixed through every rename wave, so every project ever saved
loads into the same audio path. Spring Reverb's `springReverbMode`
(0 Standard, 1 Tape, 2 Classic, 3 Lush) is the newest instance: the 0/1
ints are its stable save contract, and load clamps to `0..kNumModes-1` with
default 0 (`plugin/src/ProcessorState.cpp`), so presets saved before
Classic and Lush existed can never fall off the enum.

## Single-source-of-truth strip specs

When a node strip's knob list, visual order, or slot behavior changes, the
fix belongs in one header:
`plugin/ui/views/nodeview/StudioDelayKnobSpecs.h` holds the strip spec, the
visual order, and the slot constants for Studio Delay, consumed by the
build path, the value-resync path, the grey-out logic, and the tap-hide
logic in `plugin/ui/views/nodeview/NodeView.cpp`. The earlier bug class —
values/readouts drifting when a resync walked raw `paramsFor()` order
without the strip's re-seat — was fixed by making every consumer read the
same spec instead of re-deriving it.

## Discrete cycle params: the supply-rail example

A multi-stop cycle param (a `CycleToggle` strip) is wired like any other
param, with three extras. Timotheos `supply` (0..2 = 9V/12V/18V) is the
reference: `ChainBlock.h` carries a `timotheosSupply` slot plus a
`timotheosParams()` funnel; `plugin/src/ProcessorChain.cpp` adds the row,
the copy path, the `setProperty` mapping, the whitelist entry, and the
discrete clamp (values snap to 0/1/2); `plugin/src/ProcessorState.cpp`
saves and loads it, and a project saved before the param existed loads the
first stop (9V) because a missing property falls to the default rather than
the dual-key path; `plugin/ui/model/ChainState.{h,cpp}` binds the UI strip.
On the engine side the stop scales the saturation rail window
(`plugin/src/effects/timotheos/Timotheos.cpp`: `rail = railSat * (1 + slope * 3 * supply)`) —
the factor is exactly 1 at the first stop, so a default project renders
bit-identically before and after the param was introduced. New cycle params
follow the same five-point plumbing (slot, row/copy/set/whitelist/clamp,
state save/load with a first-stop default, UI binding, engine scale). The
same plumbing produced Spring Reverb's `springReverbMode` — a four-value
discrete param with a stable 0/1 legacy contract — through slot + funnel in
`plugin/include/ChainBlock.h`, save/load with a tolerant clamp in
`plugin/src/ProcessorState.cpp`, the UI strip binding, and the engine-side
mode semantics.

## Normalized faces

Knob values in the aggregate are normalized 0..1, not physical units. Faces
convert: e.g. Studio Delay's `modRate` knob is 0..1 normalized and the UI
maps it through a log law (`modRateHz()`, 0.05..20 Hz); the depth knobs are
plain fractions. Any new knob follows the same split — physical units live
in the engine's conversion helpers, never in the aggregate.
