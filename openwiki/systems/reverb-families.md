---
type: "Reference"
title: "Spring, Ocean & Retro reverb families"
description: "Load-bearing laws for the SpringReverb, OceanReverb, and RetroReverb families: the XL two-trim level mechanics, and the 2026-12-09 audit-wave rules (island oversampling, saturateWet bound, lazy arming, denormal guard, test contract). OceanReverb now has its own dedicated page."
tags: [reverb, retroreverb, springreverb, oceanreverb, dsp, laws]
openwiki_generated: true
generated: { by: "pi", at: "2026-12-13T18:43:16.058Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-13T18:43:16.058Z
sources:
  - id: openwiki-source-3c5d7b43442b41cf58ee5629
    resource: repo://plugin/include/effects/retroreverb/RRDenormals.hpp
  - id: openwiki-source-6c23a4b94ae8d6251039f6f5
    resource: repo://plugin/include/effects/retroreverb/xl/concert.hpp
  - id: openwiki-source-e467a1da613bf4f0e1f37915
    resource: repo://plugin/include/effects/retroreverb/xl/concert48.hpp
  - id: openwiki-source-08d05ba1a475b622ca12080a
    resource: repo://plugin/include/effects/retroreverb/xl/xl_engine_set.hpp
  - id: openwiki-source-0863da961afe27f7704110e8
    resource: repo://plugin/src/effects/oceanreverb/OceanReverb.cpp
  - id: openwiki-source-c450b8608814ecdd909d165d
    resource: repo://plugin/src/effects/retroreverb/RetroReVerb.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-fbe20d668cd183c9fb53adb2
    resource: repo://script/test-dsp.sh
  - id: openwiki-source-94f77ed5ecf463cbdef3a35c
    resource: repo://test/src/ocean_reverb_audible_diff_tests.cpp
  - id: openwiki-source-4cb316e553c5910540cb01e2
    resource: repo://test/src/ocean_reverb_effect_tests.cpp
  - id: openwiki-source-8d04ab42b784a78ade49a34b
    resource: repo://test/src/retro_reverb_tests.cpp
  - id: openwiki-source-eb6e55b68712208f16dad484
    resource: repo://test/src/reverb_ceiling_p0_tests.cpp
---

# Spring, Ocean & Retro reverb families

The remaining reverb kinds beyond the Rack ReVerb's 21 modes:
**SpringReverb**, **OceanReverb**, and **RetroReverb** (6 base + 22 XL
programs) — each with its own load-bearing law.

## OceanReverb

OceanReverb is now a **six-mode system** on a 16-line orthonormal
Sylvester-Hadamard FDN wash: **Hall / Tape / Gated / Shimmer / Surf /
Swell** (`oceanReverbMode` 0..5, frozen never-renumbered contract; the
audit that once declined a mode axis was superseded by the user-
commissioned six-mode wave, 2026-12-12; as of the 2026-12-13 character
wave modes 4/5 display as **Surf/Swell** — a display-only rename via
`OceanReverb::modeName()`, enum `kSpringBed`/`kTankBed` and indices 4/5
unchanged). The character wave gave every mode an audible identity law —
tape echo saturation + wow/flutter, the audible −30.5 dBFS/0.25 s Gated
cut, lush detuned-octave Shimmer voices, the dense rippling Surf bed, the
deep diffuse Swell bed — and every mode pair is now gated
audibly-different (`PairwiseFloorMatrix`). The per-mode laws, the
digest-isolation discipline, the wrapper-side trim table, the six factory
presets, and the audit-wave house laws all live on the dedicated
[ocean-reverb](ocean-reverb.md) page.

Budget note (updated): the Ocean CPU caps are `kOceanReverbCeilingUs = 250`
avg / `kOceanReverbSpikeUs = 1100` max per block (worst mode **Surf
(kSpringBed) 92.2 µs warm avg** — 2.7× headroom under the absolute 250
µs cap; the 83 µs keep-threshold is a derivation of the original 61 µs-
era baseline and Surf exceeds it, so the absolute cap is the governing
guard), enforced at BENCHMARK tier (`script/test-dsp.sh`). Test contract:
**70 `OceanReverbTest` TESTs + 3 `OceanAudibleDiffTest` TESTs** + the
default-tier character probe.

## Program names: internal OK, vendor not

Program names are **internal designations** (`dark_hall`, `rich_plate`,
…) — fine to keep. **Vendor references are not** (de-branding law): the
140-plate pass and its predecessors dropped vendor names from comments
and UI strings while keeping measurement provenance.

## RetroReverb XL

**22 XL programs** (plus 6 base programs, 28 total — `kNumModes` is
`static_assert`-ed against `6 + xl::graphs.size()`)
(`XL::Programs` + `set_native_controls` in
`plugin/include/effects/retroreverb/xl/concert48.hpp`). The level
mechanics are two distinct trims:

1. **`levelFol` loop-stability trim INSIDE the loop** — caps like
   dark_hall 0.98, rich_plate 0.88 keep the feedback network stable.
2. **post-engine `wet_gain` output trim** — rich_plate 2.0,
   resonant_chords 0.25, multiband_delay 1.37, chamber 1.29, small_room
   1.18.

**The wet gain never touches loop gain** — the two trims must stay
separate (re-verified intact by the 2026-12-09 audit wave).
**Retune rule:** any program retune must re-verify the chain
peak ceiling + the budget pins.

### Rate law & chain oversampling island (2026-12-09 wave)

The engines are native **48 kHz** integer machines (base: 20 480 Hz
native rows; XL: ~32.5 kHz native). `prepare(double sampleRate,
int maxBlockFrames = 4096)` (RetroReVerb.cpp) accepts **48 kHz ×
{1, 2, 4, 8}**: at ×2/×4/×8 each buffer round-trips through the house
`ChainOversampler` **base-rate island** (`processBaseRateIsland`:
decimate → native engine → interpolate, minimum-phase, >90 dB
stopband), with `Processor.cpp` passing `chainBaseBlockSize()` so the
island capacity equals base × factor = chain-domain block. Chain rates
**outside** that set (44.1k-style) stay dry passthrough **with a DBG
log** — the old silent disable was bug B1. Host sample rate never
reaches the block: the chain's Lanczos boundary resamples to the 48 kHz
chain domain first. Pinned by `OversamplingIslandWetTail` (×2/×4/×8,
energy ratios 0.97–1.03) and `OversamplingChainMatchesBaseRate`
(0.98–1.02) in `test/src/retro_reverb_tests.cpp`.

### Output bound — saturateWet

The old hard `std::clamp(±1.0)` was replaced by `saturateWet()`
(RetroReVerb.cpp): **identity within ±1.0, C¹ tanh knee to a ±1.5
bound**, applied post-engine only. The audit's feared collision with the
wet_gain boosts proved unreachable in measured stimulus space (max raw
wet 0.834; the ADC model hard-limits at full scale) — the stage remains
as a bounded runaway net. Normal-path output is bit-identical to the old
clamp (which was identity below 1.0).

### XL lifecycle & CPU laws

- **Dirty-check:** `XLEngineSet::setControls` runs a `sameParams()`
  compare over all 9 engine-driving fields; unchanged knob events skip
  the full recompile (it executes under `chainMutex` with a blocking
  audio-thread fallback, so stalls are user-visible).
- **Lazy arming:** engines arm per program on first use
  (`armOne` = `prepare()` **then** `activate()` — the order is
  load-bearing; `activate()` alone leaves `CircuitControl::table_`
  null). `prepareAll` stays validation-only.
- **Kernel-table prewarm:** the one-time static dirt/clock kernel tables
  (~385 ms, 56.13 MB total: EventAdc48 29.65 MB + EventDac48 26.48 MB)
  are built in `prepareAll`, keeping the cost on the prepareToPlay
  thread — measured first-XL-arm stall 382.2 ms → 0.0 ms.
- **Soft clip:** the per-row feedback operand clip is a deg-4 odd
  polynomial (`soft_clip_tanh`, xl/concert.hpp) replacing `std::tanh` —
  max deviation 1.94e-4 vs `tanhf`, 3.9–6.4× faster. Loop caps and the
  ±262 144 accumulator clamp are untouched.
- **Queue observability:** converter event-queue overflow uses
  saturating counters + one-time DBG (engine/dac.hpp, xl/dac_xl48.hpp) —
  release builds no longer fail silently.
- **Smoothing:** the per-sample coefficient sweep skips idle graphs
  (settled flag) and snaps at |gap| < 1e-6 — bit-identical renders.

### Numeric safety

`RetroReverb::process` opens with `ScopedFlushDenormals`
(`plugin/include/effects/retroreverb/RRDenormals.hpp` — the third copy
of the house tape-echo-origin FTZ|DAZ guard; **effects never
cross-include each other's headers**, so each carries its own copy).
The host path already wrapped callbacks in `juce::ScopedNoDenormals`
(Processor.cpp), so the per-effect guard protects the **direct engine
consumers** (DspTests, UI testbed) where long slow-pole tails otherwise
spend most samples in denormal range. Both integer cores sanitize
non-finite inputs at the engine boundary and clamp accumulators every
edge.

### Parameter smoothing & persistence

- `retroReverbWidth` is persisted in `ProcessorState` save/restore
  (backward-compatible: missing key → 0.5).
- `setParams` **dirty-checks** the filter-coefficient inputs
  {mode, treble, crossover, bass} before zeroing XL post-filter states
  (unconditional zeroing caused per-move ticks mid-tail).
- Coefficient smoothing is **time-constant** (`k = 1 − exp(−n/(sr·0.15s))`),
  not per-block — fader ramp speed is block-size invariant.

### Known pre-existing behaviors (adjudicated 2026-12-09, not regressions)

- **XL setParams order-dependence:** incremental application (per-knob
  `setBlockParam`) vs bulk application (single `setParams`) yields
  different XL compiled-dynamics state (`set_native_controls`
  `update_decay` history dependence). Present identically at the
  pre-wave HEAD; the state round-trip test applies params **mode last**
  for a bit-identical render. Engine fix (deterministic re-seed when no
  samples processed since arm) is an open follow-up.
- **Modes 26/27** ("Plate / Plate", "Plate / Hall") wire **no
  modulator** in the bank — `modDepth` is inert there by design
  (`setControlsImpl` skips `set_modulation` when count = 0); pinned as
  disconnected in the liveness test.
- **Mode-recall asymmetry:** base→base switches cut delay lines
  (firmware-faithful); XL→XL switches preserve each engine's frozen
  tail and resume it on return. Documented firmware mimicry, not a bug.
- **Treble is a cut control** with a designed step at 0.5 (≥ 0.5 →
  20 kHz, no filtering); liveness probes must straddle 0.0 vs 1.0.

### Test contract

`RetroReverbTest`: **31/31** (12 tests added by the 2026-12-09 wave in
`test/src/retro_reverb_tests.cpp`): bit-identical state round-trip,
corner extremes across all 28 modes, ≥30 s soak, block-size invariance
{32…4096}, sample-rate lifecycle, oversampling island ×2/×4/×8, mix
square-taper law, live-parameter click guard, XL fader liveness for
modes 6–27, and bypass with a live tail. **decay = 0 is the engine's
minimum-decay setting, NOT silence** — corner tests assert the decay
law (arrived → late-window RMS < first-tail-window, else late < 1e-4),
never a silence floor. `ReverbMixParity` needed no threshold shift from
the soft-clip change.

## SpringReverb

SpringReverb is now a **standalone four-mode spring system** — the mode
axis `springReverbMode` selects one of four engine laws
(SpringReverb.h:62-65): **Standard** (the modern character pass:
boom/splash/envelope), **Tape** (the tape derived-constant reshape on the
modern law), **Classic** (the pre-character-pass law of 964db018 — fixed
density), and **Lush** (modern law + a compact stereo tank). Modes 0/1
are the stable save contract; load clamps to 0..3 (default 0). The full
engine law, per-mode detail, the tape-clamp / tank-window fields of
`springReverbParams()`, and the guard inventory live on the dedicated
[spring-reverb](spring-reverb.md) page.

Budget note (kept): the spring ceiling is **2× the reverb ceiling**
budget (D2 law), registered as
`kSpringCeilingUs = kReverbCeilingUs * 2.0` (`kReverbCeilingUs = 90.0`,
reverb_ceiling_p0_tests.cpp:251-252) and enforced at BENCHMARK tier
(`script/test-dsp.sh`; ~90 µs reverb / ~180 µs spring per-block caps).
Per-mode CPU guards: `SpringReverbModeCpuBaseline` /
`SpringReverbModeCpuGuard` (reverb_ceiling_p0_tests.cpp:455/:491).
