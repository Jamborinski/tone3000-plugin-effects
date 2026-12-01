# RackReVerb IR residuals — batch 3d (mode-table tuning: Chamber / Cathedral / Ambient)

Data-driven tuning pass over the 3c measurement. Three per-mode `dark`
(output-LPF) values changed in `plugin/src/effects/rackreverb/RackReverb.cpp`
(the `MODES` table, field 11). 16 kHz is **excluded** from the tuning objective
(see verdict below). The 6 kHz hiss floor (`dark` ≥ 0.01667) is respected.

## CRITICAL — the IR dumper is non-deterministic (methodology caveat)

`RackReVerb.DumpModeIrs` (test/src/rack_reverb_tests.cpp:251 `renderModeImpulse`)
goes through the full `TONE3000Processor` chain and **does not seed the engine
dither** (`Yonie::ReverbBuffer::setDitherSeed`, reverbbuffer.h:919). The other four
render helpers in the same file (`renderEngine`, `renderEngineFdn`,
`renderEngineShimmer`, `renderEngineHall`) *do* call `setDitherSeed(12345u)` and
their A/B bit-identity tests pass — so the engine state is properly zeroed and the
non-determinism is the **unseeded 12-bit dither**, not uninitialized buffers. It is
a test-harness defect, not a production bug.

Measured run-to-run variance of a single render's band balance (4 independent
dumps of the same binary, Chamber, tail 1.5–2.0 s, rel to each run's max band):

| band    | run1  | run2  | run3  | run4  | spread |
|---------|------:|------:|------:|------:|-------:|
|   31.5 |   0.0 |  -0.0 |  -5.3 |  -1.9 |   5.3 dB |
|   63.0 |  -5.0 |  -0.6 |  -4.5 |  -1.2 |   4.3 dB |
|  125.0 |  -0.9 |  -0.4 |  -7.5 |   0.0 |   7.5 dB |
|  250.0 |  -0.2 |  -1.8 |  -1.0 |  -2.8 |   2.7 dB |
|  500.0 |  -1.6 |  -2.3 |  -4.5 |  -1.9 |   3.0 dB |
| 1000.0 |  -3.3 |   0.0 |  -3.7 |  -1.0 |   3.7 dB |
| 2000.0 |  -3.1 |  -0.4 |   0.0 |  -0.6 |   3.1 dB |
| 4000.0 |  -3.6 |  -1.0 |  -4.1 |  -4.0 |   3.1 dB |
| 8000.0 |  -3.1 |  -0.8 |  -1.2 |  -2.7 |   2.3 dB |
| 16000.0| -10.1 |  -7.9 |  -9.3 | -10.1 |   2.2 dB |

**Consequence:** the 3c "before" and 3d "after" residual tables are each a single
random sample of a distribution with a 2.2–7.5 dB per-band noise floor. A few-dB
tuning change is **not separable** from that noise in a single-shot before/after
diff. The before/after tables below are therefore **directional / indicative only**,
not a valid confirmation that the residual shrank. Reliable validation for this
batch is the deterministic suite (below). A `setDitherSeed` seam through the
processor chain (or a direct-engine dumper rewrite mirroring the other four
helpers) is needed to make the IR residual a real tuning signal — see the open
question at the end.

## 16 kHz artifact verdict — EXCLUDED

The engine is 24 kHz-internal (band-limited to 12 kHz); `renderModeImpulse`
renders at 48 kHz. Any energy above ~12 kHz in our IR cannot be reverb content —
it is upsampling/AA transition-band imaging + the 12-bit dither. Measured
absolute level of the 16 kHz band in the tail window (Chamber / Ambient /
Cathedral): **−72.6 / −68.6 / −73.5 dBFS**, i.e. ~22–28 dB *above* the ~−96 dBFS
16-bit dither floor and only ~5–11 dB below the tail's overall RMS (~−63 dBFS).
That is far too much energy to be dither alone → it is the 24k→48k transition-band
imaging, which no `dark` value can remove. The reference beds are genuine 96 kHz
captures with real 16 kHz content we physically cannot reproduce. **Therefore 16
kHz is excluded from the tuning objective; tuning targets 31.5 Hz–8 kHz.**

## Table changes (before → after), field 11 = `dark`

| mode | field | before | after | Hz (6000+6000·d) | motivator (3c, in-range) |
|------|-------|-------:|------:|------------------:|--------------------------|
| 2 Chamber   | dark | 0.16667 | 0.01667 | 7.0 k → 6.1 k (floor) | bright 4–8 kHz vs all 4 beds: 8k up to +13.3 dB (Old 33), 4k +4…+9 dB |
| 3 Cathedral | dark | 0.25000 | 0.16667 | 7.5 k → 7.0 k | proxy beds read us bright 4–8 kHz: 8k +14.1 dB / 4k +5.6 dB (Old 33) |
| 4 Ambient   | dark | 0.33333 | 0.25000 | 8.0 k → 7.5 k | hot 4–8 kHz shelf (4k +3.3 dB avg); 16 kHz deficit excluded as artifact |

Rows 0 (Room), 1 (Plate), 5 (Hall) untouched. `kHallPresets` (NodeView.cpp, row 5
only) untouched. The 250–500 Hz low-mid dip in Cathedral is a comb-structure
feature (not LPF-addressable) and the comparison is proxy-only → left as-is this
pass.

## Before / after residual tables (diff dB = our − bed; directional only)

### Chamber (mode 2) — 4k is the in-range band the dark step targets

| bed | band | 3c before | 3d after |
|-----|------|----------:|---------:|
| Small Dark 18 | 4k / 8k / 16k | +4.2 / +2.8 / +3.5 | +0.6 / +5.2 / +4.4 |
| Medium 17     | 4k / 8k / 16k | +4.5 / +2.5 / +4.8 | +0.8 / +4.8 / +5.7 |
| Large 20      | 4k / 8k / 16k | +1.9 / +1.8 / +4.2 | −1.7 / +4.1 / +5.0 |
| Old 33        | 4k / 8k / 16k | +8.5 / +13.3 / +18.8 | +4.8 / +15.7 / +19.6 |

4k trend is downward (consistent with the darker LPF) but within the ±3.1 dB 4k
render noise; 8k went *up* — pure render noise (a lower LPF cannot raise 8k).
Net: not a reliable single-shot confirmation; directionally the LPF now sits at the
6 kHz floor, the darkest it is allowed.

### Cathedral (mode 3, proxy) — 4k / 8k

| bed | band | 3c before | 3d after |
|-----|------|----------:|---------:|
| Large Dark 24 | 4k / 8k / 16k | +1.4 / +0.8 / +0.9  | +3.4 / +0.8 / +2.3 |
| Old 33        | 4k / 8k / 16k | +5.6 / +14.1 / +17.3 | +7.6 / +14.1 / +18.7 |

Proxy-only; 8k vs Old 33 essentially unchanged (+14.1 both runs) — within render
noise. Low-mid 250–500 dip persists (−4.3 dB @500 after) as noted.

### Ambient (mode 4) — 4k / 8k

| bed | band | 3c before | 3d after |
|-----|------|----------:|---------:|
| Small Dark 11 | 4k / 8k / 16k | +5.3 / +5.9 / −4.7  | +2.4 / +3.9 / +6.6 |
| Med 13        | 4k / 8k / 16k | +0.7 / −2.7 / −13.6 | −2.3 / −4.7 / −2.3 |
| Deep 15       | 4k / 8k / 16k | +3.5 / +0.4 / −11.9 | +0.5 / −1.6 / −0.6 |
| Large Dark 18 | 4k / 8k / 16k | +3.5 / +1.3 / −8.4  | +0.6 / −0.6 / +2.9 |

4k shelf softened on 3 of 4 beds (Small Dark 11 +5.3→+2.4, Med 13 +0.7→−2.3,
Large Dark 18 +3.5→+0.6) — consistent with the darker LPF, though within the
±3.1 dB 4k noise. The 16 kHz "deficit" is gone from the objective (artifact).

## Per-mode verdict

- **Chamber:** dark now at the 6 kHz floor (max allowed damping). Directionally
  addresses the 3c bright-4–8 kHz signature. Single-shot IR cannot confirm the
  dB-level gain (render noise).
- **Cathedral:** one step darker; proxy-only so magnitudes are not a real target.
  Low-mid dip left (comb-structure, out of minimal scope).
- **Ambient:** one step darker; the 4k shelf is the remaining in-range residual and
  is only partially LPF-addressable (4k sits below the cutoff). 16 kHz excluded.

## Validation (deterministic)

- Linux `cmake --build build --target DspTests -j12`: **OK** (incremental, 3 s).
- `DspTests --gtest_filter='RackReverb.*:RackReVerb.*'`: **6/6 pass**, incl. the 4
  A/B bit-identity tests.
- ModeRms (per-mode, deterministic): Room −20.34, Plate −20.34, Chamber −22.20,
  Cathedral −23.90, Ambient −21.02, Hall −23.79 dBFS → **spread 3.567 dB ≤ 4.0**
  (stable: 3.5673 / 3.5678 / 3.5677 across 3 runs).
- AllParamsSweep: running in background → /tmp/dsp_sweep_3d.log.
- Windows: `cmake --build build-win --target TONE3000_Standalone -j12` →
  dist/windows/TONE3000.exe, served on :8766 (see parent report).

## Open question (needs a decision)

The 3c IR harness measures a non-deterministic render, so it cannot validate a
few-dB tuning change in single-shot. Options:
(a) add a `setDitherSeed` seam through the `TONE3000Processor`→`RackReverb`→
    `ReverbBuffer` path (touches production headers) so `DumpModeIrs` is
    reproducible; or
(b) rewrite `renderModeImpulse` to drive a direct `Yonie::ReverbBuffer` (mirroring
    the four existing seeded helpers) — test-file-only, no production change; or
(c) accept directional tuning + deterministic-suite validation for now and defer
    the IR-harness fix to a follow-up batch.
