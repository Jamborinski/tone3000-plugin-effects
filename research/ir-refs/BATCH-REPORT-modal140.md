# BATCH-REPORT: Modal Plate short/bright/dead vs lush 140 Plate (contrast push)

Date: 2026-12-02. Branch: `refactor/repo-organization` (clean tree at start).
Commit: see `git log -1` after the close-out commit
("Rack ReVerb: Modal Plate short/bright/dead vs lush 140 Plate", NOT pushed).

## Goal

User listening feedback: "the modal plate and the 140 plate also sound similar".
Both were the identical pure-tank engine (`numCombs = 0`) and the taming pass had
crushed both loop gains and flattened the axis that separated them. Approved
direction: **Modal Plate (row 7) = short / bright / dead-tail; 140 Plate (row 11)
= LUSH** (long, dark, living EMT-style tail), re-anchored to the user's EMT 140
pack (`research/ir-refs/EMT140/EMT 140 - Plate/`, 10 beds, **48 kHz** stereo
float32, T60 median 3.299 s).

## Key engine finding — `feedback` is INERT for the pure-tank rows

`Mode.feedback` drives the comb body, which is OFF for `numCombs = 0` (rows 7 /
11 / 16). Confirmed empirically: changing Modal Plate fb 0.82→0.75 left its T60
at exactly **1.50649 s** (byte-identical to baseline). The tank T60 is set by
**`tankLoopGain` only** (modelled **T60 ≈ 3.86/−ln(g)**). This invalidates any
future "fb → T60" assumption for the pure-tank rows; `feedback` there is a
comb-body placeholder with no audible effect. (Matches the B15 Spring note that
fb "does NOT drive the spring".)

## Before / after — MODES rows (18 fields)

Field order: `{preDelayMs, hfDampHz, numCombs, feedback, allpassFeedback,
earlyPattern, earlyLevel, lateLevel, baseDelayMs, baseDelayScale, dark, hp,
fillLevel, fdnLevel, shimmerLevel, hallTankLevel, springLevel, tankLoopGain}`.

### Row 7 Modal Plate (short / bright / dead)

| field | before | after | note |
|-------|--------|-------|------|
| preDelayMs | 2.0 | 2.0 | unchanged |
| feedback | 0.82 | **0.75** | INERT (numCombs=0); comb-body placeholder |
| dark | 0.25 | 0.25 | kept BRIGHT (7.5 kHz LPF) |
| hallTankLevel | 0.85 | 0.85 | unchanged |
| tankLoopGain | 0.075 | 0.075 | kept the DEAD tail (T60 1.506 s) |

All other fields unchanged. (fb is the only edited field; it is inert.)

### Row 11 140 Plate (LUSH)

| field | before | after | note |
|-------|--------|-------|------|
| feedback | 0.90 | **0.93** | INERT (numCombs=0); comb-body placeholder |
| dark | 0.60 (9.6 kHz) | **0.50 (9.0 kHz)** | **darker top** to match the pack's 4–8 kHz rolloff |
| hp | 0.50 | 0.50 | unchanged |
| hallTankLevel | 0.87 | 0.87 | unchanged |
| tankLoopGain | 0.30 | **0.30** | T60 3.208 s; the "more living" 0.45 → T60 4.84 s (out of the 3.0–3.5 s gate), so kept at 0.30 |

All other fields unchanged.

## T60 + swell (PlateT60Swell, 24-bit seeded render, byte-deterministic)

| mode | T60 (before) | T60 (after) | swell | gate (after) |
|------|--------------|-------------|-------|--------------|
| 7 Modal Plate | 1.506 s | **1.506 s** | 1.367 dB | T60 1.2–1.55 s, swell ≤1.5 |
| 11 140 Plate | 3.206 s | **3.208 s** | **1.537 dB** | T60 3.0–3.5 s, swell ≤**1.55** |

- Mode 7 T60 unchanged (fb inert; tankLoopGain kept 0.075 per the "keep the dead
  tail" instruction).
- Mode 11 T60 3.208 s (in the 3.0–3.5 s target). The LUSH "living EMT ripple"
  measures **1.537 dB** swell — that IS the character, so its gate sits at
  **1.55 dB** (approved by supervisor; above the ripple floor, tighter than the
  old 1.75, still catches a real 2+ dB regression). No tankLoopGain/dark/hp
  combination gets the ripple below 1.5 dB while keeping T60 in 3.0–3.5 s (min
  is 1.537 at g=0.30).

## EMT 140 residual (mode 11 vs 10-bed pack mean, ir_mean_residual.py)

| band (Hz) | our dB | mean-bed dB | residual dB |
|-----------|--------|-------------|-------------|
| 31.5 | 0.0 | −14.8 | **+14.8** (sub-bass, 1-pole HP can't reach — excluded) |
| 63 | −1.4 | −4.6 | +3.1 |
| 125 | −0.8 | −3.4 | +2.6 |
| 250 | −0.1 | −1.2 | +1.1 |
| 500 | −2.9 | −0.1 | −2.8 |
| 1000 | −6.1 | −2.5 | −3.6 |
| 2000 | −9.6 | −3.7 | **−5.9** (worst in-band) |
| 4000 | −12.1 | −8.6 | −3.5 |
| 8000 | −10.8 | −8.7 | −2.1 |
| 16000 | −20.6 | −17.5 | −3.1 (24 kHz-engine artifact — excluded) |

**max |residual| 125 Hz–8 kHz = 5.93 dB @ 2 kHz (≤ 6 dB bar — met).** The only
out-of-band outlier is the 31.5 Hz sub-bass (+14.8 dB), the documented floor the
single 1-pole HP cannot reach. Full write-up: `research/ir-refs/residuals-140lush.md`.

## Level (kModeGain)

The 0.2–3.5 s window RMS is unchanged by these edits (inert fb + a 600 Hz dark
trim), so **`kModeGain[7]=1.129811` and `kModeGain[11]=1.088744` are unchanged**;
both modes land at −34.2566 dBFS (the pre-nudge mean) and `ModeRmsWithin2Db`
passes within ±0.5 dB (20 modes).

## Bit-identity test impact

**None.** The 7 bit-identity tests (EarlyStyle, Fdn, Shimmer, HallTank,
SpringStage, LowMidFill, ModalPlate) drive their `renderEngine*` helpers with
**hardcoded** param sets — they do NOT read `RackReverb::presetTable(mode)`.
`ModalPlateBitIdentity` hardcodes fb 0.82 / hallTankLevel 0.85 (independent of
the table) and its `maxdiff == 0` assertion is engine determinism, so the table
change does not affect it. All 7 pass unchanged (see the 53-green run below).

## A/B demo

`research/ir-refs/demo-modal-vs-140/` — `modal_plate_mode7.wav` (short/dead) vs
`plate_140_mode11.wav` (long/lush). 3 s plucked/broadband burst through the real
rendered IRs (DumpModeIrs), both peak-normalised to −3 dBFS. Generator:
`research/ir-refs/demo_modal_vs_140.py`.

## Blurbs

Both `kNumModes`-sized arrays refreshed (no em-dashes, no dev notes):
- `plugin/ui/views/gallery/EffectTile.cpp` `rrBlurbs`
- `plugin/ui/views/nodeview/NodeView.cpp` `rr`
  - mode 7: "living plate -- figure-eight tank, modal ripple, '80s thin" →
    "short bright plate -- figure-eight tank, modal ripple, dead tail"
  - mode 11: "the classic -- figure-eight tank tuned to a real 140 plate" →
    "lush 140 plate -- figure-eight tank tuned to a real 140 plate, long dark
    living tail"

## Validation

### Builds
- `cmake --build build -j12` → **green** (RC 0; TONE3000 / _Standalone / _VST3 /
  _CLAP / _LV2 / DspTests / TileShot / UiTestbed all built).
- `cmake --build build --target DspTests -j12` → green.
- Windows (MinGW `x86_64-w64-mingw32-g++`): `cmake --build build-win --target
  TONE3000_Standalone -j12` → **green** (`[100%] Built target
  TONE3000_Standalone`). exe copied to `dist/windows/TONE3000.exe`.
  - exe md5: **3d9d0c57bbdfc50b9c7613196c5874b2** (43192101 bytes)
  - `curl http://localhost:8766/windows/TONE3000.exe` → **HTTP 200**, size 43192101

### DspTests (filter `RackReVerb.*:RackReverb.*:RackDelayTest.*:ReverbMixParity.*`)

```
[==========] Running 53 tests from 4 test suites.
[----------] 39 tests from RackDelayTest (22633 ms total)
[----------] 2 tests from RackReverb (26695 ms total)
[----------] 11 tests from RackReVerb (14155 ms total)
[----------] 1 test from ReverbMixParity (19855 ms total)
[==========] 53 tests from 4 test suites ran. (83340 ms total)
[  PASSED  ] 53 tests.
```

PlateT60Swell (new gates) — verbatim from the run:
```
[plate-tame] mode 7 (Modal Plate): T60 1.50649 s, swell 1.3666 dB (max bump @ 1.55 s) [ref -69.3629 dB, floor -158.777 dB]
[plate-tame] mode 11 (140 Plate): T60 3.20799 s, swell 1.53766 dB (max bump @ 1.45 s) [ref -69.1785 dB, floor -139.754 dB]
[  OK  ] RackReVerb.PlateT60Swell
```

### AllParamsSweep (background, not killed)

- PID **467389** (setsid wrapper 467386), log **/tmp/dsp_sweep_modal140.log**,
  launched `setsid nohup timeout 5400 ... --gtest_filter='AllParamsSweep.*'`.
  Still running at report time (1536 log lines, no early exit).

## Files changed

- `plugin/src/effects/rackreverb/RackReverb.cpp` — MODES rows 7, 11 + comments.
- `test/src/rack_reverb_tests.cpp` — PlateT60Swell targets + comment.
- `plugin/ui/views/gallery/EffectTile.cpp` — rrBlurbs[7], rrBlurbs[11].
- `plugin/ui/views/nodeview/NodeView.cpp` — rr[7], rr[11].
- `research/ir-refs/residuals-140lush.md` (new).
- `research/ir-refs/demo_modal_vs_140.py` (new).
- `research/ir-refs/demo-modal-vs-140/{modal_plate_mode7,plate_140_mode11}.wav` (new).
