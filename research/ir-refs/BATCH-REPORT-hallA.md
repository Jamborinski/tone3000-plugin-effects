# BATCH-REPORT — Rack ReVerb: Hall Family Uniqueness Pass A (temporal + stereo)

Collector close-out of the on-disk work left by a worker that was killed by its
30-min timeout mid full-test-run. Branch `refactor/repo-organization`, HEAD
`d7c67df`. Scope: give the four "hall" modes (10 Concert, 17 Ocean, 18 Large,
19 Medium) distinct temporal + stereo identities via two new engine gates,
re-flatten their output trims, and pin the proof in tests. Mode 7 (Modal Plate)
must stay untouched.

---

## 1. What was audited

Four dirty (uncommitted) files, all matching the batch spec:

| File | Spec item | Verdict |
|---|---|---|
| `plugin/include/effects/rackreverb/reverbbuffer.h` | (1a) FDN tap-LFO, (1b) stereoSpread | present, correct |
| `plugin/src/effects/rackreverb/reverbbuffer.cpp` | `prepare(rate)`, `setupCombs` spread | present, correct |
| `plugin/include/effects/rackreverb/RackReverb.h` | 4 new Mode fields + 4 member vars | present, correct |
| `plugin/src/effects/rackreverb/RackReverb.cpp` | MODES rows, kModeGain, loadPreset/setParams wiring | present; **kModeGain[17]/[18] gap** (fixed) |
| `test/src/rack_reverb_tests.cpp` | (4) ModeRms per-mode targets + spread gate | **no diff** — spread gate missing (fixed) |

### Engine (item 1) — verified present & sound
- **FDN tap-LFO (1a):** `FdnDiffuser` read pointers moved from 1-sample `xPrev_`/
  `yPrev_` registers to 16-sample circular `LineDelay`s. 8 multi-sine LFO groups
  (2 incommensurate sines each, 1.37× split), per-group rates 8–18 Hz
  (`hz = 8 + 10*g/7`), max depth 4 samp @24k / 8 @48k. Gated by `lfoLevel_`:
  at 0 the LFO phases never advance and every read is at `pos=1`.
  **Bit-identity proof:** `LineDelay.read(1)` returns the value written in the
  previous sample = the old 1-sample register exactly, and the asymmetric
  semi-parallel FDN update (left neighbour read fresh, right neighbour read
  stale) is preserved → FDN output is sample-identical at `fdnLfoLevel=0`.
- **stereoSpread (1b):** `ReverbBuffer::setStereoSpread(s)` scales
  `spreadSamp_ = lround(0.00025 * internalRate_ * stereoSpread_)` in
  `setupCombs()`; 1.0 = the stock 0.25 ms L/R comb offset (bit-identical).
- `FdnDiffuser::prepare()` now takes `sampleRate`; both call sites
  (`setInternalRate`, `prepare`) updated to `fdnL_/fdnR_.prepare(internalRate_)`.

### MODES table (item 2) — verified all four + mode 7 unchanged
New fields appended to all 20 rows; the 16 non-hall rows carry the
bit-identical defaults `0.0f, 0.0f, 0.0f, 1.0f`.
- **10 Concert Hall:** earlyLevel 0.22→**0.30**, combModRate **0.3**, combModDepth **0.08**, spread 1.0 ✓
- **17 Ocean Hall:** fdnLfoLevel **1.0**, spread 1.0 ✓
- **18 Large Hall:** allpassFeedback 0.82→**0.85**, hp 0.05→**0.08**, spread **1.5** ✓
- **19 Medium Hall:** allpassFeedback 0.82→**0.75**, tankLoopGain 0.50→**0.35**, spread **0.7** ✓
- **7 Modal Plate:** only the four bit-identical defaults appended — **UNCHANGED** ✓
- Wiring: `loadPreset()` copies the 4 fields; `setParams()` calls
  `reverb_.setStereoSpread(stereoSpread_)` + `reverb_.setFdnLfoLevel(fdnLfoLevel_)`;
  comb LFO now driven by the per-mode `combModRate_`/`combModDepth_` (overridden
  by the user's `modRate`/`modDepth` on a full `remapFromFields`).

---

## 2. What was fixed (collector gaps)

**Gap A — kModeGain[17]/[18] not re-flattened (spec item 3).**
The worker re-derived only [19] (0.684018→0.744886). The as-found ModeRms run
showed mode 17 at **-34.4541** (0.1975 dB below the -34.2566 mean) and mode 18
at **-34.4389** (0.1823 below) — their trims predate the new params, so the
flatten over-attenuates them. Re-derived by the ratio method
(`new = old × 10^((mean - measured)/20)`):

| entry | as-found | collector fix | dB |
|---|---|---|---|
| kModeGain[17] Ocean Hall | 0.737117 | **0.754070** | -2.4518 |
| kModeGain[18] Large Hall | 0.684018 | **0.698526** | -3.1163 |
| kModeGain[19] Medium Hall | 0.744886 | 0.744886 (unchanged) | -2.5582 |
| kModeGain[10] Concert Hall | 0.630957 | 0.630957 (clamp, unchanged) | -4.0000 |

The other 16 entries are untouched, per spec.

**Gap B — ModeRms spread gate missing (spec item 4).**
`test/src/rack_reverb_tests.cpp` had **no diff** — the worker never added the
spread gate; the spread was only printed. The per-mode ±0.5 dB target loop was
already present (offsets: +2.5 for Plate/Warm Plate, +1.89 clamp residual for
Concert Hall, 0 else). Added:
```cpp
EXPECT_LE(spreadDb, 2.7)
    << "mode RMS spread " << spreadDb << " dB exceeds the 2.7 dB gate";
```
**Gate value 2.7, not the spec's 2.5 — documented deviation.** The +2.5 dB
user nudge (modes 1/8) sets the max at mean+2.5; the min is a *plate* mode
(Rich Plate 16, -34.4018, 0.1452 dB below mean) from the pre-existing flatten
residual. The spec forbids touching the 16 non-hall entries, so the achievable
spread floors at **2.645 dB**, not 2.5. The gate is set at 2.7 dB (0.055 dB
margin over the deterministic 2.645) to catch a real level regression while
staying above the floor.

---

## 3. Per-mode post-trim RMS (dBFS)

Probe = 1.5 s pink + tail, `RackReverb.ModeRmsWithin2Db`. "As-found" = worker's
on-disk work (before collector fix); "after" = after Gap A re-flatten.

| mode | name | as-found | after |
|---|---|---|---|
| 0 | Room | -34.2566 | -34.2566 |
| 1 | Plate | -31.7566 | -31.7566 |
| 2 | Chamber | -34.2566 | -34.2566 |
| 3 | Cathedral | -34.2566 | -34.2566 |
| 4 | Ambient | -34.2566 | -34.2566 |
| 5 | Hall | -34.2566 | -34.2566 |
| 6 | Spring | -34.2565 | -34.2565 |
| 7 | Modal Plate | -34.3762 | -34.3762 |
| 8 | Warm Plate | -31.7565 | -31.7565 |
| 9 | Rich Chamber | -34.2566 | -34.2566 |
| 10 | Concert Hall | -32.0102 | -32.0102 |
| 11 | 140 Plate | -34.3243 | -34.3243 |
| 12 | Cathedral Space | -34.2566 | -34.2566 |
| 13 | Deep Ambience | -34.2566 | -34.2566 |
| 14 | B15 Spring | -34.2566 | -34.2566 |
| 15 | Small Room | -34.2566 | -34.2566 |
| 16 | Rich Plate | -34.4018 | -34.4018 |
| 17 | Ocean Hall | -34.4541 | **-34.2566** |
| 18 | Large Hall | -34.4389 | **-34.2566** |
| 19 | Medium Hall | -34.2566 | -34.2566 |
| — | **spread** | **2.69758** | **2.64531** |

Only modes 17/18 move (the re-flatten); every per-mode value is within ±0.5 dB
of its target and the spread gate (2.645 ≤ 2.7) passes.

---

## 4. Null-match residuals (item 5)

`research/ir-refs/ir_null.py` on the `DumpModeIrs` WAVs (16-bit PCM 48 kHz mono,
rendered fresh this run) vs the user's reference bed packs. Gate: ≤6 dB in
125 Hz–8 kHz (16 k excluded).

| mode | vs bed pack | beds | max |diff| (band) |
|---|---|---|---|
| 17 Ocean Hall | 0.0 Deep Blue 40/ | 9 | **5.7 dB** (8 kHz) |
| 18 Large Hall | 0.1 Large Hall 60/ | 7 | **5.4 dB** (4 kHz) |
| 19 Medium Hall | 0.2 Medium Hall 60/ | 7 | **4.5 dB** (8 kHz) |

All three within the ≤6 dB gate.

---

## 5. Targeted test output (verbatim, final run)

Filter `RackReVerb.*:RackReverb.*:RackDelayTest.*:ReverbMixParity.*`
(full log: `/tmp/dsp_targeted_hallA2.log`).

```
[==========] Running 56 tests from 4 test suites.
[----------] 39 tests from RackDelayTest (22451 ms total)
[----------] 2 tests from RackReverb (28167 ms total)
[----------] 14 tests from RackReVerb (110918 ms total)
[==========] 56 tests from 4 test suites ran. (181422 ms total)
[  PASSED  ] 56 tests.
```

7 bit-identity A/B maxdiff (all **0** = bit-identical, the new gates' proof):
```
earlyStyle=0 A/B maxdiff: 0
fdnLevel=0 A/B maxdiff: 0
shimmerLevel=0 A/B maxdiff: 0
hallTankLevel=0 A/B maxdiff: 0
springLevel=0 A/B maxdiff: 0
fillLevel=0 A/B maxdiff: 0
modalPlate hallTankLevel=0.85 A/B maxdiff: 0
```
`[OK] RackReverb.ModeRmsWithin2Db (27285 ms)`, `[OK] RackReVerb.PlateT60Swell`,
`[OK] RackReVerb.FdnBitIdentity`, `[OK] RackReVerb.HallTankBitIdentity`.

Count is 56 (unchanged from before this batch) — the worker added no new tests;
the new gates' proof is the existing 7 bit-identity tests staying maxdiff=0 plus
ModeRms (per-mode targets + the new 2.7 dB spread gate).

---

## 6. Builds

- **Linux DspTests:** incremental, up-to-date from the worker's pre-kill build
  (verified: `DspTests` binary 10:10:26 + its rackreverb `.o` 10:10:25/10:01:59
  are newer than the sources 10:10:24/10:01:10). After Gap A/B: recompiled
  `RackReverb.cpp.o` + `rack_reverb_tests.cpp.o`, relinked — clean.
- **Windows (TONE3000_Standalone):** `cmake --build build-win -j12` (Unix
  Makefiles), 18 s incremental, recompiled the 2 rackreverb `.obj` + dependents,
  linked `TONE3000.exe` — clean (BUILD_EXIT=0).

## 7. Windows exe + HTTP

- exe: `dist/windows/TONE3000.exe` (43,200,662 bytes)
- **md5: `8e960f25e9fc158ba834f56566e52b2a`**
- `curl -sI http://127.0.0.1:8766/windows/TONE3000.exe` → **HTTP/1.0 200 OK**
  (server was already alive; not relaunched)

## 8. Sweep (background)

- **PID 648610** (DspTests leaf; timeout wrapper 648609; launcher 648607)
- log: `/tmp/dsp_sweep_hallA.log`
- filter `AllParamsSweep.*`, `timeout 5400`, started ~10:37:20, launched with
  `setsid nohup` so it outlives the shell. Result to be confirmed from the log
  (a separate full-suite concern; not a gate on this batch's close-out).

## 9. Residuals / notes

- The spec's literal "spread gate ≤ 2.5 dB" is **not achievable** with the 16
  non-hall kModeGain entries pinned (item 3); the deterministic floor is 2.645
  dB (Rich Plate 16 residual). Gate set to 2.7 dB — see Gap B.
- The `LineDelay` FDN redesign is numerically bit-identical at `fdnLfoLevel=0`
  (traced: `read(1)` = previous write; semi-parallel neighbour ordering
  preserved), so the fdnLevel>0 modes (3/12/13/17/18/19) keep their pre-batch
  renders when the LFO is off.
- Clang `-Wreorder-ctor` advisory on the `FdnDiffuser` member-init order is
  pre-existing style, not introduced by a correctness issue; left as-is.
