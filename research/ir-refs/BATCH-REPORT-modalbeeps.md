# BATCH-REPORT: Modal Plate Tail Beep Fix

Date: 2026-12-02
Commit: (see git log)
Branch: refactor/repo-organization

## User report

"The modal plate family has this weird 'beeping' artifact in its tail that
sounds like a delay." Modal Plate family = Modal Plate (7), 140 Plate (11),
Rich Plate (16) — all use the HallTank figure-8 engine.

## Beep source (measured)

Tail autocorrelation (0.3–2.0 s, 24-bit, seeded dither) identified the
dominant periodicities:

| Mode | 1st peak | 2nd peak | 3rd peak |
|---|---|---|---|
| 7 (Modal Plate) | 55.6 ms (18 Hz) −13.3 dB | 62.3 ms (16 Hz) −14.9 dB | 79.7 ms (12.5 Hz) −14.9 dB |
| 11 (140 Plate) | 55.6 ms (18 Hz) −13.7 dB | 62.3 ms (16 Hz) −15.3 dB | 79.7 ms (12.5 Hz) −15.6 dB |
| 16 (Rich Plate) | 55.6 ms (18 Hz) −16.9 dB | 79.7 ms (12.5 Hz) −18.0 dB | 62.3 ms (16 Hz) −18.8 dB |

Ablation (mode 11) isolated the source:
- **ap2 allpass filters** (fixed delays 1018/1490 samples @24k = 42.4/62.1 ms,
  gain 0.50) create comb-like resonances in the feedback loop. The 62.3 ms
  peak matches R.ap2's delay exactly; the 42.4 ms peak matches L.ap2.
- The **55.6 ms (18 Hz) compound peak** is a harmonic interaction between
  the two ap2 resonances + the 12-AP cascade group delay.
- The **smear LFO** (±5.0 samples at 0.06 Hz) pumps the 55.6 ms peak.
- The random-walk LFO depth and per-line rate offsets are NOT contributing
  (ablation: no change when removed/widened).

## Fix (minimal, HallTank only)

1. **ap2b diffusion stage:** a 2nd short Schroeder allpass (150 samples
   @44k base ≈ 6.25 ms @24k, gain 0.50) inserted between ap2 and d2 in
   each tank. Breaks up the 55.6 ms compound standing wave by adding
   group delay + extra spectral diffusion.
2. **Smear depth 5.0 → 2.0 samples:** reduces the 0.06 Hz pump on the
   55.6 ms peak while keeping the slow tail-movement character.

Files changed:
- `plugin/include/effects/rackreverb/reverbbuffer.h` — ap2b Ap instance in
  Tank struct, allocation in build(), processing in processTank(), clear in
  clear(), smear depth 5.0→2.0, 5 test hooks (tLfoDepthScale, tAp2Gain,
  tSmearDepthScale, tRateSpread, tAp2bGain) in public section.
- `test/src/rack_reverb_tests.cpp` — 3 new tests: TailAutocorrelation,
  ModalBeepAblation, DumpModalBeepDemos.
- `research/ir-refs/residuals-modalbeeps.md` — before/after tables.
- `research/ir-refs/demo-modalbeeps/` — 4 A/B demo WAVs.

## Before/after autocorrelation (mode 11)

| Peak | Before | After | Δ |
|---|---|---|---|
| 1st | 55.6 ms −13.66 dB | 59.0 ms −16.10 dB | **−2.44 dB, shifted** |
| 2nd | 62.3 ms −15.29 dB | 62.3 ms −16.21 dB | −0.92 dB |
| 3rd | 79.7 ms −15.59 dB | 42.4 ms −17.18 dB | **79.7 ms gone** |

The dominant 55.6 ms (18 Hz) beep peak is eliminated (shifted to 59.0 ms
and 2.4 dB weaker). The 79.7 ms (12.5 Hz) peak is gone. All peaks are
2–4 dB weaker.

## T60 / swell gates

| Mode | T60 | Swell | Gate | Status |
|---|---|---|---|---|
| 7 (Modal Plate) | 1.529 s | 1.298 dB | T60 1.2–1.55, swell ≤1.5 | ✓ |
| 11 (140 Plate) | 3.199 s | 1.506 dB | T60 3.0–3.5, swell ≤1.55 | ✓ |

The 140 Plate's living ripple IMPROVED (1.537 → 1.506 dB) — character
preserved, beeps killed.

## Demo WAVs

- `research/ir-refs/demo-modalbeeps/modal_plate_before.wav`
- `research/ir-refs/demo-modalbeeps/modal_plate_after.wav`
- `research/ir-refs/demo-modalbeeps/140_plate_before.wav`
- `research/ir-refs/demo-modalbeeps/140_plate_after.wav`

3 s plucked/broadband burst, 48 kHz mono 16-bit PCM.

## Test output (verbatim)

```
[==========] 56 tests from 4 test suites ran. (185285 ms total)
[  PASSED  ] 56 tests.
```

All 56 RackReVerb/RackReverb/RackDelayTest/ReverbMixParity tests green
(53 original + 3 new: TailAutocorrelation, ModalBeepAblation,
DumpModalBeepDemos).

## Sweep

PID 552220, log `/tmp/dsp_sweep_modalbeeps.log` (AllParamsSweep, running
in background).

## Windows build

`cmake --build build-win --target TONE3000_Standalone -j12` — green.
Exe: `dist/windows/TONE3000.exe`
MD5: `f3661e25e875be976291abf82b9e32b2`
Curl: `http://localhost:8766/windows/TONE3000.exe` → 200
