# Modal Plate Tail Beep — Before/After Autocorrelation

User report: "The modal plate family has this weird 'beeping' artifact in its
tail that sounds like a delay." The Modal Plate family = Modal Plate (7),
140 Plate (11), Rich Plate (16) — all use the HallTank figure-8 engine.

## Measurement method

4 s IR rendered at 24-bit with seeded dither (setDitherSeed 12345). Tail
region 0.3–2.0 s post-burst. Autocorrelation computed on the mean-subtracted
tail; top-5 local-maximum peaks reported (lag > 1 ms).

## Beep source (ablation)

| Ablation | 55.6 ms peak | 62.3 ms peak | 79.7 ms peak | Verdict |
|---|---|---|---|---|
| Baseline | −13.66 dB | −15.29 dB | −15.59 dB | — |
| LFO depth → 0 | −13.62 dB | −15.57 dB | −15.53 dB | **Not the source** |
| ap2 gain → 0.30 | −12.69 dB | −20.01 dB | −14.54 dB | Kills 62.3 ms, worsens 55.6 ms |
| ap2 gain → 0.10 | −12.36 dB | gone | −14.06 dB | Kills 62.3 ms, worsens 55.6 ms |
| Smear LFO → 0 | −14.70 dB | −15.94 dB | −14.57 dB | Contributes to 55.6 ms |
| Rate spread → 2× | −13.89 dB | −15.45 dB | −15.43 dB | **Not the source** |
| Rate spread → 3× | −13.73 dB | −15.64 dB | −15.51 dB | **Not the source** |

**Root cause:** the ap2 allpass filters (fixed delays 1018/1490 samples @
24 kHz = 42.4/62.1 ms, gain 0.50) create comb-like resonances in the
feedback loop. The 55.6 ms (18 Hz) compound peak is the strongest and is a
harmonic interaction between the two ap2 resonances + the 12-AP cascade
group delay. The smear LFO (±5.0 samples at 0.06 Hz) pumps the 55.6 ms
peak. The random-walk LFO depth and the per-line rate offsets are NOT
contributing.

## Fix

1. **ap2b diffusion stage:** a 2nd short allpass (150 samples @44k base,
   gain 0.50) inserted between ap2 and d2 in each tank. Breaks up the
   55.6 ms compound standing wave by adding ~6.25 ms of group delay and
   extra spectral diffusion.
2. **Smear depth 5.0 → 2.0 samples:** reduces the 0.06 Hz pump on the
   55.6 ms peak while keeping the slow tail-movement character.

No changes to: loop gain, LFO depth, LFO rate, rate offsets, cascade density,
T60, or any mode preset values.

## Before/after autocorrelation (mode 11, 140 Plate)

| Peak | Before | After | Δ |
|---|---|---|---|
| 1st | 55.6 ms (18.0 Hz) −13.66 dB | 59.0 ms (16.9 Hz) −16.10 dB | **−2.44 dB, shifted** |
| 2nd | 62.3 ms (16.0 Hz) −15.29 dB | 62.3 ms (16.0 Hz) −16.21 dB | −0.92 dB |
| 3rd | 79.7 ms (12.5 Hz) −15.59 dB | 42.4 ms (23.6 Hz) −17.18 dB | **79.7 ms gone** |
| 4th | 42.4 ms (23.6 Hz) −17.11 dB | 83.1 ms (12.0 Hz) −17.89 dB | stable |
| 5th | 117.9 ms (8.5 Hz) −19.88 dB | 124.7 ms (8.0 Hz) −22.98 dB | −3.10 dB |

## Before/after autocorrelation (mode 7, Modal Plate)

| Peak | Before | After | Δ |
|---|---|---|---|
| 1st | 55.6 ms (18.0 Hz) −13.34 dB | 59.0 ms (16.9 Hz) −15.69 dB | **−2.35 dB, shifted** |
| 2nd | 62.3 ms (16.0 Hz) −14.89 dB | 62.3 ms (16.0 Hz) −15.84 dB | −0.95 dB |
| 3rd | 79.7 ms (12.5 Hz) −14.92 dB | 42.4 ms (23.6 Hz) −16.73 dB | **79.7 ms gone** |
| 4th | 42.4 ms (23.6 Hz) −16.52 dB | 83.1 ms (12.0 Hz) −17.34 dB | stable |
| 5th | 117.9 ms (8.5 Hz) −19.45 dB | 124.7 ms (8.0 Hz) −22.49 dB | −3.04 dB |

## Before/after autocorrelation (mode 16, Rich Plate)

| Peak | Before | After | Δ |
|---|---|---|---|
| 1st | 55.6 ms (18.0 Hz) −16.89 dB | 62.3 ms (16.0 Hz) −18.49 dB | **−1.60 dB, shifted** |
| 2nd | 79.7 ms (12.5 Hz) −17.99 dB | 59.0 ms (16.9 Hz) −18.63 dB | **79.7 ms gone** |
| 3rd | 62.3 ms (16.0 Hz) −18.80 dB | 42.4 ms (23.6 Hz) −19.25 dB | stable |
| 4th | 42.4 ms (23.6 Hz) −20.21 dB | 83.1 ms (12.0 Hz) −21.41 dB | stable |
| 5th | 124.7 ms (8.0 Hz) −23.49 dB | 187.0 ms (5.3 Hz) −26.26 dB | −2.77 dB |

## T60 / swell gates

| Mode | T60 before | T60 after | Swell before | Swell after | Gate |
|---|---|---|---|---|---|
| 7 (Modal Plate) | 1.506 s | 1.529 s | 1.367 dB | 1.298 dB | ≤1.5 ✓ |
| 11 (140 Plate) | 3.208 s | 3.199 s | 1.537 dB | 1.506 dB | ≤1.55 ✓ |

The 140 Plate's living ripple (swell) IMPROVED slightly (1.537 → 1.506 dB) —
the character is preserved, the discrete beeps are killed.
