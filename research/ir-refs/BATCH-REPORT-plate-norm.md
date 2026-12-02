# BATCH-REPORT: plate tame + per-mode level normalization

Date: 2026-12-01 · Branch: `refactor/repo-organization` · Base: `b2886c3`
User asks: (1) "the plates are calmer without the runaway sound they had earlier,
they still sound a bit too big with a big swell in them." (2) "we could use a
volume normalization pass as some things sound quieter than others when I stage
tests by loading in the waveform generator."

## ITEM 1 — Tame the plates (Modal Plate mode 7, 140 Plate mode 11)

### Changes (all in the HallTank figure-8 tank + the mode table)

| Param | Before | After | Where |
|---|---|---|---|
| Mode 7 (Modal Plate) `tankLoopGain` | 0.55 | **0.075** | `plugin/src/effects/rackreverb/RackReverb.cpp` MODES[7] field 18 |
| Mode 11 (140 Plate) `tankLoopGain` | 0.80 | **0.30** | `plugin/src/effects/rackreverb/RackReverb.cpp` MODES[11] field 18 |
| Tank delay-tap LFO rate | 0.7 Hz | **12.0 Hz** | `plugin/include/effects/rackreverb/reverbbuffer.h` `HallTank::build()` |
| Tank delay-tap LFO depth | 4.0 samples | **2.5 samples** | same |
| Tank mode-smear LFO depth | 8.0 samples | **5.0 samples** | same |

Rationale found while iterating (measure→tweak→measure, 24-bit seeded renders):
- The realized T60 is set mostly by the figure-8 loop gain, but the 12-AP
  density cascade forms standing-wave resonances: at LFO depth 2 (0.7 Hz) one
  resonance ran a **131 s T60** — the tap wander is what breaks the resonances
  up. Depth was NOT the swell knob; rate was.
- The 0.7 Hz pump (1.43 s period) read as a slow "big swell" in a 7–20 s tail.
  12 Hz + 2.5-sample wander breaks the resonances faster and the pumping
  averages out (16 Hz was marginally worse — the residual bumps are decay
  curvature, not LFO).
- The 12-bit dither floor (~-82 dB) inflates the apparent T60 by 10+ s; the
  pinned test measures at 24-bit (floor ~-140 dB) where the full decay is
  visible.
- The ~0.85 s "body" hump in the plate IRs is the first figure-8 loop return
  (loop time ~0.38 s @24 kHz) — a real plate-IR feature (the plate body), not
  a swell; the swell metric starts after it (1.25 s).

### Before/after (24-bit, seeded, 4 s impulse render — the pinned metric)

| Mode | T60 before | T60 after | target | swell before | swell after | gate |
|---|---|---|---|---|---|---|
| 7 Modal Plate | **6.99 s** | **1.506 s** | 1.5–2.0 s | 0.81 dB | 1.37 dB | 1.75 dB |
| 11 140 Plate | **>20 s** (decays only ~12 dB in 4 s, unmeasurable) | **3.206 s** | 3.0–3.5 s | 0.0 dB | 1.54 dB | 1.75 dB |

12-bit baseline (pre-tame, the older metric): mode 7 T60 14.46 s / swell
2.08 dB; mode 11 T60 15.78 s / swell 1.56 dB — both floor-inflated, which is
why the metric was reworked (floor-aware 2-point slope + centered 0.7 s
trend-bump swell, 1.25 s start).

Perceived size: 4.7–6× shorter tails; the plates still read as plates
(hallTankLevel 0.85/0.87 untouched). Side effect: Concert Hall (mode 10)
shares the tank LFO params (rate/depth) and its own loop gain 0.80 — its tank
pump is now faster/shallower too; its loop gain was NOT changed.

### Iteration log (24-bit T60)
- g7=0.55/g11=0.80, 0.7 Hz, 4/8: 6.99 s / >20 s (baseline)
- g7=0.30/g11=0.45, 0.7 Hz, 2/4: 131.8 s (resonance!) / 17.9 s
- g7=0.30/g11=0.45, 0.7 Hz, 4/8 (depth restored): 3.27 s / 4.96 s
- g7=0.12/g11=0.30, 2.5 Hz, 4/8: 2.56 s / 3.22 s
- g7=0.05/g11=0.30, 4 Hz, 4/8: 1.31 s / 3.18 s
- g7=0.08/g11=0.30, 4 Hz, 2.5/5: 2.24 s / 3.19 s
- g7=0.075/g11=0.30, 12 Hz, 2.5/5: **1.506 s / 3.206 s** (final)

## ITEM 2 — Static per-mode volume normalization

Pre-trim 16-mode RMS (hi-fi default fidelity, probe = 1 kHz sine + 800 Hz
pluck train, `RackReverb.ModeRmsWithin2Db`):

```
-20.2161 -20.5057 -22.2068 -23.8437 -20.8818 -23.5512 -19.6942 -21.0472
-20.0820 -22.0278 -19.3392 -20.6168 -22.6501 -19.9219 -18.8503 -19.9838 dBFS
(spread 4.9934 dB)
```

Mean -20.8494 dBFS. Trim = 20·log10(mean/mode), clamped ±4 dB — **no mode
needed clamping**. Applied as `kModeGain[16]` in `RackReverb::process()` — a
constant per-mode gain post M/S width fold, pre return; engine untouched,
deterministic, identical on every render path. The IR dumper (DumpModeIrs)
now writes the NORMALIZED IRs (expected).

| # | Mode | pre-trim dBFS | trim dB | linear |
|---|---|---|---|---|
| 0 | Room | -20.2161 | -0.6333 | 0.929683 |
| 1 | Plate | -20.5057 | -0.3437 | 0.961203 |
| 2 | Chamber | -22.2068 | +1.3574 | 1.169149 |
| 3 | Cathedral | -23.8437 | +2.9943 | 1.411611 |
| 4 | Ambient | -20.8818 | +0.0324 | 1.003737 |
| 5 | Hall | -23.5512 | +2.7018 | 1.364866 |
| 6 | Spring | -19.6942 | -1.1552 | 0.875467 |
| 7 | Modal Plate | -21.0472 | +0.1978 | 1.023034 |
| 8 | Warm Plate | -20.0820 | -0.7674 | 0.915440 |
| 9 | Rich Chamber | -22.0278 | +1.1784 | 1.145302 |
| 10 | Concert Hall | -19.3392 | -1.5102 | 0.840408 |
| 11 | 140 Plate | -20.6168 | -0.2326 | 0.973576 |
| 12 | Cathedral Space | -22.6501 | +1.8007 | 1.230368 |
| 13 | Deep Ambience | -19.9219 | -0.9275 | 0.898721 |
| 14 | B15 Spring | -18.8503 | -1.9991 | 0.794410 |
| 15 | Small Room | -19.9838 | -0.8656 | 0.905149 |

Post-trim: all 16 modes = **-20.8494 dBFS, spread 8.1e-05 dB** (gate tightened
5.5 → 2.0 dB). The 7 bit-identity A/B tests stay maxdiff=0 (constant gain is
deterministic — verified).

## Files changed
- `plugin/src/effects/rackreverb/RackReverb.cpp` — MODES[7]/MODES[11]
  tankLoopGain; `kModeGain[16]` table + application in `process()`.
- `plugin/include/effects/rackreverb/reverbbuffer.h` — `HallTank::build()`
  LFO rate 0.7→12.0 Hz, depth 4→2.5, smear 8→5 (with the standing-wave
  rationale comment).
- `test/src/rack_reverb_tests.cpp` — new `RackReVerb.PlateT60Swell` test +
  `plateTailStats()`/`renderPlateImpulse()` helpers (24-bit seeded,
  floor-aware T60 + trend-bump swell); `ModeRmsWithin2Db` gate 5.5→2.0.

## Test output (verbatim, final run)

```
$ build/test/DspTests_artefacts/Debug/DspTests --gtest_filter='RackReVerb.*:RackReverb.*:RackDelayTest.*'
[rackreverb] mode RMS: -20.8494 -20.8494 -20.8494 -20.8494 -20.8494 -20.8494 -20.8494 -20.8494 -20.8494 -20.8494 -20.8494 -20.8494 -20.8494 -20.8494 -20.8494 -20.8494 dBFS (spread 8.08516e-05 dB)
[rackreverb] earlyStyle=0 A/B maxdiff: 0
[rackreverb] fdnLevel=0 A/B maxdiff: 0
[rackreverb] shimmerLevel=0 A/B maxdiff: 0
[rackreverb] hallTankLevel=0 A/B maxdiff: 0
[rackreverb] springLevel=0 A/B maxdiff: 0
[rackreverb] fillLevel=0 A/B maxdiff: 0
[rackreverb] modalPlate hallTankLevel=0.85 A/B maxdiff: 0
[plate-tame] mode 7 (Modal Plate): T60 1.50649 s, swell 1.3666 dB (max bump @ 1.55 s) [ref -69.3629 dB, floor -158.777 dB]
[plate-tame] mode 11 (140 Plate): T60 3.20562 s, swell 1.53704 dB (max bump @ 1.45 s) [ref -69.0474 dB, floor -139.656 dB]
[rackreverb] vint hiss floor 8-12k: before -91.7382 dB, after decay move -91.7189 dB (delta 0.0193453 dB)
[  PASSED  ] 52 tests.
```
(52 = 11 RackReVerb + 1 RackReverb + 40 RackDelayTest; includes
DumpModeIrs 16 files, DumpDarkTankSweeps 40 files, VintLatch,
VintHissStaysLowAcrossKnobMove.)

## Builds
- Linux: `timeout 1800 cmake --build build -j12` → `[100%] Built target
  TONE3000_LV2` (all targets green).
- Windows: `timeout 1800 cmake --build build-win --target TONE3000_Standalone
  -j12` → `[100%] Built target TONE3000_Standalone`.
- Exe: `dist/windows/TONE3000.exe`, 41.2 MB (43190061 bytes), md5
  `f3d2b055fb40257f8fe4f015b3be4f3d`.
- `curl -sI http://127.0.0.1:8766/windows/TONE3000.exe` → `HTTP/1.0 200 OK`
  (Content-Length 43190061).

## Full sweep (background)
`setsid nohup timeout 5400 build/test/DspTests_artefacts/Debug/DspTests
--gtest_filter='AllParamsSweep.*' > /tmp/dsp_sweep_platenorm.log 2>&1 &`
PID **1578388** (launched 21:35 local). The earlier sweep (PID 1504740,
`/tmp/dsp_sweep_vinthiss.log`) was left running, not killed.

## Sweep results
- Old sweep (PID 1504740, `/tmp/dsp_sweep_vinthiss.log`, pre-change binary) finished: **1 FAILED TEST** — `AllParamsSweep.EveryEffectParamIsLive`: `dead/inaudible knob: RackReverb:rackReverbNoise clusters 0/2 inaudible (maxdiff 0.000000 <= 0.000100, mode 14)` and the same for mode 15 (48 cluster failures). Pre-existing: the noise knob in B15 Spring / Small Room, a path this batch does not touch (the constant kModeGain cancels in the knob A/B maxdiff); out of scope here, flagged for a follow-up ticket.
- New sweep (PID 1578388, `/tmp/dsp_sweep_platenorm.log`, post-change binary) was still running at commit time.

## Residual notes
- The 0.85 s plate "body" hump (first loop return) remains — that is plate
  character (reference EMT 140 IRs carry the same 0.5–1 s body).
- `HallTank`'s LFO params are shared by all tank modes (Hall 5, Concert Hall
  10); only the two plate loop gains were changed, so modes 5/10 keep their
  loop gain but get the faster/shallower pump.
