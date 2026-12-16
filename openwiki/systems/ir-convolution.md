---
type: "Reference"
title: "IR convolution & model loading"
description: "The EffectKind::Convolution IR path — ConvolutionReverb and its shared BudgetConvolver spread-OLA tail engine — the cost-budget gates, the crossfade NaN incident, IR ground-truth channel rules, and the 2026-12-16 CPU-optimization series (baseline decomposition, measured nulls, the landed packed r2c route, ranked root causes)."
tags: [convolution, budget-convolver, conv-reverb, cpu-optimization, fft, ir-loading]
openwiki_generated: true
generated: { by: "pi", at: "2026-12-16T18:08:53.110Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-16T18:08:53.110Z
sources:
  - id: openwiki-source-7bffef5a8b4bf505c090b70d
    resource: repo://docs/agents/dsp-invariants.md
  - id: openwiki-source-49cc2f4683cd66fe93498aed
    resource: repo://plugin/include/effects/conv/BudgetConvolver.h
  - id: openwiki-source-da9f31bb956db4b346ca69c7
    resource: repo://plugin/src/effects/cabinet/IRCabinet.cpp
  - id: openwiki-source-eb685ad24b7abfd67178e533
    resource: repo://plugin/src/effects/conv/BudgetConvolver.cpp
  - id: openwiki-source-d8041e84a03828e0d221b0ce
    resource: repo://plugin/src/effects/conv/ConvolutionReverb.cpp
  - id: openwiki-source-8a517d0ba4e262c409b9866c
    resource: repo://plugin/src/ProcessorModelLoader.cpp
  - id: openwiki-source-fbe20d668cd183c9fb53adb2
    resource: repo://script/test-dsp.sh
  - id: openwiki-source-4017e27046de4d17514aba17
    resource: repo://test/src/budget_convolver_cost_tests.cpp
  - id: openwiki-source-0d801fbc7dbda2abd25ff483
    resource: repo://test/src/conv_digest_pin_tests.cpp
  - id: openwiki-source-323fe87bd1df0bede6a732eb
    resource: repo://test/src/convolution_reverb_tests.cpp
---

# IR convolution & model loading

`EffectKind::Convolution` (engine dir `conv/`) — the convolution reverb
path — plus the model/IR loading ground rules in
`plugin/src/ProcessorModelLoader.cpp`.

## The cost budget (BENCHMARK tier, opt-in)

`test/src/budget_convolver_cost_tests.cpp` — `BudgetConvolverCost` gates:

- **FlatPerBlockCostLongKernel**: a ~39 s stretched kernel @ 48 kHz
  (1.87M taps, tail M ≈ 228 segments, K = ceil(M/32) old-products per
  call), measured at block sizes 64/128/256. Caps (policy 2026-12-05):
  **max < 18000 µs, avg ≤ 2000 µs**.
- The caps are Debug-calibrated worst case ×2: the original 1.0 ms max /
  75 µs avg were hardware-calibrated at a651e48 (9950X3D, Release only);
  Debug builds measure max ~8.6 ms (unoptimized OLA setup bursts) and avg
  up to ~836 µs even isolated, making the old caps config-sensitive
  flakes. New caps: max 8564→18000 µs, avg 836→2000 µs. Release still
  measures max ~691 µs / avg ~48 µs, so any order-of-magnitude regression
  (e.g. a per-call re-schedule blowup) is caught in both configs.
- **BitCompatLongTail**: the spread-OLA engine stays numerically
  JUCE-non-uniform **bit-identical** at ~30 s kernel lengths — the
  spreading is a pure re-schedule, not a re-derivation.

Both are BENCHMARK-tier (2026-12-05), opt-in via
`script/test-dsp.sh` `BENCHMARK_TESTS` (cap registration at
`script/test-dsp.sh:121`).

## The crossfade NaN incident (root cause + fix)

The conv crossfade produced NaNs when the host feed block size varied.
Root cause: a uniform branch wrapped the **whole buffer ignoring the
actual sample count n**, leaving stale `fadeOutBuf_` staging that grew
×1.65 per call until it overflowed. Fix: operate on an `AudioBuffer` view
of the first n samples only. Pinned by
`ConvolutionReverb.CrossfadeFeedBlockSizeInvariance`
(`test/src/convolution_reverb_tests.cpp:402`); ASAN+TSAN verified; tests
use the `flushPendingRebuildForTest` seam to drive deterministic rebuilds.

## IR is ground truth for channel count

`ProcessorModelLoader` derives the input channel count from the ACTUAL IR
file as loaded (`reader->numChannels`, ProcessorModelLoader.cpp:369-375 and :1089) —
the IR is ground truth; the `.meta` sidecar is metadata only (2026-11-24
fix). NAM model JSON is likewise read for shape detection
(`is_a2_shape(modelJson["config"], &channels)`, :142) and
`metadata.gear_type` for the UI glyph (:189-196), but never overrides what
the audio file actually contains.

## Production-visible knobs get guard patterns

The conv **shape-knob drag is production-visible** — the same guard-pattern
catalog applies as everywhere else (off-states bit-identical, peak
ceilings, pins demonstrated to fail against pre-fix code).

## CPU-optimization series (2026-12-16, `b86a656f`..`5f3a28c4`)

Same method template as the
<!-- openwiki: broken internal link [rack-reverb.md#cpu-optimization-series-2026-12-1516-ed24da213dcd86f] heading anchor "cpu-optimization-series-2026-12-1516-ed24da213dcd86f" does not exist in "rack-reverb.md". Fix the href or restore the target, then delete this comment. -->
[rack-reverb CPU-optimization series](rack-reverb.md#cpu-optimization-series-2026-12-1516-ed24da213dcd86f):
pin-first, interleaved A/B medians, honest nulls reported. Scope: **
ConvolutionReverb and its shared tail engine BudgetConvolver**
(`plugin/src/effects/conv/{ConvolutionReverb,BudgetConvolver}.cpp`; the
engine is also consumed by IRCabinet — the tail is built at
`plugin/src/effects/cabinet/IRCabinet.cpp:907`). Protocol: 48 kHz, block
128, drive 0.001f re-armed per call, 600 warm + 256 timed samples,
`steady_clock`, median-of-per-process-medians over 5 fresh-engine reps.

### Baseline of record (pre-series `c80f4455`)

| Path | µs/call avg | Notes |
|---|---|---|
| tail-only stereo | 11.23 (max 346) | direct BudgetConvolver, 2-ch synthetic tail 285600 = 5.95 s (engine prints M=35/K_=2) |
| tail-only mono | 5.62 | → **mono double-kernel waste 5.61 µs = 50% of the tail** |
| full-path mono | 22.32 | reproduces the 2026-10-15 anchor 22.94/388.3 on a different machine + synthetic IR — cost is content-blind |
| full-path stereo | 33.20 | |

Head+wrapper floor ≈ **11.1 µs** (full mono minus tail-only; corroborated
by a plain `juce::dsp::Convolution` 0.5 s single-IR render at 13.21 µs).
The asset-gated `ReverbCeiling.ConvolverCost_6sFatPlate`/`_5sSmallWooden`
SKIP without the `/mnt/c` IR assets; the repo-trimmed `research/ir-refs`
copies (Fat Plate 15.wav 1.49 s → 71453 samples; Small Wooden 12.wav
1.20 s → 57629) render 21.70/21.75.

### Decomposition (temporary counter build + unit bench; Σ reconciles 97.4%, residual 2.6%)

Of the 11.117 µs tail-only: **input FWD transforms 4.720 µs (42.5%)**,
**INV+materialise transforms 4.922 (44.3%)**, products
(`convolveAccumulate`, BudgetConvolver.cpp:71) 0.941 (8.5%),
helpers/copies/FILL-EMIT 0.25 (2.2%). Per-call **median 0.040 µs vs mean
11.1 — the cost is bursty**: transforms fire only at frame boundaries
(1 FWD in `pushFrame` :244 + 1 INV in `materialiseBlock` :277 per
8192-sample frame = per 64 calls at blk 128, ×2 channels); IR-segment
spectra are precomputed ONCE at ctor (BudgetConvolver.cpp:235-241; 70
transforms for M=35×2ch). Unit costs: FWD 151.05 µs, INV 157.50, product5op
2.409; SpinLock 7.09 ns + alloca ~2 ns (negligible). Active FFT engine =
`juce::dsp::FFTFallback` — **FFTW dlopen fails on the dev machine** (only
the versioned `libfftw3f.so.3` exists, no unversioned symlink; no MKL; IPP
is MSVC-only); its real-only route **clothes buffers**: zero-fill to
complex-16384 + full complex FFT + symmetrize/interleave.

### Waves (ledger, honest nulls included)

- **W1a feeder scratch pre-sizing** (IRCabinet template): **NULL** — mono
  −0.038 / stereo −0.249 µs, below run-to-run spread; 18/18 SHA-256 hashes
  identical; reverted, zero commits.
- **W1b `convolveAccumulate` 5-op→single-pass fusion**: **NULL** —
  −0.175/−0.219/−0.210 µs (tail/mono/stereo), 8-10/10 pairwise but under
  the 0.5 µs bar and inside σ; 18/18 hashes identical; reverted.
- **W2** the decomposition microbench (above).
- **W3 packed R2C — LANDED** (`b86a656f` + `373f628c`, polish `5f3a28c4`):
  pin-first — new permanent suite `ConvDigestPin`
  (`test/src/conv_digest_pin_tests.cpp`), 14 FNV-1a 64-bit render digests
  (house pattern from `rack_reverb_tests.cpp`): ConvolutionReverb ×8 (long
  285600 stereo default+mod1, medium 71453, mono feed, short 24000,
  silence/DC/impulse edges) + IRCabinet ×6, recorded on the UNMODIFIED
  `c80f4455` engine. Engine commit: **true packed real-FFT route** — pack
  kFrame=8192 reals into complex `z[n]=x[2n]+i·x[2n+1]` (upper half zero)
  → `juce::dsp::FFT` order-13 complex-8192 core → standard half-size-complex
  unpack into the SAME `kPacked=16385`-float product layout;
  `convolveAccumulate`, storage (`seg_`/`ring_`/`acc`), schedule, and OLA
  UNCHANGED; `fft_` order 14→13; new one-shot 8193-entry unpack twiddle
  table (+64 KB/instance); `prepareForConvolution`/`unpackSymmetric`
  removed; per-call alloca eliminated (old route: ~128 KB stack per
  transform). **Re-record = IDENTITY**: all 14 digests BIT-IDENTICAL
  pre/post, per-sample max abs/rel delta 0.0 — the spectrum-level route
  delta (max rel ~8.4e-6) and the r2c→c2r round-trip (worst 3.6e-7) round
  back to the same floats through the untouched product+inverse stage
  (justification comment in the pin file + commit body). A/B (9 rounds
  strict alternation × 5 reps, 3-40× sigma): **tail-only 11.117→7.192 µs
  (−35.3%)**, full-mono 17.869→15.680 (−12.3%), full-stereo 36.022→31.484
  (−12.6%), cab-render 35.428→31.495 (−11.1%); worst-case block spikes
  334.6→203.1 / 261.5→142.3 / 523.4→284.4 / 363.1→226.6 µs. Gates: 69/69
  targeted (BudgetConvolverCost 3/3 incl. BitCompatLongTail relMax=0 and
  SliceInvariant bit-exact 0.0; ConvolutionReverb 35/35; IrCabinet +
  CabinetAlignToggle 25/25; BudgetConvolver 3/3; ConvDigestPin 3/3) AND
  full DspTests 2041 passed / 0 failed / 7 asset-skips (16 min). objdump:
  zero `vfmadd`/`vfmsub`. Independent reviewer audit: SHIP as-is, no
  P0/P1 (pack/unpack hand re-derived at DC/Nyquist/mirror bins;
  normalization algebraically exact-once for all inputs and all JUCE
  engines; lifecycle clean — fresh-construct-only, non-copyable; zero
  remaining callers of the removed functions). `5f3a28c4` = polish closing
  the two actionable review P2s (engine-selection-scope note in the
  pin-file header; stale BudgetConvolver.h provenance comments refreshed;
  EOF newline).

### Ranked root causes + verdicts (post-series)

1. **Mono double-kernel waste 5.61 µs — DEFERRED.** Needs a State
   width-rebuild design: today one State serves 1-ch + 2-ch feeds with no
   rebuild trigger (triggers at ConvolutionReverb.cpp:641-643/:702-703;
   feeds :843/:984-985) — a skip would defer-forever and corrupt the first
   stereo feed.
2. **Head+wrapper floor ~11.1 µs — INTRINSIC.** JUCE uniform head +
   per-sample wet clip logf/LUT (ConvolutionReverb.cpp:967-972) + gain
   smoothers (:864/:875/:885).
3. **Product-accumulate traffic — measured NULL** (the stage is 8.5%).
4. **Feeder allocations — measured NULL.**
5. **Boundary spikes — INTRINSIC** to the spread-OLA design, bounded by one
   transform (grid-straddle sub-slice contract, BudgetConvolver.cpp:301-310),
   now ~203 µs worst-case; caps green.
6. **Cloaked scalar FFT — FIXABLE, LANDED −35.3%.**

Remaining headroom (parked): a packed-storage/product variant (halves
`seg_`/`ring_` memory + product traffic; ceiling ≈0.5 µs since products are
8.5%); fast-sin (dead end, measured in the rack-reverb series); FMA
(impossible at the SSE2 baseline without banned compiler flags).

**Caveat — pin digest scope:** the digests are **engine-selection scoped**
(JUCE picks the FFT backend at runtime; the hashes are valid on the pin
machine's `FFTFallback` resolution) — documented in the pin-file header
(`test/src/conv_digest_pin_tests.cpp:39-45`).
