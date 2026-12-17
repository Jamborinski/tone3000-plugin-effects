---
type: "Reference"
title: "Studio ReVerb"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-10T01:45:34.997Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-10T01:45:34.997Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-5fba7bd6fbd3028bb9aa2a86
    resource: repo://plugin/include/effects/reverb/plate/plate_engine.h
  - id: openwiki-source-a39b5bf3f0c2579fe0c85ecb
    resource: repo://plugin/include/effects/studioreverb/StudioReverb.h
  - id: openwiki-source-2e9c3b61befbb3c97dbac048
    resource: repo://plugin/src/effects/studioreverb/engine/legacy/DattorroTank.cpp
  - id: openwiki-source-299ef9f6a154a9b8a1094a9b
    resource: repo://plugin/src/effects/studioreverb/engine/legacy/FDNReverb.cpp
  - id: openwiki-source-2e1b01586cf6b8fb5d682c8f
    resource: repo://plugin/src/effects/studioreverb/engine/legacy/ReverseRoomEngine.h
  - id: openwiki-source-3ff9c70f86bc8d0f4d1d0abf
    resource: repo://plugin/src/effects/studioreverb/engine/legacy/SharedReverbEngine.cpp
  - id: openwiki-source-ca65b8deb2dce5dddc6cd21e
    resource: repo://plugin/src/effects/studioreverb/engine/legacy/VelvetTail.h
  - id: openwiki-source-e2ed0a8913d4ef23ef8e1228
    resource: repo://plugin/src/effects/studioreverb/engine/PresetCalibration.hpp
  - id: openwiki-source-4bdd17c8c0e7320fcd0d1bbc
    resource: repo://plugin/src/effects/studioreverb/engine/SREngineCore.cpp
  - id: openwiki-source-4e2b9f1767fd26ee6dd8241a
    resource: repo://plugin/src/effects/studioreverb/engine/VoicingTables.hpp
  - id: openwiki-source-6922f44ba66fcb22426ea8b8
    resource: repo://plugin/src/effects/studioreverb/StudioReVerb.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-20c83d572d97ba03f654862b
    resource: repo://plugin/ui/model/ChainState.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-22db8812ec3771683e6a7ddc
    resource: repo://test/src/dat_probe_tests.cpp
  - id: openwiki-source-d0059d39e9eb21c3b48e23df
    resource: repo://test/src/studio_reverb_tests.cpp
---

# Studio ReVerb

`EffectKind::StudioReverb` — the 25-voice modelled reverb host. Host:
`plugin/include/effects/studioreverb/StudioReverb.h` (wrapper) +
`plugin/src/effects/studioreverb/StudioReVerb.cpp`; engine:
`plugin/src/effects/studioreverb/engine/` — **SREngineCore** over the
`legacy/` shared multiband engine tree and the `dsp/` own engines.

> **Attribution note (corrected 2026-12-09):** this page previously
> misattributed the Plate/DAT engines (`processDat`/`datApf` in
> `plugin/include/effects/reverb/plate/plate_engine.h`, the fix-wave
> legacy-law tests `PlateComb`/`SpringCompare`, `DatGuards` in
> `test/src/dat_probe_tests.cpp`) to Studio ReVerb. Those belong to the
> **separate 6-mode `EffectKind::Reverb`** (`plugin/include/effects/reverb/Reverb.h`,
> modes Plate/Spring/Room/Chamber/Hall/Digital, documented in
> `plugin/docs/reverb-modes.md`). Grep-verified: the studioreverb tree
> includes nothing from `effects/reverb/`. The plate/DAT content now lives
> with that effect's documentation, not here.

## Host + engine split

The host is split from the engine: **SREngineCore / EngineConfigTables /
ParamTables** plus `dsp/` and `legacy/` subtrees. **`Params` is a
13-parameter positional aggregate** (`mode, decay, pre, size, diffusion,
loCut, hiCut, tone, width, modRate, modDepth, duck, space`) mirrored in
ChainBlock — the house law, order is the save-compat contract; every
other consumer (state save/restore, UI `ChainState`, `BlockRow`,
preset capture) is name-keyed, so the positional contract is confined to
the single `ChainBlock::studioReverbParams()` aggregate.

**SRVERB2** is the repo's **own internal shorthand** ("Studio ReVerb 2",
SREngineCore.cpp) — kept everywhere; it is not a vendor token.

## Signal path

`StudioReverb::process()` copies in/out into stereo scratch, applies the
per-lane Haas width offset (mono lanes only), and calls
`SREngineCore::processBlock()`; the house chain blend applies
`mixScale()` (space-dependent wet share) once at the block mix
(`Processor.cpp`), with the engine's own `Mix` forced to 1.0 (100% wet)
inside the wrapper. Per-voice chain order: engine render → early fields
→ octave trim → stereo bands → band limit → ducker → equal-power wet/dry
mix (`MixSmoother`, sin/cos law, 2 ms smoothing). Threading: `prepare()`
takes the host's max block size (plumbed via `chainDomainBlockSize()`
since 2026-12-09; the old 8192 hardcode would truncate oversized host
blocks); `setParams()` runs on the message thread serialized against the
audio thread by `chainMutex`, and engine params cross as relaxed
`std::atomic<float>`.

## 25 modes → engines

Mode *i* = `kVoiceNames[i]` = `factoryVoices()` order, with
`kOwnEngineByName` remaps:

| Modes | Engine |
|---|---|
| 0 Plate, 15 Ambience | AccurateHall (FDN) |
| 1, 3 (plates) | SectionPlate (own SectionReverbEngine) |
| 2 Dark Plate, 11 Small Room | Dattorro |
| 4 Surf '63 Spring | Spring |
| 5 Bright Hall, 7 Cathedral, 8 78 Digital | DenseHall |
| 6 Hall, 12 Medium Room | ParallelMultiband |
| 9 79 Chamber | QuadTank |
| 10 Chamber | Chamber (own SectionReverbEngine) |
| 13, 17 (rooms) | Room (own SectionReverbEngine; 17 reverse=1) |
| 14 Tiled Room | TiledRoom composite |
| 16 80s Gated | legacy NonLinearEngine |
| 18 Black Hole, 19 Afterglow | Shimmer |
| 20–23 Nonlinear S/M/L/Huge | NonLinBurstEngine (own) |
| 24 Reverse Swell | ReverseRoom (algo 9) + VelvetTail (legacy, raw — no remap) |

Mode 19's display name is **Afterglow** (renamed 2026-12-09 from
"Deep Blue Day" for IP-scrub consistency — the same-category "Blade
Runner 224" had been scrubbed to "78 Digital" in d9cf1c08); the
factory-row **key** "Deep Blue Day" and the mode index are unchanged —
display-only per the d9cf1c08 rule.

Unreachable engine slots (kept frozen for save-compat, deletion
deliberately deferred): **{1 DattorroVintage, 2 SixAPTank, 4 standalone
FDN + MultibandFDN, 8 VintageTank, 11 SparseField-standalone,
12 AccurateHall32}** — "unreachable from Studio ReVerb's modes", not
absolutely dead: the separate legacy plugin product still uses these
engines ("the legacy plugin keeps its engine", PresetCalibration.hpp).
8/12 were removed as members in an earlier pass (enum + fallback only);
11's component (`sparseField_`) is live in four composites, only its
standalone slot is unused. **Algo 9 (ReverseRoom) left this set on
2026-12-09** — it now serves mode 24 raw (no `kOwnEngineByName` remap).

## Per-voice CPU campaign (2026-12 — CLOSED)

The bit-identity per-voice CPU-optimization campaign: WAVE 0 preservation →
six optimization waves + a final hygiene wave → closed at WAVE 6 with the
fleet verdict **no measured ≥2 µs lever remains outside the sub-ULP
re-record class**.

**Preservation contract (WAVE 0).** `cb950067` pins render digests for all
25 voices (`test/src/studio_reverb_digest_pin_tests.cpp` — 29 rows across
`VoiceRenderDigestsAtDefaults` / `EdgeStateVariants` /
`FreshInstanceStabilityAcrossConstructions`); `2fbef924` adds
`ReverbCeiling.StudioReverbVoiceCpuGuard`
(`test/src/reverb_ceiling_p0_tests.cpp` — all 25 voices, blk128 stereo
48 kHz, median-of-3 passes × 256 blocks, warm 64, cap
`kStudioReverbVoiceCeilingUs = 325.0` µs/block ≈ 3× the then-worst voice).
Measurement protocol: the house harness drives engines IN-PLACE (buffer
filled once, `process()` repeated → steady-state self-excitation; fine for
FP-op-count costs, but tail/silence probes need real drive discipline);
±2 µs resolvability floor with median-of-3 is mandatory — Nonlinear voices
are bimodal ±30 µs whole-pass on this box.

**Landed waves (every one digest-verified bit-identical):**

- **WAVE 1 VelvetTail:** `2d9f313c` 4-wide sample steps, m24 −53.8 %
  bit-identical; `9ee6814a` enabled the dormant 4-lane path, sub-ULP
  re-record −5.6 % — voice24's hash re-recorded
  (`0x0862678d802c2267` → `0x9f0fde60c3fcf668`), the single series
  exception, with its no-worse-axis argument. Cumulative m24
  106.9 → ~46.4 µs (2.26–2.3×). Global-diffuser candidate REVERTED
  (null, −0.7 µs).
- **WAVE 2 DenseHall stage-outer:** `77194dc8` bit-identical, m5 −10.2 % /
  m7 −10.8 % / m8 −12.9 %. buildupDiffuser scoped out (null, IPC ~5);
  AP-diffusion skipped at the gate.
- **WAVE 3 HONEST NULL:** CoherentSineLFO was already `fastSin` since
  Tier-B `226aff64`; the "per-sample std::sin" premise came from the stale
  `DspUtils.h:265` comment (fixed in `841f9d3e`).
- **WAVE 4 sparseField tap-outer:** `ca8ddfb4` bit-identical, m14
  −9.30 µs + composites m5 −6.98 / m6 −7.25 / m7 −6.32 / m8 −5.91 /
  m9 −4.28 / m12 −4.10 µs.
- **WAVE 5 PMB densifier SoA slot-0:** `71721521` bit-identical, m12
  −2.27 / m6 −1.62 µs; **explicit `<emmintrin.h>` SSE2 intrinsics under
  `#if defined(__SSE2__)`** (NOT auto-vectorization — the record wording
  was corrected by the WAVE 5 audit), member layout unchanged.
- **WAVE 6 Hann-window LUT (Shimmer):** `87ddf747` bit-identical, m18
  −3.25 / m19 −7.65 µs; 4096-entry prepare-time LUT, 224 KB contained
  layout shift, pins confirm offset-invariance.
- **Final hygiene wave:** `40ac583f` SparseEarlyField `n ≥ ringLen`
  degenerate-fallback boundary hardening; `841f9d3e` stale-comment fixes;
  `b3be3160` adds the `GatedDenseHallStageDigests` TEST (4 rows:
  `sr-dhgate-*`) — engine-level direct-instantiation pins, the only
  permanent coverage of stage S (the in-loop sustain-band limiter, which
  is seam-unreachable with zero public callers). The WAVE 2 audit's P2
  premise ("default pins never activate gated stages") was REFUTED: the
  factory rows bake per-preset gate state (`kDenseHallOctaveT60ByName`,
  `kHfSustainByName`) so stages D+H are live in the `sr-voice05/07/08/10`
  pins — proven by empirical env flips (`SRVERB_DHOCT` / `SRVERB_HFSUS`
  move pinned hashes).

- **A2 DenseHall SoA octave damping (post-campaign addendum, 2026-12-16,
  `b591a6a2`):** the parked A2 landed as a bit-identical extension of WAVE
  2 — the fork-#2 octave-shelf state went SoA `octZ1_/octZ2_[shelf][line]`
  (2x256 B, class end; the 8x228 B per-line `OctaveBandDamping` bank and
  its `processShelf` removed) so each 4-line group runs as packed SSE2
  (`stageDOctavePackedSse2`, WAVE 5 idiom; per-lane DF1 sequence verbatim,
  `stageDOctaveScalar` fallback). 5-round interleaved house-protocol A/B:
  m5 Bright Hall 87.701 → 84.901 µs (−2.80), m7 Cathedral 80.211 → 77.581
  (−2.63), m8 78 Digital 62.951 → 60.031 (−2.92); zero base/new overlap on
  the targets in every round; 22 non-target voices ≤ ±0.16 µs. 33/33 pin
  rows unmoved, family 26/26, guard 25/25 under 325 µs, full suite 2056 ran
  / 0 failed; MinGW: 29 dependent TUs at release flags, zero vfmadd/vfmsub
  in every DenseHallReverb function. (The one suite-run `WaveChain.
  StateSaveRestorePreservesWaveFields` failure seen mid-campaign was a
  timing flake — Wave-only chain, no reverb; baseline suite, isolated run,
  and the fresh in-suite run all pass.)

**Guarantees.** All 29 baseline hashes render EXACTLY on campaign baseline
`f46c0649` (voice24's documented re-record is the single series exception);
full suite 2054 ran / 2047 passed / 7 pre-existing skips / 0 failed; per-wave
MinGW TU gates; Windows full-exe gate SUCCEEDED
(`TONE3000-win-20261216-151724`, md5
`a9d521ea83df48ff74985fdd357b605b`); all landed waves audited OK — zero
required fixes across 7 audits.

**Two index spaces (audit trap).** StudioReverb voice MODE indices (0–24,
`kVoiceNames`) are a DIFFERENT space from the legacy `EngineType` algo
indices: algo 15 = `ParallelMultiband` (served by the "Vocal Hall" /
"Parallel Hall" presets, `FactoryVoices.hpp`) but **mode 15 = Ambience =
algo 10 AccurateHall FDN** (factory row `FactoryVoices.hpp:1149`,
`// algo 10 AccurateHall`). The WAVE 5 audit's "voice 15 routes to
`EngineType::ParallelMultiband`" claim was this confusion (it read the
`pmb_` member comment "algo 15", `SharedReverbEngine.h:600`); the mode
table above is code-verified correct.

**Parked (owner-sanction required).** ~~DenseHall A2 SIMD octave damping~~
**LANDED 2026-12-16 `b591a6a2`** (see the A2 row above); sub-ULP below-gate
work (`QuadTank.h:108` StereoMod sin active on
m9 depth 0.10, −1.17 µs, under the gate); GranularPitchShifter shared-LUT
variant (14×16 KB per-instance → 1/14 memory; per-instance avoids
static-init questions; do not change without a ticket).

**Open product decisions.** ~~NonLinBurst modes 20/21 Decay-knob clamp
 degeneracy~~ **RESOLVED (owner ruling "fix it", 2026-12-16; landed
 f276f4ff):** the absolute Decay overwrite (`StudioReverb::setParams` →
 `kneeForDecaySeconds` clamp) pinned every setting from
 `kMaxDecaySeconds` up onto `kMaxKneeMs` 2316.84 ms — a ~64 % (Lush) dead
 zone, voices 20/21 bit-identical at defaults, factory-row decays
 (0.27/0.29/0.36/0.46 s) unreachable. Fix: `NonLinBurstEngine::
 decaySecondsForKnob` — the wrapper **row-anchors** the knob for voices
 20–23 (noon = the factory row's burst, ends = the engine's honoured
 `kMinKneeMs`..`kMaxDecaySeconds` range; log-linear between anchors).
 All three symptoms fixed: 41/41 distinct knees+tap counts over the knob
 travel; `kMaxKneeMs` remains the hard CPU ceiling (knob max = the old
 clamped worst case; default cost DROPPED −88 to −89 %, 48.6 → 5.2–9.0
 µs/blk same-machine A/B); four distinct default renders, pinned by
 `StudioReverbNonLinDecayKnob` + the re-recorded digest rows 20–23
 (old→new table in the pin-file header). **Behavior change for existing
 projects:** every knob position above the old clamp point audibly
 changes (the mapping is row-relative now). Design fork resolved by the
 owner's three symptoms (row anchoring is the only minimal law that keeps
 the rows alive at the fixed 0.5 knob default); the SectionReverb sibling
 law (`pushSectionParameters`, row-relative ratios) is the house precedent.
 Still open: silent-tail skip (gated/burst
 engines reach exact zero 0.8–4.8 s post-burst; NonLinBurst
 `zeroDecayedState` detects but never skips; tank modes never reach exact
 zero). Awaits owner ruling.

**Other-engine degeneracy scan (same investigation, RECORDED not fixed —
 owner ruling covers NonLinBurst 20–23 only):** mode 24 Reverse Swell has
 the same plateau shape at the TOP of its travel — Decay maps to the
 VelvetTail `setGlobalDecayScale` clamp (0.1..8.0, `VelvetTail.h`), reached
 at ~1.68 s of plain decay (Normal-space knob ≈ 0.44 up) — but it is a
 single row (no voice-collapse symptom). SectionReverb voices (1/3/10/13/
 17) are row-relative by design with no collapse; `SectionReverbEngine`
 clamps `reverbTime` to its step table (line 685 region), so a top-of-
 travel plateau is possible there too. Shared-engine voices map Decay
 monotonically to their range max — no degeneracy.

## Reverse Swell (mode 24) — the dynamic gated reverse

The 25th voice wires the legacy `ReverseRoomEngine` + `VelvetTail`
(algo 9) as an own factory row appended to `ownFactoryPresets()`:
pre-onset silence → concave ~310 ms swell → **hard cliff to −90 dBFS**,
input-keyed (hold 340 ms + 60 ms/s, cap 450 ms; 470 ms onset window),
over a feed-forward sparse velvet-noise FIR tail with per-band decoupled
T60s and anti-correlated wide bass. Live knobs: **Decay** = gate
hold/tail scale, **Size** = velvet span + ER tap span, **Diffusion** = ER
tap density; every other knob is a documented engine-constant no-op
(KnobLiveness encodes the same via EngineType). Distinct from mode 17
"Reverse Taps", which is a **static** time-invariant reversed 364-tap
pattern (SectionReverb Room `reverse=1`, tail muted at −96 dB, no gate):
Reverse Swell reacts to what you play and snaps off when you stop.

## Picker order — display-only permutation

Mode indices are the save contract, so picker ordering is a **display
permutation**, never a row move: `StudioReverb::kModeDisplayOrder` /
`modeForDisplaySlot()` (constexpr + static_assert in StudioReverb.h)
slots mode 24 directly after mode 17; the node-view popup renders 5
columns × 140 px (5×5 grid for 25 voices; RetroReverb's 4-column menu
unchanged) and the gallery tile combo consumes the same helper, with item
values remaining true mode indices. Factory rows are **append-only** —
an insert would renumber every saved mode int;
`FactoryVoicesCoversEveryMode` pins size + `back()` + mid-list index 17
("Reverse Taps") so neither a missing row (OOB hazard at
`StudioReVerb.cpp` voices index) nor a silent reorder passes.

## Space selector

`space` 0/1/2 = Tight/Normal/Lush scales decay/pre-delay ranges and the
wet share (`mixScale()`); **Lush is bit-identical to the block before the
selector existed**, which is why the state-restore fallback for saves
lacking `studioReverbSpace` is 2.0 (Lush) since 2026-12-09 — legacy
dev-build saves restore to the sound they were saved with.

## Freeze semantics (2026-12-09 audit fixes)

`SharedReverbEngine` gates **every fresh-input bus** while frozen — early
reflections, sparse field, diffuse ER, the refl-tap/etap `dryMono` feed,
the sustain limiter, and the early-tank duck all read a zero feed
(`frozenZero_`) instead of the live input, so the held tail owns the
output and drains cleanly; non-frozen paths are bit-identical by
construction. Known limitations (documented, deliberately not fixed in
the audit batch): freeze is **not exposed** in the wrapper `Params`, and
the own engines have incomplete freeze semantics — `algorithmFreezes()`
returns false for SectionReverb modes (real loops, no freeze API) and
Spring/legacy-NonLinear freeze differently (live sustain / gate retrigger
respectively). ReverseRoom (mode 24) is a feed-forward program with
nothing to hold — freeze is a documented no-op for it.

## Wrapper hardening (2026-12-09 audit batch)

- **Fresh-block re-arm:** `addEffectBlock` pushes the block's stored
  params into the freshly prepared engine pre-splice — a new block no
  longer renders raw factory defaults against ChainBlock UI defaults.
- **NaN guards:** all 12 float params pass `std::isfinite` in `setParams`
  (fallback = last applied value); `std::clamp` alone passes NaN through.
- **No output clamp:** the wet signal is no longer hard-clamped to ±1 —
  factory gain trims (up to +7.6 dB) legitimately exceed it; engines
  carry their internal safety clips.
- **Haas SR compensation:** the lane offset max scales with
  `sampleRate/48000` (12 samples @ 48 kHz, bit-identical), clamped < 64
  (ring invariant); the ring write is ungated so width=0 → width>0 no
  longer replays stale audio.
- **Damping smoothing:** FDN and Dattorro damping biquads ramp
  coefficients over one block (zipper-free fast sweeps; bit-identical
  steady state); SectionReverb `crossPole` rides the same ramp; the
  ModulatedDamping LUT's release-build safety is a runtime safe-slot
  fallback, not an `assert`.

## Stereo image

`StereoBands` (LR4 crossovers at 300 Hz / 5 kHz) provides per-band width
tilt. Rows: Small Drum Room (uniform 0.969), **Deep Blue Day/Afterglow
{0.95, 0.95, 0.77}** (mono-ish highs over a decorrelated tail, per its
factory-row intent), **Black Hole {0.901 ×3}** (broadband, per the
factory correlation note), **Bright Hall {0.969 ×3}** (uniform). Added
2026-12-09 — the engine capability predated the rows.

## Mod defaults — single source

The voice-0 modulation seeds (`srverbVoice0ModRate01()` /
`srverbVoice0ModDepth01()` in `ChainBlock.h`) are the single source of
truth; the UI `ChainState` mirrors and `BlockRow` forward to them since
2026-12-09 (they previously hardcoded stale 0.25/0.4 literals). The DSP
state deliberately does **not** persist modRate/modDepth — they re-seed
from the voice on every restore.

## Tests

`test/src/studio_reverb_tests.cpp` (incl. `FactoryVoicesCoversEveryMode`
— the 25-mode contract guard), `studio_reverb_sweep_tests.cpp`
(all 25 voices × 3 spaces × 11 knobs, liveness + bounded + tail-decay),
`studio_reverb_voice_mod_tests.cpp`, `studio_reverb_state_restore_tests.cpp`
(save-blob round trip, mod re-seed policy),
`studio_reverb_small_room_wild_tests.cpp`,
`studio_reverb_digest_pin_tests.cpp` (the campaign's 33 render-digest pin
rows + gated-stage coverage), and `ReverbCeiling.StudioReverbVoiceCpuGuard`
in `reverb_ceiling_p0_tests.cpp`. Run:
`./script/test-dsp.sh 'StudioReverb*'` (26 tests, 8 suites — incl. `StudioReverbNonLinDecayKnob`, the row-anchored Decay-knob regression) — the CPU
guard is not in that filter; run
`./script/test-dsp.sh 'ReverbCeiling.StudioReverbVoiceCpuGuard'` for it. UI regression for the node-strip cycle-strip leak fix lives
in `plugin/ui/testbed/SelfTests.cpp` (compressor→studioreverb switch,
zero visible cycle strips).
Untested (known gaps): freeze behavior, NaN rejection, sample-rate
switching, mono/Haas-lane output.
