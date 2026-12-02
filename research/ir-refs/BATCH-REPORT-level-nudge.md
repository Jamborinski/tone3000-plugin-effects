# Batch Report: Perceptual Level Nudge — Plate and Warm Plate

Date: 2026-12-01
Branch: refactor/repo-organization
Base: 846a368 "Rack ReVerb: tooltip text, plate menu order, broadband level rebalance"

## ITEM — Perceptual level nudge: Plate and Warm Plate are QUIET

The user stages at 100 % mix (= exactly the engine output the probe measures). In their
A/B, **Plate (mode 1) and Warm Plate (mode 8) sound quiet** compared to the other modes.
(Apply a constant gain nudge only to the two modes; do NOT cut the modes the earlier
"modal/140 plates loud" reading implied.)

The `kModeGain[16]` table already probe-flattens all 16 modes to the pre-nudge mean
(-34.2566 dBFS). This pass adds a **+2.5 dB user perceptual nudge** on top of the probe-
flatten for exactly two modes:

- Mode 1 (Plate): +2.5 dB
- Mode 8 (Warm Plate): +2.5 dB
- All other 14 modes: UNCHANGED.

The nudge is a constant per-mode gain (post M/S width fold, pre return, engine untouched),
so the 7 bit-identity A/B renders stay sample-identical (maxdiff = 0).

## New kModeGain Table

File: `plugin/src/effects/rackreverb/RackReverb.cpp`

Only two rows change; the other 14 are byte-identical to 846a368.

| Mode | Name | Old linear | New linear | Old (dB) | New (dB) | Delta |
|------|------|-----------|-----------|----------|----------|-------|
| 1 | Plate | 1.343757 | **1.791929** | +2.5664 | +5.0664 | **+2.5 nudge** |
| 8 | Warm Plate | 1.056795 | **1.409259** | +0.4798 | +2.9798 | **+2.5 nudge** |

(The nudge factor is 10^(2.5/20) = 1.333521432; new = old * 1.333521432, verified to
exactly +2.5 dB over the old float32 value.)

## Test Update

File: `test/src/rack_reverb_tests.cpp` (`RackReverb.ModeRmsWithin2Db`)

The broadband pink-noise probe is unchanged. The assertion changed from a single 16-mode
spread gate (`spread <= 2.0 dB`) to **per-mode targets**: each mode's measured RMS must
equal `(pre-nudge mean -34.2566 dBFS + offset)` within +/-0.5 dB, where:

- offset = **+2.5 dB** for modes 1 (Plate) and 8 (Warm Plate) — the nudge.
- offset = **+1.89 dB** for mode 10 (Concert Hall) — the **clamp residual**: its flatten
  gain is clamped at -4.0 dB but its pre-trim deficit was -5.89 dB, so 1.89 dB stays above
  the mean. (The original spec's "0 dB for the rest" assumed every other mode sat exactly
  on the mean, which the pre-existing clamped mode 10 does not; supervisor confirmed the
  +1.89 clamp-residual offset on 2026-12-01.)
- offset = **0 dB** for the other 13 modes.

The 16-mode spread is still printed for visibility (it is now ~2.5 dB by construction from
the nudge, so it is no longer asserted at the old <=2.0 dB band).

### Per-Mode Measured vs Target (verbatim)

```
[rackreverb] mode RMS: -34.2566 -31.7566 -34.2566 -34.2566 -34.2566 -34.2566 -34.2565 -34.2566 -31.7565 -34.2566 -32.3656 -34.2566 -34.2566 -34.2566 -34.2566 -34.2566 dBFS (spread 2.5001 dB)
```

| Mode | Name | Measured (dBFS) | Target (dBFS) | Offset | \|err\| (dB) |
|------|------|-----------------|---------------|--------|-------------|
| 0 | Room | -34.2566 | -34.2566 | 0 | 0.000 |
| 1 | Plate | -31.7566 | -31.7566 | +2.5 | 0.000 |
| 2 | Chamber | -34.2566 | -34.2566 | 0 | 0.000 |
| 3 | Cathedral | -34.2566 | -34.2566 | 0 | 0.000 |
| 4 | Ambient | -34.2566 | -34.2566 | 0 | 0.000 |
| 5 | Hall | -34.2566 | -34.2566 | 0 | 0.000 |
| 6 | Spring | -34.2565 | -34.2566 | 0 | 0.000 |
| 7 | Modal Plate | -34.2566 | -34.2566 | 0 | 0.000 |
| 8 | Warm Plate | -31.7565 | -31.7566 | +2.5 | 0.000 |
| 9 | Rich Chamber | -34.2566 | -34.2566 | 0 | 0.000 |
| 10 | Concert Hall | -32.3656 | -32.3666 | +1.89 (clamp) | 0.001 |
| 11 | 140 Plate | -34.2566 | -34.2566 | 0 | 0.000 |
| 12 | Cathedral Space | -34.2566 | -34.2566 | 0 | 0.000 |
| 13 | Deep Ambience | -34.2566 | -34.2566 | 0 | 0.000 |
| 14 | B15 Spring | -34.2566 | -34.2566 | 0 | 0.000 |
| 15 | Small Room | -34.2566 | -34.2566 | 0 | 0.000 |

All 16 within +/-0.5 dB of their target. Spread 2.5001 dB (was 1.89 dB before the nudge,
now +2.5 dB by construction from the two boosted plate modes).

## Files Changed

1. `plugin/src/effects/rackreverb/RackReverb.cpp` — kModeGain[16] table (modes 1, 8) + comment
2. `test/src/rack_reverb_tests.cpp` — ModeRmsWithin2Db per-mode target assertion + comment

No engine, plate-loop, dither, or other files touched.

## Test Results (verbatim)

```
[==========] Running 52 tests from 3 test suites.
[----------] 39 tests from RackDelayTest
[----------] 2 tests from RackReverb
[rackreverb] mode RMS: -34.2566 -31.7566 -34.2566 -34.2566 -34.2566 -34.2566 -34.2565 -34.2566 -31.7565 -34.2566 -32.3656 -34.2566 -34.2566 -34.2566 -34.2566 -34.2566 dBFS (spread 2.5001 dB)
[       OK ] RackReverb.ModeRmsWithin2Db (19293 ms)
[       OK ] RackReverb.VintLatchReseedsFidelityParams (885 ms)
[----------] 11 tests from RackReVerb
[       OK ] RackReVerb.EarlyStyleBitIdentity (77 ms)
[       OK ] RackReVerb.FdnBitIdentity (86 ms)
[       OK ] RackReVerb.ShimmerBitIdentity (149 ms)
[       OK ] RackReVerb.HallTankBitIdentity (90 ms)
[       OK ] RackReVerb.SpringStageBitIdentity (119 ms)
[       OK ] RackReVerb.LowMidFillBitIdentity (81 ms)
[       OK ] RackReVerb.ModalPlateBitIdentity (81 ms)
[       OK ] RackReVerb.DumpModeIrs (2572 ms)
[       OK ] RackReVerb.DumpDarkTankSweeps (6709 ms)
[       OK ] RackReVerb.PlateT60Swell (313 ms)
[       OK ] RackReVerb.VintHissStaysLowAcrossKnobMove (1933 ms)
[==========] 52 tests from 3 test suites ran. (55267 ms total)
[  PASSED  ] 52 tests.
```

All 52 green including the 7 bit-identities (maxdiff = 0), PlateT60Swell, the Vint latch
tests, and VintHissStaysLowAcrossKnobMove — confirming the nudge is a clean constant gain.

## Background Sweep

PID: 1729601
Log: /tmp/dsp_sweep_nudge.log
Command: `build/test/DspTests_artefacts/Debug/DspTests --gtest_filter='AllParamsSweep.*'`
Launched: `setsid nohup timeout 5400 ... > /tmp/dsp_sweep_nudge.log 2>&1 &`
Note: the earlier sweep (PID 1654562, log /tmp/dsp_sweep_relevel.log) had already
completed and was left untouched (not killed).

## Builds

- Linux full build (`cmake --build build -j12`): green (RC 0, all targets)
- Linux DspTests (`cmake --build build --target DspTests -j12`): green (RC 0)
- Windows TONE3000_Standalone (`cmake --build build-win --target TONE3000_Standalone -j12`): green (RC 0)

## Windows Exe

Path: `dist/windows/TONE3000.exe`
Size: 43,190,061 bytes (41.2 MB)
MD5: `4be8f25edde257999eb2c2d02e5b17cf`
HTTP: `curl -sI http://127.0.0.1:8766/windows/TONE3000.exe` -> 200 OK (Content-Length 43190061)
