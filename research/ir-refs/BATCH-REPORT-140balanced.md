# BATCH-REPORT-140balanced — 140 Plate default to the user's balanced 2.5 s setting

Date: 2026-12-02 · branch `refactor/repo-organization` · base HEAD `15d346f`

## 1. Listening-pass origin (user, verbatim intent)

> "the default settings are a bit on the lush side for the plates... I set the
> 140 Plate to Decay 65%, Diffuse 0.66, and Late 25% and that gave it a nice
> balanced sound for guitar and approximating the target I have (roughly a
> 2.5 second NEVO EMT 140 IR) as a default."

## 2. The change (row 20 only — `plugin/src/effects/rackreverb/RackReverb.cpp`)

Knob→engine mappings (verified): Decay 0..1 → fb = 0.25 + 0.70·v;
Diffuse 0..1 → allpassFb = 0.50 + 0.40·v; Late → lateLevel direct.

| field        | before | after  | knob source            |
|--------------|-------:|-------:|------------------------|
| feedback     | 0.986  | 0.705  | Decay 65 %             |
| allpassFb    | 0.85   | 0.764  | Diffuse 66 %           |
| lateLevel    | 0.65   | 0.25   | Late 25 %              |

No other field of row 20 changed; all 20 other rows untouched. The row comment
was updated to document the hand-tuned default (the old "fb 0.986 so the COMB
T60 lands ~3.0–3.5 s" note is replaced by the 2026-12-02 balanced-default note).

## 3. T60 (measured, suite method)

Measured with the DspTests `plateTailStats` renderer (`renderPlateImpulse`,
4 s @ 48 kHz, 24-bit, seeded dither — the same path PlateT60Swell uses; a
temporary measurement-only targets entry for mode 20 was added, run, and
reverted — `test/src/rack_reverb_tests.cpp` is back to its committed state).

| state   | T60     | swell |
|---------|--------:|------:|
| before  | 18.535 s | 5.44 dB |
| after   | 5.367 s  | 12.44 dB |

The old default's realized T60 was ~18.5 s, not the ~3.5 s the comb-only
Schroeder estimate (6.9078·6 ms/−ln 0.986) implied — the tank colour layer
(hallTankLevel 0.40, tankLoopGain 0.30) + fill + comb beating carry the long
tail. That is what read "lush". After the change the comb body decays fast and
the tail is tank-dominated (~3.2 s inherent tank T60 + slow comb beating),
measured 5.367 s. The 16-bit DumpModeIrs WAVs cannot resolve the T60 (16-bit
quantization floor ~−41 dB rel-peak; `t60_probe.py` clamps at the 4 s window
end, 3.700 s, for both states). The user's "≈2.5 s NEVO EMT 140" percept was
the listening target; no test asserts mode 20's T60, so no gate changed.

## 4. EMT 140 null match (ir_mean_residual.py, 10-bed pack, 125 Hz–8 kHz, 16 k excluded)

| band  | our dB (before) | bed dB | residual (before) | our dB (after) | residual (after) |
|-------|----------------:|-------:|------------------:|---------------:|-----------------:|
| 125   | -12.0           | -3.4   | -8.6              | -6.9           | -3.5             |
| 250   | -8.4            | -1.2   | -7.2              | -5.6           | -4.4             |
| 500   | -5.6            | -0.1   | -5.5              | -4.5           | -4.4             |
| 1000  | -1.7            | -2.5   | +0.8              | -4.8           | -2.3             |
| 2000  | 0.0             | -3.7   | +3.7              | -6.1           | -2.4             |
| 4000  | -2.7            | -8.6   | +5.9              | -2.8           | +5.8             |
| 8000  | -15.6           | -8.7   | -6.9              | -10.2          | -1.5             |

max |residual| 125–8 kHz: **before 8.64 dB @ 125 Hz** (over the ~6 dB bar) →
**after 5.81 dB @ 4000 Hz** (OK ≤ 6 dB). The shorter decay darkens the low-mid
tail dip and lifts the 8 kHz gap; **no re-tune was needed** (0 of 3 tries used).

## 5. kModeGain[20]

**Unchanged at 0.878026f.** Mode 20 post-change RMS = **−34.2566 dBFS**
exactly at the flatten target (pink probe LCG 42, 0.2–3.5 s post-burst window)
with the existing gain; 21-mode spread = 2.50113 dB (≤ 2.7 dB gate). The other
20 entries untouched. (The shorter decay's lost tail energy is compensated by
the kModeGain that was already flattened for this row — the probe window is
dominated by the early body, not the long tail.)

## 6. Tests (verbatim, final binary)

`DspTests --gtest_filter='RackReVerb.*:RackReverb.*:RackDelayTest.*:ReverbMixParity.*'`:

```
[==========] Running 59 tests from 4 test suites.
[rackreverb] mode RMS: -34.2566 -31.7566 -34.2566 -34.2566 -34.2566 -34.2566
  -34.2565 -34.2572 -31.7565 -34.2566 -32.0102 -34.2572 -34.2566 -34.2566
  -34.2566 -34.2566 -34.2577 -34.2566 -34.2566 -34.2566 -34.2566 dBFS
  (spread 2.50113 dB)
[rackreverb] earlyStyle=0 A/B maxdiff: 0
[rackreverb] fdnLevel=0 A/B maxdiff: 0
[rackreverb] shimmerLevel=0 A/B maxdiff: 0
[rackreverb] hallTankLevel=0 A/B maxdiff: 0
[rackreverb] springLevel=0 A/B maxdiff: 0
[rackreverb] fillLevel=0 A/B maxdiff: 0
[rackreverb] modalPlate hallTankLevel=0.85 A/B maxdiff: 0
[rackreverb] combPeak=0 A/B maxdiff: 0
[rackreverb] combTaper=1.0 A/B maxdiff: 0
[rackreverb] hfShelf=0 A/B maxdiff: 0
[plate-tame] mode 7 (Modal Plate): T60 7.2313 s, swell 14.3197 dB (max bump @ 2.75 s)
[plate-tame] mode 11 (Lush Plate): T60 3.46792 s, swell 1.39989 dB (max bump @ 1.55 s)
[tail-acf] mode 20 (140 Plate) top 5 periodicity peaks:
  1. lag=2833  period=59.0208 ms  freq=16.9432 Hz  rel=-18.2387 dB
  2. lag=2992  period=62.3333 ms  freq=16.0428 Hz  rel=-18.6081 dB
  3. lag=2036  period=42.4167 ms  freq=23.5756 Hz  rel=-19.1828 dB
  4. lag=3989  period=83.1042 ms  freq=12.0331 Hz  rel=-22.5246 dB
  5. lag=2823  period=58.8125 ms  freq=17.0032 Hz  rel=-24.1421 dB
[  PASSED  ] 59 tests.
```

TailAutocorrelation mode-20 no-delay gate: strongest peak −18.2 dB, nothing in
the 400–600 ms tank-loop band above −30 dB → PASS. PlateT60Swell (modes 7/11)
unchanged and passing. ModeRms 21 modes within ±0.5 dB per-mode targets.

## 7. AllParamsSweep (background)

PID **1089513** · log **/tmp/dsp_sweep_140bal.log** ·
`timeout 5400 DspTests --gtest_filter='AllParamsSweep.*'` (setsid nohup,
launched 13:19 local).

## 8. Windows build

`cmake --build build-win --target TONE3000_Standalone -j12` — recompiled
`RackReverb.cpp.obj` under MinGW, link OK. Staged
`dist/windows/TONE3000.exe`:
md5 **dacc1ee236c9b6a7773274bdc87e0d3f**.
`curl -sI http://127.0.0.1:8766/windows/TONE3000.exe` → **HTTP 200 OK**.

## 9. Demo re-render

`research/ir-refs/demo-hybrid140/` re-rendered via `demo_hybrid140.py`
(overwritten): lush(11) 1–8 kHz centroid 4022 Hz; hybrid(20) 3963 Hz; both
peak-normalised −3 dBFS.

## 10. Notes / gotchas

- **9p stale-`.o` trap bit twice this session:** the first
  `cmake --build build -j12` did NOT recompile `RackReverb.cpp.o` (mtime
  granularity), so an early DspTests run and the first DumpModeIrs were
  stale-binary results. Fixed by `rm -f` of the exact `.o` per tree
  (DspTests, TONE3000, UiTestbed, TileShot) + rebuild; every subsequent run
  showed the `Building CXX` line. All numbers in this report are from
  verified-fresh binaries (float-constant check: 0.705 present, 0.986 absent
  in the linked binary).
- The pre-change rendered IR in `research/ir-refs/rendered/` had already been
  overwritten by the first (stale-binary) dump of this session; the true
  before-state was reconstructed by `git stash` → rebuild → DumpModeIrs.
- The 4 `research/ir-refs/demo-modalbeeps/*.wav` modified files are expected
  session leftovers — NOT committed.
