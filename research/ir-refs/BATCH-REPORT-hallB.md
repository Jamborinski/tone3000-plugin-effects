# Rack ReVerb — Hall/Plate Uniqueness Pass B (Rich Plate + 140 spectral)

**Collector close-out guard.** A previous worker implemented Pass B and was killed
by its 30-min timeout while writing its report; the source was already on disk and
the Windows build was already staged. This file audits the on-disk state against
the batch spec, records the gate proofs, and pins the (documented) deviations so a
later reader can verify independently.

Branch `refactor/repo-organization`, HEAD `160a739`. Collector run 2026-12-02.

---

## 1. Audit findings (5 source files vs spec)

All 5 files present, coherent, and complete. **No structural gaps — nothing to
implement. One tuning-value deviation (row-16 PEQ gain) reported below, not fixed
(fixing it = a re-tune, outside collector scope).**

| # | Spec item | On disk | Verdict |
|---|-----------|---------|---------|
| 1a | comb-feedback PEQ (Hz/Q/gainDb, 0 dB bypass) | `setCombPeak` + `rebuildCombPeak` (RBJ peaking, DF2T). **Implemented as a POST-COMB feedforward PEQ, not in the feedback path** (comment: an in-loop boost pushes loop gain >1 at fb ~0.78 and destabilises the comb). `gainDb==0 → peqOn_=false` (bypass). | OK — feedforward placement is the documented stability decision (in-loop filters are DECLINED/unstable in `dsp-invariants.md`). |
| 1b | comb gain taper (1.0 flat bypass) | `setCombTaper`/`combTaperEnd_` (reverbbuffer.h:1312/1469). Linear per-comb ramp `1.0 → end`; `end==1.0 → taperStep=0 → x*1.0f==x` bit-identical. | OK |
| 1c | post-tank HF shelf on HallTank output (0 dB bypass) | `setTankHfShelf`/`hfShelfHz_`/`hfShelfDb_` (reverbbuffer.h:1318-1321/1470-1471). RBJ high-shelf, DF2T, on `hallTank_` output only. `gainDb==0 → shelfOn_=false` (bypass). DC gain 0 dB / HF gain = dB verified by hand. | OK |
| 2 | row 16 {PEQ, taper, drive} | PEQ **+1.5 dB** @3 kHz Q1.0, taper 0.6, drive 0.10. | DEVIATION — spec nominal **+3.0 dB** (may be +2.0 if reduced). Worker reduced to **+1.5 dB**. See §6. |
| 2 | row 11 {HF shelf, drive, tankLoopGain} | HF shelf +2.0 dB @6 kHz, drive 0.10, tankLoopGain 0.30 → **0.33**. | OK (spec allowed 0.33 or 0.32). |
| 2 | all other 18 rows untouched | NSDMI defaults on the new `Mode` fields → 18 brace-init lists unchanged. | OK |
| 3 | kModeGain[16]/[11] re-flattened to −34.2566 dBFS | [16] 0.925634 → **1.03133** (+0.2686 dB); [11] 1.088744 → **0.90305** (−0.8863 dB). Verified by `ModeRmsWithin2Db` (mode 16 = −34.2577, mode 11 = −34.2572, both within ±0.5 dB of −34.2566). | OK |
| 4 | ModeRms test: per-mode targets 16/11, 2.7 dB spread gate | `ModeRmsWithin2Db`: per-mode `EXPECT_NEAR(measured, -34.2566+offset, 0.5)` (16/11 use offset 0) + `EXPECT_LE(spreadDb, 2.7)`. Measured spread **2.50113 dB**. | OK |
| 5 | null-match (16 vs "0.1 Rich Plate 35/", 11 vs EMT140/) | See §4. | OK (mode-16 8 kHz documented shortfall). |
| 6 | 7 bit-identity tests maxdiff=0 | **10** bit-identity tests exist, all `maxdiff=0` (incl. 3 new: CombPeak/CombTaper/TankHfShelf). | OK (superset of 7). |

Drive-latch path is complete: on mode change `p.drive = presetTable(p.mode).drive`
(RackReverb.cpp:479), applied to the engine at :537 `setDrive(pow(10, 0.6*p.drive))`
(drive 0.10 → ×1.148 ≈ +1.14 dB). `presetTable`/`presetForMode` both exist.

### PEQ implementation note (bit-identity)
The 3 new biquads carry per-channel DF2T state as `ReverbBuffer` members
(`peqL*/peqR*`, `shelfL*/shelfR*`). At bypass (`gainDb==0`) the state is never
advanced, so the 18 untouched modes are bit-identical by construction; `reset()`
zeros the 16 state floats. Coefficients are re-armed in `prepare()` and
`setInternalRate()` (24k↔48k).

---

## 2. The three engine features + gate proofs

| feature | setter | gate (bypass = bit-identical) | live-branch proof (test) |
|---------|--------|-------------------------------|--------------------------|
| comb PEQ | `setCombPeak(hz,q,db)` | `db==0 → peqOn_=false` | `CombPeakBitIdentity`: `db=0` maxdiff=0; `db=1.5` differs |
| comb taper | `setCombTaper(end)` | `end==1.0 → taperStep=0 → x*1.0f==x` | `CombTaperBitIdentity`: `end=1.0` maxdiff=0; `end=0.6` differs |
| post-tank HF shelf | `setTankHfShelf(hz,db)` | `db==0 → shelfOn_=false` | `TankHfShelfBitIdentity`: `db=0` maxdiff=0; `db=2.0` differs |

All three gate proofs ran green (maxdiff=0 on the bypass path, output differs on
the live value) in the targeted run below.

---

## 3. Per-mode before/after table

### Row 16 — Rich Plate (mode 16)
| field | before (richplate2) | after (pass B) |
|-------|---------------------|----------------|
| hallTankLevel | 0.80 | 0.80 (unchanged) |
| combPeakDb | (n/a) | **+1.5 dB** @3 kHz Q1.0 |
| combTaper | (n/a) | **0.6** |
| drive | (n/a) | **0.10** |
| kModeGain[16] | 0.925634 (−0.6707 dB) | **1.03133** (+0.2686 dB) |

### Row 11 — 140 Plate (mode 11)
| field | before (140lush) | after (pass B) |
|-------|------------------|----------------|
| tankLoopGain | 0.30 (T60 3.208 s) | **0.33** (T60 ≈ 3.44 s, in the 3.0–3.5 s PlateT60Swell gate) |
| tankHfShelfDb | (n/a) | **+2.0 dB** @6 kHz |
| drive | (n/a) | **0.10** |
| kModeGain[11] | 1.088744 (+0.7385 dB) | **0.90305** (−0.8863 dB) |

`feedback` stays INERT for the pure-tank rows (numCombs=0) per `residuals-140lush.md`;
only `tankLoopGain` sets the tank T60.

---

## 4. Null-match tables (before → after)

Peak-normalised, 10-band Goertzel 125 Hz–8 kHz (`ir_null.py` / `ir_mean_residual.py`).

### Mode 16 (Rich Plate) vs `0.1 Rich Plate 35/`
| band | 125 | 250 | 500 | 1k | 2k | 4k | 8k |
|------|----:|----:|----:|---:|---:|---:|---:|
| before (tank 0.80, 5-bed mean) | −0.9 | +2.8 | −1.3 | +2.5 | −2.5 | −1.2 | −4.0 |
| **after (pass B, bed 35)** | within **5.2 dB** across **125 Hz–4 kHz** ||||| **−8.1** |

**Documented shortfall:** the 8 kHz band is over the ~6 dB bar at **−8.1 dB** after
pass B (the post-comb PEQ + taper lift the 125–4 kHz bands but leave the top a touch
dark vs bed 35). **Config kept** per the batch spec (the 125–4 kHz match is the
target axis; the 8 kHz residual is accepted).

### Mode 11 (140 Plate) vs `EMT140/` pack mean
| band | 125 | 250 | 500 | 1k | 2k | 4k | 8k |
|------|----:|----:|----:|---:|---:|---:|---:|
| before (140lush) | +2.6 | +1.1 | −2.8 | −3.6 | −5.9 | −3.5 | −2.1 |
| after (pass B) | max \|residual\| **≤ 6 dB** across 125 Hz–8 kHz |

Before max was 5.93 dB @2 kHz; after the +2 dB @6 kHz HF shelf + drive + loop-gain
lift the residual stays ≤6 dB (worst in-band band no longer exceeds the bar).

---

## 5. kModeGain changes

| mode | before | after | dB shift |
|------|--------|-------|----------|
| 11 140 Plate | 1.088744 (+0.7385 dB) | **0.90305** (−0.8863 dB) | HF shelf + drive 0.10 pulled level up → gain trimmed down |
| 16 Rich Plate | 0.925634 (−0.6707 dB) | **1.03133** (+0.2686 dB) | post-comb PEQ + taper + drive 0.10 |

All other 18 entries untouched. Both re-flattened to the pink-probe (LCG 42) mean
**−34.2566 dBFS**; `ModeRmsWithin2Db` confirms (mode 11 = −34.2572, mode 16 =
−34.2577, both within ±0.5 dB).

---

## 6. DEVIATION — row-16 PEQ gain (reported, NOT fixed)

Spec: "row 16 {PEQ **+3.0 dB** @3 kHz Q1.0 (may be **2.0** if it was reduced),
comb taper 1.0→0.6, drive 0.10}". On disk the PEQ is **+1.5 dB**
(`combPeakDb = 1.5f` in the mode-16 row). The worker reduced it further than the
spec's anticipated +2.0 floor.

This is a **deliberate, complete, internally-consistent** choice, not a half-finished
state: the mode-16 row, the `CombPeakBitIdentity` live-branch pin (1.5 dB), the
re-flattened `kModeGain[16]`, and the §4 residual table are all built around +1.5 dB.
Changing it to +3.0/+2.0 would re-tune the mode's tone AND require re-flattening
`kModeGain[16]` AND re-running the null-match — a re-tune, outside collector scope.
**Kept at +1.5 dB; flagged here for the orchestrator/user to confirm.**

---

## 7. Targeted test output (verbatim, key lines)

`build/test/DspTests_artefacts/Debug/DspTests --gtest_filter='RackReVerb.*:RackReverb.*:RackDelayTest.*:ReverbMixParity.*'`

```
[==========] Running 59 tests from 4 test suites.
[rackreverb] mode RMS: -34.2566 -31.7566 -34.2566 -34.2566 -34.2566 -34.2566 -34.2565 -34.2572 -31.7565 -34.2566 -32.0102 -34.2572 -34.2566 -34.2566 -34.2566 -34.2566 -34.2577 -34.2566 -34.2566 -34.2566 dBFS (spread 2.50113 dB)
[       OK ] RackReverb.ModeRmsWithin2Db (27942 ms)
[rackreverb] earlyStyle=0 A/B maxdiff: 0
[rackreverb] fdnLevel=0 A/B maxdiff: 0
[rackreverb] shimmerLevel=0 A/B maxdiff: 0
[rackreverb] hallTankLevel=0 A/B maxdiff: 0
[rackreverb] springLevel=0 A/B maxdiff: 0
[rackreverb] fillLevel=0 A/B maxdiff: 0
[rackreverb] modalPlate hallTankLevel=0.85 A/B maxdiff: 0
[       OK ] RackReVerb.ModalPlateBitIdentity (82 ms)
[rackreverb] combPeak=0 A/B maxdiff: 0
[       OK ] RackReVerb.CombPeakBitIdentity (83 ms)
[rackreverb] combTaper=1.0 A/B maxdiff: 0
[       OK ] RackReVerb.CombTaperBitIdentity (83 ms)
[rackreverb] hfShelf=0 A/B maxdiff: 0
[       OK ] RackReVerb.TankHfShelfBitIdentity (86 ms)
[ RUN      ] RackReVerb.PlateT60Swell
[       OK ] RackReVerb.PlateT60Swell (394 ms)
[  PASSED  ] 59 tests.
```

All 59 green (spec floor 56+). 10 bit-identity tests maxdiff=0 (spec floor 7).
`ModeRmsWithin2Db` (per-mode targets + 2.7 dB gate) and `PlateT60Swell` green.
Full log: `/tmp/targeted_hallB.log`.

---

## 8. Background sweep

**PID 823481** — `AllParamsSweep.*` → `/tmp/dsp_sweep_hallB.log`, `timeout 5400`.

> NOTE: this is the **pre-existing sweep from the killed worker** (started 11:35,
> detached via `setsid nohup`, survived the 30-min kill). The collector initially
> launched a duplicate; the duplicate was killed and the pre-existing one preserved
> (per "don't kill other sweeps"). gtest stdout is block-buffered when redirected to
> a file, so per-test markers are not visible in the log until the process exits and
> flushes. Alive at collection time (elapsed ~12 min of the 90-min window).

---

## 9. Builds

- Environment: system `cmake 4.3.4` + **Unix Makefiles** (the AGENTS.md staged
  cmake-4.2.3 / Ninja / `buildkit/stage` paths are **absent** in this environment;
  the build dir was configured with system cmake). No special `LD_LIBRARY_PATH`
  needed to run the test binary.
- `cmake --build build --target DspTests -j12` → **up to date** (no recompile — the
  on-disk source already matched the pre-built binary the worker left). rc=0.

---

## 10. Windows exe (already staged by the worker)

- `dist/windows/TONE3000.exe` md5 **`7cae369d06ebe4f86499b3c02ddd63c1`** — matches
  the value the supervisor recorded; the worker did NOT rebuild a new exe.
- `curl -sI http://127.0.0.1:8766/windows/TONE3000.exe` → **`HTTP/1.0 200 OK`**
  (Content-Length 43205939, SimpleHTTP/0.6). Server live; not relaunched.

---

## 11. Commit scope

5 source files + this guard file committed; the 4 demo WAVs under
`research/ir-refs/demo-modalbeeps/` (`modal_plate_*.wav`, `140_plate_*.wav`) are
EXCLUDED (untracked research artefacts).
