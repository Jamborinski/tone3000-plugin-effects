---
type: "Reference"
title: "DSP test suite"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-12T19:16:20.376Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T19:16:20.376Z
sources:
  - id: openwiki-source-8037e2358a2c4f9b2c722a11
    resource: repo://AGENTS.md
  - id: openwiki-source-fbe20d668cd183c9fb53adb2
    resource: repo://script/test-dsp.sh
  - id: openwiki-source-4b8e7dce368774e92d99ea30
    resource: repo://test/CMakeLists.txt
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
exit code alone.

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
(1685 tests / 177 suites).

## Counts

The binary lists **1685 tests** across all tiers as of 2026-12-12 (0 failed,
7 environmental skips from absent local fixture material); the default tier
is **1626** after the bench-tier exclusion, and the bench tier is the 59
`BENCHMARK_TESTS`. Counts are lower-bound snapshots — they grow as pins are
added and never as a target to pad.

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

## What green does and does not prove

The suite compiles real plugin sources against the fixtures in
`test/files/` and pulls UI core sources into the test build — so a green
DspTests run does **not** prove the full UI links or renders. GUI behavior
is verified separately via the GUI targets (UiTestbed, TileShot, and
manual/gallery runs).

## Machine rules

- Run under `taskset -c 0-11` (the `-j12` cap rule): bare `-j32` on
  parallel builds has OOM-killed the machine cgroup before.
- Reference IR captures under `research/ir-refs/` are gitignored local
  material; the BATCH-REPORT documents describing them are tracked. Tests
  that load those fixtures skip gracefully when the material is absent.

## Known-stale material

Two TileShot UI golden images (nam.png, nam-shift.png) are stale after UI
changes and need human re-approval; CI does not check them. The TileShot
`--strip` teardown double-free is pre-existing and cosmetic (exit-code
noise, not a test failure).
