# Rich Plate (MODE 16) — Differentiation + Tank-Side Re-Tune (residuals 2)

Follow-up to `residuals-richplate.md`. User listening feedback: "rich plate and
warm plate sound very similar". Both are the same family by construction (comb
plate + low-mid fill); the old Rich Plate only added a tank at 0.55 + a darker
top, which THICKENED the comb body rather than transforming it. This pass pushes
Rich Plate along the axes its 5-bed reference pack supports and decides which
side of the algorithm split it belongs to:

- **Pure comb plates:** Plate (1), Warm Plate (8)
- **Pure tank/modal plates:** Modal Plate (7), 140 Plate (11)
- **Rich Plate (16):** was a hybrid → now **TANK-SIDE** (see below).

## Why the two sounded similar (axis analysis)

Rendered both modes' IRs (DumpModeIrs, seeded dither) and nulled BOTH against
the 5 "0.1 Rich Plate" beds (`ir_mean_residual.py`, 0.5 s our-tail window,
10-band Goertzel, level-normalised):

The 5-bed MEAN peaks at **500 Hz** (0.0 dB rel to its own max) with a strong
**63 Hz** body (−1.5) and only a mild HF rolloff (**8 k = −5.4**). The divergence
axes — where the beds sit ABOVE Warm Plate's render — are exactly the low-mid +
HF the figure-eight tank provides:

| band  | 500 | 2k  | 8k  |
|-------|----:|----:|----:|
| bed mean dB | −0.2 | −2.7 | −5.4 |
| Warm Plate (8) dB | −6.1 | −8.4 | −11.9 |
| **beds − Warm Plate** | **+5.9** | **+5.7** | **+6.5** |

Warm Plate (comb-only) runs dark at 500 Hz, 2 k and 8 k — max |residual| vs the
5-bed mean is **6.57 dB @ 8 k** (over the ~6 dB bar). The old Rich Plate (tank
0.55) was closer (5.73 dB) but the comb body (12 combs) was still the dominant
voice, so it only thickened Warm Plate.

## Placement decision: TANK-SIDE (Modal Plate family)

The beds' signature is a 500 Hz peak + 63 Hz body + live 2–8 k — the modal/tank
character, not the 12-comb metallic comb shape. So Rich Plate is pushed
**tank-dominant**: `hallTankLevel 0.55 → 0.80` (the same tank class as the pure
modal plates — Modal Plate 0.85 / 140 Plate 0.87 — but with the comb texture left
underneath: `numCombs 12` vs the pure tanks' `numCombs 0`). `tankLoopGain 0.30`
kept (< 1, the tank's T60). The comb body stays as texture; the tank becomes the
dominant voice. **Rich Plate → the Modal Plate menu column** `{7, 11, 16}`.

## Mode Parameters (before → after)

Only `hallTankLevel` changes (the main modal axis). All other fields untouched.

| Field | before | after | Note |
|-------|-------:|------:|------|
| hallTankLevel | 0.55 | **0.80** | tank-dominant (modal-plate class) |
| (all 17 other fields) | — | unchanged | preDelay 0, hfDamp 10000, 12 combs, fb 0.78, diffuse 0.85, baseDelay 6, scale 0.15, dark 1.0, hp 0.03, fill 0.45, tankLoopGain 0.30 |

## Residuals (before vs after, vs 5-bed mean, 125 Hz–8 kHz)

`ir_mean_residual.py rendered/Rich Plate.wav <5 beds>`:

| band  | 125 | 250 | 500 | 1k  | 2k  | 4k  | 8k  |
|-------|----:|----:|----:|----:|----:|----:|----:|
| **before** (tank 0.55) | −1.5 | +2.7 | −2.4 | +2.3 | −4.2 | −0.7 | **−5.7** |
| **after** (tank 0.80)  | −0.9 | +2.8 | −1.3 | +2.5 | −2.5 | −1.2 | **−4.0** |

- **max |residual| 125–8 k: 5.73 dB → 3.97 dB** @ 8 k (now comfortably ≤ 6 dB).
- The tank push lifts every divergence axis: **500 Hz −2.4 → −1.3**, **2 k
  −4.2 → −2.5**, **8 k −5.7 → −4.0**, **63 Hz +1.3 → +0.4** (the tank carries the
  low-mid body + lifts the 2–8 k the comb body runs dark).
- Warm Plate (8) is unchanged: max |residual| **6.57 dB @ 8 k** — so the two modes
  now sit on opposite sides of the beds (Rich Plate matches the modal beds, Warm
  Plate stays the metallic comb). That is the perceptual separation.

## Per-bed residuals (after: tank 0.80)

`ir_null.py rendered/Rich Plate.wav <bed>` — max |diff| over 125 Hz–8 k:

| bed  | T60   | max |diff| 125–8k | worst band |
|------|-------|-----:|------------|
| 35   | 0.420 s | 4.0 dB | 8 k |
| 42   | 0.798 s | 4.3 dB | 8 k |
| 50   | 1.479 s | 5.7 dB | 8 k (the brightest-8 k bed) |
| 55   | 1.821 s | 4.2 dB | 1 k |
| 59   | 2.843 s | 4.0 dB | 250 |

(T60 from `t60_probe.py`; our rendered IRs' tails do not reach the probe's 60 dB
floor inside the 4 s window, so the probe saturates at 3.7 s for every mode — the
per-band residual, not T60, is the tuning metric. The bed T60 median 1.479 s is
what `feedback 0.78` targets.)

## Level re-flatten (kModeGain[16])

The 0.55 → 0.80 tank push raised mode 16's broadband level +0.3696 dB (post-old-
gain probe −33.887 dBFS). Re-flattened to the probe mean (−34.2566 dBFS):

- `kModeGain[16]`: **0.965858 → 0.925634** (−0.3017 → −0.6707 dB)
- `ModeRmsWithin2Db`: mode 16 now lands at **−34.2565 dBFS** (target −34.2566,
  within 0.0001 dB); 18-mode spread 2.5001 dB (the +2.5 Plate/Warm-Plate nudge).

## A/B demo

`research/ir-refs/demo_richplate_vs_warmplate.py` (numpy FFT-convolution of a
3 s seeded plucked/broadband burst with each mode's rendered wet IR, both
peak-normalised to −3 dBFS):

- `research/ir-refs/demo-richplate-vs-warmplate/warm_plate_mode8.wav`
- `research/ir-refs/demo-richplate-vs-warmplate/rich_plate_mode16.wav`

Rich Plate reads rounder / warmer / more modal (the tank fills the 500 Hz + 2–8 k
and adds a smooth figure-eight body); Warm Plate stays metallic and comb-driven.

## What stayed bit-identical

Rows 0–15 + 17 untouched. The 7 bit-identity tests (EarlyStyle / Fdn / Shimmer /
HallTank / Spring / LowMidFill / ModalPlate) all report `maxdiff = 0`. Only
`hallTankLevel` on row 16 + `kModeGain[16]` changed.
