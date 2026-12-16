---
type: "Reference"
title: "Vibrato modulation effect"
description: "The dedicated Vibrato effect block (EffectKind::Vibrato): a wet-only modulated delay-line vibrato engine with four modes (Classic/Tape/Modern/Random), capped feedback, fixed-seed PRNGs, the full carrier/registration sweep, six brand-free factory presets, and the 34-test verification battery with pinned golden digests."
tags: [effects, vibrato, modulation, delay-line, mode-wave]
sources:
  - id: openwiki-source-c303298e5a4754b23930cd1c
    resource: repo://plugin/include/effects/vibrato/Vibrato.h
  - id: openwiki-source-9ad861c6856912a251cba4e7
    resource: repo://plugin/src/effects/vibrato/Vibrato.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-c181f978df7f65c97221e13e
    resource: repo://test/src/all_params_sweep_tests.cpp
  - id: openwiki-source-8e06f567590781715d3e8bcc
    resource: repo://test/src/vibrato_tests.cpp
verified:
  - by: openwiki/0.9.0
    at: 2026-12-15T23:48:46.680Z
generated: { by: "pi", at: "2026-12-15T23:48:46.680Z" }
---

# Vibrato modulation effect

The dedicated Vibrato block — a wet-only modulated delay-line pitch
vibrato with four characters. **Disambiguation:** UniMod's effect also
carries an internal mode called "Vibrato" (index 1 of its 8-mode axis);
that is one voice inside a modulation box, while this page's Vibrato is
the standalone block in the **Modulation** add-menu category, with its own
four-mode axis, six knobs, and factory preset row. The two never share
code or presets.

## Engine architecture

Files: `plugin/include/effects/vibrato/Vibrato.h` (311 lines),
`plugin/src/effects/vibrato/Vibrato.cpp` (443 lines),
`plugin/include/effects/vibrato/VDenormals.hpp` (FTZ|DAZ
`ScopedFlushDenormals` guard). House engine shape — plain C++ class, no
APVTS, no `juce::SmoothedValue`: `prepare(sampleRate)` sizes the lines,
`setParams` maps the normalized faces to control targets, `process` is the
per-sample inner loop with zero allocation, `setLane(0|1)` picks the side
(the two ends of the spread in a stereo chain), `latencySamples() = 0`.
Threading like JuneChorus: prepare from prepareToPlay, setParams on the
message thread under chainMutex, process on the audio thread.

**Per-side delay lines.** Two `Side` structs (Vibrato.h:129-166), each with
its own circular line, linear-interp DC-restore memory (`z1`), feedback tap
(`lastOut` — the raw read, pre-DC/tone, Vibrato.cpp:339), DC blocker state,
tone one-pole, the smoothed modulation offset (`vibSmooth`), and the full
mode-gated LFO dynamics (phases, wow/flutter/drift, S&H state + PRNG).
Line sizing: `length = kLineMaxDelayMs(16.0) * sr * 0.001 * 2` (Vibrato.cpp:41-46)
— allocated for MAX (14 ms base + ±1.2 ms excursion + interp guard at
192 kHz), never realloc; `writePos` starts at `length-1` (the June priming).
The interp read is JuneChorus's linear DC-restore form
(`raw = line[prev] + line[read] * (1-frac)`, Vibrato.cpp:332-335); the wet
sum passes the June DC block with the pole law `dcCoef = 0.999f -
kDcCutoff * 0.4f` (`kDcCutoff = 0.01`, Vibrato.cpp:237-240 — a direct pole
measured −24.6 dB at 440 Hz, the recorded bug fix), then the fixed wet gain
(`kWetGain = 1.0f`) and the output clamp
`wet = isfinite ? jlimit(-10, 10, wet) : 0` (Vibrato.cpp:354). The block's
Mix handles dry blending — the engine is wet-only output.

**Output is the vibrato pair.** Stereo renders the two sides with the LFO
phase offset by `spread`; mono chains carry both channels through one
engine (setLane inert). No saturation anywhere inside the feedback loop —
the cap below is the entire stability story.

## Mode axis (the save contract)

`enum Mode { kClassic = 0, kTape = 1, kModern = 2, kRandom = 3 }`,
`kNumModes = 4` (Vibrato.h:76-82); `modeName(index)` jlimit-clamps over
`kNumModes - 1` (Vibrato.h:83-89). Ints are append-only — never
renumbered. The zero-seed law holds: no live mode transition ever moves
any other field; character rides mode-internal always-on floors.

- **Latch discipline:** `setParams` (Vibrato.cpp:192) checks
  `newMode != lastMode_` (:201), runs `resetModeDynamics()` (the
  mode-gated LFO/PRNG state, per-side with fixed seeds — header
  `resetModeDynamics`), and updates the latch AFTER the check.
  `setParamsFromState` (Vibrato.cpp:211) pre-syncs the latch so a restored
  state never fires the edge (the June precedent). `reset()` (Vibrato.cpp:79)
  hard-restarts all LFO phases + PRNG state, re-syncs the latch (:86), and
  snaps every smoothed value to its target — the cold-start/determinism law
  (golden-digest churn isolation depends on it).
- **Transition ramp:** the Classic damping stage is the only discontinuous
  element, so it rides a 5 ms `dampMix_` one-pole with a 1e-6 epsilon
  endpoint snap (Vibrato.cpp:372-374, :416-418) and a hard skip
  (`if (dampMix_ != 0.0f)`, :349) — settled renders are bit-clean. The
  floors ride the existing 5 ms control smoothing; `reset()` snaps
  `dampMix_` to its endpoint (:114). The modulation offset itself glides
  through a deliberately fast 1 ms one-pole (`kOffsetTauSec = 0.001`; <0.4%
  depth loss at the 10 Hz top of the rate law).

## Parameter laws

`Params` order (Vibrato.h:91-104, matches the positional packer):
`rate, depth, time, spread, tone, feedback, mode` — all faces 0..1 except
the mode int.

| Knob | Law | Constants |
|---|---|---|
| rate | TWO-SEGMENT log 0.1→1.6→10 Hz (a single log law 0.1..10 has its geometric center at 1.0 Hz, not the approved noon) | `kVibRateMinHz 0.1 / kVibRateNoonHz 1.6 / kVibRateMaxHz 10.0`; `rateHzFrom01` (Vibrato.cpp:16); engine + KnobScale display identical |
| depth | ±1.2 ms excursion at depth 1 around the base time | `kVibMaxExcursionMs 1.2` → `excursion_` in prepare (:36) |
| time | linear 2..14 ms base delay; 0.4 default = 6.8 ms (the ~7 ms anchor); live edits glide, prepare/reset snap (the BbdDelay P8 law) | `kVibMinDelayMs 2.0 / kVibMaxDelayMs 14.0` |
| spread | 0..1 → 0..180° LFO phase offset between the sides | `kSpreadMaxCycles 0.5f` |
| tone | wet LP 2..20 kHz log, **HIGH = BRIGHTER** (user ruling, opposite of June's pole-side); cutoff jlimit'd to [20, sr*0.45] | `kToneMinHz 2000 / kToneMaxHz 20000`; `toneCoefFromHz` (Vibrato.cpp:24) |
| feedback | loop gain 0..0.9, off by default; NO saturation/clip inside the loop → unconditionally bounded (the house law; a tanh loop form is NOT needed) | `kMaxFeedback 0.9f`; `fbTarget_ = jlimit(0,1,feedback) * kMaxFeedback` (Vibrato.cpp:184) |

## Mode DSP laws + floor/ceiling constants

Every character dial carries an always-on mode-internal floor/ceiling —
audible on the FIRST output, not only in recirculation. The select laws
(match the comments after the reviewer pass, computeTargets at
Vibrato.cpp:147-190): **spread = whole-term max-select**, **depth =
additive-around-base with clamp**, **tone = multiplicative ceiling**
(`min(user, ceil)` — a floor would BRIGHTEN, backwards under the
high=brighter law). Hard-skip branch swaps keep the else path bit-identical.

- **kClassic (0)** — smooth sine + always-on gentle HF damping: depth floor
  `kClassicDepthFloor 0.30`; a second 10 kHz one-pole blended onto the wet
  at HALF weight (`kClassicDampHz 10000`, `kClassicDampAmount 0.5f`).
  Measured: a full blend dragged the Classic noise centroid ~6.7 kHz →
  ~5.2 kHz — a hard LP, not gentle damping (deviation recorded).
- **kTape (1)** — triangle walker + wow/flutter 3-sine sum + seeded drift
  walk + darker roll-off. LFO mixture weights sum to 1.0: triangle
  `kTapeTriWeight 0.55` + wow/flutter sum `kTapeWowSumWeight 0.30` + drift
  `kTapeDriftFinalWeight 0.15`. The 3-sine law is the TapeEcho anchor set:
  `kTapeWowHz 0.05 / kTapeMidHz 0.7 / kTapeFlutterHz 4.3` at weights
  `0.5714 / 0.2857 / 0.1429`; drift walk `kTapeDriftHz 0.2` at weight 0.25
  (TapeEcho's quarter-depth law). Floors: `kTapeDepthFloor 0.40` +
  `kTapeToneCeil 0.35` (~3.4 kHz wet LP ceiling — measured Tape noise
  centroid 3890 Hz vs Classic 5453).
- **kModern (2)** — clean full-bandwidth sine, no damping (hard-skipped),
  quadrature: `kModernSpreadFloor 0.5` (= 90° of L/R phase offset — the
  brief's "0.25 (90deg)" note is internally inconsistent with the approved
  0..180° law, so the floor lands the STATED 90 degrees; deviation recorded)
  + `kModernDepthFloor 0.35`.
- **kRandom (3)** — sample-and-hold warble: fixed-seed xorshift32 redrawn
  at rate/4 Hz (`kRandomRedrawDiv 4.0`, measured step rate 0.50 Hz at
  default), one-pole smoothed ~25 ms (`kRandomTauSec 0.025`), depth floor
  `kRandomDepthFloor 0.45`. The two sides run distinct seeds, so the stereo
  lanes decorrelate structurally.

**Fixed PRNG seeds** (NEVER `juce::Random` — time-seeding is recorded
digest debt): drift-table fill `kDriftSeed 0x4B0B17AEu` (deliberately
distinct from TapeEcho's `0x7A11DE0u` — Vibrato's own drift), S&H side
seeds `kRandomSeed0 0x1234ABCDu` / `kRandomSeed1 0x9E3779B9u` (header
:236-241). The 1024-wide drift table (the TapeEcho Drifter law) is built
ONCE in prepare (Vibrato.cpp:48-72): xorshift fill → circular 64-wide
moving average → peak renormalise. All PRNG state restores in
reset()/prepare deterministically. A worker bug the pins caught: the S&H
PRNG state was never seeded (first draw dead) — fixed to seed-then-draw.

## Carriers, registration, UI

The new param rode the full five-carrier + two-whitelist sweep
(`vibratoMode` is the discrete one; the other six are continuous):
`ChainBlock.h` field + positional `vibratoParams()` append (:1158-1159
area, mode key conventionally first among the kind's fields in the
preset/capture order), `ProcessorChain.cpp` row default (:2024), copy,
property push (:2962), setter, and BOTH whitelists (`isEffectParam`
carries all 7, `isDiscreteEffect` carries only the mode, :3679/:3695);
`ProcessorState.cpp` save/load (:451/:1038, the load clamp reads
`Vibrato::kNumModes` SYMBOLICALLY); `ChainState.cpp` clamped parse
(:364-366); `Processor.cpp` engine dispatch (:1937) + prepare arm (:894).
Registration: kind enum + "vibrato" strings, Modulation add-menu category
(now 32 leaves after the phaser wave; pins at `SelfTests.cpp:1401`), icon SVGs
(`research/icons/vibrato.svg` + node/) + AudioIcons, palette 32
(`node_model_tests.cpp:83`, old pins recorded in comment), a dedicated
`addEffectVibrato` Help key (no Tremolo-key reuse — that debt stays only on
ampTremolo), every param/mode documented in Help.cpp.

**UI:** `refreshModeLine` branch (NodeView.cpp:2101) with the family menu
for mode selection (`modeTable`'s vibrato entry, `ModeTableEntry` over
`kNumModes`), blurbs table at :362, and the preset-bar reveal riding the
second-chain list (`|| k == "vibrato"` — the list now also carries phaser +
rackDelay; locate by symbol). No header-slot toggles in
v1, so no clearance assertions; the strip carries the six knobs + the mode
line. UiTestbed pin `VibratoStripShowsPresetBar` (SelfTests.cpp:6074).

## Factory presets

Seven rows — **Default** first (the 2026-12-15 Default-row law: values
byte-exact to the fresh-insert NSDMI, one click = exact fresh state), then
six brand-free characters (Law 9 — no gear names anywhere) — all 7 params
with `vibratoMode` FIRST (the zero-seed law), real-unit values in engine
clamps. Table `kVibratoPresets` (NodeView.cpp — anchors move with kind
additions; locate by symbol):

| Preset | mode | rate | depth | time | spread | tone | feedback |
|---|---|---|---|---|---|---|---|
| **Default** | 0 | 0.50 | 0.50 | 0.40 | 0 | 0.50 | 0 |
| Shimmer | 0 | 0.25 | 0.30 | 0.30 | 0.40 | 0.50 | 0 |
| Classic | 0 | 0.62 | 0.50 | 0.40 | 0 | 0.55 | 0 |
| Tape Wobble | 1 | 0.35 | 0.55 | 0.45 | 0.20 | 0.30 | 0.10 |
| Spin | 2 | 0.80 | 0.70 | 0.40 | 0.30 | 0.60 | 0 |
| Wide Drift | 2 | 0.45 | 0.50 | 0.50 | 0.90 | 0.50 | 0 |
| Random Warble | 3 | 0.55 | 0.65 | 0.45 | 0.50 | 0.45 | 0.15 |

User presets land in `vibratoPresets.json` via `t3k::presets::Store`;
see the vibrato branch section in the presets-persistence page. Mix/In/Out
are never captured (block-level).

## Level law: no trim table

Measured engine RMS at factory dials: Classic −14.807 / Tape −14.870 /
Modern −14.802 / Random −14.803 dBFS — spread 0.01 dB, far inside ±3 dB,
so per the surgical law NO trim table ships and the level-law test pins it
(`VibratoLevelTest.LevelLawAcrossAllFourModes`, vibrato_tests.cpp:1627).
The knob-grid sweep ceiling holds worst-case at −3.5 dBFS (below the no-clip
gate at unity wet; the grid bed amplitude is 0.07 for this reason — a 0.2
chord exceeds −1 dBFS, deviation recorded).

## Verification battery

`test/src/vibrato_tests.cpp` — 34 TEST() across 7 suites: VibratoTest (4:
wet alive/finite, depth-floor wobble, rate liveness, family-metric
substitution), VibratoSweepTest (6 knob sweep-liveness gates),
VibratoModeTest (golden digests, churn, pairwise distinctness, bounded,
clamp+names, zero-seed, click-free, restore-no-edge), VibratoChainTest (real
chain: fresh-block defaults, per-knob carrier liveness, zero-seed through
the real chain, knob-grid ceiling, factory presets at 100% wet (the 7-row
verbatim mirror — Default first; the pairwise character matrix excludes
index 0 with rationale; `PresetStoreRoundTrip` asserts 7 rows),
save/restore cycle), VibratoGuardTest (5
burst-domain perceptual guards), VibratoStabilityTest (sample-rate × block
× lane grid, silence-in/out, cold-start determinism), VibratoLevelTest (1).
Plus the synthesized sweep row `T3K_SWEEP_KIND_TEST(Vibrato)`
(all_params_sweep_tests.cpp:863, `intModeAxis` with `modeCount` = 4).

Pinned state (2026-12-15, from the first green run):

- Golden digests (FNV-1a, fixed xorshift32 stimulus, factory dials):
  Classic `0xB46963CC` / Tape `0xE921A7BC` / Modern `0x1DCD9DD6` / Random
  `0x16E90605`; churn-cycled digests `0xC7231C49 / 0x600F1B34 /
  0x3C5F01EB / 0xB4C9E5E4` — unchanged after cycling all modes back.
- Pairwise distinctness (nrmsd): raised-dial minimum 0.1441, clean-canvas
  minimum 1.1722 (gate 0.05); factory-preset pairwise minimum 1.1477
  (gate 0.10, measured at 100% wet).
- Click-free worst-case mode-pair maxJump 0.0377 (Random→Tape; gate 0.5).
- Random's warble guard uses a substituted metric — the delay-domain NCC
  step rate `viDelayStepRateHz` (measured 0.50 Hz ≈ rate/4) — because the
  click-index/6-sigma family metrics do not apply to a smoothed S&H body
  (the L45 substitution law; recorded deviation).
- Full-suite state: DspTests 1960 ran / 0 failed / 7 fixture skips (EMT-140
  and the missing "Fat Plate 15.wav" fixture — pre-existing, no new
  failures). UiTestbed walk green.

## Future waves

All four mode digests are pinned from the first green run: a future wave
must keep every mode bit-identical (churn-isolation included). New modes
append at index 4 — never renumber. Any floor/ceiling retune moves the
affected mode's digest and requires the re-pin ritual (old value +
rationale in the test comment).
