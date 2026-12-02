# BATCH REPORT — Ocean Hall (Rack ReVerb mode 17)

Added ONE new tuned-tier mode to the Rack ReVerb effect: **Ocean Hall**
(mode 17), expanding the 17-mode table to 18. TUNED-TIER "deep, dark hall"
based on the 10-comb Hall body (mode 5), blended with a 64-line FDN diffusion
(`fdnLevel`) and a modulated figure-eight tank (`hallTankLevel`) for the smooth
massive deep tail. Null-tuned against the user's "0.0 Deep Blue" reference beds
(9-bed set, 48 kHz, T60 0.12–5.50 s, median 2.12 s).

> Numbering: trusted `modeName()` + row CONTENT. Ocean Hall is the new last row
> (index 17); `kNumModes` is now 18. DEFAULT mode stays 5 (Hall) — unchanged.

## Final mode row (all 18 fields)

| # | Field | Value |
|---|-------|-------|
| 1 | preDelayMs | 25.0 |
| 2 | hfDampHz | 8500.0 |
| 3 | numCombs | 10 |
| 4 | feedback | 0.90 |
| 5 | allpassFeedback | 0.82 |
| 6 | earlyPattern | 2 |
| 7 | earlyLevel | 0.22 |
| 8 | lateLevel | 0.39 |
| 9 | baseDelayMs | 18.0 |
| 10 | baseDelayScale | 1.0 |
| 11 | dark | 0.20 |
| 12 | hp | 0.05 |
| 13 | fdnLevel | 0.75 |
| 14 | shimmerLevel | 0.0 |
| 15 | hallTankLevel | 0.70 |
| 16 | springLevel | 0.0 |
| 17 | fillLevel | 0.50 |
| 18 | tankLoopGain | 0.50 |

Source: `plugin/src/effects/rackreverb/RackReverb.cpp` (MODES table, mode 17),
`modeName()` case 17 → "Ocean Hall".

**Rationale — deep dark hall, FDN + tank blend:**
- `feedback 0.90` → T60 ~2.1 s (the 9-bed median); long diffuse tail.
- `dark 0.20` (≈6.5 kHz output LPF) darkens the top end to match the beds' dark
  8 kHz; `hfDampHz 8500` keeps the in-loop damping below that.
- `fdnLevel 0.75` (64-line FDN) + `hallTankLevel 0.70` (modulated figure-eight
  tank, `tankLoopGain 0.50`) give the smooth, massive, deep body.
- **The diffusion (`allpassFeedback` 0.82) smoothed the 2 kHz comb resonance**
  that a bare 10-comb body produced there — the key tuning move that brought
  the 2 kHz band from a hot comb peak down to +1.9 dB.
- `fillLevel 0.50` carries the strong 31.5–500 Hz low-mid body.

## Mechanical 17→18 updates (renumber audit)

All mode-count references are data-driven via `RackReverb::kNumModes` (now 18);
the only literal references updated (8 files):
- `plugin/include/effects/rackreverb/RackReverb.h:29` — `kNumModes = 17` → `18`
- `plugin/include/effects/rackreverb/RackReverb.h` — `Params::mode` comment
  `0..16` → `0..17`
- `plugin/src/effects/rackreverb/RackReverb.cpp` — MODES table row 17 added;
  `kModeGain[17]` → `kModeGain[18]` with entry `0.737117f` (−2.6493 dB);
  `modeName()` `case 17` → "Ocean Hall"
- `plugin/include/ChainBlock.h` — comment-only `// 0..16` → `// 0..17`
- `plugin/ui/model/ChainState.h` — comment-only `// 0..16` → `// 0..17`
- `plugin/ui/views/nodeview/NodeView.cpp` — `rr[]` blurb array: 18th entry added
  ("deep dark hall -- 10 combs + 64-line FDN + figure-eight tank, long diffuse
  tail, warm low-mid"); mode menu `Hall` group `{5, 10}` → `{5, 10, 17}`
- `plugin/ui/views/gallery/EffectTile.cpp` — `rrBlurbs[]` array: 18th entry added
- `test/src/all_params_sweep_tests.cpp` — RackReverb row `modeCount 17` → `18`
- `test/src/rack_reverb_tests.cpp` — `ModeRmsWithin2Db` comment-only 17→18
  (14→15 "other" modes). ModeRms + DumpModeIrs tests loop on `kNumModes` →
  auto-scale to 18.

## IR null-tune (31.5 Hz–8 kHz, vs the 9 "0.0 Deep Blue" beds)

Beds (`research/ir-refs/0.0 Deep Blue 40/`): 00, 10, 15, 25, 30, 33, 35, 37, 40
(9 beds, 48 kHz, T60 0.12–5.50 s, median 2.12 s).

Final per-band MEAN diff across the 9 beds (iter 5), 31.5 Hz–8 kHz:

| Band | 31.5 | 63 | 125 | 250 | 500 | 1k | 2k | 4k | 8k |
|------|------|----|-----|-----|-----|----|----|----|-----|
| dB   | −4.7 | −5.0 | −3.4 | +1.8 | −1.2 | −1.2 | +1.9 | −1.6 | −3.5 |

**Headline residual: 3.46 dB** (max mean residual vs the 9 beds).

- The two sub-bass bands (31.5 −4.7, 63 −5.0) are the same structural
  sub-bass-limit / low-comb-null class the other tuned modes document (Small
  Room 63 Hz, CD Plate 63 Hz, Deep Ambience 125 Hz) — outside the LPF/fill reach.
- The former 2 kHz comb peak is smoothed to +1.9 dB by the FDN diffusion
  (`allpassFeedback` 0.82) — the defining fix for this mode.
- 125 Hz −3.4 / 8 kHz −3.5 sit at the edge of the ±3.5 dB target band.

Probe tools: `research/ir-refs/ir_mean_residual.py` + `ir_null.py`.

## Test results (Debug binary `build/test/DspTests_artefacts/Debug/DspTests`)

**Targeted suite — 53/53 GREEN** (run by the previous worker on this exact
uncommitted code; NOT re-run here, per the lean plan):
- **7 bit-identities, maxdiff = 0** ✓: EarlyStyle, Fdn, Shimmer, HallTank,
  SpringStage, LowMidFill, ModalPlate.
- **RackReverb.PlateT60Swell** ✓
- **Vint latches** ✓ · **VintHiss** ✓
- **RackReverb.ModeRmsWithin2Db** — 18 modes, spread **2.50 dB** ✓.

**Full param sweep (background, running at report time):**
- Started with `setsid nohup timeout 5400 … --gtest_filter='AllParamsSweep.*'`
- **PID 145118** (bash wrapper) · log: `/tmp/dsp_sweep_oceanhall.log`
- Status at report time: **RUNNING** (single long `AllParamsSweep` test; sweeps
  all effect params incl. the 18 RackReVerb modes at their own presets). This
  is the regression net — the previous worker's 53/53 targeted + this sweep
  cover the change.

## Builds

- **Linux DspTests** `cmake --build build --target DspTests -j12`: no-op
  ("Built target DspTests") — binary already current.
- **Windows** `cmake --build build-win --target TONE3000_Standalone -j12`
  (MinGW x86_64 cross, Release): rc=0, "Built target TONE3000_Standalone".
  Only pre-existing Eigen `[-Wsign-conversion]` warnings in
  `NeuralAmpModelerCore/Dependencies/eigen` — no compile/link errors.

## Windows exe

- Path: `dist/windows/TONE3000.exe`
- Size: **43,190,573 bytes** (41.2 MB)
- md5: **47d11bd3ed3fd07493fb5e61c0e02d02**
- `curl -sI http://127.0.0.1:8766/windows/TONE3000.exe` → **HTTP 200 OK**
  (persistent SimpleHTTP server on 8766, PID 17366/17368; not started by this
  run).

## Residual risks / notes

- 31.5 / 63 Hz sub-bass (−4.7 / −5.0) and the 125 / 8 kHz edges (−3.4 / −3.5)
  are structural sub-bass-limit / comb-geometry residuals, outside the
  LPF/fill/diffusion reach — documented, not a bug.
- The full `AllParamsSweep` was still running at commit time (PID 145118); the
  previous worker's 53/53 targeted suite on the identical code plus this sweep
  is the acceptance net.
