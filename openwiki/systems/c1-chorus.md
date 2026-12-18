---
type: "Systems"
title: "C-1 Chorus — classic 512-stage BBD chorus ensemble effect block"
description: "The EffectKind::C1Chorus block: a functional model of the classic early-'80s Boss-style CE-1 chorus/ensemble signal path — level-driven preamp soft-clip, pre-emphasis/anti-imaging filtering into a 512-stage-BBD-class modulated fractional delay line (Lagrange-3) and reconstruction LP, the single-intensity-knob law, Chorus/Vibrato modes with the vibrato dry-mute gate riding through the pan (keepWet = 1 − spread·gate), the continuous dry-left/wet-right stereo spread knob, five-carrier wiring, the factory Default/Classic/Ensemble rows, and the 18-test verification battery with pinned digests. The Peak meter was removed 2026-12-17 per user ruling (the block carries no meter; the icon's LED dot is artwork only)."
tags: [effects, c1-chorus, chorus, vibrato, bbd, modulation, dsp, mode-wave, presets]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-18T04:49:35.592Z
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
  - id: openwiki-source-2901ea56ec500847a7febc71
    resource: repo://plugin/ui/core/AudioIcons.h
  - id: openwiki-source-2cc0983ddb88288e69accf75
    resource: repo://plugin/ui/core/KnobScale.h
  - id: openwiki-source-20c83d572d97ba03f654862b
    resource: repo://plugin/ui/model/ChainState.cpp
  - id: openwiki-source-44f6dfbbe93c22f4f01d2fc3
    resource: repo://plugin/ui/model/ChainState.h
  - id: openwiki-source-91b4ff9757dfba3f149ba6d5
    resource: repo://plugin/ui/testbed/SelfTests.cpp
  - id: openwiki-source-d806f0d9a2546c7efd4d27ac
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-93e87918911a3134726c8ce6
    resource: repo://test/src/c1_chorus_ceiling_tests.cpp
  - id: openwiki-source-21f3e62c2571beacc2a9b026
    resource: repo://test/src/c1_chorus_tests.cpp
  - id: openwiki-source-949fdcdad6535ec560064216
    resource: repo://test/src/node_model_tests.cpp
generated: { by: "worker", at: "2026-12-18T04:49:35.592Z" }
---

# C-1 Chorus — classic 512-stage BBD chorus ensemble effect block

The **33rd EffectKind** (`C1Chorus`, appended at the enum tail after
`AutoWah` — `plugin/include/ChainBlock.h:62`, kind string `"c1Chorus"` at
`:95`/`:130`), landed 2026-12-17 in commit `a5310494`. Engine:
`plugin/include/effects/c1chorus/C1Chorus.h` + `plugin/src/effects/c1chorus/C1Chorus.cpp`
(+ `C1Denormals.hpp`, the per-effect FTZ|DAZ scoped-flush guard). Zero
latency (`latencySamples() == 0`), no engine mix param (the block Mix rides
the standard `params.mix` rail — the bbdChorus pattern).

Three follow-up commits corrected this feature record after it first
landed: **`0b514c17`** removed the Peak meter per user ruling, **`5fc8a22b`**
fixed the vibrato spread dead-ear defect (the `keepWet` law), and
**`61429bf0`** shipped the UI wave (live mode-inactive grey-out, continuous
Spread knob, Gain rename, pedal-panel icon). The page below describes the
post-correction state.

## Functional architecture

The fixed ticket contract, all four stages in the engine header's own summary
(`C1Chorus.h:23-46`):

1. **Input preamp stage** — the `Gain` dial (display name; the carrier is
   still `c1ChorusLevel` — the Level→Gain rename is display-only,
   `61429bf0`) drives an asymmetrical soft clip:
   drive `1 + kPreDriveMax·level²` (kPreDriveMax 6 → 7× at Gain 1,
   `C1Chorus.cpp:245`), then `tanh(u) + kPreAsym·t²` with kPreAsym 0.22
   (`C1Chorus.cpp:255-256`) — even-order coloration that shifts the transfer
   off odd-symmetry, bounded and foldback-free.
2. **Post-preamp split** — Output A = dry passthrough in Chorus mode, dry
   **MUTED** in Vibrato (the smoothed hard gate, `dryLeg[c] = pre *
   gateSmooth_`, `C1Chorus.cpp:259`); Output B = the wet path.
3. **Wet path** — pre-emphasis one-pole HP (`kPreEmphHz` 150 Hz, LP-complement
   form) + 3rd-order anti-imaging LP (three one-poles, composite −3 dB
   `kAntiImageHz` ≈ 10 kHz, per-pole corner scaled by
   `kThreePoleScale` 0.50984) → **modulated fractional delay line**: total
   delay `3 + 7·depth·lfo01` ms — exactly 3–10 ms at full depth, ~4.75 ms
   center at the factory dial (`C1Chorus.cpp:239-242`, constants
   `kDelayBaseMs`/`kDelaySpanMs` `C1Chorus.h:154-155`); the line is the
   512-stage-BBD-class ensemble heart, read back with **Lagrange-3
   interpolation** (`readDelayCubic`), sized in `prepare()` for the full
   3–10 ms envelope + tap reach so the depth law never reallocates
   (`C1Chorus.h:104-108`). Wet-only BBD-class coloration: a very low-level
   odd-order subtractive cubic `wet − kColorCubic·wet³` (kColorCubic 0.07,
   `C1Chorus.cpp:275-276`) → **de-emphasis/reconstruction LP**: two cascaded
   one-poles, composite ≈ 10 kHz (`kReconHz`, `kTwoPoleScale` 0.64359).
4. **LFO** — slightly asymmetrical triangle/sine hybrid: an uneven-split
   triangle (rises over `kTriRiseFrac` 0.46 of the cycle) mixed
   `kTriSineMix` 0.55 with a sine (`lfoWave`, `C1Chorus.cpp:191-206`).
   **Phase-continuous**: the phase is integrated per sample and the RATE is
   one-pole-smoothed (τ `kRateTauSec` 20 ms) — intensity moves never jump
   (`C1Chorus.cpp:222-235`). Depth (τ 30 ms), level (τ 20 ms), gate
   (τ 5 ms) and spread (τ 30 ms) smooth the same way with per-sample
   coefficients derived from the sample rate in `prepare()`.

Per-channel output DC blockers (10 Hz, `kDcHz`) remove the preamp asymmetry's
DC term (`C1Chorus.cpp:307-317`).

## The single-intensity-knob law

One control — `Intensity` — scales the Chorus-mode LFO **rate (0.5→5 Hz) AND
depth together** (`applyParams`, `C1Chorus.cpp:170-190`;
`kChorusRateMinHz`/`kChorusRateMaxHz` `C1Chorus.h:165-166`). This is the
task-specified product law and a **deliberate deviation from the reference
unit**, which used separate intensity/rate controls — see Fidelity
provenance below.

## Modes: Chorus / Vibrato (the save contract)

`enum Mode { Chorus = 0, Vibrato = 1 }`, `kNumModes` 2 — append-only, ints
never renumbered; mode persisted as `c1ChorusMode`
(`C1Chorus.h:55-63`). **ZERO entry seeds**: a mode change re-aims smoothed
targets only, never re-seeds a dial. The mode selects WHICH dials drive the
LFO: Chorus = Intensity (single-knob law); Vibrato = `Vib Rate`
(`kVibRateMinHz`..`kVibRateMaxHz` 0.5–8 Hz) + `Vib Depth`. **Vibrato
dry-mute law**: `gateTarget_ = 0` hard-gates the dry path, smoothed over
τ 5 ms (`kGateTauSec`, "a few ms") so mode switches never click — this is
the repo's task law, not the reference unit's behavior. Both modes share ONE
signal path, so `resetModeDynamics()` is intentionally empty (no per-mode
dynamics to clear — contrast BbdChorus/JuneChorus, `C1Chorus.cpp:145-160`).
`setParamsFromState()` pre-syncs the mode latch so a restored Vibrato state
does NOT fire the live mode edge over saved values
(`C1Chorus.h:84-86`; the JuneChorus/BbdChorus precedent).

## Stereo spread law (the `keepWet` combine)

`stereoSpread` (0..1 **continuous**, **default 1**): 1 = hard-panned
**dry-LEFT / wet-RIGHT** render on a 2-channel buffer; 0 = summed dry+wet on
both channels. The stereo combine is NOT a plain pan
(`C1Chorus.cpp:288-320`):

```
keepWet = 1 − spreadSmooth_ · gateSmooth_
outL = dryLeg[0] + keepWet · wetLeg[0]
outR = wetLeg[1] + keepWet · dryLeg[1]
```

The dry-mute law **rides through the pan**: where the vibrato gate has
silenced a dry leg, its pan slot fills with the wet instead of going dead.
This is the 2026-12-17 dead-ear fix (`5fc8a22b`): the original combine
(`outL = dryLeg[0] + (1−spread)·wetLeg[0]`) left Vibrato at spread=1 with L
EXACTLY silent (measured RMS 0.000 while R carried the wet at 0.455) —
toggling spread in Vibrato collapsed the volume into one ear. The dry
itself is still fully muted at its source (`dryLeg = pre * gateSmooth_`,
untouched), so the vibrato dry-mute law is preserved.

Law interactions:

- **Chorus is BIT-IDENTICAL**: steady Chorus snaps `gateSmooth_` to exactly
  1.0f (reset law + smoother fixed point), so `keepWet` collapses to
  `1 − spreadSmooth_` exactly — the mode-0 digest pin
  `0xa21a69059a378731` is unchanged, the proof.
- **Spread is behaviorally INERT in Vibrato under this law (intended)**:
  with the gate at 0, `keepWet` is 1 regardless of spread — the wet rides
  every pan configuration and the toggle is exact by construction. The UI
  wave (`61429bf0`) therefore greys the Spread knob out in Vibrato mode.
- **Rejected alternative** (recorded in `5fc8a22b`): a wet-substitution
  formula was considered and rejected — it double-counts (+6 dB at vibrato
  spread=0) and fails the parity law; the `keepWet` scaling keeps every
  spread position level-correct.

A 1-channel buffer renders summed dry+wet — the spread is a stereo-buffer
behavior; the class has no `setLane` (it is channel-pair aware via
`buffer.getNumChannels()`, `C1Chorus.h:87-90`). The spread ramp smooths over
τ 30 ms. Consequence for tests: L/R-panning blocks must run in MONO chain
mode (`setStereoMode(false)`) — stereo chain mode hands the block 1 channel
per lane and the pan dies (the BbdChorus width law).

## Peak meter — REMOVED (2026-12-17 user ruling)

The original feature brief (a5310494) carried a preamp Peak-LED meter;
user decision 2026-12-17 ruled the C-1 block does NOT need it, and
`0b514c17` removed the whole feature cleanly: the engine peak-hold, the
`c1ChorusPeakMeterDb` ChainBlock atomic, the kind-scoped `"peak"` payload
field in `getMeterLevels`, the `MeterLevels` peak field + JSON parse,
`MeterStore::blockPeakId`, the `GrMeter` peak-scale parameterization
(restored to its pre-a5310494 state), the NodeView strip attach/resets, and
the `PeakLedTriggerLaw` test. **The audio path was never fed by the meter**,
so the digest pins were verified unchanged by the removal (mode0
`0xa21a69059a378731`, mode1 `0x3ad7f9bb2233f82a` at that point — the mode1
pin then moved in `5fc8a22b`, see below). The block simply has no meter
now; the pedal-panel icon retains a peak-LED **dot as artwork only**
(`61429bf0`).

## Five-carrier wiring map

A param of this kind must exist in all five places (house law):

1. **ChainItem (UI model)** — six `c1Chorus*` fields with defaults
   0.5/0.5/0.5/0.5/spread 1.0/mode 0 (`ChainState.h:385-390`);
   `parseItem` missing-key→factory-default fallbacks
   (`ChainState.cpp:407-417`; spread parses as a **continuous clamped 0..1
   fraction** — the old 0/1 detent quantization was REMOVED with the
   continuous-knob wave, `61429bf0`).
2. **ChainBlock (audio block)** — matching fields + the positional
   `c1ChorusParams()` funnel whose ORDER MUST MATCH `C1Chorus::Params`
   (`ChainBlock.h:1508-1530`); the engine member at `ChainBlock.h:2190`.
3. **ProcessorChain rows** — row fields (`ProcessorChain.cpp:2078-2084`),
   block→row sync (`:2530-2536`), row→ValueTree params
   (`:3064-3069`). Insert re-arm rides the LEVEL carrier (there is no
   `c1ChorusMix` param to re-arm, `ProcessorChain.cpp:493,542-548`).
4. **ProcessorState save/load** — `ProcessorState.cpp:490-495` (save) /
   `:1121-1127` (load, clamped; mode clamped to `kNumModes-1`).
5. **setBlockParam string carrier** — the runtime param path every UI
   control drives (e.g. the Spread knob, `NodeView.cpp:3019`); the
   dispatch/prepare arms are `Processor.cpp:1963-1964` (process) and
   `:899` (prepare) — an explicit branch BEFORE the Tremolo fallback, per
   the effects-map dispatch law. The carriers (`c1ChorusLevel`,
   `c1ChorusStereoSpread`) were NOT touched by the UI wave — display label
   and face only.

## UI surfaces

- **Gallery tile (tapA, 5-knob face)** — Gain / Intensity / Vib Depth /
  Vib Rate (0.5–8 Hz face, `scales::c1VibRateHz()`, `KnobScale.h:2171`) /
  Stereo Spread on a **continuous `%` face** (`scales::c1Spread()`,
  `KnobScale.h:2195` — identity 0..1 storage, fraction01 sibling convention;
  `EffectParams.cpp:401-424`; face size 5 at `EffectTile.cpp:327-328`; knob
  order is the position-map contract).
- **Node strip (8 knobs, one row)** — Mix / In / Out trio + the 5 continuous
  dials INCLUDING Spread (`c1ChorusStripSpecs`, `NodeView.cpp:3000-3022`;
  `kMaxKnobs` 8 in the single-row default layout — the delay/tremolo 8-knob
  precedent, `NodeView.cpp:3113-3118`). The tapA On/Off toggle hack is GONE
  (`61429bf0`); the resync path iterates the same table (build/resync/labels
  can't drift).
- **Mode-inactive grey-out (live)** — Chorus mode dims Vib Depth + Vib Rate
  (Vibrato-mode-only dials); Vibrato mode dims Intensity (the vibRate/vibDepth
  pair takes over) AND Spread (behaviorally inert under the `keepWet` law).
  Both faces: the node strip (`setEnabled(false)` + `theme::kDisabledOpacity`
  in `refreshModeLine` `NodeView.cpp:2139-2153` + the `rebuildStripKnobs`
  tail `:3404-3416` — the Germanium both-places rule) and the gallery tile
  (`EffectTile` syncKnobs, 0.35 alpha, the overdrive no-tone precedent;
  resyncs live on chain revision).
- **Gain rename (display-only)** — the strip + gallery knob labels and the
  Help text read "Gain"; the carrier `c1ChorusLevel` and the help KEY names
  are unchanged (no state/wiring churn).
- **Mode line + menu** — the active mode name via `C1Chorus::modeName()`
  (`NodeView.cpp:2137-2138`; the menu table `:4507-4508`).
- **Glyph — de-branded classic chorus-ensemble pedal panel** (`61429bf0`):
  `kC1Chorus`/`kC1ChorusNode` redrawn as a pedal-panel silhouette — rounded
  chassis, jack nubs at the top edge, a four-knob faceplate with the
  depth/rate linking bracket, a mono/stereo switch, a peak-LED dot (artwork
  only — there is no meter) and two footswitches; no vendor or product
  marks/lettering. The node variant simplifies to chassis + knob dots +
  bracket + footswitches for ~30px readability. Routed at `AudioIcon.h:101`
  /`:153`/`:213`; palette kind `kKindC1Chorus` reuses the JuneChorus colour
  (`NodeModel.cpp:54`). `AudioIcons.h` is hand-edited per the a5310494
  precedent (research/icons carries no c1Chorus.svg).
- **Add menu** — the 11th Modulation leaf, right after bbdChorus, with a
  dedicated help key `addEffectC1Chorus` (`AddMenuCategories.h:58`,
  `Help.h:106-107`); the UiTestbed inventory pin is `{2, 5, 7, 11, 3, 4, 2}`
  (`SelfTests.cpp:1403`) and the node palette pin 34
  (`node_model_tests.cpp:80-86`, old pin 33 recorded in-test).
- Help keys for all five knobs (the Spread copy follows the continuous knob —
  the On/Off wording is gone).

## Factory presets

Three rows in `presetFactoryTable("c1Chorus")` (`NodeView.cpp:6029-6050`,
each with `mix` 0.5):

| Row | Mode | Level | Intensity | Vib Depth | Vib Rate | Spread |
|---|---|---|---|---|---|---|
| Default | 0 | 0.50 | 0.50 | 0.5 | 0.50 | 1.0 |
| Classic | 0 | 0.50 | 0.25 | 0.3 | 0.40 | 1.0 |
| Ensemble | 0 | 0.50 | 0.85 | 0.6 | 0.55 | 0.0 |

The spread values (1/1/0) are valid continuous values as-is — the continuous-
knob wave required no factory-table change. The **Default row == the exact
fresh-insert NSDMI** (the 2026-12-15 default-row law; pinned by
`FactoryDefaultRowMatchesFreshInsert`), and the character rows are
pairwise-distinct in the 100%-wet audition regime
(`CharacterRowsPairwiseDistinct` — Ensemble peaks +1.36 dBFS under the
0.4-amplitude broadband stimulus). Classic = the subtle ensemble (low
intensity, spread ON); Ensemble = the wide wash (high intensity, spread
OFF) — `test/src/c1_chorus_tests.cpp:1025-1160`.

## Test battery (18 tests)

`test/src/c1_chorus_tests.cpp` (16 tests) + `test/src/c1_chorus_ceiling_tests.cpp`
(2 CPU tests, BENCHMARK tier — registered in `script/test-dsp.sh`), plus two
carrier round-trip tests appended to `test/src/effect_ui_scale_tests.cpp`
(`C1ChorusKnobsWrittenViaUiScaleSurviveResync`,
`C1ChorusFaceEndpointsLandOnStorageExtremes`). Since the first record the
battery traded one test for another: `PeakLedTriggerLaw` was removed with
the meter (`0b514c17`) and `SpreadToggleLevelParity` was added with the
dead-ear fix (`5fc8a22b`). Highlights:

- **Render-digest pins** (`ModeGoldenDigestPinned`,
  `c1_chorus_tests.cpp:1149-1200`): FNV-1a-64 over the interleaved
  (L, R) render — mode0-house-default `0xa21a69059a378731` (unchanged since
  the first pin AND through the meter removal — the Chorus bit-identical
  proof), mode1-vibrato **`0x565f78003e196243`** — a sanctioned re-baseline
  in `5fc8a22b`: the old pin `0x3ad7f9bb2233f82a` hashed the defective
  silent-left vibrato render; the new pin carries the wet on BOTH ears
  (rms 0.208 on L, was 0) with the dry still muted. Re-baseline only through
  the sanctioned protocol — explicit approval + commit body. A compile-time
  `static_assert` ties the digest table's size to `kNumModes` (the coverage
  law — plain C array, no tautological sizing).
- **Spread-toggle level parity** (`SpreadToggleLevelParity`,
  `c1_chorus_tests.cpp:952-1023`): the no-silent-ear inequality
  (`min(rmsL, rmsR) > 0.1·max`) in BOTH modes at BOTH spread ends — the
  check the defect failed — plus per-ear spread-toggle RMS parity: Vibrato
  pinned EXACT (1.0, toggle-inert by construction), Chorus pinned at the
  measured dry+wet comb-sum deltas L=1.14782 / R=1.27713 (house
  measure-then-pin).
- **24 corner extremes** (`CornerExtremesAreFinite`: 4 global corners +
  5 params × 2 extremes × 2 modes, `c1_chorus_tests.cpp:588-604`).
- **Block-size invariance** 32..4096 (`BlockSizeInvariance`).
- **Rate lifecycle** 44.1k/48k/96k/192k (`SampleRateLifecycle`) + the
  vibrato rate-invariance (rateScale) probe (`VibratoRateIsRateInvariant`).
- **Knob-liveness curve probes** — 21 positions (≥ 20 law) through the real
  `setBlockParam` carrier at factory defaults, fresh processor per position,
  BOTH channels measured (a wet-side knob cannot move L at spread=1) with
  `mode` armed first (vibDepth/vibRate are inert in Chorus mode BY DESIGN,
  `c1_chorus_tests.cpp:346-380`).
- **Vibrato dry-mute** (`VibratoMutesDry`, `:824` — reconciled to the
  one-sidedness-free law: at spread=1 Vibrato L carries the WET, not the
  dry; corrL == corrR, L/R level parity on a mono source, |corrL| below the
  dry's correlation — the mute still holds), **spread pan law**
  (`StereoSpreadLaw`, `:874`).
- **State round-trip bit-identical** (`StateRoundTripIsBitIdentical`).
- **CPU**: medians 4.42 µs (Chorus) / 4.29 µs (Vibrato) per 128-block
  @ 48 kHz (engine-level in-place protocol, median-of-3-passes-of-256,
  warm); cap `kC1ChorusCeilingUs` **13.5 µs** (3×-worst law: 3 × 4.42 =
  13.26 → 13.5, `c1_chorus_ceiling_tests.cpp:53`), guard
  `CpuGuardPerMode` skips on the 0.0 placeholder. The meter removal did not
  move the CPU numbers (the meter never fed the render).

## Fidelity provenance

**This page (and commit bodies only) is the sanctioned
measurement-provenance surface** — vendor/product/chip names may appear here
and nowhere else; shipped code stays de-branded by house law (2026-12-13):
every code comment describes FUNCTION, never provenance (`C1Chorus.h:6-9`),
and the internal designation is "C-1 Chorus". The `61429bf0` icon obeys the
same law: the pedal-panel silhouette is a layout homage with NO vendor or
product marks/lettering.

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
