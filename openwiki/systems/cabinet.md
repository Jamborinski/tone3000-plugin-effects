---
type: system
title: Cabinet IR Block (IRCabinet)
description: The dual-IR cabinet effect block — slot state, convolution engine threading law, per-slot band/pan/Phase-Time post-chain, A/B blend, Level persistence, and the idempotent autophase auto-align (realign), plus its known open threading item.
tags: [cabinet, ir, convolution, dsp, autophase, threading, juce]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-08T17:58:47.920Z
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
generated: { by: "pi", at: "2026-12-08T17:58:47.920Z" }
---

# Cabinet IR Block (IRCabinet)

The `Cabinet` block blends two guitar/bass cabinet IRs (slots A and B, `kNumSlots = 2`)
through convolution, then a per-slot tone post-chain, and sums them with an A/B blend.
Sources: `plugin/include/effects/cabinet/IRCabinet.h` (~500 lines),
`plugin/src/effects/cabinet/IRCabinet.cpp` (~1200 lines),
`test/src/cabinet_tests.cpp`. Parameter wiring lives in
`plugin/src/ProcessorChain.cpp` (`cab*` params) and `plugin/src/ProcessorState.cpp`
(persistence). The shared convolution-engine patterns (head + budget tail, engine
swap laws) are documented on the [IR convolution](ir-convolution.md) page; how the
cabinet tests run is covered by the [DSP test suite](../build-and-ops/dsp-test-suite.md).

## Signal path

Per slot, after the convolver: **Smooth (anti-alias LP) → HP → Low shelf → Mid peak →
High shelf → LP** (six two-pole IIR bands, `bandL[6]`/`bandR[6]` per slot) →
**linear** pan (`cabPanA/B`: unity at centre, far side fades linearly to zero at the
hard edge — `gL = pan<=0.5 ? 1 : 2(1−pan)`, `gR = pan>=0.5 ? 1 : 2·pan`) →
`IrPhaseDelay` ("Phase Time", 0–3 ms, `cabPhaseTimeA/B`)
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
Each slot then stores **pristine data only** (`origL_`/`origR_`, never trimmed,
never flipped) plus the alignment decision (`alignTrim_`, `alignFlip_`,
`baseInverted_`); the effective polarity is derived as
`baseInverted_ != alignFlip_`. `deriveWorkingIr()` is the single derivation point —
drops the leading trim (clamped so ≥1 sample remains) and applies the sign once —
used by `makeSlotState`, `kernelPreview()`, `irSeconds()`, `exportBlendedIr()`, and
the realign rebuilds, so no working copy is ever stored (commit `79f70716` halved
per-slot IR memory: ~11.5 MB worst case at the 30 s cap → ~5.7 MB, ~95 KB for a
typical 500 ms cab IR).

### Engines

Each slot's convolver engine is an immutable `State` (JUCE `dsp::Convolution` head plus
a `BudgetConvolver` spread-OLA tail for IRs longer than 1 s), built by `makeSlotState`
and swapped as a `shared_ptr<State>` under `stateLock_`. `process()` copies the
pointers once per block under the lock and runs unlocked; an in-flight pass keeps the
old engine alive via its `shared_ptr` copy.

## Threading law for cross-thread state

Every piece of message-thread→audio-thread state follows one of the idioms below:

1. **Owned DSP objects** (convolver engines): `shared_ptr<State>` swapped under
   `stateLock_`, snapshotted once per block in `process()`.
2. **Scalar knob positions** (`phaseTimeMs_`, the six band targets
   `smooth01_/hp01_/low01_/mid01_/high01_/lp01_`, and `rate_`): `std::atomic<double>`
   mirrors; `process()` copies them once per block into a `LiveSnap` struct and reads
   only the snapshot. `pan01_`/`punch01_` stay plain because the audio thread reads
   only their `SmoothedValue`s, never the raw mirrors.
3. **Continuous controls** (gain/blend/pan/punch mixes): JUCE `SmoothedValue` targets.
4. **Filter coefficient handles** (`IIR::Coefficients<float>::Ptr`, JUCE's non-atomic
   ref-counted pointer): never written onto the `Filter` members from the message
   thread. `rebuildFilters` builds an immutable `BandCoeffs` snapshot and swaps it in
   as `shared_ptr<const BandCoeffs>` under `stateLock_`; `process()` grabs it in the
   same per-block lock section and publishes it onto the audio-thread-private
   `bandL`/`bandR` members once per block before the sample loop. A null snapshot
   bypasses the bands (defensive; `prepare()` always builds one). This closed the
   former data-race/use-after-free hazard on coefficient swaps (see below).
5. **Chunked-convolver feed scratch** (`chunkFeed_`/`chunkHead_`/`chunkTail_`, sized
   2 × `kIrConvolverMaxBlockSize` once in `prepare()`): audio-thread-exclusive,
   reached through non-owning `AudioBuffer` views — the RT chunk loop does no
   per-chunk heap allocation (commit `db231853`; the ConvolutionReverb sibling
   still allocates per chunk, noted as a known pattern difference).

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
2. **Coarse pass:** mono mid of the first 100 ms of each IR, anti-aliased with an
   8-tap boxcar (`boxcarLowpass`, length `ds`) before the 8× stride decimation —
   without it, aliasing can shift the coarse peak beyond the ±`ds` fine window's
   recovery — then mean-subtracted and bounded cross-correlated over lags ±3 ms;
   each lag's magnitude is divided by its overlap count so longer overlaps are not
   favoured.
3. **Fine pass:** the coarse peak is re-correlated at full rate over a ±`ds` window,
   giving **1-sample integer resolution** (the old 8-sample quantisation left up to
   ±4 samples of comb-prone residual misalignment).
4. **Decision:** the peak's magnitude picks the offset and its sign picks the polarity
   flip; the decision is stored per slot as `(alignTrim_, alignFlip_)`.
5. **Apply:** the decision is stored and the engines are rebuilt from the **pristine**
   data via `deriveWorkingIr` (trim the later slot's head for positive lag, flip
   polarity when the sign is negative, on top of `baseInverted_` — never toggling a
   stored flag). Engines are rebuilt only after the correlation succeeds, and
   `lastAlignOffset_` commits only when every engine rebuild committed
   (`allCommitted`).

**Idempotence invariant:** because trims/flips are always re-derived from pristine
copies and a stored decision that matches is skipped, reloading the same IRs (or
toggling Align off/on) yields byte-identical slot state — the same preset sounds the
same on every load.

## Commit-after-build law

`loadBuffer` and `realign` both build the candidate `State`
**before** committing the pristine/decision fields. If the engine build fails (≈ OOM only), the previous
engine and fields stay intact and `lastError` is reported, so `kernelPreview()`,
`irSeconds()`, and `exportBlendedIr()` can never describe an IR that is not playing.

## Coefficient race — closed (residuals noted)

The former MAJOR open item — `rebuildFilters` assigning the six IIR bands'
coefficients handles (JUCE non-atomic `ReferenceCountedObjectPtr`) on the message
thread while `process()` dereferenced them per sample on the audio thread, a data
race and use-after-free-class hazard that fired on every filter-knob move — is
closed (commit `767f867a`) by the per-block `BandCoeffs` snapshot idiom described
in the threading law: the message thread never touches `Filter::coefficients`
again, the old `Coefficients` stays alive as long as any block snapshot holds it,
and the no-`reset()` carry-over that keeps knob changes click-free is preserved
(pinned by `IrCabinet.KnobChangeNoTransient`). Residuals: TSan coverage has not
been run (the new `IrCabinet.FilterParamHammerNoCrash` smoke test is
single-threaded: 200 iterations interleaving all seven per-IR message-thread
setters with `process()` blocks, asserting finite output and live wet), and the
null-snapshot bypass path is defensive-only, unexercised by tests.

## Export

`exportBlendedIr()` writes the block's **true effective impulse response**: each slot's
IR derived from pristine data through the same `deriveWorkingIr` path the engines use
(so the autophase trim and polarity flip are already carried), normalised by the same
`0.125/√(max channel energy)` factor the engine paths apply, resampled to the export
rate via `dsp::LanczosResampler<float, 2, 12>` — the same A=12 instantiation as the
chain boundary resampler — for mixed-rate pairs (the RT path is untouched; commit
`3685ef51` replaced a linear interpolator that imaged above the old Nyquist and
drooped ~3.5 dB at band top), and summed with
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
- `FilterParamHammerNoCrash` — race smoke: all seven per-IR setters interleaved with
  `process()` blocks, 200 iterations, finite output throughout;
- `ExportBlendedIrMixedRateResamples` — a 44.1 kHz slot exported at 48 kHz pins the
  exact resampled length (`lround(1000·48000/44100)`), finite samples, positive peak
  (exercises the Lanczos mixed-rate path);
- `CabinetAlignToggle.EnableRerunsRealignOnLoadedIrs` — chain-level: toggling Align ON
  re-runs realign on already-loaded IRs and the trim is observable in saved state.

All run inside the `DspTests` target (filter `*Cabinet*`); see the
[DSP test suite](../build-and-ops/dsp-test-suite.md) page for how to build and run them.
