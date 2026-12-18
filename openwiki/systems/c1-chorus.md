---
type: "Systems"
title: "C-1 Chorus — classic 512-stage BBD chorus ensemble effect block"
description: "The EffectKind::C1Chorus block: a functional model of the classic early-'80s Boss-style CE-1 chorus/ensemble signal path — level-driven preamp soft-clip + peak meter, pre-emphasis/anti-imaging filtering into a 512-stage-BBD-class modulated fractional delay line (Lagrange-3) and reconstruction LP, the single-intensity-knob law, Chorus/Vibrato modes with the vibrato dry-mute gate, hard dry-left/wet-right stereo spread, the Peak-LED meter plumbing, five-carrier wiring, the factory Default/Classic/Ensemble rows, and the 18-test verification battery with pinned digests."
tags: [effects, c1-chorus, chorus, vibrato, bbd, modulation, dsp, mode-wave, presets, metering]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-18T02:39:37.444Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-f3cd32295afbe764312069d6
    resource: repo://plugin/include/effects/c1chorus/C1Chorus.h
  - id: openwiki-source-19f8a1586a6047af686d90f9
    resource: repo://plugin/src/effects/c1chorus/C1Chorus.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-0490e4977561f96691e5608f
    resource: repo://plugin/ui/core/AddMenuCategories.h
  - id: openwiki-source-662a719979ab4536c76a7da5
    resource: repo://plugin/ui/core/AudioIcon.h
  - id: openwiki-source-20c83d572d97ba03f654862b
    resource: repo://plugin/ui/model/ChainState.cpp
  - id: openwiki-source-44f6dfbbe93c22f4f01d2fc3
    resource: repo://plugin/ui/model/ChainState.h
  - id: openwiki-source-2140fee2b55ba5c94b5ab012
    resource: repo://plugin/ui/services/MeterStore.cpp
  - id: openwiki-source-91b4ff9757dfba3f149ba6d5
    resource: repo://plugin/ui/testbed/SelfTests.cpp
  - id: openwiki-source-d806f0d9a2546c7efd4d27ac
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-1243cc9274cb003e5c53134c
    resource: repo://plugin/ui/widgets/GrMeter.h
  - id: openwiki-source-93e87918911a3134726c8ce6
    resource: repo://test/src/c1_chorus_ceiling_tests.cpp
  - id: openwiki-source-21f3e62c2571beacc2a9b026
    resource: repo://test/src/c1_chorus_tests.cpp
  - id: openwiki-source-34a79a04e9ddbb2ab43b3d18
    resource: repo://test/src/effect_ui_scale_tests.cpp
  - id: openwiki-source-949fdcdad6535ec560064216
    resource: repo://test/src/node_model_tests.cpp
generated: { by: "pi-worker", at: "2026-12-18T02:39:37.444Z" }
---

# C-1 Chorus — classic 512-stage BBD chorus ensemble effect block

The **33rd EffectKind** (`C1Chorus`, appended at the enum tail after
`AutoWah` — `plugin/include/ChainBlock.h:62`, kind string `"c1Chorus"` at
`:95`/`:130`), landed 2026-12-17 in commit `a5310494`. Engine:
`plugin/include/effects/c1chorus/C1Chorus.h` + `plugin/src/effects/c1chorus/C1Chorus.cpp`
(+ `C1Denormals.hpp`, the per-effect FTZ|DAZ scoped-flush guard). Zero
latency (`latencySamples() == 0`), no engine mix param (the block Mix rides
the standard `params.mix` rail — the bbdChorus pattern).

## Functional architecture

The fixed ticket contract, all four stages in the engine header's own summary
(`C1Chorus.h:22-38`):

1. **Input preamp stage** — the `Level` dial drives an asymmetrical soft clip:
   drive `1 + kPreDriveMax·level²` (kPreDriveMax 6 → 7× at Level 1,
   `C1Chorus.cpp:250`), then `tanh(u) + kPreAsym·t²` with kPreAsym 0.22
   (`C1Chorus.cpp:264-265`) — even-order coloration that shifts the transfer
   off odd-symmetry, bounded and foldback-free. The preamp drive also feeds
   the block's **Peak-LED meter path** (below).
2. **Post-preamp split** — Output A = dry passthrough in Chorus mode, dry
   **MUTED** in Vibrato (the smoothed hard gate, `gateSmooth_`,
   `C1Chorus.cpp:270`); Output B = the wet path.
3. **Wet path** — pre-emphasis one-pole HP (`kPreEmphHz` 150 Hz, LP-complement
   form) + 3rd-order anti-imaging LP (three one-poles, composite −3 dB
   `kAntiImageHz` ≈ 10 kHz, per-pole corner scaled by
   `kThreePoleScale` 0.50984) → **modulated fractional delay line**: total
   delay `3 + 7·depth·lfo01` ms — exactly 3–10 ms at full depth, ~4.75 ms
   center at the factory dial (`C1Chorus.cpp:244-246`, constants
   `kDelayBaseMs`/`kDelaySpanMs` `C1Chorus.h:165-167`); the line is the
   512-stage-BBD-class ensemble heart, read back with **Lagrange-3
   interpolation** (`readDelayCubic`), sized in `prepare()` for the full
   3–10 ms envelope + tap reach so the depth law never reallocates
   (`C1Chorus.h:110-113`). Wet-only BBD-class coloration: a very low-level
   odd-order subtractive cubic `wet − kColorCubic·wet³` (kColorCubic 0.07,
   `C1Chorus.cpp:281-282`) → **de-emphasis/reconstruction LP**: two cascaded
   one-poles, composite ≈ 10 kHz (`kReconHz`, `kTwoPoleScale` 0.64359).
4. **LFO** — slightly asymmetrical triangle/sine hybrid: an uneven-split
   triangle (rises over `kTriRiseFrac` 0.46 of the cycle) mixed
   `kTriSineMix` 0.55 with a sine (`lfoWave`, `C1Chorus.cpp:194-206`).
   **Phase-continuous**: the phase is integrated per sample and the RATE is
   one-pole-smoothed (τ `kRateTauSec` 20 ms) — intensity moves never jump
   (`C1Chorus.cpp:236-240`). Depth (τ 30 ms), level (τ 20 ms), gate
   (τ 5 ms) and spread (τ 30 ms) smooth the same way with per-sample
   coefficients derived from the sample rate in `prepare()`.

Per-channel output DC blockers (10 Hz, `kDcHz`) remove the preamp asymmetry's
DC term (`C1Chorus.cpp:305-320`).

## The single-intensity-knob law

One control — `Intensity` — scales the Chorus-mode LFO **rate (0.5→5 Hz) AND
depth together** (`applyParams`, `C1Chorus.cpp:185-190`;
`kChorusRateMinHz`/`kChorusRateMaxHz` `C1Chorus.h:176-177`). This is the
task-specified product law and a **deliberate deviation from the reference
unit**, which used separate intensity/rate controls — see Fidelity
provenance below.

## Modes: Chorus / Vibrato (the save contract)

`enum Mode { Chorus = 0, Vibrato = 1 }`, `kNumModes` 2 — append-only, ints
never renumbered; mode persisted as `c1ChorusMode`
(`C1Chorus.h:56-64`). **ZERO entry seeds**: a mode change re-aims smoothed
targets only, never re-seeds a dial. The mode selects WHICH dials drive the
LFO: Chorus = Intensity (single-knob law); Vibrato = `Vib Rate`
(`kVibRateMinHz`..`kVibRateMaxHz` 0.5–8 Hz) + `Vib Depth`. **Vibrato
dry-mute law**: `gateTarget_ = 0` hard-gates the dry path, smoothed over
τ 5 ms (`kGateTauSec`, "a few ms") so mode switches never click — this is
the repo's task law, not the reference unit's behavior. Both modes share ONE
signal path, so `resetModeDynamics()` is intentionally empty (no per-mode
dynamics to clear — contrast BbdChorus/JuneChorus, `C1Chorus.cpp:160-171`).
`setParamsFromState()` pre-syncs the mode latch so a restored Vibrato state
does NOT fire the live mode edge over saved values
(`C1Chorus.h:84-86`; the JuneChorus/BbdChorus precedent).

## Stereo spread law

`stereoSpread` (0..1, **default 1**): 1 = hard-panned **dry-LEFT / wet-RIGHT**
render on a 2-channel buffer; 0 = summed dry+wet on both channels
(`C1Chorus.cpp:303-320`). A 1-channel buffer renders summed dry+wet — the
spread is a stereo-buffer behavior; the class has no `setLane` (it is
channel-pair aware via `buffer.getNumChannels()`, `C1Chorus.h:87-90`). The
spread ramp smooths over τ 30 ms. Consequence for tests: L/R-panning blocks
must run in MONO chain mode (`setStereoMode(false)`) — stereo chain mode
hands the block 1 channel per lane and the pan dies (the BbdChorus width
law).

## Sample-rate law

Every ms/sample-count/cutoff constant is specified at **48 kHz** and scaled
by `rateScale_ = 48000/sampleRate` computed in `prepare()`
(`C1Chorus.cpp:52`) — chain oversampling must never retime the engine
(`prepare` is fed the CHAIN rate, `Processor.cpp:899`). `prepare()` resets
DSP state, never param identity, and re-syncs the mode latch. Knob moves are
smoothed zipper-free with block-size-invariant time constants. `process()`
allocates nothing, takes no locks, makes no blocking calls
(`C1Chorus.h:35-43`).

## Peak-LED meter plumbing

The preamp **peak-hold** (instant attack, ~300 ms one-pole release
`kPeakRelTauSec`, linear peak of the preamp drive, `C1Chorus.cpp:299`)
converts once per block to dB with a −60 floor (`C1Chorus.cpp:322-324`,
`peakMeterDb()`). The plumbing mirrors the compressor GR atomics:

1. `ChainBlock.h:732-736` — `std::atomic<float> c1ChorusPeakMeterDb{-60.0f}`,
   written by the audio thread right after `C1Chorus::process()`
   (`Processor.cpp:1971`; parked blocks hold the floor, `Processor.cpp:1515`).
2. `ProcessorChain.cpp:3487-3488` — `getMeterLevels()` surfaces it as the
   **"peak" payload field, kind-scoped** to `EffectKind::C1Chorus` (absent
   for every other kind, the "gr" twin law).
3. `ChainState.h:803-805` — `MeterLevels::Block.peak` (dBFS −60..0; −121
   sentinel = payload carried none); parsed at `ChainState.cpp:907`.
4. `MeterStore.cpp:47-48,101-104` — `blockPeakId(blockId)` = `"block:<id>:peak"`;
   updated when `b.peak > -120`.
5. `GrMeter.h:44-56` — `setPeakScale(true)` renders the store value in its
   dBFS peak domain; the node strip's shared GR-bar widget is repointed at
   the C-1 block's peak id and revealed on the mode line
   (`NodeView.cpp:2157-2161`), and the studioCompressor branch resets the
   peak scale so a c1Chorus→comp switch cannot strand the bar in the peak
   domain (`NodeView.cpp:2183-2185`).

## Five-carrier wiring map

A param of this kind must exist in all five places (house law):

1. **ChainItem (UI model)** — six `c1Chorus*` fields with defaults
   0.5/0.5/0.5/0.5/spread 1.0/mode 0 (`ChainState.h:381-390`);
   `parseItem` missing-key→factory-default fallbacks
   (`ChainState.cpp:404-413`; spread parses as a 0/1 detent).
2. **ChainBlock (audio block)** — matching fields + the positional
   `c1ChorusParams()` funnel whose ORDER MUST MATCH `C1Chorus::Params`
   (`ChainBlock.h:1500-1530`); the engine member at `ChainBlock.h:2196`.
3. **ProcessorChain rows** — row fields (`ProcessorChain.cpp:2078-2084`),
   block→row sync (`:2530-2535`), row→ValueTree params
   (`:3064-3069`). Insert re-arm rides the LEVEL carrier (there is no
   `c1ChorusMix` param to re-arm, `ProcessorChain.cpp:493,542-548`).
4. **ProcessorState save/load** — `ProcessorState.cpp:490-495` (save) /
   `:1121-1127` (load, clamped; mode clamped to `kNumModes-1`).
5. **setBlockParam string carrier** — the runtime param path every UI
   control drives (e.g. the spread toggle, `NodeView.cpp:2148`); the
   dispatch/prepare arms are `Processor.cpp:1964-1965` (process) and
   `:899` (prepare) — an explicit branch BEFORE the Tremolo fallback, per
   the effects-map dispatch law.

## UI surfaces

- **Gallery tile (tapA, 5-knob face)** — Level / Intensity / Vib Depth /
  Vib Rate (0.5–8 Hz face, `scales::c1VibRateHz()`, `KnobScale.h:2171`) /
  Stereo Spread on-off detent (`EffectParams.cpp:401-424`; face size 5 at
  `EffectTile.cpp:327-328`; knob order is the position-map contract).
- **Node strip (7 knobs, one row)** — Mix / In / Out trio + the 4 continuous
  dials; Stereo Spread is deliberately NOT a strip knob (it rides the tapA
  header toggle — the studioComp HQ no-dual-control pattern,
  `NodeView.cpp:3005-3032` + `:2130-2155`). The strip's resync path iterates
  the same table (build/resync/labels can't drift).
- **Mode line + menu** — the active mode name via `C1Chorus::modeName()`;
  the mode button's menu picks it (`NodeView.cpp:2130-2139`).
- **Glyph** — the unique detuned-ensemble wave-stack art (three offset wave
  traces stepping right; tile and node art identical, the bbdChorus
  node-equals-tile pattern — `AudioIcons.h` `kC1Chorus`/`kC1ChorusNode`,
  routed at `AudioIcon.h:101`/`:153`/`:213`); palette kind
  `kKindC1Chorus` reuses the JuneChorus colour with the C-1 glyph
  (`NodeModel.cpp:54`).
- **Add menu** — the 11th Modulation leaf, right after bbdChorus, with a
  dedicated help key `addEffectC1Chorus` (`AddMenuCategories.h:58`,
  `Help.h:106-107`); the UiTestbed inventory pin is `{2, 5, 7, 11, 3, 4, 2}`
  (`SelfTests.cpp:1403`) and the node palette pin 34
  (`node_model_tests.cpp:80-86`, old pin 33 recorded in-test).
- Help keys for all five knobs + the spread toggle (`Help.h:106-107`).

## Factory presets

Three rows in `presetFactoryTable("c1Chorus")` (`NodeView.cpp:6029-6050`,
each with `mix` 0.5):

| Row | Mode | Level | Intensity | Vib Depth | Vib Rate | Spread |
|---|---|---|---|---|---|---|
| Default | 0 | 0.50 | 0.50 | 0.5 | 0.50 | 1.0 |
| Classic | 0 | 0.50 | 0.25 | 0.3 | 0.40 | 1.0 |
| Ensemble | 0 | 0.50 | 0.85 | 0.6 | 0.55 | 0.0 |

The **Default row == the exact fresh-insert NSDMI** (the 2026-12-15
default-row law; pinned by `FactoryDefaultRowMatchesFreshInsert`), and the
character rows are pairwise-distinct in the 100%-wet audition regime
(`CharacterRowsPairwiseDistinct` — Ensemble peaks +1.36 dBFS under the
0.4-amplitude broadband stimulus). Classic = the subtle ensemble (low
intensity, spread ON); Ensemble = the wide wash (high intensity, spread
OFF) — `test/src/c1_chorus_tests.cpp:294-322`.

## Test battery (18 tests)

`test/src/c1_chorus_tests.cpp` (16 tests) + `test/src/c1_chorus_ceiling_tests.cpp`
(2 CPU tests, BENCHMARK tier — registered in `script/test-dsp.sh`), plus two
carrier round-trip tests appended to `test/src/effect_ui_scale_tests.cpp`
(`C1ChorusKnobsWrittenViaUiScaleSurviveResync`,
`C1ChorusFaceEndpointsLandOnStorageExtremes`). Highlights:

- **Render-digest pins** (`ModeGoldenDigestPinned`,
  `c1_chorus_tests.cpp:1061-1076`): FNV-1a-64 over the interleaved
  (L, R) render — mode0-house-default `0xa21a69059a378731`, mode1-vibrato
  `0x3ad7f9bb2233f82a` (first pinned run 2026-12-17 at HEAD `7755a1c9` +
  the C-1 lanes; re-baseline only through the sanctioned protocol — explicit
  approval + commit body). The mode1 rms=0 print is the dry-mute law (the
  harness measures L only; vibrato gates L to silence — the hash pins the
  vibrato wet on R). A compile-time `static_assert` ties the digest table's
  size to `kNumModes` (the coverage law — plain C array, no tautological
  sizing).
- **24 corner extremes** (`CornerExtremesAreFinite`: 4 global corners +
  5 params × 2 extremes × 2 modes, `c1_chorus_tests.cpp:544-587`).
- **Block-size invariance** 32..4096 (`BlockSizeInvariance`).
- **Rate lifecycle** 44.1k/48k/96k/192k (`SampleRateLifecycle`) + the
  vibrato rate-invariance (rateScale) probe (`VibratoRateIsRateInvariant`).
- **Knob-liveness curve probes** — 21 positions (≥ 20 law) through the real
  `setBlockParam` carrier at factory defaults, fresh processor per position,
  BOTH channels measured (a wet-side knob cannot move L at spread=1) with
  `mode` armed first (vibDepth/vibRate are inert in Chorus mode BY DESIGN,
  `c1_chorus_tests.cpp:347-368`).
- **Vibrato dry-mute** (`VibratoMutesDry`), **spread pan law**
  (`StereoSpreadLaw`), **peak-LED trigger law** (`PeakLedTriggerLaw` — the
  ChainBlock atomic surfaced via getMeterLevels "peak").
- **State round-trip bit-identical** (`StateRoundTripIsBitIdentical`).
- **CPU**: medians 4.42 µs (Chorus) / 4.29 µs (Vibrato) per 128-block
  @ 48 kHz (engine-level in-place protocol, median-of-3-passes-of-256,
  warm); cap `kC1ChorusCeilingUs` **13.5 µs** (3×-worst law: 3 × 4.42 =
  13.26 → 13.5, `c1_chorus_ceiling_tests.cpp:53`), guard
  `CpuGuardPerMode` skips on the 0.0 placeholder.

## Fidelity provenance

**This page (and commit bodies only) is the sanctioned
measurement-provenance surface** — vendor/product/chip names may appear here
and nowhere else; shipped code stays de-branded by house law (2026-12-13):
every code comment describes FUNCTION, never provenance (`C1Chorus.h:6-9`),
and the internal designation is "C-1 Chorus".

The block functionally emulates the classic **early-'80s Boss CE-1**
chorus/ensemble signal path: the preamp staging is TA7136P-class, the
512-stage bucket-brigade delay is MN3002-class clocking, with pre-emphasis
in / de-emphasis out filtering and the CE-1's dry-LEFT / wet-RIGHT output
routing. Verified research sources: the CE-1 service manual
(stompboxelectronics.com, `BOSS-CE1_ServiceNotes.pdf`) and the Archive.org
`boss_CE-1_SCHEMATICS` schematic collection.

**DOCUMENTED CORRECTION (product-law deviation):** the reference unit uses
**SEPARATE intensity/rate controls**; this repo ships the task-specified
**SINGLE-intensity-knob law** (Intensity scales LFO rate 0.5–5 Hz AND depth
together) as a deliberate product decision — recorded here as the rationale,
per the commit body of `a5310494`. Likewise the **vibrato dry-mute** is the
repo's task law (a pure wet-only vibrato face), not a behavior of the
reference unit.

## Cross-references

- [Effects systems map](effects-map.md) — the kind-registry entry (33 kinds,
  Chorus & modulation family row).
- [Presets & persistence](presets-persistence.md) — the carrier rows,
  missing-key→default backward compat, and the factory table.
- [Quickstart](../quickstart.md) — task routing.
- Family neighbors: [bbd-chorus](bbd-chorus.md) (the save-contract +
  width-law precedent), [june-chorus](june-chorus.md) (mode-edge law
  order), [studio-chorus](studio-chorus.md), [vibrato](vibrato.md) (the
  dedicated pitch-vibrato system — a different thing), 
  [stereo-width-lanes](stereo-width-lanes.md) (shared width laws).
