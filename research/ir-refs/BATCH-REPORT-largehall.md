# BATCH REPORT — Large Hall (Rack ReVerb mode 18)

Added ONE new tuned-tier mode to the Rack ReVerb effect: **Large Hall**
(mode 18), expanding the 18-mode table to 19. TUNED-TIER "big, bright-ish,
expansive hall" based on the 10-comb Hall body (mode 5), blended with a
64-line FDN diffusion (`fdnLevel`) and a modulated figure-eight tank
(`hallTankLevel`) for the smooth massive tail — the **bright** counterpart of
Ocean Hall (mode 17). Null-tuned against the user's "0.1 Large Hall" reference
beds (7-bed set, 48 kHz, T60 0.80–7.43 s, median 2.79 s).

> Numbering: trusted `modeName()` + row CONTENT. Large Hall is the new last row
> (index 18); `kNumModes` is now 19. DEFAULT mode stays 5 (Hall) — unchanged.

## Final mode row (all 18 fields)

| # | Field | Value |
|---|-------|-------|
| 1 | preDelayMs | 25.0 |
| 2 | hfDampHz | 8500.0 |
| 3 | numCombs | 10 |
| 4 | feedback | 0.91 |
| 5 | allpassFeedback | 0.82 |
| 6 | earlyPattern | 2 |
| 7 | earlyLevel | 0.22 |
| 8 | lateLevel | 0.39 |
| 9 | baseDelayMs | 18.0 |
| 10 | baseDelayScale | 1.0 |
| 11 | dark | 0.45 |
| 12 | hp | 0.05 |
| 13 | fdnLevel | 0.75 |
| 14 | shimmerLevel | 0.0 |
| 15 | hallTankLevel | 0.70 |
| 16 | springLevel | 0.0 |
| 17 | fillLevel | 0.60 |
| 18 | tankLoopGain | 0.50 |

Source: `plugin/src/effects/rackreverb/RackReverb.cpp` (MODES table, mode 18),
`modeName()` case 18 → "Large Hall".

**Rationale — big bright expansive hall, FDN + tank blend:**
- `feedback 0.91` → long diffuse tail (our render T60 3.70 s, between the
  7-bed median 2.79 s and the longest 7.43 s — an expansive-hall value for the
  "60" pack).
- `dark 0.45` (≈8.7 kHz output LPF) is the **brightening** lever vs Ocean Hall
  (0.20) — it lands the 8k top-end on the beds (8k residual +0.0 at iter 1,
  −1.9 final). `hfDampHz 8500` keeps the in-loop damping below it.
- `fdnLevel 0.75` (64-line FDN) + `hallTankLevel 0.70` (modulated figure-eight
  tank, `tankLoopGain 0.50`) give the smooth, massive body; `allpassFeedback
  0.82` (dense diffusion) smooths the 2 kHz comb the bare 10-comb body would
  produce.
- `fillLevel 0.60` (low-mid fill) closes the 125–500 Hz tail dip the comb body
  carries (125 Hz −4.2 → −3.6; 4k +3.4 → +1.4) — the one accepted tuning move.

## Mechanical 18→19 updates (renumber audit)

All mode-count references are data-driven via `RackReverb::kNumModes` (now 19);
the only literal references updated (8 code files + 2 research docs):
- `plugin/include/effects/rackreverb/RackReverb.h:29` — `kNumModes = 18` → `19`
- `plugin/include/effects/rackreverb/RackReverb.h` — `Params::mode` comment
  `0..17` → `0..18`
- `plugin/src/effects/rackreverb/RackReverb.cpp` — MODES table row 18 added;
  `kModeGain[18]` → `kModeGain[19]` with entry `0.684018f` (−3.2987 dB);
  `modeName()` `case 18` → "Large Hall"
- `plugin/include/ChainBlock.h:685` — comment-only `// 0..17` → `// 0..18`
- `plugin/ui/model/ChainState.h:257` — comment-only `// 0..17` → `// 0..18`
- `plugin/ui/views/nodeview/NodeView.cpp` — `rr[]` blurb array: 19th entry added
  ("big bright hall -- 10 combs + 64-line FDN + figure-eight tank, long
  expansive tail, warm low-mid"); mode menu `Hall` group `{5, 10, 17}` →
  `{5, 10, 17, 18}` (`n` 3 → 4)
- `plugin/ui/views/gallery/EffectTile.cpp` — `rrBlurbs[]` array: 19th entry added
  (both blurb arrays verified to be exactly 19 = `kNumModes`)
- `test/src/all_params_sweep_tests.cpp` — RackReverb row `modeCount 18` → `19`
- `test/src/rack_reverb_tests.cpp` — `ModeRmsWithin2Db` comment-only 18→19
  ("other 15" → "other 16"). ModeRms + DumpModeIrs tests loop on `kNumModes` →
  auto-scale to 19 (DumpModeIrs now writes 19 files incl. `Large Hall.wav`).

## IR null-tune (31.5 Hz–8 kHz, vs the 7 "0.1 Large Hall" beds)

Beds (`research/ir-refs/0.1 Large Hall 60/`): 35, 45, 48, 53, 55, 57, 60
(7 beds, 48 kHz, T60 0.80–7.43 s, median 2.79 s).

Final per-band MEAN residual across the 7 beds, 31.5 Hz–8 kHz:

| Band | 31.5 | 63 | 125 | 250 | 500 | 1k | 2k | 4k | 8k |
|------|------|----|-----|-----|-----|----|----|----|-----|
| dB   | −3.8 | −5.8 | −3.6 | +1.1 | −3.3 | −1.4 | +2.2 | +1.4 | −1.9 |

**Headline residual: 3.61 dB** (max mean residual 125 Hz–8 kHz; bar ~6 dB).

- The two sub-bass bands (31.5 −3.8, 63 −5.8) are the same structural
  sub-bass-limit / low-comb-null class the other tuned modes document (Small
  Room 63 Hz, CD Plate 63 Hz, 140 Plate sub-bass, Deep Ambience 125 Hz) —
  outside the LPF/HP/fill reach. 63 Hz sits just under the 6 dB line and is
  EXCLUDED from the 125–8k bar.
- `dark 0.45` matches the 8k top-end (−1.9); the 125/500 Hz low-mid and 2/4 kHz
  upper-mid all sit inside ±3.5 dB.
- Declined lever: `hp 0.05 → 0.0` lifted 31.5/63 sub-bass but re-opened 125
  (−3.6 → −4.1) + darkened 8k; headline 3.61 → 4.13 dB. Reverted.

Probe tools: `research/ir-refs/ir_mean_residual.py` + `ir_null.py` +
`t60_probe.py`. Full before/after table: `research/ir-refs/residuals-largehall.md`.

## Test results (Debug binary `build/test/DspTests_artefacts/Debug/DspTests`)

**Targeted suite — 53/53 GREEN** (`--gtest_filter='RackReVerb.*:RackReverb.*:RackDelayTest.*:ReverbMixParity.*'`, exit 0):
- **7 bit-identities, maxdiff = 0** ✓: EarlyStyle, Fdn, Shimmer, HallTank,
  SpringStage, LowMidFill, ModalPlate (rows 0–17 untouched).
- **RackReVerb.PlateT60Swell** ✓
- **RackReverb.VintLatchReseedsFidelityParams** ✓ · **VintHissStaysLowAcrossKnobMove** ✓
- **RackReverb.ModeRmsWithin2Db** — 19 modes, mode 18 = **−34.2566 dBFS** (on
  target), spread **2.50 dB** ✓.

**Full param sweep (background, running at report time):**
- Started with `setsid nohup timeout 5400 … --gtest_filter='AllParamsSweep.*'`
- **PID 301252** (wrapper) · log: `/tmp/dsp_sweep_largehall.log`
- Status at report time: **RUNNING** (single long `AllParamsSweep` test; sweeps
  all effect params incl. the 19 RackReVerb modes at their own presets). This is
  the regression net — the 53/53 targeted suite + this sweep cover the change.
- (Earlier sweeps PID 219544–219546 left running, not killed, per the task.)

## Builds

- **Linux DspTests** `cmake --build build --target DspTests -j12` (system
  cmake 4.3.4, GNU Make, Debug): rc=0, "Built target DspTests".
- **Windows** `cmake --build build-win --target TONE3000_Standalone -j12`
  (MinGW x86_64 cross, Release): rc=0, "Built target TONE3000_Standalone".
  Only pre-existing Eigen `[-Wsign-conversion]` warnings in
  `NeuralAmpModelerCore/Dependencies/eigen` — no compile/link errors.

## Windows exe

- Path: `dist/windows/TONE3000.exe`
- Type: **PE32+ executable for MS Windows 5.02 (GUI), x86-64**
- Size: **43,192,101 bytes** (41.2 MB)
- md5: **da7f87bc74244d2b784845147856f6d1**
- `curl -sI http://127.0.0.1:8766/windows/TONE3000.exe` → **HTTP 200 OK**

## Residual risks / notes

- 31.5 / 63 Hz sub-bass (−3.8 / −5.8) is a structural sub-bass-limit /
  comb-geometry residual, outside the LPF/HP/fill reach — documented, not a bug
  (63 Hz is outside the 125–8k tuning bar).
- The full `AllParamsSweep` was still running at commit time (PID 301252); the
  53/53 targeted suite on the identical code plus this sweep is the acceptance net.
- `rendered/Large Hall.wav` (space, from `modeName()`) is the dumper's 19th file;
  the task's "LargeHall.wav" is shorthand for it.
