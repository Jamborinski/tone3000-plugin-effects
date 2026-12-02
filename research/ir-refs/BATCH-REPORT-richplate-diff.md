# BATCH-REPORT — Rich Plate differentiation + Plate/Modal Plate menu split

Two items, one commit:
1. **Differentiate Rich Plate (mode 16) from Warm Plate (mode 8)** — user feedback
   "rich plate and warm plate sound very similar".
2. **Split the mode-menu Plate column into Plate (comb) + Modal Plate (tank)** —
   7 → 8 columns, total width must NOT grow.

## Item 1 — axis analysis

**What made them similar.** Both are the same family by construction (12-comb
plate + low-mid fill). The old Rich Plate only added a figure-eight tank at
`hallTankLevel 0.55` + a darker top, which THICKENED the comb body rather than
transforming it — the 12-comb metallic voice stayed dominant, so Rich Plate read
as "a slightly fuller Warm Plate".

**What now separates them.** The 5 "0.1 Rich Plate" beds (`ir_mean_residual.py`,
0.5 s our-tail window, 10-band Goertzel) peak at **500 Hz** with a strong
**63 Hz** body and only a mild HF rolloff (**8 k = −5.4**). The divergence axes —
where the beds sit ABOVE Warm Plate's render — are the low-mid + HF the tank
provides:

| band  | 500 | 2k  | 8k  |
|-------|----:|----:|----:|
| 5-bed mean | −0.2 | −2.7 | −5.4 |
| Warm Plate (8) | −6.1 | −8.4 | −11.9 |
| **beds − Warm Plate** | **+5.9** | **+5.7** | **+6.5** |

Warm Plate (comb-only) max |residual| vs the mean is **6.57 dB @ 8 k** (over the
~6 dB bar). Pushing Rich Plate tank-dominant makes it match the modal beds while
Warm Plate stays the metallic comb — the two now sit on opposite sides of the
reference, which is the perceptual separation.

**Which side Rich Plate landed on + why: TANK-SIDE (Modal Plate family).** The
beds' signature (500 Hz peak + 63 Hz body + live 2–8 k) is the modal/tank
character, not the 12-comb comb shape. So `hallTankLevel 0.55 → 0.80` — the same
tank class as the pure modal plates (Modal Plate 0.85 / 140 Plate 0.87) but with
the comb texture left underneath (`numCombs 12` vs the pure tanks' `numCombs 0`).
`tankLoopGain 0.30` kept (< 1). **Rich Plate → the Modal Plate menu column.**

## Before / after row 16

Only `hallTankLevel` changed (the main modal axis) + the level re-flatten.

| Field | before | after |
|-------|-------:|------:|
| hallTankLevel | 0.55 | **0.80** |
| kModeGain[16] | 0.965858 (−0.3017 dB) | **0.925634 (−0.6707 dB)** |
| (all other 17 fields) | unchanged | unchanged |

Full after row:
`{0.0f, 10000.0f, 12, 0.78f, 0.85f, 1, 0.05f, 0.65f, 6.0f, 0.15f, 1.0f, 0.03f, 0.0f, 0.0f, 0.80f, 0.0f, 0.45f, 0.30f}`

## Residual tables (vs 5-bed mean, 125 Hz–8 kHz)

| band  | 125 | 250 | 500 | 1k  | 2k  | 4k  | 8k  | max |
|-------|----:|----:|----:|----:|----:|----:|----:|----:|
| before (tank 0.55) | −1.5 | +2.7 | −2.4 | +2.3 | −4.2 | −0.7 | −5.7 | **5.73 dB** |
| after (tank 0.80)  | −0.9 | +2.8 | −1.3 | +2.5 | −2.5 | −1.2 | −4.0 | **3.97 dB** |
| Warm Plate (8)     |  0.0 | −0.1 | −5.9 | +1.4 | −5.7 | −1.2 | −6.6 | **6.57 dB** |

The tank push lifts every divergence axis (500 −2.4→−1.3, 2 k −4.2→−2.5,
8 k −5.7→−4.0, 63 +1.3→+0.4). Per-bed max |diff| 125–8 k (after):
35 → 4.0, 42 → 4.3, 50 → 5.7 (brightest-8 k bed), 55 → 4.2, 59 → 4.0 dB. Full
tables: `residuals-richplate2.md`.

## Item 2 — menu width math (HARD CONSTRAINT: 8-col ≤ 7-col total)

Layout: `total = n·colWidth + (n−1)·kColGap`, `kColGap = 4`
(`plugin/ui/widgets/ContextMenu.h` Column ctor).

| | columns | colWidth | total px |
|---|--------:|---------:|---------:|
| **before** | 7 | 130 | **934** |
| **after**  | 8 | 113 | **932** |

**932 ≤ 934 ✓** (2 px narrower). New column split (NodeView.cpp `openModeMenu`):

```
Room{0,15} · Plate{1,8} · Modal Plate{7,11,16} · Chamber{2,9} ·
Hall{5,10,17} · Cathedral{3,12} · Ambience{4,13} · Spring{6,14}
```

Text fit: the longest label "Cathedral Space" = 89.4 px @ 12 px (PIL/Arimo
measure). The compressed column (`kContextTight`: padX 10, font 12) gives a 93 px
text area (113 − 2·10) → fits with 3.6 px margin. `kContextTight` is threaded
only to the mode menu (ContextMenu/MenuRow/NodeView); every other menu keeps
`kContext` (font 13, padX 12) unchanged.

## A/B demo WAVs

`research/ir-refs/demo_richplate_vs_warmplate.py` (numpy FFT-convolution of a 3 s
seeded plucked/broadband burst with each mode's rendered wet IR, both peak-normalised
to −3 dBFS):
- `research/ir-refs/demo-richplate-vs-warmplate/warm_plate_mode8.wav`
- `research/ir-refs/demo-richplate-vs-warmplate/rich_plate_mode16.wav`

(Rich Plate: rounder/warmer/more modal; Warm Plate: metallic/comb-driven.)

## Test output (verbatim)

`build/test/DspTests_artefacts/Debug/DspTests --gtest_filter='RackReVerb.*:RackReverb.*:RackDelayTest.*:ReverbMixParity.*'`

```
[rackreverb] mode RMS: -34.2566 -31.7566 -34.2566 -34.2566 -34.2566 -34.2566 -34.2565 -34.2566 -31.7565 -34.2566 -32.3656 -34.2566 -34.2566 -34.2566 -34.2566 -34.2566 -34.2565 -34.2566 dBFS (spread 2.5001 dB)
[rackreverb] earlyStyle=0 A/B maxdiff: 0
[rackreverb] fdnLevel=0 A/B maxdiff: 0
[rackreverb] shimmerLevel=0 A/B maxdiff: 0
[rackreverb] hallTankLevel=0 A/B maxdiff: 0
[rackreverb] springLevel=0 A/B maxdiff: 0
[rackreverb] fillLevel=0 A/B maxdiff: 0
[rackreverb] modalPlate hallTankLevel=0.85 A/B maxdiff: 0
[  OK  ] RackReverb.ModeRmsWithin2Db (23134 ms)
[  OK  ] RackReverb.VintLatchReseedsFidelityParams (927 ms)
[  OK  ] RackReVerb.EarlyStyleBitIdentity (80 ms)
[  OK  ] RackReVerb.FdnBitIdentity (90 ms)
[  OK  ] RackReVerb.ShimmerBitIdentity (156 ms)
[  OK  ] RackReVerb.HallTankBitIdentity (86 ms)
[  OK  ] RackReVerb.SpringStageBitIdentity (122 ms)
[  OK  ] RackReVerb.LowMidFillBitIdentity (84 ms)
[  OK  ] RackReVerb.ModalPlateBitIdentity (83 ms)
[  OK  ] RackReVerb.PlateT60Swell (335 ms)
[  OK  ] RackReVerb.VintHissStaysLowAcrossKnobMove (2019 ms)
[==========] 53 tests from 4 test suites ran. (81728 ms total)
[  PASSED  ] 53 tests.
```

All 53 green: 7 bit-identities `maxdiff = 0` (rows 0–15 + 17 untouched),
PlateT60Swell, Vint latches, VintHiss, ModeRmsWithin2Db (mode 16 = −34.2565,
target −34.2566).

## Sweep (background)

- **PID 219544** · log `/tmp/dsp_sweep_richplate2.log` ·
  `--gtest_filter='AllParamsSweep.*'` · left running (not killed).
- The pre-existing sweep PID 145118 was left alone per the brief (it finished on
  its own during this run).

## Builds

- **Linux DSP:** `cmake --build build --target DspTests -j12` → `[100%] Built
  target DspTests` (green).
- **Windows (MinGW x86_64-w64-mingw32):** `cmake --build build-win --target
  TONE3000_Standalone -j12` → `[100%] Built target TONE3000_Standalone` (green —
  also proves the UI menu changes compile).

## Exe + curl

- md5 `b492bb728f12f0e8e184492d86636674`
  (`build-win/plugin/TONE3000_artefacts/Release/Standalone/TONE3000.exe`, staged
  to `dist/windows/TONE3000.exe`).
- `curl http://localhost:8766/windows/TONE3000.exe` → **200** (43191589 bytes).
