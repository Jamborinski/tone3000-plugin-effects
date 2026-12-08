---
type: system
title: Cabinet IR Block (IRCabinet)
description: The dual-IR cabinet effect block — slot state, convolution engine threading law, per-slot band/pan/Phase-Time post-chain, A/B blend, Level persistence, and the idempotent autophase auto-align (realign), plus its known open threading item.
tags: [cabinet, ir, convolution, dsp, autophase, threading, juce]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-08T16:40:32.658Z
sources:
  - id: openwiki-source-1694127fb2225bc2d6c458b9
    resource: repo://plugin/include/effects/cabinet/IRCabinet.h
  - id: openwiki-source-da9f31bb956db4b346ca69c7
    resource: repo://plugin/src/effects/cabinet/IRCabinet.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-20f55f362c8e987c0afa0304
    resource: repo://test/src/cabinet_tests.cpp
generated: { by: "pi", at: "2026-12-08T16:40:32.658Z" }
---

# Cabinet IR Block (IRCabinet)

The `Cabinet` block blends two guitar/bass cabinet IRs (slots A and B, `kNumSlots = 2`)
through convolution, then a per-slot tone post-chain, and sums them with an A/B blend.
Sources: `plugin/include/effects/cabinet/IRCabinet.h` (~430 lines),
`plugin/src/effects/cabinet/IRCabinet.cpp` (~1070 lines),
`test/src/cabinet_tests.cpp`. Parameter wiring lives in
`plugin/src/ProcessorChain.cpp` (`cab*` params) and `plugin/src/ProcessorState.cpp`
(persistence). The shared convolution-engine patterns (head + budget tail, engine
swap laws) are documented on the [IR convolution](ir-convolution.md) page; how the
cabinet tests run is covered by the [DSP test suite](../build-and-ops/dsp-test-suite.md).

## Signal path

Per slot, after the convolver: **Smooth (anti-alias LP) → HP → Low shelf → Mid peak →
High shelf → LP** (six two-pole IIR bands, `bandL[6]`/`bandR[6]` per slot) →
constant-power pan (`cabPanA/B`) → `IrPhaseDelay` ("Phase Time", 0–3 ms, `cabPhaseTimeA/B`)
→ the block output:

```text
out = (1 - blend) · A · gainA + blend · B · gainB
```

with 5 ms `SmoothedValue` ramps on blend and per-slot gain. An optional shared **Punch**
reference convolver (`cabPunchA/B`) blends an extra reference signal per slot.
`cabLevelA/B` sets per-slot Level over a ±24 dB window with 0.5 = 0 dB.

### Quad-downmix on load

`loadBuffer` folds multichannel IRs to stereo once at load time:
L = (c0 + c2)/√2, R = (c1 + c3)/√2 — the same law as the convolution reverb.
The folded stereo data is kept in two forms per slot:

- **pristine copies** (`origL_`/`origR_`) — never trimmed, never flipped;
- **working copies** (`rawL_`/`rawR_`) — what realign() may trim and what the engines
  are built from, with `phaseInverted == baseInverted_ != alignFlip_`.

### Engines

Each slot's convolver engine is an immutable `State` (JUCE `dsp::Convolution` head plus
a `BudgetConvolver` spread-OLA tail for IRs longer than 1 s), built by `makeSlotState`
and swapped as a `shared_ptr<State>` under `stateLock_`. `process()` copies the
pointers once per block under the lock and runs unlocked; an in-flight pass keeps the
old engine alive via its `shared_ptr` copy.

## Threading law for cross-thread state

Every piece of message-thread→audio-thread state follows one of three idioms:

1. **Owned DSP objects** (convolver engines): `shared_ptr<State>` swapped under
   `stateLock_`, snapshotted once per block in `process()`.
2. **Scalar knob positions** (`phaseTimeMs_`, the six band targets
   `smooth01_/hp01_/low01_/mid01_/high01_/lp01_`, and `rate_`): `std::atomic<double>`
   mirrors; `process()` copies them once per block into a `LiveSnap` struct and reads
   only the snapshot. `pan01_`/`punch01_` stay plain because the audio thread reads
   only their `SmoothedValue`s, never the raw mirrors.
3. **Continuous controls** (gain/blend/pan/punch mixes): JUCE `SmoothedValue` targets.

`prepare()` re-seeds the per-slot gain smoothers from the stored `level01_` mirror
(pan does the same from its mirror), so a sample-rate change or preset re-prepare
**preserves the user's per-slot Level** instead of snapping to unity. The preset-load
path additionally pushes the persisted `cabLevelA/B` through `setSlotLevel` *after*
`prepareBlockForChainRate` re-prepares the block.

### Phase Time smoothing

`IrPhaseDelay` ramps its effective delay toward the block target with a 5 ms
`SmoothedValue<float>` (per-sample `getNextValue()`, re-clamped), so dragging the
Phase Time knob morphs the wet signal continuously instead of stepping the read
pointer (which used to click up to ~144 samples at 48 kHz). A settled 0 ms target
keeps a true zero-sample bypass (write-first-then-read at `dInt = 0`).

## Autophase / auto-align (`realign`)

"Autophase" is `IRCabinet::realign()` — a cross-correlation auto-align, not an LFO;
there is no phase accumulator or oscillator in this block. It runs automatically from
`loadBuffer` when both slots hold IRs and `autoAlign_` is on, and re-runs when the
`cabAutoAlign` toggle is switched **on** (the handler in `ProcessorChain.cpp` calls
`realign()` for already-loaded IRs).

Mechanism:

1. **Guards:** both slots non-empty, positive rates, and sample-rate match within
   1 Hz (a rate difference is a resample, not an offset — realign bails).
2. **Coarse pass:** mono mid of the first 100 ms of each IR, mean-subtracted,
   decimated 8× (`ds = 8`), bounded cross-correlation over lags ±3 ms; each lag's
   magnitude is divided by its overlap count so longer overlaps are not favoured.
3. **Fine pass:** the coarse peak is re-correlated at full rate over a ±`ds` window,
   giving **1-sample integer resolution** (the old 8-sample quantisation left up to
   ±4 samples of comb-prone residual misalignment).
4. **Decision:** the peak's magnitude picks the offset and its sign picks the polarity
   flip; the decision is stored per slot as `(alignTrim_, alignFlip_)`.
5. **Apply:** working copies are rebuilt from the **pristine** data plus the decision
   (trim the later slot's head for positive lag, flip polarity when the sign is
   negative, on top of `baseInverted_` — never toggling a stored flag). Engines are
   rebuilt only after the correlation succeeds, and `lastAlignOffset_` commits only
   when every engine rebuild committed (`allCommitted`).

**Idempotence invariant:** because trims/flips are always re-derived from pristine
copies and a stored decision that matches is skipped, reloading the same IRs (or
toggling Align off/on) yields byte-identical slot state — the same preset sounds the
same on every load.

## Commit-after-build law

`loadBuffer` and `realign` both build the candidate `State` **before** committing the
raw/pristine/decision fields. If the engine build fails (≈ OOM only), the previous
engine and fields stay intact and `lastError` is reported, so `kernelPreview()`,
`irSeconds()`, and `exportBlendedIr()` can never describe an IR that is not playing.

## Known limitation / open item

`rebuildFilters` assigns the six IIR bands' `coefficients` handles
(JUCE `ReferenceCountedObjectPtr`, non-atomic) on the **message thread** while
`process()` dereferences them **per sample** on the audio thread. This is a formal
data race and a use-after-free-class hazard: the message-thread assignment can drop
the old `Coefficients` refcount to zero and delete it while the audio thread is mid
`processSample`. It fires on every filter-knob move / automation tick. Audited as
**MAJOR** (fix sketched, not yet implemented): snapshot the coefficient handles in a
per-slot `shared_ptr<const BandCoeffs>` swapped under `stateLock_`, grabbed in the
existing per-block lock section of `process()`, and published onto the
audio-thread-private `Filter` members once per block — closing the UAF while
preserving the no-`reset()` state carry-over that keeps knob changes click-free
(locked in by `IrCabinet.KnobChangeNoTransient`). The scalar-param half of this bug
class was already closed by the atomic mirrors + `LiveSnap` above; the
coefficient-pointer half is the remainder. TSan coverage has not been run.

## Export

`exportBlendedIr()` writes the block's **true effective impulse response**: each slot's
*working* IR data (which already carries the autophase trim and polarity flip, with
`phaseInverted` applied as a sign flip), normalised by the same `0.125/√(max channel
energy)` factor the engine paths apply, resampled to the export rate, and summed with
the **current** blend and Level targets (`(1−b)·A·gA + b·B·gB`). So autophase decisions
**are** baked into exports. The per-slot post-chain (bands, pan, Phase Time) is *not*
part of the export — it is the IR-level blend only. If one slot is empty, that slot
exports alone; if both are loaded at different rates, the export uses the higher rate.

## Tests

The `IrCabinet` gtest fixture in `test/src/cabinet_tests.cpp` (plus the
`CabinetAlignToggle` fixture) pins the laws above: blend/gain/phase-invert/quad-downmix
laws, auto-align coherent blend and polarity, per-slot level/filter/punch attenuation,
knob-change no-transient, filter bypass at defaults, Phase Time wet delay, and the
audit-era regression tests:

- `SlotLevelSurvivesPrepare` — Level survives re-prepare (±24 dB both directions);
- `RealignIdempotent` — reload + explicit re-runs give identical offsets/flags/lengths;
- `PhaseTimeChangeNoStepDiscontinuity` — a continuous sine sliced across blocks shows
  no step when Phase Time changes mid-stream;
- `RealignFindsOffsetNotMultipleOfDownsample` — a 100-sample (non-multiple-of-8) shift
  on a band-limited fixture is found exactly (discriminates the fine pass);
- `RealignMeanSubtractionIgnoresDcOffset` — DC-biased IRs still align (discriminates
  mean-normalised correlation);
- `CabinetAlignToggle.EnableRerunsRealignOnLoadedIrs` — chain-level: toggling Align ON
  re-runs realign on already-loaded IRs and the trim is observable in saved state.

All run inside the `DspTests` target (filter `*Cabinet*`); see the
[DSP test suite](../build-and-ops/dsp-test-suite.md) page for how to build and run them.
