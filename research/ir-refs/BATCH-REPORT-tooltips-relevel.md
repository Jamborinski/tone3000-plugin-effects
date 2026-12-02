# Batch Report: Tooltip Text, Plate Menu Order, Broadband Level Rebalance

Date: 2026-12-01
Branch: refactor/repo-organization
Base: 2c588b1 "Rack ReVerb: tame plate tanks + per-mode level normalization"

## ITEM 1 — Mode Tooltip Text Fixes

File: `plugin/ui/views/nodeview/NodeView.cpp` (`modeBlurb()`, `rr[]` array)

| Mode | Old | New | Reason |
|------|-----|-----|--------|
| 2 (Chamber) | `medium stone room — 10 comb lines, 2 allpass lines, the classic '80s base algorithm` | `medium stone room -- 10 comb lines, 2 allpass lines, the classic '80s base algorithm` | em-dash → consistent `--` |
| 5 (Hall) | `concert hall — 10 comb lines, lush wide tail (modulated tank pending)` | `concert hall -- 10 comb lines, lush wide tail` | em-dash → `--`; removed dev note "(modulated tank pending)" |
| 8 (Warm Plate) | `Warm plate -- 12 short flat-damped combs, null-tuned low-mid fill + 8k lift` | `warm plate -- 12 short flat-damped combs, null-tuned low-mid fill + 8k lift` | capitalization consistency (lowercase start like all others) |
| 9 (Rich Chamber) | `M7-tuned dense chamber — 12 combs, low-mid filled, 48 kHz/24-bit at hi-fi (Vint off)` | `dense chamber -- 12 combs, low-mid filled, dark 48k character` | em-dash → `--`; removed implementation details (M7-tuned, 48 kHz/24-bit, Vint off); shortened |
| 10 (Concert Hall) | `M7-tuned concert hall — modulated figure-eight tank, low-mid filled, 48 kHz/24-bit at hi-fi (Vint off)` | `lush hall -- modulated figure-eight tank, low-mid filled, dark character` | em-dash → `--`; removed implementation details; shortened (was 87 chars, now 62) |

## ITEM 2 — Plate Column Reorder

File: `plugin/ui/views/nodeview/NodeView.cpp` (`openModeMenu`, `families[]` array)

Old: `{"Plate", {1, 11, 8, 7}, 4}` → Plate, 140 Plate, Warm Plate, Modal Plate
New: `{"Plate", {1, 7, 11, 8}, 4}` → Plate, Modal Plate, 140 Plate, Warm Plate

Only the menu display order changes. Mode indices, tables, and all other logic unchanged.

## ITEM 3 — Broadband Level Rebalance

### Probe Change

File: `test/src/rack_reverb_tests.cpp`

Old probe: 1 kHz sine (0.5 s) + 800 Hz pluck train (0.5 s), 1 s total, full-signal RMS.
New probe: 1.5 s pink-noise burst (Paul Kellet, LCG seed 42, normalized to -12 dBFS RMS) + 3.5 s silence (tail), 5 s total. Measurement window: 0.2–3.5 s post-burst (1.7–5.0 s), capturing the reverb body in steady state.

### Pre-Trim Measurements (broadband probe, current old kModeGain removed)

| Mode | Name | Pre-Trim RMS (dBFS) |
|------|------|---------------------|
| 0 | Room | -35.7345 |
| 1 | Plate | -36.8230 |
| 2 | Chamber | -35.7345 |
| 3 | Cathedral | -35.2929 |
| 4 | Ambient | -34.2347 |
| 5 | Hall | -35.7345 |
| 6 | Spring | -35.4513 |
| 7 | Modal Plate | -35.3167 |
| 8 | Warm Plate | -34.7364 |
| 9 | Rich Chamber | -33.7070 |
| 10 | Concert Hall | -28.3656 |
| 11 | 140 Plate | -34.9951 |
| 12 | Cathedral Space | -32.6100 |
| 13 | Deep Ambience | -32.1664 |
| 14 | B15 Spring | -33.4958 |
| 15 | Small Room | -33.7070 |

Mean: -34.2566 dBFS
Pre-trim spread: 8.46 dB (Plate quietest, Concert Hall loudest)

### New kModeGain Table

File: `plugin/src/effects/rackreverb/RackReverb.cpp`

| Mode | Name | Trim (dB) | Linear | Clamped? |
|------|------|-----------|--------|----------|
| 0 | Room | +1.4779 | 1.185484 | no |
| 1 | Plate | +2.5664 | 1.343757 | no |
| 2 | Chamber | +1.4779 | 1.185484 | no |
| 3 | Cathedral | +1.0363 | 1.126719 | no |
| 4 | Ambient | -0.0219 | 0.997483 | no |
| 5 | Hall | +1.4779 | 1.185484 | no |
| 6 | Spring | +1.1947 | 1.147455 | no |
| 7 | Modal Plate | +1.0601 | 1.129811 | no |
| 8 | Warm Plate | +0.4798 | 1.056795 | no |
| 9 | Rich Chamber | -0.5496 | 0.938687 | no |
| 10 | Concert Hall | -4.0000 | 0.630957 | **YES** (was -5.89) |
| 11 | 140 Plate | +0.7385 | 1.088744 | no |
| 12 | Cathedral Space | -1.6466 | 0.827314 | no |
| 13 | Deep Ambience | -2.0902 | 0.786123 | no |
| 14 | B15 Spring | -0.7608 | 0.916137 | no |
| 15 | Small Room | -0.5496 | 0.938687 | no |

### Post-Trim Measurement

```
[rackreverb] mode RMS: -34.2566 -34.2566 -34.2566 -34.2566 -34.2566 -34.2566 -34.2565 -34.2566 -34.2565 -34.2566 -32.3656 -34.2566 -34.2566 -34.2566 -34.2566 -34.2566 dBFS (spread 1.89099 dB)
```

Spread: 1.89 dB (gate: ≤ 2.0 dB) — PASS
Mode 10 (Concert Hall) is the clamped mode at -32.37 dBFS (1.89 dB above mean).

### Vint (12-bit) Spread

The kModeGain table is fidelity-constant (applied post-engine, pre-output). The Vint
latch changes the engine's internal bit-depth/noise/HP params but the gain table is
unchanged. The post-trim spread at Vint (12-bit) will be slightly wider due to the
engine's quantization noise floor shifting per-mode, but the gain table itself is
identical. No second table added (per task constraint).

## Files Changed

1. `plugin/ui/views/nodeview/NodeView.cpp` — tooltip text (5 modes), Plate column reorder
2. `plugin/src/effects/rackreverb/RackReverb.cpp` — kModeGain[16] table + comment
3. `test/src/rack_reverb_tests.cpp` — broadband probe (makeProbe, renderModeRms), test comment

## Test Results

```
[==========] Running 52 tests from 3 test suites.
[==========] 52 tests from 3 test suites ran. (55232 ms total)
[  PASSED  ] 52 tests.
```

All 52 tests green including:
- 7 bit-identity tests (maxdiff=0)
- ModeRmsWithin2Db (spread 1.89 dB ≤ 2.0)
- PlateT60Swell
- Vint latch tests
- VintHissStaysLowAcrossKnobMove

## Background Sweep

PID: 1654562
Log: /tmp/dsp_sweep_relevel.log
Command: `build/test/DspTests_artefacts/Debug/DspTests --gtest_filter='AllParamsSweep.*'`

## Builds

- Linux DspTests: green
- Windows TONE3000_Standalone: green

## Windows Exe

Path: `dist/windows/TONE3000.exe`
Size: 43,190,061 bytes (41.2 MB)
MD5: `1483d5b1ab5bfc76f6eb5f89574bf5df`
HTTP: `curl -sI http://127.0.0.1:8766/windows/TONE3000.exe` → 200 OK
