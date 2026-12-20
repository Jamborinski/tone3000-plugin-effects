---
type: "Reference"
title: "Spring, Ocean & Retro reverb families"
description: "Load-bearing laws for the SpringReverb, OceanReverb, and RetroReverb families: the XL two-trim level mechanics, and the 2026-12-09 audit-wave rules (island oversampling, saturateWet bound, lazy arming, denormal guard, test contract). OceanReverb now has its own dedicated page; Vintage Spring (AmpSpring), the model-based spring-tank block, is listed as a spring-family member and documented on its own page (vintage-spring.md)."
tags: [reverb, retroreverb, springreverb, oceanreverb, dsp, laws]
openwiki_generated: true
generated: { by: "pi", at: "2026-12-20T17:29:24.114Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-20T17:29:24.114Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-4b17dd880e1822767fea1e5b
    resource: repo://plugin/include/effects/ampspring/AmpSpringRanges.h
  - id: openwiki-source-8888a3cc8005ad18b4b97700
    resource: repo://plugin/include/effects/retroreverb/RetroReverb.h
  - id: openwiki-source-3c5d7b43442b41cf58ee5629
    resource: repo://plugin/include/effects/retroreverb/RRDenormals.hpp
  - id: openwiki-source-d103344a290c9a68e703f253
    resource: repo://plugin/include/effects/retroreverb/xl/alt_voicing.hpp
  - id: openwiki-source-6c23a4b94ae8d6251039f6f5
    resource: repo://plugin/include/effects/retroreverb/xl/concert.hpp
  - id: openwiki-source-e467a1da613bf4f0e1f37915
    resource: repo://plugin/include/effects/retroreverb/xl/concert48.hpp
  - id: openwiki-source-08d05ba1a475b622ca12080a
    resource: repo://plugin/include/effects/retroreverb/xl/xl_engine_set.hpp
  - id: openwiki-source-76bd8c9568ef6b3be61982f1
    resource: repo://plugin/src/effects/ampspring/AmpSpringDSP.cpp
  - id: openwiki-source-0863da961afe27f7704110e8
    resource: repo://plugin/src/effects/oceanreverb/OceanReverb.cpp
  - id: openwiki-source-c450b8608814ecdd909d165d
    resource: repo://plugin/src/effects/retroreverb/RetroReVerb.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-fbe20d668cd183c9fb53adb2
    resource: repo://script/test-dsp.sh
  - id: openwiki-source-94f77ed5ecf463cbdef3a35c
    resource: repo://test/src/ocean_reverb_audible_diff_tests.cpp
  - id: openwiki-source-4cb316e553c5910540cb01e2
    resource: repo://test/src/ocean_reverb_effect_tests.cpp
  - id: openwiki-source-de5d6dd82a16aa2ede0a7519
    resource: repo://test/src/retro_reverb_digest_pin_tests.cpp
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

`RetroReverbTest`: **41/41** (12 tests added by the 2026-12-09 wave; +8 Alt
liveness/click tests by the 2026-12-17 Alt feature; +`AltRichPlateToggleMidTail-
IsRampSmoothed` (m19 rework) +`AltHighDecayDoesNotLimitCycle` (m8
re-curation) in `test/src/retro_reverb_tests.cpp`): bit-identical state round-trip,
corner extremes across all 28 modes, ≥30 s soak, block-size invariance
{32…4096}, sample-rate lifecycle, oversampling island ×2/×4/×8, mix
square-taper law, live-parameter click guard, XL fader liveness for
modes 6–27, and bypass with a live tail. **decay = 0 is the engine's
minimum-decay setting, NOT silence** — corner tests assert the decay
law (arrived → late-window RMS < first-tail-window, else late < 1e-4),
never a silence floor. `ReverbMixParity` needed no threshold shift from
the soft-clip change.

`RetroReverbDigestPin`: **5 TESTs** (`test/src/retro_reverb_digest_pin_tests.cpp`,
CPU-campaign WAVE 1 `00efb308` + Alt feature `e100f7ab`) — the latency tripwire (FNV-1a-64 over the
28-mode `latencySamples()` vector == `0x43899d1d0dde10c3`, identical at
×1/×2/×4/×8 — the constant-0 contract, a tripwire not a discriminator), the
28-mode ×1 render-digest matrix, the island rows (m0×8, m27×2/×4/×8), and a
fresh-instance stability check. Drive protocol: deterministic LCG band noise
(seed `0x1234567 + 0x9E3779B9·ch`, amp 0.1, 2 s window), engine-level
in-place. **Modes 0≡2 render bit-identically** (both run network 0 with
identical predelay minima/spans — a bank-routing fact, recorded as-is per
house law). The 32 off-state rows + the 22 `AltRenderDigests` rows (modes 6–27
Alt-on; v3/v4 re-records: m19 sanctioned default-inversion swap, m8 dead-zone
note) are the standing bit-identity gate for any future RetroReverb engine
change.

### Alt voicing toggle (2026-12-17 — LANDED)

Per-mode curated **alternate-voice toggle** for the XL programs (owner feature;
RetroReverb ONLY). Mechanism: `xl/alt_voicing.hpp` — a 22-row constexpr
`AltVoicing` table of **control-side deltas only** (decay remap `decay_lo/hi`,
diffusion floor, `cap_alt`/`wet_gain_alt` overrides, mod rate×16/step-add/borrow,
post-filter shelf/LPF shifts, dynamics force) + a `dual_state` m19 row with
explicit on-state values; applied via a whole-term `if (p.alt)` branch in
`XLEngineSet::setControlsImpl` — **hard-skip law**: off = pre-Alt code verbatim
for the 21 single-state rows, zero new float ops when off, the WAVE-2
`loop_cap_unit_` identity skip intact. No bank-blob regeneration, no topology
change. Carrier `retroReverbAlt` (0/1 double, lit ≥0.5) across all five surfaces
(ChainBlock NSDMI 0.0 · ProcessorChain BlockRow/sync/serialization/allowlist/
isDiscreteEffect · ChainState · ProcessorState missing-key→0 · NodeView copy);
UI = "Alt" header button on the tapA() slot (RackDelay idiom), **disabled+greyed
on base modes 0–5**, mode-line suffix `"<Mode> · Alt: <word>"` via
`RetroReverb::altName()`; presets: all 10 rows Alt=0.00 + capture/restore
(Default row == fresh insert).

**Owner rulings that fixed values (verbatim):** "dark halls alt oscilates" →
m8 `cap_alt` 0.99 reverted to 0 (bounded ≠ musical — the owner ear outranks the
stability grid); "dark hall still oscillates at high decay levels (about 95% and
higher)" — "for dark halls alt mode only that is" → m8 re-curation; "replace the
current rich plate default with the current lush" + "make an even lusher mode
for its alt Lush mode" (rationale: the lush voicing "sounds more like IRs of the
actual rich plate") → m19 default inversion; "rich hall is good now" → Rich
Plate **APPROVED**.

**Measured values (evidence `~/.pi/agent/campaign-evidence/zz_retroreverb_alt/`):**
m19 default = lush cap **0.93** + remap 127/254 + floor 24 (the classic 0.88
default is **DISCONTINUED** — a sanctioned, owner-ruled state change); m19 Alt =
even-lush cap **0.98** + floor **48** (stability cliff measured at cap 1.02 —
sustained limit cycle; shipped ≥0.04 below the cliff; floor sweep 24–63
stability-identical — the floor rides the feedforward diffusion allpass, not the
loop; Diffuse knob stays live above ~0.76); m8 = remap band **127/225**
(`decay_hi` 254→225 — see the oscillation guard below); m22 fb-cell push **128**
(192 passes-tight = instability onset, 254 violates the decay-0 cap); m21
`wet_gain_alt` **0.35** (+40%, peak law); NO wet re-trims (m19 peak 1.97× the
22-program median, inside the natural spread — two-trim law held).

**bounded ≠ musical, now MEASURED:** the oscillation class the
bounded/finite/soak tests could not hear (m8 Alt's ~500 Hz high-decay limit
cycle passed every stability contract) got a permanent musical guard:
`AltHighDecayDoesNotLimitCycle` — late-tail envelope **plateau** (min active
≥2%-of-peak windowed RMS / peak; clean decay ≈0.02, limit cycle 0.27–0.65) <0.10
at decay 0.90/0.95/1.00; the rejected old-row baselines (0.2722@0.95, 0.6470@1.00)
are recorded in the test comment; non-vacuity proven revert-test-restore. The
fix traced the trigger to the diffusion-floor interaction at raw ≥~230 (bands
capping raw <~230 are clean at both 0.95 and 1.00). The **decay-0.5 digest pin
is BLIND to m8 Alt re-curation** (the raw 176–190 dead zone renders
bit-identically — the v4 pin note records this); the guard is the only high-decay
pin for that row. Pattern: future cap-variant rows adopt the guard.

**Dirt-sweep click-bound amendment:** `kM19DirtSweepClickBound = 6.0`,
mode-19 dirt ONLY (the 3.0× guard was calibrated on the quiet classic; the
owner-ruled louder default measures 4.41× lush / 4.76× even-lush — distributed
growth, not a click: 23 deltas >0.30 across the ramp, max mid-ramp at dirt≈0.44,
not the DAC-bypass branch; the dirt path is byte-unchanged). Owner-audition
flag: revert WITH the voicing if the ear hears a dirt-sweep artifact.

**Pin history:** v1 (`e100f7ab`: 32 off rows + 22 Alt rows) → v3 (`0a52c773`:
m19 sanctioned re-record — off row classic→lush `0x2f80fa8ea5a20e77`, empirically
== the old lush Alt row; alt row → even-lush `0x2c94eb837f14d1e9`) → v4
(`5be07eac`: m8 Alt hash UNCHANGED `0x6af3d0d5a3ac7ee2` — dead-zone note). The
53 frozen rows + islands + latency tripwire verified unmoved at every re-record.

**Follow-up finding:** **m15 (Inverse Room) OFF-state soak instability
(pre-existing)** — a value-no-op Alt config (floor→0, step→0) fails LongSoak at
the heaviest corner (win1 1.61× running max, 0.26..0.72 beating 30 s) while the
shipped m15 Alt row (E3 floor-only) passes; the off-state soak coverage
{0,6,13,19,27} missed it — the Alt-dimension extension surfaced it. Backlog
task #1; any off-state fix touches the frozen render law + pins → own pin
protocol required. The approved m15 row (remap + step+4) measured UNSTABLE →
E3 fallback per the never-ship-unstable law.

**OPEN items (owner pending):** (1) motion-family curation verdict — modes
17/18/20/26: the brief's "variance rises" claim is MEASURED-FALSE (8 metric
variants; Alt smooths the envelope); rows pinned as liveness-shape + measured
direction, table-only amendable. (2) Base-6 Alt wave — design complete
(Controls-overlay on the base engine path, zero engine changes, reuses the XL
carriers/UI; 6-row first pass proposed; step transients accepted as default —
the base path has NO smoothing; mode-0≡2 digest-distinctness is the critical
pin; `decay_optimization=false` excluded pending measurement).

Commits: `e100f7ab` (stage-1 engine) + `523bcd86` (stage-2 carriers/UI/tests)
+ `f261c4b9` (m8 cap revert) + `0a52c773` (m19 rework) + `5be07eac` (m8
re-curation + guard). Audits: stages 1–2 PASS no amends
(`audit_stages1-2.md`); fix-commits audit per closeout.

## SpringReverb (2026-12-17 — CLOSED)

Fourth in the RackReverb → Conv-Reverb → StudioReverb → StudioCompressor
series. Baseline `60861df3` → `54756ceb`: **2 commits** (pin wave +
one engine landing), both audited commit-scoped. Conditional gate —
campaign proceeds ONLY if a measured configuration exceeds ~60 µs/blk:
**PROCEED**. All 22 XL programs (modes 6–27) measured at **86.6–106.0
µs/blk** at ×1/default knobs (blk128@48k stereo, engine-level, median of
3 fresh-engine reps, spread ≤0.46); base modes 0–5 at 29.2–30.0 (corroborates
the 2026-12-16 fleet sweep's 30.7 default-state figure). Worst
island-inclusive config: mode 27 (Rich Split) ×8 = 121.2 µs. The
ChainOversampler island is **not** the cost: 2.0/6.0/13% share at
×2/×4/×8 (island wrap lives inside `RetroReverb::process`,
RetroReVerb.cpp:335-352). Knob extremes: only `dirt=1` adds ≥2 µs
(+2.2…+4.8, non-default state).

**Decomposition (mode 27, 105.2 µs same-session wrapper total):** core graph
**69.5%** (`xl/concert.hpp:150-283` + `graph_list.inc` rows — intrinsic-dominant:
one shared-state serial machine; L enters at row 0, R mid-graph, so 2-wide
channel lane-packing is impossible); DAC **12%** (`xl/dac_xl48.hpp` —
structural event dispatch, NOT redundant instructions); native glue 7%;
wrapper side 5%; ADC ~1% (already GCC-auto-vectorized). Classification:
**throughput-leaning** (IPC ≈ 3–5, 31–46 cycles/row — latency largely hidden
by MLP). The 56 MB EventAdc/EventDac kernel tables are a prepare-time RAM
cost only — hot footprint ≈0.5–0.7 MB, L2-resident; memory-layout levers
have a ceiling of ~0. Hot path is transcendental-clean (soft_clip deg-4
inlined; `saturateWet`'s tanh executes zero times on house drive).

**Landings:**

- `00efb308` (WAVE 1, test-only): pin-first `RetroReverbDigestPin` coverage —
  32 audio rows + latency tripwire, recorded on the baseline engine.
- `54756ceb` (WAVE 2): **loop-cap identity skip** — `set_loop_cap`
  (concert.hpp:135-144) sets a runtime `loop_cap_unit_` flag (bitwise
  `cap==1.0f`); node()'s per-row `int32→float→int32` trim round-trip is
  skipped for the 20/22 graphs whose constexpr cap is 1.0f (concert48.hpp:77-80;
  operand = `int16×8` ≤ 2¹⁸ < 2²⁴ → exact value identity, integer type so no
  NaN path exists at the skip point). rich_plate 0.88 / dark_hall 0.98 run
  the byte-identical old expression. Interleaved A/B (zero distribution
  overlap): m27 −8.82, m11 −8.96, m13 −7.53, m20 −11.23, m16 −9.45, m27×8
  −8.59 µs; base control flat. **Heavy set 98–106 → 89–94 µs/blk.**

**Dead ends / nulls (measured — do not retry):** settled-coefficient
block-rate hoist (premises held in code, gates green, but OoO already hides
the instruction share — medians inside noise; a stable m11 +7.2 was
layout-confounded via a +163 KB .text page shift); DAC interval-memo +
weight-hoist (heavy median −0.74, inside the 1.477 µs null floor; the
idle-channel evolve-cut premise was FALSIFIED — fires 0.000/frame and is
unsound in principle); DAC SSE2 7-mode lane-pack (textbook-clean — zero
FMA/AVX objdump, verbatim scalar fallback — heavy median −0.42: the scalar
scheduler already extracts the fold's ILP); **delay-line software prefetch
= active regression +1.7…+4.4 µs on every XL config** (MLP hides the
latency; prefetcht0 cost dominated — prefetch class CLOSED for RetroReverb
XL); wrapper wetSample fusion (inlining-trap clone guard PASSED — net
−211 B, no spills — but heavy median +0.157 inside the 1.293 floor; GCC 15.3
already hoists the loop-invariant tests to codegen identity; the apparent
m13 −3.47 was an uncorroborated single-config layout outlier). Series
carry-overs hold: fast-sin, short-chain interleaving, convolveAccumulate
fusion, feeder pre-sizing, FMA-via-target-attrs, blind force-inline.

**Measurement-protocol addition (box-specific):** the dev box's per-file
page-cache backing is a layout lottery — byte-identical binaries measured
±3.6 µs apart on the same config. Sound A/B = one engine per binary +
fresh-copy re-roll per run + counterbalanced interleaved rounds +
null-validated floor (old-vs-old pair, ≤~1.5 µs) before any decision.

**Close-out state:** no RetroReverb CPU cap exists today (`kReverbCeilingUs
= 90.0` is ConvolutionReverb-scoped; a RetroReverb-scoped guard would need
an owner ruling — all 22 XL modes exceed 90 numerically). 3×-worst cap
computation: 3 × 106.02 = 318 µs (364 island-inclusive). Latency law held
throughout (tripwire green at every wave; `latencySamples()` returns 0 —
island is minimum-phase). Parity close: the HEAD pin suite renders
**BYTE-IDENTICAL on the 60861df3 baseline engine** (throwaway-worktree
cumulative-equality check: DigestPin 4/4 + RetroReverbTest 31/31). Evidence:
`~/.pi/agent/campaign-evidence/zz_retroreverb_wave0|scout|wave1..4|closeout/`.

**Standing gates for future RetroReverb CPU work:** the 32-row pin suite is
the bit-identity gate for any engine change; no compiler-flag changes on
retroreverb TUs; objdump zero-FMA verification on any new kernel (MinGW
zero-FMA gate via standalone compile of dependent TUs at Windows release
flags minus -flto); NaN/clamp/runaway semantics frozen (saturateWet knee,
loop caps, ±262 144 accumulator clamp). The heavy-set plateau ≈89–94 µs/blk
is STRUCTURAL (core graph 69.5%, intrinsic in the bit-identical class) —
sub-60 µs would require an algorithmic-class change outside the
optimization contract (owner decision, not a wave task).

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

## Vintage Spring (AmpSpring)

**Vintage Spring** (kind `AmpSpring`, display name "Vintage Spring", added
2026-12-20) is the second spring reverb block in the family — a
**model-based stereo spring-tank DSP**, separate from the four-mode
`SpringReverb` system above. Where SpringReverb selects one of four engine
laws (Standard / Tape / Classic / Lush) via `springReverbMode`, Vintage
Spring exposes **three selector axes**: **8 tank characters**
(Zing / Drone / Clank / Bark / Glint / Tick / Tink / Surf — Surf is the
factory default), **5 preamp voices** (Clean / Tube / FET / Germ / HiFi —
Clean is the default), and **3 mix modes** (Pre = preamp distortion only,
Verb = spring-tank reverb, Duck = the tank ducked by the dry signal). Its
chain is a bipolar **Dwell** input gain (−24..+24 dB, 0 dB at centre) → a
five-voice preamp stack → an excitation strike law → recirculating
spring-tank lines (per-model damping + low-frequency structure) → a wash
bed → inter-channel spill → M/S width → optional ducking → an
HPF/LPF/Mid/Presence/Volume post section, with a user-controllable **Mod
Rate / Depth** drift LFO (off at the factory) and K-weighted (BS.1770)
loudness matching across all eight models. The full engine law, the
 tank / preamp / mix save contracts, the stability + loudness invariants,
and the 38-test behavioural contract live on the dedicated
[vintage-spring](vintage-spring.md) page.
