---
type: "Reference"
title: "DSP test suite"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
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

## Counts

The default tier was **1263 tests** as of 2026-12-06. The binary lists
**1316 tests** total across tiers (bench-tier tests are excluded from the
default run). The default-tier count is a lower-bound snapshot — it grows
as pins are added and never as a target to pad.

## Bench tier: the audit probe

The bench tier includes `StudioDelayAuditProbe`
(`test/src/studio_delay_audit_probe.cpp`), the measurement harness built
during the delay audit: mode-distinctness matrices (musical-signal and
sustained-tone), the dirt ladder (measured realised dB, monotonicity),
stability checks, and the gallery WAV renderers that produce the A/B
listening files under `dist-win/earcheck/`. Bench registration lives in
`script/test-dsp.sh` and `test/CMakeLists.txt`.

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
