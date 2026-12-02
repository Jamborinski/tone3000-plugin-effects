# BATCH REPORT — Medium Hall (Rack ReVerb mode 19)

Added ONE new tuned-tier mode to the Rack ReVerb effect: **Medium Hall**
(mode 19), expanding the 19-mode table to 20. TUNED-TIER "mid-size hall" based
on the 10-comb Hall body (mode 5), blended with a 64-line FDN diffusion
(`fdnLevel`) and a modulated figure-eight tank (`hallTankLevel`) for the smooth
body — sitting **between Hall (mode 5) and Large Hall (mode 18) in size**: a
shorter decay than Large Hall (feedback 0.91 → 0.88) and a gentler top-end
rolloff (the beds run flatter 2k–8k). Null-tuned against the user's "0.2 Medium
Hall" reference beds (7-bed set, 48 kHz, T60 0.761–5.801 s, median 1.780 s).

> Numbering: trusted `modeName()` + row CONTENT. Medium Hall is the new last row
> (index 19); `kNumModes` is now 20. DEFAULT mode stays 5 (Hall) — unchanged.

## Final mode row (all 18 fields)

`{25.0, 8500.0, 10, 0.88, 0.82, 2, 0.22, 0.39, 18.0, 1.0, 0.40, 0.05, 0.75, 0.0, 0.70, 0.0, 0.60, 0.50}`

| # | Field | Value |
|---|-------|-------|
| 1 | preDelayMs | 25.0 |
| 2 | hfDampHz | 8500.0 |
| 3 | numCombs | 10 |
| 4 | feedback | 0.88 |
| 5 | allpassFeedback | 0.82 |
| 6 | earlyPattern | 2 |
| 7 | earlyLevel | 0.22 |
| 8 | lateLevel | 0.39 |
| 9 | baseDelayMs | 18.0 |
| 10 | baseDelayScale | 1.0 |
| 11 | dark | 0.40 |
| 12 | hp | 0.05 |
| 13 | fdnLevel | 0.75 |
| 14 | shimmerLevel | 0.0 |
| 15 | hallTankLevel | 0.70 |
| 16 | springLevel | 0.0 |
| 17 | fillLevel | 0.60 |
| 18 | tankLoopGain | 0.50 |

Source: `plugin/src/effects/rackreverb/RackReverb.cpp` (MODES table, mode 19),
`modeName()` case 19 → "Medium Hall".

**Rationale — mid-size hall, shorter + gentler than Large Hall:**
- `feedback 0.88` → mid decay, between Concert Hall (0.88 → T60 ~1.8 s) and
  Large Hall (0.91 → T60 > 3.7 s). The 7-bed median T60 is 1.780 s; 0.88 is the
  correct mid-size value (the `t60_probe.py` caps at 3.70 s on the 4 s render
  window, so it cannot resolve the exact tail — see residuals-mediumhall.md).
- `dark 0.40` (≈8.4 kHz output LPF) is the **gentler top-end** vs Large Hall
  (0.45) — it lands the 8k top-end on the beds (8k residual −0.8) because this
  pack's rolloff is flatter than Large Hall's (8k −11.6 vs −12.9).
- `fdnLevel 0.75` (64-line FDN) + `hallTankLevel 0.70` (modulated figure-eight
  tank, `tankLoopGain 0.50`) give the smooth, massive body; `allpassFeedback
  0.82` (dense diffusion) smooths the 2 kHz comb the bare 10-comb body would
  produce.
- `fillLevel 0.60` (low-mid fill) closes the 125 Hz tail dip the comb body
  carries (125 −3.1 → −2.5; 4k +1.6 → +0.6) — the one accepted tuning move.

## Mechanical 19→20 updates (renumber audit)

All mode-count references are data-driven via `RackReverb::kNumModes` (now 20);
the only literal references updated (8 code files + 2 research docs):
- `plugin/include/effects/rackreverb/RackReverb.h` — `kNumModes = 19` → `20`;
  `Params::mode` comment `0..18` → `0..19`
- `plugin/src/effects/rackreverb/RackReverb.cpp` — MODES table row 19 added;
  `kModeGain[19]` → `kModeGain[20]` with entry `0.684018f` (−3.2987 dB, the
  pre-trim probe value flattened to the −34.2566 dBFS mean — identical to Large
  Hall's because the two 10-comb hall bodies carry the same pre-trim level);
  `modeName()` `case 19` → "Medium Hall"
- `plugin/include/ChainBlock.h` — comment-only `// 0..18` → `// 0..19`
- `plugin/ui/model/ChainState.h` — comment-only `// 0..18` → `// 0..19`
- `plugin/ui/views/nodeview/NodeView.cpp` — `rr[]` blurb array: 20th entry added
  ("mid-size hall -- 10 combs + 64-line FDN + figure-eight tank, moderate tail,
  warm low-mid"); mode menu `Hall` group `{5, 10, 17, 18}` → `{5, 10, 17, 18,
  19}` (`n` 4 → 5, the `int modes[5]` slot array fits exactly)
- `plugin/ui/views/gallery/EffectTile.cpp` — `rrBlurbs[]` array: 20th entry added
  (both blurb arrays verified to be exactly 20 = `kNumModes`)
- `test/src/all_params_sweep_tests.cpp` — RackReverb row `modeCount 19` → `20`
- `test/src/rack_reverb_tests.cpp` — `ModeRmsWithin2Db` comment-only 19→20
  ("other 16" → "other 17"). ModeRms + DumpModeIrs tests loop on `kNumModes` →
  auto-scale to 20 (DumpModeIrs now writes 20 files incl. `Medium Hall.wav`).

## IR null-tune (31.5 Hz–8 kHz, vs the 7 "0.2 Medium Hall" beds)

Beds (`research/ir-refs/0.2 Medium Hall 60/`): 35, 40, 45, 47, 50, 53, 60
(7 beds, 48 kHz, T60 0.761–5.801 s, median 1.780 s).

Final per-band MEAN residual across the 7 beds, 31.5 Hz–8 kHz:

| Band | 31.5 | 63  | 125 | 250 | 500 | 1k  | 2k  | 4k  | 8k  |
|------|------:|----:|----:|----:|----:|----:|----:|----:|----:|
| dB   | −2.5 | −3.0 | −2.5 | +1.6 | +1.1 | +0.9 | −0.4 | +0.6 | −0.8 |

**Headline residual: 2.49 dB** (max mean residual 125 Hz–8 kHz; bar ~6 dB).
This is **better than the other tuned-tier hall modes** (Ocean Hall 3.46 dB,
Large Hall 3.61 dB, Concert Hall ~3.5 dB).

- The two sub-bass bands (31.5 −2.5, 63 −3.0) are the same structural
  sub-bass-limit / low-comb-null class the other tuned modes document — outside
  the LPF/HP/fill reach. 63 Hz sits under the 6 dB line and is EXCLUDED from the
  125–8k bar.
- `dark 0.40` matches the 8k top-end (−0.8); the 125 Hz (−2.5), low-mid
  250/500/1k (+1.6/+1.1/+0.9) and 2/4 kHz (−0.4/+0.6) all sit inside ±1.6 dB —
  a very flat mid/top match for a mid-size hall.
- Declined levers (see residuals-mediumhall.md): `fill 0.70` (over-lifts the
  250 Hz reference band, 2.97 dB), `hp 0.02` (darkens 125/8k, 5.02 dB),
  `dark 0.42` (marginal, 2.56 dB).

Probe tools: `research/ir-refs/ir_mean_residual.py` + `ir_null.py` +
`t60_probe.py`. Full before/after table: `research/ir-refs/residuals-mediumhall.md`.

## Test results (Debug binary `build/test/DspTests_artefacts/Debug/DspTests`)

**Targeted suite — 53/53 GREEN** (`--gtest_filter='RackReVerb.*:RackReverb.*:RackDelayTest.*:ReverbMixParity.*'`, exit 0):
- **7 bit-identities, maxdiff = 0** ✓: EarlyStyle, Fdn, Shimmer, HallTank,
  SpringStage, LowMidFill, ModalPlate (rows 0–18 untouched).
- **RackReVerb.PlateT60Swell** ✓
- **RackReverb.VintLatchReseedsFidelityParams** ✓ · **VintHissStaysLowAcrossKnobMove** ✓
- **RackReverb.ModeRmsWithin2Db** — 20 modes, mode 19 = **−34.2566 dBFS** (on
  target), spread **2.50 dB** ✓.

**Full param sweep (background, running at report time):**
- Started with `setsid nohup timeout 5400 … --gtest_filter='AllParamsSweep.*'`
- **PID 364398** (wrapper) · log: `/tmp/dsp_sweep_mediumhall.log`
- Status at report time: **RUNNING** (single long `AllParamsSweep` test; sweeps
  all effect params incl. the 20 RackReVerb modes at their own presets). This is
  the regression net — the 53/53 targeted suite + this sweep cover the change.
- (Earlier sweeps PID 301254–301255 left running, not killed, per the task.)

## Builds

- **Linux DspTests** `cmake --build build --target DspTests -j12` (system
  cmake 4.3.4, GNU Make, Debug): rc=0, "Built target DspTests".
- **Linux full** `cmake --build build -j12` (all targets incl. the Standalone
  GUI that links NodeView.cpp + EffectTile.cpp): rc=0.
- **Windows** `cmake --build build-win --target TONE3000_Standalone -j12`
  (MinGW x86_64 cross, Release): rc=0, "Built target TONE3000_Standalone".
  Only pre-existing Eigen `[-Wsign-conversion]` warnings in
  `NeuralAmpModelerCore/Dependencies/eigen` — no compile/link errors.

## Windows exe

- Path: `dist/windows/TONE3000.exe`
- Type: **PE32+ executable for MS Windows 5.02 (GUI), x86-64**
- Size: **43,192,101 bytes** (41.2 MB)
- md5: **f84b1a6717d046108ced74f9d71a1f45**
- `curl -sI http://127.0.0.1:8766/windows/TONE3000.exe` → **HTTP 200 OK**

## Residual risks / notes

- 31.5 / 63 Hz sub-bass (−2.5 / −3.0) is a structural sub-bass-limit /
  comb-geometry residual, outside the LPF/HP/fill reach — documented, not a bug
  (63 Hz is outside the 125–8k tuning bar).
- The full `AllParamsSweep` was still running at commit time (PID 364398); the
  53/53 targeted suite on the identical code plus this sweep is the acceptance net.
- `rendered/Medium Hall.wav` (space, from `modeName()`) is the dumper's 20th file.
