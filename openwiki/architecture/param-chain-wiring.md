---
type: "Reference"
title: "Param & chain wiring"
description: "How a knob's value travels from the UI into an effect engine — positional funnels, mode-int save contracts, face units (normalized vs real), prepare/restore ordering, fully-wet defaults, and single-source clamp windows."
tags: [parameters, chain-wiring, persistence, knobs, effects, restore]
openwiki_generated: true
generated: { by: "pi", at: "2026-12-15T15:22:43.102Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-15T15:22:43.102Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-6f913a0b436598a64ba8b5e5
    resource: repo://plugin/include/effects/amptremolo/AmpTremolo.h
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
  - id: openwiki-source-2cc0983ddb88288e69accf75
    resource: repo://plugin/ui/core/KnobScale.h
  - id: openwiki-source-d806f0d9a2546c7efd4d27ac
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-e98c442748e0eb2d6b06ec02
    resource: repo://plugin/ui/views/nodeview/StudioCompKnobSpecs.h
  - id: openwiki-source-fd75a3058aa51eb11f055ab2
    resource: repo://plugin/ui/views/nodeview/StudioDelayKnobSpecs.h
  - id: openwiki-source-34942db957942a87aa1908e9
    resource: repo://test/src/chain_load_param_restore_tests.cpp
  - id: openwiki-source-34a79a04e9ddbb2ab43b3d18
    resource: repo://test/src/effect_ui_scale_tests.cpp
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

The newest worked example is Amp Tremolo: `ChainBlock::ampTremoloParams()`
(`plugin/include/ChainBlock.h:1674-1678`) carries the explicit ordering
comment `{style, rateHz, depth, outputGainDb}` and matches
`AmpTremolo::Params` (`plugin/include/effects/amptremolo/AmpTremolo.h:159-164`)
field-for-field — note its fields store REAL units (Hz, dB), not normalized
fractions; see "Faces & units" below.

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

Amp Tremolo's `ampTremoloStyle` (0/1/2) joins the contract on day one: the
stored ints keep the historical order, and the 2026-12-15 display rename
Blackface/Tweed/Brownface → Optical/Bias/Harmonic was display-only through
`KnobScale::ampTremoloStyle()` — the single names source feeding both the
node-strip mode line and the mode menu. Restore clamps to `0..kNumStyles-1`
with default 0 (`plugin/src/ProcessorState.cpp:731-732`).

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

## Faces & units: normalized fractions vs real units

Legacy knob values in the aggregate are normalized 0..1 and the face
converts: e.g. Studio Delay's `modRate` knob is 0..1 normalized and the UI
maps it through a log law (`modRateHz()`, 0.05..20 Hz); the depth knobs are
plain fractions. Studio Compressor centralizes the per-mode face-to-unit
conversion in `ScModeRanges.h` (`kScModeRanges[8]`: Percent/Linear/Log/
Detent rows per mode), consumed by BOTH the wrapper `setParams` and the UI
readouts, with an anti-drift test
(`PresetForModeRangesTableMatchesLegacyMappings`) pinning table == legacy
mappings float-exact.

Newer effects deliberately deviate in the sanctioned direction: the
ChainBlock scalars and the funnel store REAL units — `AmpTremolo::Params`
carries `rateHz` (real Hz, 0.5..12) and `outputGainDb` (real dB, ±24) — and
the UI `KnobScale` owns the face↔unit mapping (a log-skewed rate scale; a
signed ±24 dB gain face built on the `chorusTone()` `(n−0.5)·span` pattern,
because every Knob face in this repo is normalized 0..1). The invariant
that survives either choice: the stored aggregate field defines the
persistence unit, and physical-unit conversion lives in exactly ONE layer
(engine helpers or KnobScale) — never duplicated in the face.

A corollary from the 2026-12-15 gain-knob bug: the liveness sweep
(`test/src/all_params_sweep_tests.cpp`) proves a knob MOVES the audio, not
that its RANGE is correct — a squashed-range scale (face math assuming a
bipolar knob that does not exist) passed the sweep because three distinct
wrong gains still render differently. Range-endpoint pins
(`TEST(AmpTremoloGainScale, FullRangeAcrossTheKnobFace)` in
`test/src/effect_ui_scale_tests.cpp`) are the complementary law: every
signed or skewed knob scale gets a pin asserting face 0/0.5/1 → range
min/center/max and `knobToStored` at the face extremes.

## Prepare vs restore: parameter identity survives prepare()

`prepare()` runs around a restore TWICE: the `ProcessorState` restore funnel
pushes engine params (`setParams`) BEFORE `prepareBlockForChainRate`, and
`prepareToPlay` prepares again. So `prepare()` must reset DSP state (LFO
phases, filters, smoothers, crossfade mixers) but must NOT wipe
parameter-identity fields — wiping them boots a restored non-default mode
as the default. `AmpTremolo::prepare` preserves style identity
(`prevStyle_ = style_; styleMix_ = 1.0f`,
`plugin/include/effects/amptremolo/AmpTremolo.h:125-135`) while a fresh
engine still starts at the default via the NSDMI.

The law is enforced empirically: when `prepare()` zeroed `style_`, a saved
Tweed chain booted as Blackface, and
`ChainLoadParamRestoreTest.AmpTremoloStyleRestoresOnBoot`
(`test/src/chain_load_param_restore_tests.cpp:297`) reproduced the bug
(−135.7 dB rendered-vs-expected against a −60 dB threshold) before the fix
and passes after it. The sibling
`AmpTremoloLoadedParamsRestoreOnBoot` (`:196`) pins the full param restore,
including a `gainDb = 12.0` round-trip through
`ChainState::parse(proc.getChainState(-1))` (`:207-232`).

## Fully-wet default mix list

A freshly added EFFECT block's default `mixNormalized` comes from the
fully-wet kind ternary in `addEffectBlock`
(`plugin/src/ProcessorChain.cpp:444-449`): the listed kinds (Compressor,
FetCompressor, Wave, Volume, Cabinet, Overdrive, Imperator, Timotheos,
EchoBoost, RetroReverb, StudioReverb, StudioCompressor, RackReverb,
**AmpTremolo**) get 1.0; everything else gets 0.5. BBD Delay is deliberately
NOT in the list — its user-specified factory Mix is 50% (dry + echo blend).

Because the default is mirrored in the ChainBlock NSDMI, BlockRow defaults,
the ChainState UI mirror, and the ProcessorState fallbacks, an anti-drift
pin — `AuditedDefaultsAgreeAcrossEveryMirror`
(`test/src/chain_load_param_restore_tests.cpp:645`, table `kDefaultPins` at
`:587`, AmpTremolo `mix = 1.0` row at `:627`) — asserts every mirror agrees
for each pinned kind (fresh-insert row, stripped-state reload, params-less
parse fallback). A new fully-wet kind must join BOTH the ternary and the
pin table.

## Single-source clamp windows

Clamp windows exist exactly once, in the engine constants:
`AmpTremolo::kMinGainDb/kMaxGainDb = ∓24.0`
(`plugin/include/effects/amptremolo/AmpTremolo.h:72`) feeds the engine
`setParams` clamp (`:171`), the `setBlockParam` handler
(`plugin/src/ProcessorChain.cpp:4872`), and the `ProcessorState` restore
read (`plugin/src/ProcessorState.cpp:737-738`) — grep-proven: no hardcoded
window literals remain anywhere. Widening the window (±12 → ±24 dB on
2026-12-15, to match the block In/Out knob law `(norm−0.5)·48`) was a
one-constant change; the UI scale's 48.0 span was chosen separately to
match. The same pattern applies to every engine range constant
(`kMinRateHz/kMaxRateHz`, `kNumStyles`, mode counts): handler, restore, and
engine clamps all derive from them.
