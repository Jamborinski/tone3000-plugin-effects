---
type: "Reference"
title: "Studio Compressor (multi-character)"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-17T15:26:44.629Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-17T15:26:44.629Z
sources:
  - id: openwiki-source-936cc4fa637d2380d48fbca3
    resource: repo://plugin/include/effects/studiocompressor/dsp/SCFilters.hpp
  - id: openwiki-source-7c979940edc498e8fb8058a2
    resource: repo://plugin/include/effects/studiocompressor/engine/MultiCompLanes.hpp
  - id: openwiki-source-4a50bd1f0def79b47df604c3
    resource: repo://plugin/include/effects/studiocompressor/engine/MultiCompOptoCell.hpp
  - id: openwiki-source-05b7b8e6bacaec5b4fa69c8c
    resource: repo://plugin/include/effects/studiocompressor/engine/MultiCompOptoOutputCurve.hpp
  - id: openwiki-source-d7453f8d409b0c39705afc9a
    resource: repo://plugin/include/effects/studiocompressor/StudioCompressor.h
  - id: openwiki-source-ce158bb0e9ca475ffb4e6182
    resource: repo://plugin/src/effects/studiocompressor/engine/MultiCompDSP.cpp
  - id: openwiki-source-a8540157acb6ebd19a0b793f
    resource: repo://plugin/src/effects/studiocompressor/StudioCompressor.cpp
  - id: openwiki-source-68b9ac0545d0a5f208162158
    resource: repo://test/src/studio_comp_ceiling_tests.cpp
  - id: openwiki-source-8443410d78ca193748e12962
    resource: repo://test/src/studio_comp_digest_pin_tests.cpp
  - id: openwiki-source-8989d36d5c041a51b5fe50d9
    resource: repo://test/src/studio_compressor_tests.cpp
---

# Studio Compressor (multi-character)

`EffectKind::StudioCompressor` — the eight-character studio compressor
core and its wrapper. **"MC" = multi-character** (StudioCompressor.h:13)
— NOT a vendor product name; the de-branding pass documented this
reading and zero residual vendor tokens remain in the tree.

## The SC DSP headers

All engine headers are genericized `SC*.hpp` under
`plugin/include/effects/studiocompressor/dsp/`: `SCFilters`,
`SCCrossover`, `SCFastMath`, `SCOversampler`, `SCDenormals`,
`SCSmoothed` — with macros/constants `SC_HAS_SSE`, `kSCTwoPi`,
`kSCPi`. The engine core lives in
`plugin/include/effects/studiocompressor/engine/MultiCompDSP.hpp`.

## The Sag law

```
droopDb = kSagMaxDb(3.0) · sag · clamp(grDb / kSagOnsetGrDb(12.0), 0, 1)
```

Applied **post-trim, pre-postEq**; GR comes from in/out followers with
`inLevel` captured **BEFORE** the in-place `processBlock`. **Sag
replaces Drive in the UI.** (The param was renamed from "TimeWarp" to
"fetSag"/Sag with the dual-key persistence fallback — see Presets.)

## Sidechain & post-EQ

- Sidechain **HP 20-500 Hz, detector-only** (never in the audio path).
- **3-band post-EQ**: shelf 30-400 / peak 200 Hz-5 kHz Q 0.5-4 /
  shelf 2-16 kHz, all **±12 dB**, with a **noon bypass** (flat at
  centre).

## Mode trims (output normalization)

`kModeTrimDb` per mode — **post-engine, pre-postEq, smoothed**; the
post-trim spread across modes is < 0.2 dB:

| Mode | Trim dB |
|---|---|
| OPTO | −11.80 |
| FET BLUE | +23.80 |
| VCA | +6.64 |
| BUS | −5.16 |
| FET BLACK | +11.69 |
| STUDIO VCA | +3.05 |
| DIGITAL | +9.75 |
| PARALLEL | +6.38 |

## CPU-optimization campaign (2026-12-16→17 — CLOSED)

Third in the RackReverb → Conv-Reverb → StudioReverb CPU-optimization series.
Baseline 8b3a4dbc → f5e9bf5c (+closeout): **11 commits**, all audited
commit-scoped. Final parity check: campaign pins render **BYTE-IDENTICAL** on the
8b3a4dbc baseline engine (26-row digest table + 31 FNV-1a tokens identical;
evidence `~/.pi/agent/campaign-evidence/zz_cumulative_parity/`).

**Results (µs/blk, blk128@48k stereo, engine-level, interleaved A/B medians):**
OPTO stan 45.93→32.02 (−30%), hq 93.43→67.79 (−27%); FET BLUE hq 40.52→31.91
(−21%); FET BLACK hq 39.78→28.9 (−27%); PARALLEL 37.5→29.67 (−21%); VCA/BUS/
STUDIO VCA/DIGITAL: no ≥2 µs lever (honest nulls). **PDC latency: ZERO movement**
(latency law held; digests none=0x171bb79dc8e18503 stan=0x7c942b0475a50030
hq=0x3f0a6af4d518e8eb pinned WAVE 0). **Caps: none 150 / stan 140 / hq 285**
(3×-worst law); min guard headroom 4.21× (OPTO hq). Suite at close: 2063 tests /
220 suites / 2056 passed / 0 failed / 7 skipped (asset-gated).

**Landings:**

- `dc256d54` per-block exp hoist (PARALLEL −6.2).
- `128cfdc2` per-call-site NaN-sentinel frequency-cache skip (−1.57).
- `c012e22d` x86 SSE2 Lane2 port of the OPTO cell law
  (`MultiCompLanes.hpp` +190 SSE2 section; stan −17.9% hq −16.7%; vmin/vmax via
  cmp+blend in Lane2 operand order, `vrndnq` banned SSE4.1).
- `445f65d7` colour+feed chain lane ports (−3.1/−2.8).
- `f7acf7e0` P1 fix — StereoLink mid-render toggle transition-only state-bank
  cross-sync (`OptoShelf.hpp` `seedPairLanesFromScalar`/`seedScalarFromPairLanes`;
  permanent pin `StereoLinkToggleMidRenderOpto` golden 0xbf70ef547bb2edc7).
- `39616462` curve4 SSE2 4-lane with ROUND-THEN-CORRECT rounding-trap correction
  (stan −3.97 hq −8.49; divss 8→2, sqrtss 2→1).
- `f5e9bf5c` FET C6 Lane2 via ONE guard widening (`MultiCompModes.hpp:1758`;
  −21..−26%).

**Dead ends / nulls (do not retry):** WAVE 3 both candidates REVERTED — x86
pair-path ABI restructure and force-inline prepare are an **INLINING TRAP**
(OPTO law fns are force-inline → wholesale inlining, 18.6-22 KB clones, spill
cost ≥ ABI saving; measured stan +0.41 / hq +1.38 zero-overlap regressions).
C5 NULL (c5pow=0.0 statically+dynamically dead). C6 PARKED (59-66 cyc/blk
≈ 0.014 µs; GCC unswitches+DSEs it). Series carry-overs: fast-sin,
independent-short-chain interleaving, convolveAccumulate fusion, feeder
pre-sizing, FMA-via-target-attrs.

**Refuted premises (scout, code-verified):** HQ is 2× NOT 4×
(`MultiCompDSP.cpp:30-33,:626`; 4× UI-unreachable); `busExternalOversamplers` =
BUS sidechain detector feed, not whole-chain; LocalAAStage 4× = dead code;
PARALLEL = single engine's Multiband, not dual-engine; 127-tap bank only 3.5% of
OPTO HQ (intrinsic); cell law = 76.8% of OPTO stan.

**Knob/product findings:** FET-BLUE detent-4 +21.3 µs (allButtons deactivates
`fetFeedbackActive` → legacy per-sample path — product note); FET BLUE ratio
detent-4 +20 µs (+49%, worst knob case); PARALLEL knee-max +9.09 µs; OPTO
data-dependent ±16-20 µs.

**Owner-ruling item (WAVE 5 audit) — RESOLVED, no change:** "The aarch64 NEON curve4 arm
ROUNDS its spline float→int index —
plugin/include/effects/studiocompressor/engine/MultiCompOptoOutputCurve.hpp:143:
`const int32x4_t index = vminq_s32(vcvtq_s32_f32(position), vdupq_n_s32(last - 1));`
— while the scalar reference TRUNCATES — same file :80:
`const int i = std::min(static_cast<int>(position), last - 1);`. This cross-arch
product divergence predates WAVE 5 (C1 diff contains zero changed lines inside
the NEON arm); the SSE2 arm deliberately follows the scalar reference via
round-then-correct at :218-222. Owner ruling requested: whether the NEON arm
should ever be aligned to truncation (product-behavior question, not a wave
defect)."

**Ruling (owner, 2026-12-17):** no action requested — "if it runs better and sounds the same I don't care". The NEON arm stays as-is; the divergence is a recorded, accepted cross-arch note, not a work item. Do not reopen without new evidence.

**P2 corrective items (record, no amends):**

1. WAVE 4/5 commit bodies' suite counts ("2064…"/"2065/222/9") are stale totals
   from worker runs carrying temporary zz tests pre-cleanup; authoritative
   committed-tree counts 2063/220/2056/0F/7; lesson: capture gate lines from the
   committed tree after zz cleanup.
2. Windows exe provenance: bodies lack the line; cite wave report + audit CMD 17
   (dist-win/TONE3000-win-20261217-001538/TONE3000.exe md5
   d06d6dc3e6f9548f9e1e31e9780f8deb, staged 00:15:38 > C2 commit 00:14:53;
   listener restarted post-reboot pid 186586 port 8799 HTTP 200); the MinGW
   117,536-instr/0-FMA objdump figure lives in the wave report, not the audit
   artifact.
3. B1-B6 differential-rig findings ledger location: WAVE 4 worker + audit
   records (table-fn fall-through, `_mm_movehl_ps` misuse, widen32 AND-
   contamination, mask lane-expansion, sign-mask set1_epi64x — all fixed
   pre-landing); prior-wave artifacts under
   `/home/jamborinski/.pi/agent/sessions/--home-jamborinski-dev-git--/subagent-artifacts/`
   (a382631e…_reviewer_output.md, 888593fa…_worker_output.md closing-probe).
4. Reboot evidence loss: /tmp wiped mid-audit; rule =
   `~/.pi/agent/campaign-evidence/` primary.
5. Headroom figure: global min 4.21× (OPTO hq); 9.86× is the FET BLACK hq row
   specifically.

## Tests

**43 TESTs** in `test/src/studio_compressor_tests.cpp` (`StudioCompressorTest`;
the wiki's earlier "45 (33 + 11 + 1)" count was stale). CPU-campaign suites
(authoritative counts from `--gtest_list_tests`, 2026-12-17):
`StudioCompDigestPin` (4 — render/latency/edge/fresh-instance digests + the
`StereoLinkToggleMidRenderOpto` golden), `StudioCompLatencyPin` (1 — engine
latency table at 48k), `StudioCompCeiling` (2 — CPU baseline matrix +
per-family guard; caps none 150 / stan 140 / hq 285 µs/blk ≈ 3×-worst law).
Also in the family: `StudioCompProbeTest` (11), `StudioCompLevelTest` (1).
