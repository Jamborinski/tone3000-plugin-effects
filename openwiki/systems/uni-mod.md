---
type: "Reference"
title: "UniMod"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-15T17:34:08.628Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-15T17:34:08.628Z
sources:
  - id: openwiki-source-e4365ca02a1b8951032d1dbc
    resource: repo://plugin/include/effects/unimod/UniMod.h
  - id: openwiki-source-b7df18b6d21a22dab7962371
    resource: repo://plugin/src/effects/unimod/UniMod.cpp
  - id: openwiki-source-2901ea56ec500847a7febc71
    resource: repo://plugin/ui/core/AudioIcons.h
  - id: openwiki-source-b32de023cc88008ae01fd3d9
    resource: repo://plugin/ui/views/gallery/AddTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-c181f978df7f65c97221e13e
    resource: repo://test/src/all_params_sweep_tests.cpp
  - id: openwiki-source-55bd89f0f26c0e7600b5552b
    resource: repo://test/src/uni_mod_drama_probe.cpp
  - id: openwiki-source-e64abcf08d0a00570997e629
    resource: repo://test/src/uni_mod_tests.cpp
---

# UniMod

`EffectKind::UniMod` — the **clean-room grey-box ensemble-style opto
phase modulation**. Engine: `plugin/include/effects/unimod/UniMod.h`.
Clean-room: no vendor references in prose anywhere in the tree (the
character description "ensemble/opto phase" is the house wording).

The engine is **not a delay line**: one shared sine LFO drives a lamp/LDR
thermal model whose resistances set the corner frequencies of 4 cascaded
one-pole phase shelves (control-rate rebuild every 64 samples, per-sample
coefficient lerp). Latency = 0. The feedback loop (cap `kMaxFeedback` =
0.98, `UniMod.h:199`, one-sample `fbMem_` recirculation, post-modulation
per channel) is structurally stable: loop gain ≤ 0.98 × α⁴ ≈ 0.643.

## Tests

**46 TESTs** in `test/src/uni_mod_tests.cpp` (30 pre-wave + 16 in the
`UniModModeWave` suite, `:1951-2553`) + **8 TESTs** in the drama probe
`test/src/uni_mod_drama_probe.cpp` (all 3 asserted guards still pass).

`UniModModeWave` suite: GoldenDigestsPinned (:1951),
DigestSurvivesModeCycling (:1975), AllModesPairwiseDistinct (:2041),
AllModesBoundedAndFinite (:2074), ModeChangeNeverSeedsKnobs (:2096),
CarrierLivenessGritAndEnsemble (:2156), ModeChangeIsClickFree (:2184),
SwirlBiasFloorAndBeat (:2236), EnsembleDecorrelatesLr (:2267),
DeepHalvesTheRate (:2288), ThrobPumpSignature (:2318),
GritHarmonicRise (:2361), DarkHfFalls (:2386), FactoryPresetRowsRender
(:2406), PresetRowsSurviveStateRoundTrip (:2489),
LevelLawAcrossAllEightModes (:2553).

## The mode wave (2026-12-15) — 8-mode axis

### The axis is a SAVE CONTRACT (append-only)

`enum Mode` `UniMod.h:299-307`, `kNumModes = 8` (`UniMod.h:309`):

| idx | name | law |
|---|---|---|
| 0 | Chorus | the original law: wet + Match-trimmed internal dry leg (`kChorusDryMax` 0.6, `UniMod.h:211`) — **bit-identical**, golden digest `0x852a8650` |
| 1 | Vibrato | wet-only through the 47k/220k divider (`kVibratoAtten` 0.176, `UniMod.h:212`) + `kVibMakeup` 5.0 (`UniMod.h:229`) — **bit-identical**, golden digest `0x60a4d012` |
| 2 | Swirl | second golden-ratio rate-offset LFO + lamp-bias floor |
| 3 | Ensemble | wide static L/R decorrelation: spread + intensity floors |
| 4 | Deep | in-mode half rate + deeper intensity curve + bias floor |
| 5 | Throb | wet-bus amplitude pump (~2.5 Hz) + engine-side makeup |
| 6 | Grit | unit-gain soft clip on the feedback recirculation + fb floor |
| 7 | Dark | tone ceiling toward dark + slower lamp (×1.6 thermal tau) |

Indices 0/1 keep their exact pre-wave meaning (users have saved projects
in them); every new index appends. `modeName()` (`UniMod.cpp:24`) is
display-only with a `jlimit` clamp; the clamp pin is −5→Chorus, 99→Dark
(the 99→Vibrato pin was re-cut when the axis extended). Both pre-existing
mode renders are pinned by FNV-1a golden digests (xorshift32 seed
0x5EED1234, factory dials) and proven churn-isolated: scrambled cycling
through all 8 modes returns bit-identical renders for modes 0 and 1.

### Per-mode laws (named constants, measured rationale)

All new modes are **hard-skip additive layers** over the untouched base
chain: per-layer one-pole transition gains (`kLayerTauMs` 6.0,
`UniMod.h:318`) ramp on the live mode edge and snap to hard-skip
endpoints, so settled renders are bit-clean and the original code paths
stay in the else branch (never multiply-by-0). Character floors/ceilings
are whole-term `max(user, floor)` / `min(user, ceil)` selects — **zero-seed
law**: no mode transition ever moves a user knob.

- **Swirl**: `kSwirlRatio` 0.6180339887498949 (golden ratio rate offset,
  `UniMod.h:326`), `kSwirlPhaseOffset` 0.25 cycles = 90° (`:327`),
  `kSwirlLfoAmp` 0.45 added drive amplitude (`:328`), `kSwirlBiasFloor`
  0.45 on the swirl knob (`:329`) — the phase advances at
  `rateHz × kSwirlRatio` (`UniMod.cpp:454`) and enters the lamp drive as
  `sin(2π(swirlPhase_ + offset))` (`UniMod.cpp:274`). The bias floor is
  the static body: cells sit off-center from the first sample.
- **Ensemble**: `kEnsembleSpreadFloor` 0.85 (`UniMod.h:334`) +
  `kEnsembleIntensityFloor` 0.70 (`:335`), with `kEnsembleSpreadBoost` 8.0
  (`:341`) scaling the curve+τ detune offsets — the constant decorrelation
  makes L/R beat from the first burst.
- **Deep**: `kDeepRateScale` 0.5 (`UniMod.h:347`, phase-continuous; stacks
  with the Div2 toggle = ×0.25), `kDeepIntensityCurve` 0.60 (`:348`),
  `kDeepBiasFloor` 0.40 (`:349`); applied at `UniMod.cpp:220` / `:447`.
- **Throb**: `kThrobHz` 2.5 (`UniMod.h:357`), `kThrobDepth` 0.75 (`:358`),
  `kThrobMakeup` = 1/(1−0.5·depth) ≈ 1.6 engine-side (`:359`); envelope
  `1 − depth·(0.5−0.5·cos(2π·phase))` with the phase seeded at peak so
  bursts start loud (`UniMod.cpp:430-433`); hard-skipped when not Throb.
- **Grit**: `kGritFbDrive` 2.5 unit-gain clip drive (`UniMod.h:367`,
  softClipUnit = tanh(x·g)/g — small-signal unity gain, loop bound
  preserved), `kGritFbFloor` 0.35 on the feedback knob (`:368` — the dial
  IS the grit amount), plus `kGritOutDrive` 4.0 wet-output stage (`:374`,
  ±0.25 ceiling) for first-signal character at low fb.
- **Dark**: `kDarkToneCeil` 0.20 (`UniMod.h:381` — the Tone knob saturates
  past the ceiling; direction verified against the shared law: dark half =
  one-pole LP, lower tone = darker) + `kDarkLampTauMul` 1.6 stretching the
  lamp inertia (`UniMod.cpp:281-285`) for darker, smoother sweeps.

### Mechanics

`lastMode_` latch + live-edge check → `resetModeDynamics()` (`UniMod.cpp:177-179`,
updated AFTER the check); `prepare()` re-syncs the latch (never a live
edge, `UniMod.cpp:79`, `:133-134`) and seeds `modeLive_` from params
(`:101`); `setParamsFromState()` (`UniMod.cpp:183-187`) is the
non-latching restore funnel — a state restore never fires the edge (June
precedent). The pre-wave BINARY Chorus↔Vibrato crossfade (`modeLive_`,
`UniMod.cpp:395-399`) is preserved exactly for modes 0/1; the new modes
ride their own layer gains on top.

### Deviation history (all measured, all pinned by tests)

- Ensemble's 0.85 floor alone measured 0.005-0.03 nrmsd vs Chorus (< 0.05
  gate) → `kEnsembleSpreadBoost` 8.0 added.
- Grit's recirculation-only clip was too transparent at low fb (h2/f0
  3.4e-4 → 3.8e-4); g=2.0 insufficient, g=6.0 capped the wet bus too hard
  → `kGritOutDrive` 4.0 (the wave brief's sanctioned "modest wet-output
  stage — but measure first").
- Throb's guard is spectral (P_env ≥ 20× chorus) instead of the house
  std≥3× rule — the chorus envelope already pumps at factory dials
  (std/mean 0.41 vs 0.61 = 1.48×); the depth ≥ 0.5 gate is kept.
- Dark's guard uses a broadband noise probe — a pure sine has no HF to
  attenuate (the first probe read numerical noise).
- The factory-preset render test runs at mix=1.0 (the audition regime): at
  the default 50% mix the chain nrmsd collapses to 0.016-0.041.

### Level law — no trim table shipped

Engine-level RMS at factory dials spans only **2.45 dB** across the 8
modes (max deviation: the pre-existing Vibrato makeup) — inside the ±3 dB
surgical-parity law, and the law forbids cosmetic trims, so no
per-mode trim table exists for UniMod (unlike June/BBD). Parity is pinned
permanently by `LevelLawAcrossAllEightModes` (`uni_mod_tests.cpp:2553`,
±3 dB of the 8-mode mean); chain-level measured within 0.71 dB chord /
1.41 dB sine. The trim-table path (kJuneChorusModeTrimDb idiom) is
documented in the test for future drift.

### Presets

UniMod joined the per-kind preset system with the wave — see
`openwiki/systems/presets-persistence.md` (the uniMod branch section):
5 factory rows (Factory/Swirl/Ensemble/Throb/Grit, all 12 params,
`uniModMode` FIRST), capture branch, second-chain preset-bar reveal,
`openPresetMenu` live, `uniModPresets.json` for user presets.

## The Drama retune history (load-bearing decisions)

- **Chain peak ceiling −2.25 dBFS** — the old −3.0 was a
  destructive-null accident (nulling against a specific phase), not a
  real ceiling; retuned after the Drama fix.
- **Modulation write-time constant** (the historical "write-tau 80 ms"
  mod-click decision) — since retuned; the current laws are the lamp
  thermal integrator `kLampTauMs` = 60 ms with 0.65 bleed
  (`UniMod.h:126`) and control-rate coefficient smoothing `kControlTauMs`
  = 8 ms (`UniMod.h:287`). The mode wave's Dark stretches the lamp tau
  ×1.6 in-mode (`kDarkLampTauMul`, `UniMod.cpp:281-285`).
- **Phase effects don't transfer the house click-index / 6-sigma
  metrics** — UniMod is guarded instead by **amplitude-invariance +
  no-impulse** guards (the metrics family simply doesn't apply to
  phase modulation). The mode wave adds click-free mode transitions
  (worst maxJump 0.0099 across all 56 pairs, `ModeChangeIsClickFree`).
- **Bit-identity gating via constant selection**: Fat = off renders
  compare bit-identical (render-compare harness).

## The Fat toggle (display-only rename precedent)

The `uniModBig` toggle **displays "Fat"** — the persisted identifier
stays `uniModBig` (display-only rename law: UI text moves, save keys
never do). Big swaps `kBigDryMax` for `kChorusDryMax` and `kBigVibMakeup`
for `kVibMakeup` on the Vibrato path (measured rationale at
`UniMod.h:257-272`).

## UI

- Node strip **2×6** (12 knobs: 3 trio + 9 params — the `uniModStrip`
  branch, `NodeView.cpp:3624-3627`, layout `:3824`, the row-2 budget
  `umBand` at `:1742`).
- The pre-wave **Chor/Vib/Div-2/Fat 4-button tap row is GONE** (2026-12-15
  wave): mode selection moved to the **family menu** (June-pattern
  `ModeTableEntry` with `UniMod::kNumModes` entries, `NodeView.cpp:4197`;
  mode-name table `:347-352`; the `uniMod` refresh branch `:2091` keeps
  the symbolic mode-line name). The header slot now holds only **/2**
  (`uniModSpeedDiv2`, `:2108`) + **Fat** (`uniModBig`, `:2123`); the
  `layoutStripKnobs` shift for the slot is `+2×44+6` (`:3390-3391`). The
  4-button overflow-wrap case still taught the layoutStripKnobs
  "position EVERY tap button" lesson.
- **Modulation category** in AddMenu (`AddTile.cpp:73`); icons
  `research/icons/uni-mod.svg` + node variant (`AudioIcons.h:289` kUniMod,
  `:589` kUniModNode, table `:707`).
- Help texts (`Help.cpp`): uniModMode describes all 8 modes in generic
  optical language; Fat/addEffect/Match rewrites are mode-neutral — Law 9
  clean (no vendor names).

## Sweep row

`all_params_sweep_tests.cpp`: the UniMod KindSpec row (`:223`) rides the
synthesized `intModeAxis` (field `:120`) with `modeCount = 8` (the old
fraction01/toggle encoding collapsed 8 modes), and sweeps **uniModBig as
a companion** via the new trailing `toggleParam2` field (`:125`, comment
`:217-222`) alongside `uniModSpeedDiv2`.
