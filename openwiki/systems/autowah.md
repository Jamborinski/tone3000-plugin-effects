---
type: "Systems"
title: "AutoWah — 4-mode envelope-filter (auto-wah) effect"
description: "The EffectKind::AutoWah block: a Cytomic-TPT-SVF envelope filter with a SpringReverb-derived detector behind a 150 Hz high-pass, the LOG sensitivity drive law (kAwSensDrive 52 / kAwSensLogGain 0.40) that replaced the dead linear drive, four modes (Vowel/Throat/Quack/Swell) × Up/Down Direction, the Quack-default + Mix-100% audition rulings, the CycleToggle direction control with its preset-bar shift, the 6-row factory table, and the 40-test verification battery from the 2026-12-15 wave."
tags: [effects, autowah, envelope-filter, modulation, dsp, svf, mode-wave, presets]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-16T05:45:50.909Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-4a07dd0559df5487af8b9403
    resource: repo://plugin/include/effects/autowah/AutoWah.h
  - id: openwiki-source-37c8e9da991dfb3f8831f710
    resource: repo://plugin/src/effects/autowah/AutoWah.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
generated: { by: "unknown", at: "2026-12-16T05:45:50.909Z" }
---

# AutoWah — 4-mode envelope-filter (auto-wah) effect

`EffectKind::AutoWah` (kind string `"autowah"`) is the 32nd effect kind,
appended at the END of the append-only enum (`plugin/include/ChainBlock.h:61`,
after `Phaser`) — the 33rd AddMenu leaf, the 10th entry of the Modulation
category (`plugin/ui/core/AddMenuCategories.h:62`, dedicated
`addEffectAutoWah` help key). The engine is
`plugin/include/effects/autowah/AutoWah.h` +
`plugin/src/effects/autowah/AutoWah.cpp` (+ `AWDenormals.hpp`, the
unique-prefix FTZ|DAZ copy — the house denormals-name law). It implements
the 2026-12-15 user-approved design: an envelope-driven resonant SVF wah
with a **log** drive law, a 4-mode character axis + a separate Direction
axis under the standard mode-wave contract, and a wet-only output
(`latencySamples() == 0`, `kWetGain = 1.0` pattern, no engine
bypass/Mix — the block-level Mix starts at 100% via the fully-wet kind list
in `ProcessorChain.cpp` addEffectBlock `:457`, per the user's 2026-12-15
audition ruling that SUPERSEDED an earlier same-day 85% ruling).

## Engine architecture

Per-sample core (per side; `AutoWah.cpp`):

```
raw     = 0.5 * (L + R)                        (mono-chain average)
hp      = detHpCoef_ * (detHpOut_ + raw - detHpIn_)   (150 Hz one-pole HP,
                                                 feedforward form, :310)
env     = envelope detector on |rectify(hp)|   (SpringReverb-derived,
                                                 attack/release smoothed)
pos     = clamp01(kAwSensLogGain * ln(1 + env * kAwSensDrive * sens))
                                                 (the LOG drive law, :217-244)
fc      = minFreq * (maxFreq/minFreq)^pos       (log sweep, glided)
tap     = kModeTapBp[m]*BP + kModeTapLp[m]*LP   (Cytomic TPT SVF, per side)
out     = kWetGain * smoothMakeup_ * tanh(kAwTanhMakeup * tap)   (:236)
```

The **150 Hz detector high-pass** (`kAwDetectorHpHz = 150.0`, `AutoWah.h:251`,
coefficient built in `prepare` at `AutoWah.cpp:45-46`) is the user's
first-audition law: low E/A strings must not over-trigger the sweep. Order
is fixed: raw mono average → HP → rectify → envelope (the lane caller passes
RAW in).

The **log drive law** is the dead-zone fix of the wave: the original linear
`pos = clamp01(3.0 * env * sens)` measured 0.10/0.20/0.39/0.98 octave spans
at amp 0.05/0.1/0.2/0.5 — inaudible below a hot pick. No linear gain fixes
both ends (the quiet:hot envelope ratio is 5×), so the drive is
`pos = clamp01(kAwSensLogGain * ln(1 + env * kAwSensDrive * sens))` with
`kAwSensDrive = 52.0` (`:239`) and `kAwSensLogGain = 0.40` (`:244`) — the
PAIR is the law. Measured after: 0.50/0.83/1.20/1.74 oct at the same amps,
zero cutoff-clamp at playing level; the quiet-end small-signal gain is
`kAwSensLogGain * kAwSensDrive ≈ 20.9` (vs 1.8 linear). Pinned by
`AutoWahGuardTest.QuietLevelAudibility` (fc-span gate 0.34 oct at a quiet
stimulus + a sens-0 dead-control + a sens ladder).

The **output stage** drives the makeup INTO the clipper —
`out = kWetGain * smoothMakeup_ * tanh(kAwTanhMakeup * tap)` with
`kAwTanhMakeup = 1.6` (`:255`). DEVIATION RECORD (`AutoWah.cpp:222-228`):
the user-note literal order (tanh first, then ×1.6) was MEASURED to break
the −1 dBFS knob-grid ceiling (worst 0.9839 vs 0.891); by house
law-precedence the makeup rides inside the tanh (small-signal gain identical,
tanh(x) ≈ x). Guards: FTZ|DAZ `ScopedFlushDenormals` first statement of
`process`; front-door per-channel non-finite INPUT guard; fc clamp
`[20 Hz, 0.45·fs]` keeps the TPT `g = tan(pi·fc/fs)` finite
(`kAwFcFloorHz`/`kAwFcCeilFrac`, `AutoWah.h:298-300`).

**Stereo/lane law** (the Phaser/Vibrato mono-chain pattern): a 2-channel
buffer is a MONO-CHAIN — the channel average drives ONE envelope + ONE
cutoff; each channel's own signal runs its OWN SVF; the two wet renders come
out on L/R. A 1-channel buffer uses the lane via `setLane`.

## Mode axis + Direction axis (the save contract)

`enum Mode { kVowel = 0, kThroat = 1, kQuack = 2, kSwell = 3 }` with
`kNumModes = 4` and `modeName()` = {"Vowel", "Throat", "Quack", "Swell"} +
jlimit clamp (`AutoWah.h:107-122`). Append-only: the mode INTS are the save
contract and NEVER move; every load-path clamp is symbolic over
`kNumModes`. The **default VALUE is kQuack** (the user's 2026-12-15 audition
ruling after the autowah4 build — `AutoWah.h:167`, mirrored in every carrier;
only the default value changed, not the ints). Direction is a SEPARATE
discrete int axis appended after mode: `kDirectionUp = 0 / kDirectionDown =
1` (`AutoWah.h:126-131`). `Params` field order is positional-packer order
with mode then direction LAST (`AutoWah.h:152-168`; the ChainBlock.h packer
order must match).

The **zero-seed law**: no knob is ever re-seeded on a mode or direction
change — all character comes from the mode table (output tap, Q
floor/ceiling, resting-cutoff floor, release floor, wet makeup) via
whole-term selects. The cold engine member seeds (`mode_`/`lastMode_`) stay
on the Vowel face on purpose: a kQuack cold seed would turn the first
`setParams(mode=0)` into a live mode edge, breaking the mode-0
bit-identity law (`AutoWah.h:330-336` comment; setParams always precedes
process on every real path).

## Parameter laws + first-audition defaults

All knobs store 0..1; the skewed (log) faces map through the SAME
single-segment log law as their KnobScale faces (`AutoWahSkewedFaces` pins
the round-trip):

- **Sensitivity**: the log drive law above; face 0.60 default (sens 0 =
  fully dead — the pinned negative control).
- **Attack**: 1..100 ms log, default 0.5 = 10 ms (the user's pick-transient
  law).
- **Release**: 20..800 ms log, default 0.4621316888892222 = 110 ms (the
  user's funk-16th-note reset law; was 160).
- **Min/Max Freq**: 120..1200 / 800..5000 Hz log, defaults
  0.4259687322722811 = 320 Hz / 0.6431664947275296 = 2600 Hz (the user's
  guitar-midrange vowel window; were 300/2400). The knob RANGES stay wide —
  the user's numbers are DEFAULTS, not clamp limits.
- **Resonance (Q)**: 0.7..12 log, default 0.7560699358096267 = 6.0 (the
  user's quack center; was 4.5). Throat Q ceiling `kAwThroatQCeil = 6.0`
  (`AutoWah.h:261`); Vowel Q floor ~2.

## Mode DSP laws + per-mode tables

Per-mode constant tables in `AutoWah.h`: output taps
`kModeTapBp = {1, 0, 0.7, 0}` / `kModeTapLp = {0, 1, 0.3, 1}` (`:273-274`) —
Vowel pure bandpass (the classic vowel cry), Throat pure lowpass (the dark
vocal-cord feel, Q capped 6), Quack BP-dominant 0.7/0.3 blend over a resting-
cutoff floor (the static funk cluck; moved off the old ~50/50 blend which
measured dark), Swell lowpass + always-on release floor (the auto-bloom).
Wet makeup `kModeWetMakeup = {2.4, 1.0, 1.9, 1.0}` (`:295-296`).

**Mode-wave mechanics** (the four contracts, Phaser/Vibrato pattern):
`lastMode_` latch fires a live edge only on a real mode change →
`resetModeDynamics()` clears mode-gated state, never the envelope/SVF
signal memories; control scalars glide at the house 5 ms rate;
`setParamsFromState` is the NON-LATCHING restore path (restore never fires a
live edge — pinned by `RestoreNeverFiresModeEdge`); `reset()` is the COLD
SNAP. Direction changes glide engine-side (no click) and move no knob.

## Level law: engine-side makeup, no wrapper trim

Measured per-mode engine RMS at factory dials (house continuous reference,
wet-only, real processor, mix 1.0): the log-drive re-measure put the modes
at Vowel −37.70 / Throat −25.73 / Quack −35.06 / Swell −25.81 dBFS (spread
11.97 — over the ±3 dB law), so `kModeWetMakeup` went to {2.4, 1.0, 1.9,
1.0} (Vowel +7.60 dB BP-skirt loss; Quack +5.58; Throat/Swell 1.0 — their
Resonance=0 grid corner already sits at 0.8435 of the 0.891 ceiling, NO
makeup headroom). Post-trim: **Vowel −30.10 / Throat −25.73 / Quack −29.49 /
Swell −25.81 dBFS**, mean −27.78, max deviation 2.32 dB (spread 4.37) —
pinned by `AutoWahLevelTest.LevelLawAcrossAllFourModes`. Fix path if a
future re-measure exceeds ±3 dB: ENGINE-side `kModeWetMakeup` first (smoothed
on the engage ramp), never a positive wrapper trim.

## Carriers, registration, UI

Five carriers + both whitelists (the standard chain), all re-synced to the
Quack default in one pass (the drift trap): `ChainBlock.h` — enum `:61`,
kind strings `:93`/`:127`, param fields with defaults == engine NSDMI
(`:1188-1208`, `autoWahMode = 2` at `:1202`), positional packer (mode then
direction last); `ProcessorChain.cpp` — BlockRow defaults (`:2046`),
block↔row copy, ValueTree push, `setBlockParam` setter branches
(`:4564-4590`, symbolic jlimits), BOTH whitelists (`isEffectParam` = the 6
continuous knobs at `:3742`; `isDiscreteEffect` = autowahMode +
autowahDirection at `:3759`), fully-wet insert list (`:457`);
`ProcessorState.cpp` — save `:466` / load fallback `:1072` (fallback = 2,
symbolic clamp); `ChainState.h:360` / `ChainState.cpp:380-382` — fields +
clamped parse reads (fallback = 2).

UI: dedicated help-key block (`addEffectAutoWah`, `effectAutoWah`,
autowahMode/Direction/Sensitivity/Attack/Release/MinFreq/MaxFreq/Resonance);
node color = wah-gold (240, 178, 46) (`NodeModel.cpp:44` `kKindAutoWah`),
palette slot p[23]; gallery tile 6 knobs (Sens/Attack/Release/Min/Max/Res —
`EffectParams.cpp:310-330`; Direction does NOT live in the gallery face);
node strip: mode line = the ACTIVE MODE NAME ONLY ("Quack" — the direction
half was retired onto the cycle), mode menu = the single-column family entry
(`NodeView.cpp:382`), preset-bar reveal JOINS the second-chain list (the
reveal law), 6-row factory table below.

**The direction control is a `CycleToggle`** (the house momentary segmented
cycler — single hit target, click = next cell, NOT a per-cell toggle),
wired with the StudioComp latency recipe in the `k == "autowah"` branch
(`NodeView.cpp:2162`): refreshModeLine owns the resync-on-every-refresh
(`setSelected(dirCell)` + help text + a11y `setButtonText("Direction: " +
labels()[cell])` + `onCycle → setBlockParam("autowahDirection", cell)`), so
a restore/revision can't stale the highlight. The cycle sits between the
mode button and the preset bar because **AutoWah joins the preset-bar shift
list** (`NodeView.cpp:3522-3523`: `px += awDirToggle().preferredWidth() +
6` — the one content-sized entry; the fixed 44-px siblings are TextButton
slots). Without the shift the cycle landed ON the Presets button (the
user's autowah6 screenshot); the overlap regression is pinned by bounding-box
intersection expects in the UiTestbed cycle selftest.

## Factory presets

`presetFactoryTable("autowah")` (`NodeView.cpp:5741` — locate by symbol;
anchors move with kind additions): **six rows, all carrying all 8 kind
params with autowahMode FIRST + autowahDirection SECOND** (the capture
law), mirrored verbatim in `test/src/autowah_tests.cpp`
`FactoryPresetsApplyAndRender` / `PresetStoreRoundTrip`:

| row | mode | dir | sens | atk | rel | minF | maxF | res |
|---|---|---|---|---|---|---|---|---|
| **Default** | 2 | 0 | 0.60 | 0.50 | 0.4621 | 0.4260 | 0.6432 | 0.7561 |
| Funk Swell | 0 | 0 | 0.55 | 0.50 | 0.625 | 0.35 | 0.65 | 0.62 |
| Talker | 0 | 0 | 0.85 | 0.35 | 0.25 | 0.40 | 0.60 | 0.68 |
| Deep Dive | 1 | 1 | 0.50 | 0.60 | 0.85 | 0.25 | 0.35 | 0.45 |
| Static Quack | 2 | 0 | 0.60 | 0.40 | 0.30 | 0.30 | 0.55 | 0.72 |
| Cathedral Bloom | 3 | 0 | 0.65 | 0.65 | 0.90 | 0.45 | 0.85 | 0.50 |

The **Default** row is the 2026-12-15 Default-row law: byte-exact to the
fresh-insert NSDMI (mode 2 = Quack since the default ruling) — one click
returns the block to its exact fresh state; applying presets never writes to
the store. Pairwise character distinctness (≥ 0.10 nrmsd at 100% wet)
EXCLUDES the Default row with an in-test rationale.

## Verification battery

`test/src/autowah_tests.cpp` — **39 TESTs / 7 suites** (+
`AutoWahSkewedFaces` in `effect_ui_scale_tests.cpp:1515` = 40 AutoWah-
related; full-gate context: 1980 tests, 6 shards, 0 failures):

- **AutoWahTest (4)**: `WetIsNonSilentAndFinite` (+ latency 0),
  `SensitivityFloorSweepStaysAlive`, `SensitivityChangesTheWet`,
  `FamilyMetricSubstitution` (the phase-effect metric-substitution law:
  click-index/6σ INFO-ONLY for envelope kinds; pinned instead by amplitude-
  invariance + jump-RMS gates).
- **AutoWahSweepTest (6)**: Sensitivity/Attack/Release/MinFreq/MaxFreq/
  Resonance liveness gates.
- **AutoWahModeTest (8)**: `ModeClampAndNames`, `ModeChangeNeverSeedsKnobs`,
  `GoldenDigestPinnedAllFourModes` (FNV-1a over raw float bytes, fixed seed
  0x2C1D5A7B, factory dials, L channel; RE-PIN 4 values Vowel `0x15922F0F`
  / Throat `0x17785AC7` / Quack `0x4F3E3C10` / Swell `0x4857C7B9` — the
  harness seeds params BEFORE prepare so each mode rides only its explicit
  mode, and mode 0's pin holding across the default-face move PROVES the
  mode-0 bit-identity law), `DigestSurvivesModeChurn`,
  `AllModesPairwiseDistinct`, `AllModesAreBoundedAndFinite`,
  `ModeChangeIsClickFree`, `RestoreNeverFiresModeEdge`.
- **AutoWahLevelTest (1)**: `LevelLawAcrossAllFourModes`.
- **AutoWahChainTest (7)** — real `TONE3000Processor` + `setBlockParam`:
  `FreshBlockCarriesDefaultsAndEveryParamAccepted` (incl. the fresh-block
  pins `autoWahMode == 2` and `params.mix == 1.0f` with the supersession
  comment), `EveryKnobIsLiveThroughCarrier` (ref pinned to explicit Vowel —
  on the Quack face the mode flip and minFreq=0 are documented inert),
  `ModeTransitionNeverSeedsKnobsThroughCarrier`,
  `KnobGridPeakStaysBelowNoClipCeiling` (6 knobs × 4 modes × {0,.5,1}),
  `FactoryPresetsApplyAndRender`, `PresetStoreRoundTrip`,
  `ParamsAndModePersistThroughARealSaveRestoreCycle`.
- **AutoWahStabilityTest (7)**: `SampleRateBlockLaneGrid`,
  `EnergyGrowthSlopeHarness`, `SustainedTrainPeak` (bound 3.0, measured
  0.2214), `NonFiniteInputGuarded`, `SilenceInSilenceOut`,
  `ColdStartDeterminism`, `CutoffGlideCoverage` (bound 2.4, measured
  1.4331).
- **AutoWahGuardTest (6, EACH with a negative control)**: `VowelFormantBody`,
  `ThroatDarkerThanVowel`, `QuackStaticBodyBurstGuard`, `SwellSlowBloom`
  (GAP-window centroid metric, ratio 2.343), `DirectionLiveness`,
  `QuietLevelAudibility` (the quiet-level dead-zone guard: fc-span gate 0.34
  oct, measured 0.48/0.48/0.43/0.62, sens-0 control 0.000, sens ladder
  0.23→0.61).
- UiTestbed: `AutoWahStripShowsPresetBar` pin (7 expects) + the direction-
  cycle pin (17 expects: labels/help/a11y/identity writes/wrap + the mode-
  line name-only pin + the overlap REGRESSION intersection expects) + the
  palette/leaf-count pins (32→33 leaves, p[23]).
- Sweep companion: `T3K_SWEEP_KIND_TEST(AutoWah)`
  (`all_params_sweep_tests.cpp:888`, 2 s render, intModeAxis KindSpec).

## Audition history + future waves

Three user-audition fixes shipped inside the wave, each pinned: (1) the
Windows **mojibake** (a bare narrow "·" literal decodes Latin-1 on MinGW —
every non-ASCII UI string stays U()/CharPointer_UTF8-wrapped; the separator
itself is gone now that the mode line is name-only); (2) the **dead-zone**
drive (linear 3.0 → the measured log law above); (3) the **cycle/preset-bar
overlap** (the bar-shift entry above). Remaining first-audition surface: the
log-law pair (52/0.40), the makeup table, and the mode dials are all
pending the user's ears on the autowah-series Windows builds — measure,
pin, record; do not over-tune beyond the user's notes.
