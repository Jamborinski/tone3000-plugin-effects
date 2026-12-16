---
type: "Systems"
title: "Phaser — 4-mode allpass-chain modulation effect"
description: "The EffectKind::Phaser block: a serial allpass-chain phaser with four modes (Classic/Deep/Modern/Drift), bipolar feedback with noon=purest notches, exponential log sweep, control-rate coefficient rebuild with a slew-limited per-sample glide (no τ in the loop feed), the corrected stability envelope, the five-carrier wiring, the Default+6 preset table, and the full verification battery (37 tests, golden digests, 5 negative-controlled guards, stability proofs) from the 2026-12-15 wave."
tags: [effects, phaser, modulation, dsp, allpass, mode-wave, presets]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-15T23:48:46.680Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-cbd3907558c215ba32042d82
    resource: repo://plugin/include/effects/phaser/Phaser.h
  - id: openwiki-source-6752cfbc45f821a43348ab1a
    resource: repo://plugin/src/effects/phaser/Phaser.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-34a79a04e9ddbb2ab43b3d18
    resource: repo://test/src/effect_ui_scale_tests.cpp
  - id: openwiki-source-9ba8f568287a9cb8a62e409d
    resource: repo://test/src/phaser_tests.cpp
generated: { by: "pi", at: "2026-12-15T23:48:46.680Z" }
---

# Phaser — 4-mode allpass-chain modulation effect

`EffectKind::Phaser` (kind string `"phaser"`) is the 31st effect kind,
appended at the END of the append-only enum (`plugin/include/ChainBlock.h:60`,
after `Vibrato`) — the 32nd AddMenu leaf, the 9th entry of the Modulation
category (`plugin/ui/core/AddMenuCategories.h`, dedicated
`addEffectPhaser` help key). The engine is
`plugin/include/effects/phaser/Phaser.h` +
`plugin/src/effects/phaser/Phaser.cpp` (+ `PhDenormals.hpp`, the
unique-prefix FTZ|DAZ copy — the VDenormals/PhDenormals name collision is a
house law). It implements the user-approved 2026-12-15 design: a classic
4/6-section allpass-chain phaser with a **bipolar** feedback law, a
4-mode character axis under the standard mode-wave contract, and a
wet-only output (`latencySamples() == 0`, `kWetGain` pattern, no engine
bypass/Mix — the block-level Mix defaults to 100% via the fully-wet kind
list in `ProcessorChain.cpp` addEffectBlock, per user ruling).

## Engine architecture

Per-sample core (per side; `Phaser.cpp`):

```
l(n)      = per-mode LFO ∈ [−1,1]
fc_s(n)   = clamp(center_s · 2^(depthEff · depthOct · l(n)),
                  kPhaserFcFloorHz, fcCeilEff)
center_s  = geometricCenter · 2^((s/(S−1) − 0.5) · staggerOct)   (log stagger)
a_s       = (t − 1)/(t + 1),  t = tan(π · fc_s / fs)              (:286-291)
s[n]      = x[n] + fb · v[n−1]        (1-sample-delayed recirculation,
                                        RAW pre-DC feedback tap, :322-323/:337)
v[n]      = AP_S(s[n]; a_1..a_S)      (serial cascade, y = a·x + x1 − a·y1,
                                        per-side state {x1, y1})
wet[n]    = kWetGain · 0.5 · (x[n] + v[n])                        (:340)
```

The parallel blend gives **full nulls where the cascade phase reaches π**
and resonant peaks away from them — the defining phaser signature. Output
chain: June-law DC block (`out = in − inPrev + (0.999 − kPhaserDcCutoff·0.4)·outPrev`,
`kPhaserDcCutoff = 0.01`, `:343-349`) → `isfinite ? jlimit(−10,10) : 0`.
Guards: FTZ|DAZ `ScopedFlushDenormals` first statement of `process`
(`:352`); front-door per-channel non-finite INPUT guard (`:379-381`,
`:397`) — an allpass recursion latches NaN permanently, so non-finite
input samples are replaced with 0 before they touch state.

**Stereo/lane law** (mirrors Vibrato exactly): a 2-channel buffer is a
MONO-CHAIN — the channel average drives both sides, side B's LFO phase
offset by `kPhaserSideOffsetCycles = 0.25` (π/2, `:189`, `:186`,
`:371-390`) for width; a 1-channel buffer uses the lane via `setLane`
(`:392-408`).

**Coefficient pipeline (the τ ban):** every constant is a named tunable in
`Phaser.h` with its measured rationale. Coefficients rebuild at CONTROL
RATE — `kPhaserCoefRebuildDiv = 64` samples per side (`:201`, one wavetable
lookup + S×(exp2/tan/div) amortized) — and glide per-sample through a PURE
SLEW LIMITER (`aCur += jlimit(±kPhaserMaxCoefStep, aTarget − aCur)`,
`kPhaserMaxCoefStep = 4.0e-3` (`:208`, `:305-312`), endpoint snap < 1e-6).
**No one-pole τ anywhere in the loop feed** — the standing rule
(`docs/agents/dsp-invariants.md`); control-path glides are the house
pattern (June/UniMod precedent). The Drift S&H smoothing (`:255-257`) is
modulation-path only.

**LFO system:** per-mode waveform (Classic/Deep: sine via the in-tree
wavetable; Modern: triangle; Drift: xorshift32 sample-and-hold redrawn at
rate/`kPhaserRedrawDiv = 4.0` (`:195`) with a slew-limited approach, fixed
side-distinct seeds, deterministic reset). The LFO phase accumulator is
CONTINUOUS across mode edges — that is the click-free mechanism (see mode
wave below).

## Mode axis (the save contract)

`enum Mode { kClassic = 0, kDeep = 1, kModern = 2, kDrift = 3 }` with
`kNumModes = 4` and `modeName()` = {"Classic", "Deep", "Modern", "Drift"} +
jlimit clamp (`Phaser.h:74-87`). Append-only: every load-path clamp is
symbolic over `kNumModes` (`ProcessorState.cpp`, `ChainState.cpp`,
`ProcessorChain.cpp` setter). `Params` field order is positional-packer
order with **mode LAST** (`rate, depth, feedback, tone, mode`;
`Phaser.h:93-103`, NSDMI `0.5 / 0.55 / 0.5 / 0.6 / 0`).

## Parameter laws

- **Rate**: two-segment log face→Hz, `kPhaserRateMinHz/NoonHz/MaxHz =
  0.05/0.5/5.0` (`:159-163`), times the per-mode rate scale
  {1.0, 0.6, 2.5, 1.0} — Deep sweeps 0.03–3 Hz, Modern 0.125–12.5 Hz.
  KnobScale `phaserRate` mirrors the law WITH explicit `toStored/fromStored`
  (the ui-wiring contract).
- **Depth**: `depthEff = max(userDepth, modeDepthFloor)` — a WHOLE-TERM
  select (the zero-seed law: never multiply-by-0). Even at face 0 the sweep
  keeps alive under the per-mode floor (`DepthFloorSweepStaysAlive`).
- **Feedback (bipolar — the signature ruling)**: `fb = (2·face − 1)·0.9`
  (`:66-69`); noon 0.5 → 0 = purest notches, up → resonant ring, down →
  peak/inversion character. Hard-capped ±0.9.
- **Tone (high = BRIGHTER)**: the sweep CEILING law
  `fcCeilEff = kPhaserToneFloorHz · (modeFcMax / kPhaserToneFloorHz)^toneEff`
  with `kPhaserToneFloorHz = 800` (`:167-173`) — direction verified by
  measurement (the June tone law), not assumed.
- **Sweep shape**: exponential (log) in fc, per-section geometric stagger.

## Mode DSP laws + floor/ceiling constants

Per-mode constant tables in `Phaser.h` (`kModeSections[4] = {4, 6, 4, 6}`
at `:226` plus the rate-scale / fc-range / stagger / depth-octave /
depth-floor tables):

| Mode | S | LFO | rateScale | fc range (Hz) | stagger (oct) | depthOct | depthFloor |
|---|---|---|---|---|---|---|---|
| 0 Classic | 4 | sine | 1.0 | 200–2400 | 1.2 | ±1.25 | 0.35 |
| 1 Deep | 6 | sine | 0.6 | 160–1600 | 0.9 | ±1.00 | 0.50 |
| 2 Modern | 4 | triangle | 2.5 | 160–6000 | 1.6 | ±2.25 | 0.45 |
| 3 Drift | 6 | S&H @ rate/4 | 1.0 | 180–3600 | 1.2 | ±1.75 | 0.45 |

Global floors: `kPhaserFcFloorHz = 160` (`:166`), coefficient clamp
`|a| ≤ 0.99` (belt-and-suspenders — with the 160 Hz floor it never binds at
≤ 96 kHz; at 192 kHz it compresses the LF extreme, documented in-header).

**Mode-wave mechanics** (the four contracts):
- `lastMode_` latch: `setParams` computes targets, fires a live edge only
  on a real mode change → `resetModeDynamics()` clears MODE-GATED state
  (engagement ramps re-arm, Drift PRNG re-seeds with the first hold drawn
  immediately, mode scalars re-target) and never touches the LFO phase or
  the control smoothers (`:158-172`).
- Per-section engagement ramps: when a mode change swaps the section count
  (4↔6), entering sections ramp 0→1 over `kPhaserSectionTauSec = 0.006`
  (`:214`, `:296-303`) — the ramp multiplies the section's OUTPUT-side
  contribution, keeping the recursion itself τ-free — with epsilon endpoint
  snaps so settled renders are bit-clean.
- Control scalars glide at the house 5 ms rate; `setParamsFromState` is the
  NON-LATCHING restore path (prepare-idempotent, restore never fires a
  live edge — pinned by `RestoreNeverFiresModeEdge`).
- `reset()` (`:78-125`) is the COLD SNAP: LFO phases → 0, PRNG re-seeded,
  allpass memories cleared, engagement ramps snapped to the restored mode's
  targets, smoothed controls = targets.

## Stability

- Every section is a real-coefficient allpass: |H(ω)| ≡ 1, pole at −a with
  |a| < 1 by construction (t > 0 for fc ∈ (0, fs/2)); the `|a| ≤ 0.99`
  clamp is a hard backstop.
- The feedback loop traverses fb · A · z⁻¹ ⇒ loop magnitude = |fb| ≤ 0.9 <
  1 at EVERY parameter extreme ⇒ BIBO stable in all modes.
- DC loop gain = fb < 1 (allpass unity at DC) — no ratchet (the June law).
- Output envelope: |wet| ≤ |x|max/(1−|fb|) = **5.0** at |fb| = 0.9 with
  |x|max = 0.5 (`Phaser.h:44` — the CORRECTED bound; the earlier
  "5.5·|x|" framing was algebraically unsound and was re-derived during
  review).
- Measured: sustained-feedback-train peak **2.881** vs the < 8.0 gate
  (≈ 4.4σ of the AR(1)-pole-0.9 noise statistic — consistent with the
  envelope); energy-growth slope **−0.00092288 /s** over a 12 s cleared-
  probe tail (Deep, fb max) — the ring decays to silence; knob-grid peak
  **−3.0 dBFS** (0.7044) vs the 0.891 ceiling; worst per-sample Δa
  **0.004** = `kPhaserMaxCoefStep` exactly (the limiter saturating at the
  fastest sweep — `CoefSlewStepCoversWorstCaseSweep`).

## Carriers, registration, UI

Five carriers + both whitelists (the standard chain):
`ChainBlock.h` — enum `:60`, kind strings `:91`/`:124` (both directions),
param fields with defaults == engine NSDMI (`:1175-1179`), positional
packer `phaserParams()` (mode last), engine member `Phaser phaser;`
(`:2122`), `setLane` in the spread family; `ProcessorChain.cpp` — BlockRow
defaults, block↔row copy, ValueTree push, `setBlockParam` setter (continuous
jlimit(0,1) + packer re-apply; mode clamped symbolically), BOTH whitelists
(`isEffectParam` = the 4 continuous knobs; `isDiscreteEffect` = phaserMode
ONLY), fully-wet insert list; `Processor.cpp` — `prepare` arm adjacent to
Vibrato's + dispatch branch at `:1939` BEFORE the bare-else Tremolo
fallback (the fallback trap); `ProcessorState.cpp` — save/load with
symbolic `jlimit` + factory fallback, restore via `setParamsFromState`;
`ChainState.h/.cpp` — fields + clamped parse reads (same defaults).

UI: dedicated help-key block (addEffectPhaser, effectPhaser, phaserMode,
phaserRate, phaserDepth, phaserFeedback, phaserTone — real units in prose +
the StudioDelay "Phase"-mode disambiguation); pre-existing icons
(`phaser.svg`/`node/phaser.svg`, `kPhaser`/`kPhaserNode`) wired at all
sites; node color = the modulation blue (96, 148, 238) matching Vibrato
(`NodeModel.cpp` `kKindPhaser`); gallery tile 4 knobs
(`EffectTile` numParams_ = 4, title "Phaser"); node strip: mode line +
display-only 2-column FAMILY MENU — **{"Sweeps": {Classic, Modern},
{"Characters": {Deep, Drift}}** (the JuneChorus family-menu pattern;
`makeItem` carries true mode ints so the save contract never moves);
preset-bar reveal JOINS the second-chain list (the reveal law — never a
first-chain final-else); KnobScales: `phaserRate` two-segment-log Hz with
toStored/fromStored, `phaserFeedback` bipolar-face (noon 0.5 = 0), depth/
tone fraction laws. Sweep companion: `T3K_SWEEP_KIND_TEST(Phaser)` with
the intModeAxis KindSpec (modeCount 4, renderLen 96000) + `applyModeField`
branch.

## Factory presets

`presetFactoryTable("phaser")` (NodeView.cpp phaser branch — locate by
symbol; anchors move with kind additions): **seven rows, all carrying all
5 kind params with phaserMode FIRST** (the capture law), mirrored verbatim
in `test/src/phaser_tests.cpp` `FactoryPresetsApplyAndRender` (7 rows,
`PresetStoreRoundTrip` asserts 7):

| row | mode | rate | depth | feedback | tone |
|---|---|---|---|---|---|
| **Default** | 0 | 0.50 | 0.55 | 0.50 | 0.60 |
| Shimmer | 0 | 0.25 | 0.35 | 0.50 | 0.50 |
| Slow Swirl | 0 | 0.45 | 0.60 | 0.58 | 0.55 |
| Deep Notch | 1 | 0.40 | 0.70 | 0.68 | 0.45 |
| Reso Peak | 1 | 0.55 | 0.50 | 0.92 | 0.60 |
| Fast Wide | 2 | 0.70 | 0.75 | 0.62 | 0.65 |
| Random Drift | 3 | 0.50 | 0.60 | 0.56 | 0.50 |

The **Default** row is the 2026-12-15 Default-row law: byte-exact to the
fresh-insert NSDMI — one click returns the block to its exact fresh state;
applying presets never writes to the store. `presetCapture` records the
same key order (mode first); the store file is `phaserPresets.json` via
`t3k::presets::Store`. Pairwise character distinctness (≥ 0.10 nrmsd at
100% wet, measured min 0.26) EXCLUDES index 0 with an in-test rationale —
a defaults row is legitimately close to gentle character rows.

## Level law: no trim table

Measured per-mode engine RMS at factory dials (house continuous reference,
wet-only, real processor, cycle-aligned windows): spread **1.82 dB ≤ 3 dB**
⇒ NO `kPhaserModeTrimDb` table ships; the law is pinned instead by
`PhaserLevelTest.LevelLawAcrossAllFourModes`. The documented fix path (if a
future re-measure exceeds ±3 dB): the `kJuneChorusModeTrimDb` idiom —
wrapper-side `LinearSmoothedValue` trims, entries 0.0f or ≤ −3 dB only,
post-engine/pre-mix. Known character note: **Reso Peak is the loudest row**
(rms 0.241 vs ~0.157 typical) — headroom watch on hot inputs.

## Verification battery

`test/src/phaser_tests.cpp` — **36 TESTs / 7 suites** (+ `PhaserRateScale`
in `effect_ui_scale_tests.cpp` = 37 Phaser-related; full-gate context:
1938 tests, 6 shards, 0 failures):

- **PhaserTest (4)**: `WetIsNonSilentAndFinite` (+ latency 0),
  `DepthFloorSweepStaysAlive`, `RateChangesTheWet`, `FamilyMetricSubstitution`
  (the phase-effect metric-substitution law: click-index/6σ INFO-ONLY;
  pinned instead — amplitude-invariance across {0.25,0.5,0.75,1.0},
  no-impulse max|delta| < 8× jump-RMS, interior==full jump-RMS ≤ 10%).
- **PhaserSweepTest (4)**: Rate/Depth/Feedback/Tone liveness gates.
- **PhaserModeTest (8)**: `GoldenDigestPinnedAllFourModes` (FNV-1a over raw
  float bytes, fixed-seed stimulus, factory dials: Classic `0xF3BFC817`,
  Deep `0x5009E2C4`, Modern `0xB831F855`, Drift `0x5E130B9E`),
  `DigestSurvivesModeChurn` (cycle all four modes + reset → bit-identical),
  `AllModesPairwiseDistinct` (≥ 0.05 nrmsd on BOTH raised-dial and
  clean-canvas probes at 100% wet, bursts AND sustained — measured floors
  raised 0.6553 / clean-sustained 0.1043 / clean-burst 0.0567, worst pair
  Deep-vs-Drift), `AllModesAreBoundedAndFinite` (incl. ±max bipolar
  feedback), `ModeClampAndNames`, `ModeChangeNeverSeedsKnobs`,
  `ModeChangeIsClickFree` (ALL 12 ordered mode pairs, worst maxJump
  **0.0222** Drift→Modern vs the 0.5 gate), `RestoreNeverFiresModeEdge`.
- **PhaserChainTest (7)** — real `TONE3000Processor` + `setBlockParam`
  (never the raw engine): `FreshBlockCarriesDefaultsAndEveryParamAccepted`
  (incl. the fully-wet `params.mix == 1.0` pin), `EveryKnobIsLiveThroughCarrier`,
  `ModeTransitionNeverSeedsKnobsThroughCarrier`,
  `KnobGridPeakStaysBelowNoClipCeiling` (4 knobs × 4 modes × {0,.5,1}),
  `FactoryPresetsApplyAndRender` (verbatim rows @ 100% wet, pairwise ≥ 0.10
  with Default excluded, min 0.2600), `PresetStoreRoundTrip`,
  `ParamsAndModePersistThroughARealSaveRestoreCycle`.
- **PhaserStabilityTest (7)**: `SampleRateBlockLaneGrid` (44.1/48/96 kHz ×
  blocks 32–2048 × 3 lane shapes at ±max fb), `EnergyGrowthSlopeHarness`
  (cleared probe buffers — the 1e37 garbage class), `SustainedFeedbackTrainPeak`,
  `NonFiniteInputGuarded` (+ post-garbage liveness), `SilenceInSilenceOut`,
  `ColdStartDeterminism` (setParams before prepare),
  `CoefSlewStepCoversWorstCaseSweep`.
- **PhaserGuardTest (5, EACH with a negative control)**:
  `FeedbackPositiveResonates` (ring 8.2× vs noon-0),
  `DeepNotchesDenserThanClassic` (comb-probe depth 6.1 dB deeper),
  `ModernSweepsWiderThanDeep`, `DriftWandersNonPeriodic` (15× aperiodic
  envelope reversals), `StaticBodyBurstGuard` (notches from sample 1 —
  first-burst rms 0.27510; the dry-path control must FAIL the > 0.02
  mean|wet−in| gate with 0.00000).
- **PhaserLevelTest (1)**: `LevelLawAcrossAllFourModes`.
- UiTestbed: `PhaserStripShowsPresetBar` pin (SelfTests.cpp:6108) + the
  palette/leaf-count pins re-cut 31→32 (node_model_tests.cpp:83, old pin
  recorded in comment).

## Future waves

- All engine constants are FIRST-AUDITION values pending the user's
  Windows audition — mode tables, the 6 character dials, `kWetGain = 1.0`,
  `kPhaserToneFloorHz = 800` are the tuning surface; tuning rounds steer
  the same worker lineage.
- If a future re-measure pushes mode level spread over ±3 dB, the trim
  path is documented (Level law section) — entries surgical only.
- Reso Peak headroom: consider a row-level note or engine makeup if hot
  inputs clip in the user's regime (measure first).
