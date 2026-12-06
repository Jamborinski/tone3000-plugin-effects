---
type: "Reference"
title: "IR convolution and `BudgetConvolver`"
openwiki_generated: true
sources:
  - id: openwiki-source-49cc2f4683cd66fe93498aed
    resource: repo://plugin/include/effects/conv/BudgetConvolver.h
  - id: openwiki-source-d8041e84a03828e0d221b0ce
    resource: repo://plugin/src/effects/conv/ConvolutionReverb.cpp
  - id: openwiki-source-323fe87bd1df0bede6a732eb
    resource: repo://test/src/convolution_reverb_tests.cpp
generated: { by: "pi", at: "2026-12-05T23:52:38.436Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-06T03:53:03.635Z
---


# IR convolution and `BudgetConvolver`

TONE3000's IR path must convolve kernels from a few ms (cabinet IRs) to
several seconds (reverb plates) with **zero added latency** and a **bounded
per-call CPU cost** — no multi-millisecond RT spikes, no growing delay as the
IR gets longer.

## `BudgetConvolver` (`plugin/include/effects/conv/BudgetConvolver.h`)

The house long-kernel OLA tail. It does the **same per-pair math as JUCE's
non-uniform engine** (real-only FFT 16384; the identical packed-domain
product from `juce_Convolution.cpp`: `ConvolutionEngine::
convolutionProcessingAndAccumulate / prepareForConvolution /
updateSymmetricFrequencyDomainData`, copied verbatim) — the difference is
**schedule only**:

| | JUCE non-uniform (`processSamplesWithAddedLatency`) | `BudgetConvolver` |
|--|--|--|
| **Per boundary call** | FWD FFT + **all (N−1) outstanding frame/segment products** + IFFT in **one** call, once per 8192 input samples (~5.9 Hz at 48 kHz). That is the measured multi-ms spike, scales with N — worse the longer the IR. | One 16384-point real transform + **one** new (frame × seg0) product, in **one** call. IFFT deferred to **next** call. |
| **Steady-state calls** | — | **≤ K old segment products** (K = `ceil(M / callsMax)`, `M = tailSamples/8192 + 1`) per call, bounded by construction — **no call carries more than K products**. |
| **Heaviest call cost** | FWD + N×products + IFFT (all in one call) | **one 16384-point real transform (~0.35 ms 2-ch)**, well under the 1.0 ms hard budget. |

Grid: `kFrame = 8192` samples (input frame = kernel segment),
`kFFT = 16384` (product FFT size), `kMaxCall = 256` (max RT feed slice
per call, from `ChainBlock.h::kIrConvolverMaxBlockSize`).

### Alignment with JUCE (verified verbatim)

The tail delivers block `b` (b ≥ 0) during frame `b+1`; its first 8192
emitted samples are **silent**, so the zero-latency wet onset at sample 0
comes from the **head engine** (the first 8192 kernel taps, served
separately by a JUCE uniform Convolution in `ConvolutionReverb`). Summation
**order** of the N pair products differs from JUCE's ring (that is the point
of the spread schedule); the result is the same sum of the same N products,
so results agree to float re-association — the v1 "same audible result"
contract. One irreducible residual: FWD and IFFT land at two distinct
(period-128-related) subcall offsets, so the ACF of the cost at the old
8192-sample lag is not driven to ~0 — but the rescoped gate
(`max block < 1.0 ms + no block over the old max at the old cadence`)
holds.

### API

```cpp
BudgetConvolver(tailL, tailR, channels, tailSamples)  // tail = full kernel minus head; energy-normalised
process(wet)  // adds wet (tail conv) into buffer; wet.getNumSamples() <= kMaxCall
```

## `ChainBlock.h` — the 256-sample RT block cap

`kIrConvolverMaxBlockSize = 256` (`ChainBlock.h:98`) bounds the RT feed to
`BudgetConvolver::process` — `processConvolverInChunks`
(`ChainBlock.h:107-116`) splits every host-sized block into slices ≤ 256
samples so the **per-call cost cannot inflate** with the host's block size
(the host block is at most ~4096 but the per-callback OLA product budget is
still bounded by K regardless; the slice count just multiplies the cheap
steady-state calls, not the expensive ones).

## Amplitude law: JUCE `Normalise` (energy-based)

**JUCE `Normalise` = energy-based: `0.125 / sqrt(hottest channel energy)`**
— the IR's absolute level means nothing. Two IRs with the same peak
transient but different tails (one short spike, one long diffuse tail)
normalise to the **same perceived level** because energy, not peak, sets
the gain. This is different from the amp-IR path, which uses a **−18 dB
output pad** for short IRs (see
`plugin/src/ProcessorModelLoader.cpp::computeIrNormalizationGain`) and
**no pad** for long IRs.

## `ConvolutionReverb` — the IR-driven reverb

`ConvolutionReverb.h` is the creative layer on top of this engine — the
house plate reverb (vs the FIB-mode Plate in `Reverb.h`), sharing the
same `BudgetConvolver` tail and the same JUCE `Normalise` amplitude law.
Its own additions:

- **Block-size cap** (`kIrConvolverMaxBlockSize = 256` + chunked RT feed)
  — house CPU law, same as the amp-IR path.
- **Load sequence:** load → prepare (drains JUCE's engine build) → **~150 ms
  install-fade warmup** (JUCE's internal dry crossfade elapses off the
  live path, not at first wet — the fresh tail is fed one silence frame at
  rebuild, `ConvolutionReverb.cpp:325-327`; the dedicated message-thread
  `primeSilence` warm-up was removed in the 2026-10-20 optimization-findings
  Stage 5 as a zero-caller).
- **Crossfade chunking fix (2026-12, NaN root cause):**
  `processStateConvolverInChunks`' uniform branch used to wrap the WHOLE
  buffer ignoring `n`, so a dying engine during a shape-knob-drag crossfade
  fed stale `fadeOutBuf_` staging samples (2×256 staging, never cleared) →
  overlap desync growing ×1.65 per call → NaN. Production-visible on every
  conv shape-knob drag (every block shape knob crosses fades on change).
  Fixed with an `AudioBuffer` view of the first `n` samples; pinned by
  `CrossfadeFeedBlockSizeInvariance` (the 1.228 dependence fails pre-fix);
  verified under ASAN + TSAN (instrumentation reverted after). Test-only
  flush seam `flushPendingRebuildForTest` / `Processor::flushConvRebuildForTest`
  (`Processor.h`, `ProcessorChain.cpp`) drains the pending kernel-rebuild
  settle inside the AllParamsSweep's 40 ms message pump so the sweep sees a
  live engine. **NaN watch item — RESOLVED (2026-12-05):** the
  `ModTapSmoothingLaw` / `TwoFreshEnginesSameModLayer` NaN flake under
  full-suite parallel load was a TEST-DATA bug, engine exonerated: the
  `ClickyCombIr` helper normalised an UNINITIALISED `juce::AudioBuffer`
  (JUCE docs: contents undefined) over its full length while writing only
  the ~18 comb-tap samples, so dirty-heap gap bytes rescaled — or
  NaN-poisoned — every engine's IR (fresh-engine drift in isolation, NaN
  from sample 0 when the gaps held NaN/inf bits). Fixed with `ir.clear()`
  in the helper + the `ClickyCombIrGapsAreSilence` contract pin (heap-churn
  determinism test); engine code unchanged.
- **Explicit Start/End trim window** in **seconds** of the raw IR
  (JUCE's built-in Trim is silence-stripping only — the user can cut to a
  chosen time window). The **UI faces are per-IR**: `scales::convTrimScale(
  rawSeconds)` (`KnobScale.h:675`) caps the knob at the raw IR length rounded
  up (sub-second IRs get a 1 s face) — the old fixed 10 s faces let a window
  point past a short IR's tail, and the empty window silently kept serving
  the old kernel. The raw length rides the chain state as `convRawSeconds`
  (all four state places). **On IR load** the window is reset to the full
  span and the stretch to 1.00× (`ProcessorChain.cpp:464-466` in
  `loadConvIr`, before `setParams`): `convStartS = 0.0`, `convEndS =
  rawSeconds()`, `convPitch = 0.5`.
- **User time-stretch** (25 % .. 400 % length scale, log-uniform; JUCE
  re-samples the edited IR to the engine rate — no home resampler).
- **Fade in / Fade out** fractions of the edited IR with a curve exponent
  per ramp.
- **Pre** (0..100 ms wet pre-delay), **Width** (M/S fold), smoothed **Gain**
  (0.5 = 0 dB) — all live on the wet path, none baked into the kernel.
- **Mod layer soft clip + tap-read smoothing** (commits 9a5c3c8 + 2b04a71,
  spec spc-1792538043915-13755; supersedes the 44a78ea one-pole wet-ring
  write-tau, which lowpassed the modulated layer to ~silence — layer +0.00 dB
  at mod 1.0): the wet ring write is **raw**, a `tanh` soft clip is applied
  to the **added layer only** (never the wet itself) before it is summed in:
  `lay = cl * tanh(lay / cl)` where `cl = kModClipScale = 1e-1`
  (`ConvolutionReverb.h:179`). A one-pole on the **layer sum**
  (`kModTapTauMs = 5.0`, `ConvolutionReverb.h:189`, site
  `ConvolutionReverb.cpp:829`) tames the re-emitted sharp transients — the
  wobbled taps re-emit the wet's edges far from the originals, and at width
  1.0 that incoherent material alternated ears at the 1 Hz LFO rate (the
  audible "clicking L/R" report). A one-pole on the ring FEED is the dead
  variant (3 dB by ~2 Hz kills the layer); on the LAYER SUM it passes the
  body and the sweep band (100× below the ~2 kHz corner). Zero-latency,
  stateless; scale chosen so 0% of steady-layer samples clamp across the
  full drive sweep (1e-2 clamped ~98% = an LFO-swept compression shimmer).
  `setModClipScaleForTest(scale)`: `<0` = linear (bit-exact anchor), `0` =
  ship, `>0` = explicit — `ConvolutionReverb.h:337`; `zeroModStageForTest()`
  (`h:343`) zeros the mod stage for shared-baseline law renders. Law tests:
  `ModLayerClipClickHunt`, `ModTapSmoothingLaw`,
  `TwoFreshEnginesSameModLayer` (test/src/convolution_reverb_tests.cpp).
- **Wet soft-knee peak limiter** (the final wet stage, `ConvolutionReverb.cpp:845-849`,
  gated by `clipEnabled_`, NOT applied on the dying crossfade tail): a 1024-entry
  LUT over `log|x|` in `[kClipLogLo, kClipLogHi]` with the smoothstep
  ramp/floor/ceiling law (`kClipFloorDb` lift at low levels, knee at
  `kClipKneeX`, `kClipCeilingGain` ceiling — constants at `ConvolutionReverb.h:183-196`).
  No user knob, not part of state, and deliberately **excluded from IR export**.
  Guarded by `WetClipCurveLaw` + `WetClipInPath` in
  `test/src/convolution_reverb_tests.cpp` (plain 0.3 dB tolerance; the 7
  pre-clip contract tests call `setClipEnabledForTest(false)`).
- **4.0 (quad) → stereo downmix law** at load:
  `L = (c0 + c2)/√2, R = (c1 + c3)/√2` — JUCE itself reads only channels
  0/1 and would silently drop the rear pair, so the fold happens here first.

## Kernel export (`exportKernel`, commit 89afb4e)

`ConvolutionReverb::exportKernel(targetRate, &error)` (`ConvolutionReverb.h:336`,
`ConvolutionReverb.cpp:390`) produces the IR exactly as the live engine sees
it, at the target sample rate: it re-runs the SAME linear `makeEditedState`
pipeline — Start/End trim, Time stretch, fade in/out + curves — at the raw
file rate, resamples to the target, then bakes the remaining linear stages:
**Pre** zero-pad, **Gain** (`pow(10, gainToDb/20)`), **Width** (stereo M/S
fold; a mono IR becomes the Haas interaural-delay pair). **Mod** and the wet
soft clip are live-only and deliberately not baked. The result is always
2-channel (mono duplicated). `TONE3000Processor::exportConvIr`
(`plugin/src/ProcessorChain.cpp:481`) wraps it for the UI: bits clamped
16..32, `WavAudioFormat` writer over the file stream (the
`juce::MemoryOutputStream` 0-byte trap class), the file deleted on failure.
Guarded by `ConvIrExport*` tests (`test/src/convolution_reverb_tests.cpp`) and
an `exportConvIr` WAV round-trip (`test/src/processor_tests.cpp`).

## IR short/long classification

From `plugin/src/ProcessorModelLoader.cpp`:

- **`kMaxIrSeconds = 10.0`** — hard truncate cap on **tone-catalog** IR
  length (bounds memory and engine-build time for arbitrary downloads while
  comfortably covering any published reverb IR). User-loaded WAVs are capped
  separately and higher: the engine's `ConvolutionReverb::kMaxIrSeconds =
  30.0` (`plugin/include/effects/conv/ConvolutionReverb.h:133`, the "N s IR
  cap" load error).
- **`kShortIrMaxSeconds = 1.0`** (→ `kShortIrMaxBaseSamples = 1 × 48 kHz =
  48 000` samples at the base rate) — IRs at or below this are **short**
  (cabs): uniform zero-latency engine, **−18 dB output pad**, **100 %
  default mix**. Above 1 s they are **long** (reverbs): non-uniform engine,
  **no output pad**, **50 % default mix**.
- **`kIrNonUniformHeadSamples = 8192`** (~170 ms) — the head engine size
  (the first 8192 taps, served separately by a JUCE uniform Convolution;
  the tail beyond that goes to `BudgetConvolver`).
- **The tone's catalog gear tag wins where it is unambiguous**
  (`irIsLongFor`): a tone tagged `"cab"` is always short however much room
  tail it carries (github issue #89: a 389 ms chamber, and a cab whose
  fade-out dipped under the trim floor just inside the cutoff, both flipped
  on length alone and landed 18 dB and a mix default apart from their
  siblings). Everything untagged falls back to length.

## Cross-references

- `/openwiki/architecture/audio-path.md` — the 48 k chain domain, oversampler,
  lanes, and how the IR convolver is a base-rate island inside it.
- `/openwiki/systems/effects-invariants.md` — the algorithmic Reverb (6
  FIB modes) and the plate/"140" tuning against the house convolver.
- `docs/tickets/longtail-conv-cost.md` — the original CPU-cost ticket and
  its definition of done (both hold: `max block < 1.0 ms` + `no block over
  the old max at the old cadence`).
