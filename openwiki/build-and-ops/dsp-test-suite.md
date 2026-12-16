---
type: "Reference"
title: "DSP test suite"
description: "The script/test-dsp.sh gate — runner modes, tier/shard layout, counts, bench tier, binary-selection trap, what green does and does not prove, machine rules, and the per-effect suite inventory (latest: Phaser)."
tags: [testing, dsp, test-gate, shards, pins]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-15T23:48:46.680Z
sources:
  - id: openwiki-source-8c5dcff88c842916dfe0f628
    resource: repo://.pi/lessons.md
  - id: openwiki-source-d7bcfd3e17b7693723cd28ca
    resource: repo://.pi/skills/ir-mode-tuning/SKILL.md
  - id: openwiki-source-8037e2358a2c4f9b2c722a11
    resource: repo://AGENTS.md
  - id: openwiki-source-91b4ff9757dfba3f149ba6d5
    resource: repo://plugin/ui/testbed/SelfTests.cpp
  - id: openwiki-source-fbe20d668cd183c9fb53adb2
    resource: repo://script/test-dsp.sh
  - id: openwiki-source-2e86156505dd09c0183e033d
    resource: repo://script/win-standalone.sh
  - id: openwiki-source-4b8e7dce368774e92d99ea30
    resource: repo://test/CMakeLists.txt
  - id: openwiki-source-c181f978df7f65c97221e13e
    resource: repo://test/src/all_params_sweep_tests.cpp
  - id: openwiki-source-f1a3664be5a7f8171ca3069a
    resource: repo://test/src/amptremolo_tests.cpp
  - id: openwiki-source-34942db957942a87aa1908e9
    resource: repo://test/src/chain_load_param_restore_tests.cpp
  - id: openwiki-source-34a79a04e9ddbb2ab43b3d18
    resource: repo://test/src/effect_ui_scale_tests.cpp
  - id: openwiki-source-3d2ae1878982614a2c857f42
    resource: repo://test/src/local_load_tests.cpp
  - id: openwiki-source-9ba8f568287a9cb8a62e409d
    resource: repo://test/src/phaser_tests.cpp
  - id: openwiki-source-772b9af726ffc9290c13d3d6
    resource: repo://test/src/studio_delay_audit_probe.cpp
  - id: openwiki-source-e64abcf08d0a00570997e629
    resource: repo://test/src/uni_mod_tests.cpp
  - id: openwiki-source-8e06f567590781715d3e8bcc
    resource: repo://test/src/vibrato_tests.cpp
generated: { by: "pi", at: "2026-12-15T23:48:46.680Z" }
---

# DSP test suite

`script/test-dsp.sh` is the gate for every change to the audio path. It
compiles the REAL plugin sources into a test binary and runs the suite in
tiers across shards.

## Runner modes

- **default** — tiered run: correctness + audio tiers via a 6-shard LPT
  (longest-processing-time) parallel split, then the bench tier.
- **--quick** — fast subset while iterating.
- **--bench** — bench tier only (StudioDelayAuditProbe and friends).
- **--known-bad** — empty/graceful mode for known-bad fixtures.
- **--jobs N** — shard-count override.
- **filter passthrough** — arguments after `--` go to the test binary as a
  name filter.

**The silent-0 trap:** a run that silently executes zero tests can still
exit 0. Always confirm the `Running N tests` line rather than trusting the
exit code alone. The script itself guards this: it parses the run log for
`Running 0 tests` and fails the shard loudly (`script/test-dsp.sh`).

**The rc-capture law (wave 3, 2026-12-12):** each shard's exit code is
captured immediately after the binary runs, in both the timed and untimed
branches. Before the fix, a failing shard binary leaked through as a green
run; the rule is proven by a failing-binary harness.

**The stale-binary trap (observed 2026-12-15):** the script selects the test
binary via `find "${BUILD_DIR}/test" -type f \( -name DspTests -o -name
DspTests.exe \) | head -1` (`script/test-dsp.sh:401`). A stale orphan
artefact directory (e.g. `RelWithDebInfo/` left by an old configure that no
CMake preset uses) can sort FIRST and shadow the current Release binary —
producing a fully green run that validates nothing (a 1925-test binary from
10:15 that predated the whole Phaser wave shadowed the 1938-test Release
build; the "green" 6-shard run tested zero Phaser code). Before trusting any
suite result, verify the binary's test count and mtime match the current
build; delete orphan artefact directories when found.

**SHARD_PLAN drift:** the shard-plan unit lists in `script/test-dsp.sh` can
lag the suite (observed ~370 stale units plus 6 removed entries on
2026-12-15, none Phaser-related). The runner auto-repacks on coverage
drift, so every test still executes — stale plan entries are recorded debt
for a follow-up wave, not a gate failure.

## Suite layout

`test/CMakeLists.txt` builds the single DspTests binary from all
`test/src/*_tests.cpp` files. Wave 3 (2026-12-12) split the 3650-line
`rack_delay_tests.cpp`: RackDelay tests stay, TapeEcho tests moved to
`test/src/tape_echo_tests.cpp`, JuneChorus tests to
`test/src/junechorus_tests.cpp` — the test inventory is byte-identical
(1685 tests / 177 suites). New per-effect suites land as
`test/src/<name>_tests.cpp` (newest: `test/src/phaser_tests.cpp`,
2026-12-15).

## Counts

The full-gate baseline is **1938 tests, all 6 shards green, 0 failures** as
of 2026-12-15 (post Phaser wave + Default-row law wave; historical
snapshots: 1838 earlier the same day pre-Phaser, 1685 tests / 177 suites as
of 2026-12-12, with 7 environmental skips from absent local fixture
material). Counts are lower-bound snapshots — they grow as pins are added
and never as a target to pad.

## Bench tier: the audit probe

The bench tier includes `StudioDelayAuditProbe`
(`test/src/studio_delay_audit_probe.cpp`), the measurement harness built
during the delay audit: mode-distinctness matrices (musical-signal and
sustained-tone), the dirt ladder (measured realised dB, monotonicity),
stability checks, and the gallery WAV renderers that produce the A/B
listening files under `dist-win/earcheck/`. Bench registration lives in
`script/test-dsp.sh` and `test/CMakeLists.txt`. The `BENCHMARK_TESTS` array
in `script/test-dsp.sh` is the single source of truth for the bench tier:
`.github/workflows/dsp-ci.yml` runs `ctest -E` with exactly those 59 names,
so CI never executes bench work. `test/src/os_bench.cpp` is a manual NAM CPU
bench tool with its own `main()` and is deliberately not compiled into
DspTests.

## Phaser suite (2026-12-15)

`test/src/phaser_tests.cpp` carries **36 TESTs / 7 suites** for the Phaser
kind, plus `PhaserRateScale` in `test/src/effect_ui_scale_tests.cpp` (37
Phaser-related tests total; the full gate added 39 including the sweep and
ChainRoundTrip companion rows):

- **PhaserTest (4)** — wet output non-silent and finite with
  `latencySamples() == 0`; depth-floor sweep stays alive at depth 0; rate
  liveness; and the **phase-effect metric substitution** law applied
  (click-index/6σ are INFO-ONLY for this kind — the pinned laws are
  amplitude-invariance across {0.25, 0.5, 0.75, 1.0}, no-impulse
  max|delta| < 8× jump-RMS, interior==full jump-RMS within 10%).
- **PhaserSweepTest (4)** — per-knob liveness gates (rate/depth/feedback/
  tone) through the 24-block step-after-warmup harness (kPrimeBlocks 16,
  maxDelta < 0.4).
- **PhaserModeTest (8)** — golden digests pinned for all four modes
  (FNV-1a over raw float bytes, fixed-seed stimulus, factory dials:
  Classic `0xF3BFC817`, Deep `0x5009E2C4`, Modern `0xB831F855`, Drift
  `0x5E130B9E`) with churn isolation (cycle all four modes and return —
  control == churned, bit-identical); pairwise distinctness ≥ 0.05 nrmsd on
  BOTH raised-dial and clean-canvas probes at 100% wet, bursts AND sustained
  (measured floors: raised 0.6553, clean-sustained 0.1043, clean-burst
  0.0567 — worst pair Deep-vs-Drift); bounded/finite at every mode incl.
  ±max bipolar feedback; clamp + mode-name pins; mode change never seeds
  knobs; click-free across ALL 12 ordered mode pairs (worst maxJump
  **0.0222**, Drift→Modern, vs the 0.5 gate); restore-never-fires-mode-edge
  proven by digest inequality.
- **PhaserChainTest (7)** — real `TONE3000Processor` + `setBlockParam`
  carrier tests: fresh-block defaults incl. the fully-wet
  `EXPECT_DOUBLE_EQ(block->params.mix, 1.0)` insert pin; every knob live
  through the carrier; 4-knob × 4-mode × {0, 0.5, 1} grid peak **−3.0 dBFS**
  (0.7044, Deep fb=max) vs the 0.891 ceiling; the 7 factory preset rows
  duplicated verbatim applied at 100% wet (pairwise ≥ 0.10, min measured
  0.2600, Default row excluded from the matrix with rationale); Store
  round-trip (7 rows); real save/restore cycle.
- **PhaserStabilityTest (7)** — 44.1/48/96 kHz × block {32, 128, 512, 2048}
  × 3 lane shapes at ±max feedback; energy-growth-slope harness with
  cleared probe buffers (12 s tail, Deep fb-max: **−0.00092288 /s** —
  BIBO-stable, ring decays to silence); sustained-feedback train peak
  **2.881** vs the < 8.0 gate (≈ 4.4σ AR(1)-pole-0.9 noise statistic, under
  the true envelope |x|max/(1−|fb|) = 5.0); non-finite input guard with
  post-garbage liveness; silence-in → silence-out; cold-start determinism
  (setParams before prepare); coefficient-slew worst case via the
  global-scope friend probe (worst per-sample Δa 0.004 = the
  `kPhaserMaxCoefStep` cap, limiter saturating exactly at the fastest sweep).
- **PhaserGuardTest (5, each with a NEGATIVE CONTROL)** — feedback-positive
  resonance (ring 0.016512 vs noon-0 0.002016 = 8.2×); Deep notches denser
  than Classic (comb-probe depth −46.26 vs −40.15 dB = 6.1 dB deeper);
  Modern sweeps wider than Deep (modDepth 0.0767 vs 0.0489); Drift wanders
  non-periodic (envelope reversals 5 vs 76 = 15× aperiodic); static-body
  burst guard (notches present from sample 1: first-burst rms 0.27510,
  mean|wet−in| 0.10407) with the dry-path control proving the gate FAILS
  without a static body (mean|wet−in| = 0.00000 must not pass > 0.02).
- **PhaserLevelTest (1)** — level law: per-mode engine RMS at factory dials
  on the house continuous reference (sine + pluck train, wet-only, real
  processor, cycle-aligned windows); measured spread **1.82 dB ≤ 3 dB ⇒ NO
  trim table ships** and the law is pinned instead (the
  `kPhaserModeTrimDb` fix path is documented as the kJuneChorusModeTrimDb
  idiom, entries 0.0f or ≤ −3 dB, but unused).

Companion pins: `PhaserRateScale` (`test/src/effect_ui_scale_tests.cpp` —
the two-segment-log scale law, self-contained Hz-endpoints + inverse +
identity-storage + clamp); `T3K_SWEEP_KIND_TEST(Phaser)` with the
intModeAxis KindSpec (`test/src/all_params_sweep_tests.cpp`, modeCount 4,
renderLen 96000) + the `applyModeField` "phaser" branch;
`ChainRoundTrip.PhaserKnobsWrittenViaUiScaleSurviveResync`
(`test/src/effect_ui_scale_tests.cpp`).

### The Default-row law convention (2026-12-15)

Every kind with a preset selector carries a first factory row named
**"Default"** whose values byte-exactly equal the fresh-insert
ChainBlock NSDMI. Because the row table is a file-static in
`plugin/ui/views/nodeview/NodeView.cpp` (UI code excluded from DspTests),
each suite holds a PRIVATE VERBATIM COPY of its kind's rows, kept in sync
by convention comments — drift is caught by the in-test assertions, not by
calling the table. The law adds two test conventions: the Default row must
equal the packer defaults in-test (e.g. `amptremolo_tests.cpp:377` "Default
row must equal the engine defaults at style 0"; uniMod's
`FactoryPresetRowsRender` asserts the same), and kinds whose Default row
arrived via the law wave EXCLUDE index 0 from the pairwise character
matrix, with a rationale comment — a defaults row is legitimately close to
gentle character rows (vibrato/phaser round-trips assert 7 rows; the
pairwise loops start at index 1).

## Amp Tremolo suite (2026-12-15)

`test/src/amptremolo_tests.cpp` carries 8 tests for the effect:

- `FinitenessAcrossExtremes` — the full matrix: 3 styles × rate
  {0.5, 12.0} Hz × depth {0.0, 1.0} × extreme gain values × {44.1 kHz,
  96 kHz}; every output sample of both channels asserted `std::isfinite`.
- `MidStreamStyleSwitchIsClickFree` — style change while playing;
  sample-to-sample delta bounded (3× input amplitude + 0.05).
- `TweedDcBlockHoldsMeanNearZero` — steady-audio AND silence cases;
  mean-output tolerance 1e-4 against a 0.3 signal, ~47τ settling, and a
  non-vacuous silence guard (`maxAbs > 0.02` — a no-op engine fails).
- `FlatPassThroughAtDepthZero` — 1e-5 max error for all styles;
  Brownface carries a documented settling window (its depth-0 bypass
  crossfade), Blackface/Tweed exact from sample 1.
- `StylesAreDistinctAtDefaults` — catches a no-op engine.
- `LevelParityAtDefaults` — cross-style loudness within 3 dB.
- `IdenticalStereoInputStaysMono` — pins the 0.0f stereo phase
  offset (authentic mono amp behavior).
- `FactoryPresetSeedsApplyAndRender` — the preset law test: the 5 preset
  rows duplicated verbatim through ChainBlock → `ampTremoloParams()`
  packer → engine, all-finite + audible (peak > 1e-3) renders, the
  **Default** row == fresh-ChainBlock defaults (row renamed "Factory" →
  "Default" per the 2026-12-15 law; values byte-unchanged), and pairwise
  distinctness over all 10 pairs (0.10 nrmsd threshold — 2× the tape_echo
  precedent, so inert duplicate rows fail).

Companion pins elsewhere: `AmpTremoloGainScale.FullRangeAcrossTheKnobFace`
(`test/src/effect_ui_scale_tests.cpp`) — the range-endpoint pin the
liveness sweep structurally cannot provide (a squashed-range scale passes
the sweep); `T3K_SWEEP_KIND_TEST(AmpTremolo)` with the mode-axis KindSpec
(`test/src/all_params_sweep_tests.cpp`); and the chain-load boot-restore
pair (`test/src/chain_load_param_restore_tests.cpp` params + gainDb
round-trip, style identity).

## Pin philosophy: proof-before-fix

Every regression pin from the 2026-12-15 Amp Tremolo wave was required to
FAIL against the broken state (via temporary revert cycles) before it
counted as evidence — a pin that has never been observed failing is a
tautology, not a guard. Session examples: the NAM species-guard pin
reproduced the user's ".wav through the NAM block → speaker" bug (−135.7 dB
rendered-vs-expected against a −60 dB threshold pre-guard, −31.6 dB
post-guard); the gain-scale pin reproduced the squashed "+1 dB" readout
pre-fix; the preset-bar visibility pins (now eight across the waves —
`plugin/ui/testbed/SelfTests.cpp`: ampTremolo `:5924`, bbdChorus `:6031`,
vibrato `:6074`, phaser `:6108`, tapeEcho `:6143`, bbdDelay `:6196`, plus
the ocean/june pins) failed pre-squash-fix; the style-restore pin failed
pre-`prepare()`-fix.

## What green does and does not prove

The suite compiles real plugin sources against the fixtures in
`test/files/` and pulls UI core sources into the test build — so a green
DspTests run does **not** prove the full UI links or renders. GUI behavior
is verified separately via the GUI targets (UiTestbed, TileShot, and
manual/gallery runs). For UI *visibility* claims specifically, the proof
standard is a real-app capture (UiTestbed `--capture` under xvfb) — TileShot
strip PNGs do not paint preset buttons for any kind, shipped references
included, so they are not evidence either way. The UiTestbed suite itself
(`./script/test-ui.sh` under xvfb) ran 338 groups / 3867 checks / 0 failures
at the 2026-12-15 Phaser baseline.

## Machine rules

- The `-j12` cap is machine-wide (parallel C++ builds OOM-killed the cgroup
  at bare `-j32`). Build scripts that hardcode parallelism from
  `$(nproc)` (=32 here) violate it — `script/win-standalone.sh:28` defaults
  to `$(nproc)` (overridable via `T3K_BUILD_PARALLEL`) — so run such
  scripts under `taskset -c 0-11` (`.pi/lessons.md`; nproc respects
  affinity).
- Reference IR captures under `research/ir-refs/` are gitignored local
  material (documented in `.pi/skills/ir-mode-tuning/SKILL.md`); the
  BATCH-REPORT documents describing them are tracked.

## Known-stale material

Two TileShot UI golden images (nam.png, nam-shift.png) are stale after UI
changes and need human re-approval; CI does not check them. The TileShot
`--strip` teardown double-free is pre-existing and cosmetic (exit-code
noise, not a test failure). The `script/test-dsp.sh` SHARD_PLAN unit lists
carry ~370 stale entries (2026-12-15 observation; the runner auto-repacks,
so all tests still execute — recorded debt, not a gate failure). The
`node_model_tests.cpp` palette test name still says "Thirty" while asserting
32 entries (vibrato-era debt, display-only). No factory-table tests exist
for rackreverb or studioreverb (recorded scope gap of the Default-row wave).
