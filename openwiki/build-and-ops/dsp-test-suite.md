---
type: "Reference"
title: "DSP test suite"
description: "The script/test-dsp.sh gate — runner modes, tier/shard layout, counts, bench tier, what green does and does not prove, machine rules, and the per-effect suite inventory (latest: Amp Tremolo)."
tags: [testing, dsp, test-gate, shards, pins]
openwiki_generated: true
generated: { by: "pi", at: "2026-12-15T15:22:43.102Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-15T15:22:43.102Z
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
  - id: openwiki-source-772b9af726ffc9290c13d3d6
    resource: repo://test/src/studio_delay_audit_probe.cpp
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

## Suite layout

`test/CMakeLists.txt` builds the single DspTests binary from all
`test/src/*_tests.cpp` files. Wave 3 (2026-12-12) split the 3650-line
`rack_delay_tests.cpp`: RackDelay tests stay, TapeEcho tests moved to
`test/src/tape_echo_tests.cpp`, JuneChorus tests to
`test/src/junechorus_tests.cpp` — the test inventory is byte-identical
(1685 tests / 177 suites). New per-effect suites land as
`test/src/<name>_tests.cpp` (newest: `test/src/amptremolo_tests.cpp`,
2026-12-15).

## Counts

The full-gate baseline is **1838 tests, all 6 shards green, 0 failures** as
of 2026-12-15 (historical snapshot: 1685 tests / 177 suites as of
2026-12-12, with 7 environmental skips from absent local fixture material).
Counts are lower-bound snapshots — they grow as pins are added and never as
a target to pad.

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

## Amp Tremolo suite (2026-12-15)

`test/src/amptremolo_tests.cpp` carries 8 tests for the effect:

- `FinitenessAcrossExtremes` (:116) — the full matrix: 3 styles × rate
  {0.5, 12.0} Hz × depth {0.0, 1.0} × extreme gain values × {44.1 kHz,
  96 kHz}; every output sample of both channels asserted `std::isfinite`.
- `MidStreamStyleSwitchIsClickFree` (:144) — style change while playing;
  sample-to-sample delta bounded (3× input amplitude + 0.05).
- `TweedDcBlockHoldsMeanNearZero` (:187) — steady-audio AND silence cases;
  mean-output tolerance 1e-4 against a 0.3 signal, ~47τ settling, and a
  non-vacuous silence guard (`maxAbs > 0.02` — a no-op engine fails).
- `FlatPassThroughAtDepthZero` (:254) — 1e-5 max error for all styles;
  Brownface carries a documented settling window (its depth-0 bypass
  crossfade), Blackface/Tweed exact from sample 1.
- `StylesAreDistinctAtDefaults` (:285) — catches a no-op engine.
- `LevelParityAtDefaults` (:312) — cross-style loudness within 3 dB.
- `IdenticalStereoInputStaysMono` (:344) — pins the 0.0f stereo phase
  offset (authentic mono amp behavior).
- `FactoryPresetSeedsApplyAndRender` (:379) — the preset law test: the 5
  factory rows duplicated verbatim through ChainBlock → `ampTremoloParams()`
  packer → engine, all-finite + audible (peak > 1e-3) renders, Factory row
  == fresh-ChainBlock defaults, and pairwise distinctness over all 10 pairs
  (0.10 nrmsd threshold — 2× the tape_echo precedent, so inert duplicate
  rows fail).

Companion pins elsewhere: `AmpTremoloGainScale.FullRangeAcrossTheKnobFace`
(`test/src/effect_ui_scale_tests.cpp:1360`) — the range-endpoint pin the
liveness sweep structurally cannot provide (a squashed-range scale passes
the sweep); `T3K_SWEEP_KIND_TEST(AmpTremolo)` with the mode-axis KindSpec
(`test/src/all_params_sweep_tests.cpp:128-133`, test at `:812`); and the
chain-load boot-restore pair
(`test/src/chain_load_param_restore_tests.cpp:196` params + gainDb round-trip,
`:297-362` style identity).

## Pin philosophy: proof-before-fix

Every regression pin from the 2026-12-15 Amp Tremolo wave was required to
FAIL against the broken state (via temporary revert cycles) before it
counted as evidence — a pin that has never been observed failing is a
tautology, not a guard. Session examples: the NAM species-guard pin
reproduced the user's ".wav through the NAM block → speaker" bug (−135.7 dB
rendered-vs-expected against a −60 dB threshold pre-guard, −31.6 dB
post-guard); the gain-scale pin reproduced the squashed "+1 dB" readout
pre-fix; the five preset-bar visibility pins (`plugin/ui/testbed/SelfTests.cpp`
— ampTremolo at `:5823-5883`, siblings at `:5884`/`:5930`/`:5973`/`:6026`)
failed pre-squash-fix; the style-restore pin failed pre-`prepare()`-fix.

## What green does and does not prove

The suite compiles real plugin sources against the fixtures in
`test/files/` and pulls UI core sources into the test build — so a green
DspTests run does **not** prove the full UI links or renders. GUI behavior
is verified separately via the GUI targets (UiTestbed, TileShot, and
manual/gallery runs). For UI *visibility* claims specifically, the proof
standard is a real-app capture (UiTestbed `--capture` under xvfb) — TileShot
strip PNGs do not paint preset buttons for any kind, shipped references
included, so they are not evidence either way.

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
noise, not a test failure).
