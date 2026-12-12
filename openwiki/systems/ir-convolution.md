---
type: "Reference"
title: "IR convolution & model loading"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-12T19:16:20.376Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T19:16:20.376Z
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
