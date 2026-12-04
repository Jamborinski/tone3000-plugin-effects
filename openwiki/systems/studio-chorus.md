---
type: audio-effect
title: Studio Chorus
description: The Studio Chorus effect block — a modulated-delay (LFO) stereo chorus with a Lagrange 5th-order fractional-delay read and 10 genuinely distinct DSP topologies (Standard/Subtle/Deep/Vintage/Wide/Ensemble/Organic/Rotary/Shimmer/Throaty), 12 stored parameters including the Delay and HPF knobs, a reverb-style preset-loader mode interface presented as a 3-column family menu, and a dedicated ce-chorus icon.
tags: [studio-chorus, chorus, modulated-delay, lagrange-interpolation, multi-mode, node-strip, flanger, pitch-shift, leslie]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-04T22:00:05.040Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-448b86c03d63a1d21ea5a1a9
    resource: repo://plugin/include/effects/chorus/StudioChorus.h
  - id: openwiki-source-049a1a9d6c7ec69906f355f6
    resource: repo://plugin/include/effects/rackdelay/RackDelay.h
  - id: openwiki-source-809e616f122232e2cc2ced5c
    resource: repo://plugin/src/effects/chorus/StudioChorus.cpp
  - id: openwiki-source-e6ddc64cd6088d75af275ee4
    resource: repo://plugin/src/effects/rackdelay/RackDelay.cpp
  - id: openwiki-source-662a719979ab4536c76a7da5
    resource: repo://plugin/ui/core/AudioIcon.h
  - id: openwiki-source-2901ea56ec500847a7febc71
    resource: repo://plugin/ui/core/AudioIcons.h
  - id: openwiki-source-e57b45326a18fab8a4fe2253
    resource: repo://plugin/ui/core/Help.cpp
  - id: openwiki-source-2cc0983ddb88288e69accf75
    resource: repo://plugin/ui/core/KnobScale.h
  - id: openwiki-source-20c83d572d97ba03f654862b
    resource: repo://plugin/ui/model/ChainState.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-f86508f43b660a411b21ae42
    resource: repo://test/src/studio_chorus_tests.cpp
generated: { by: "pi", at: "2026-12-04T22:00:05.040Z" }
---

# Studio Chorus

Studio Chorus is a `ChainBlockType::EFFECT` block (`EffectKind::StudioChorus`, persisted kind string `"studioChorus"`) implementing a self-contained modulated-delay (LFO-modulated) stereo chorus with a Lagrange 5th-order fractional-delay read. Like the other model-less effects it is **wet-only**: `process()` writes WET ONLY to the buffer and the block's surrounding input-gain / Mix / Out-gain machinery blends it against the dry copy the chain already made. `latencySamples()` is 0; `setLane()` and `setHostBpm()` are no-ops (the effect is not tempo-synced and has no lane law).

## 10 distinct topologies, not one pipeline

The 10 modes (`studioChorusMode`, 0..9, `kNumModes = 10`) run **genuinely distinct DSP topologies** — mirroring how RackReverb's `loadPreset()` switches sub-algorithms — rather than one fixed pipeline with a preset loader changing only knob values. `setParams()` CONFIGURES the active topology from `params.studioChorusMode`; `process()` branches on `activeMode_` to run the right kernel (`processStandard` / `processSubtle` / `processDeep` / `processVintage` / `processWide` / `processEnsemble` / `processOrganic` / `processRotary` / `processShimmer` / `processThroaty`). `presetForMode(m)` only supplies default knob positions.

| Mode | Topology |
|------|----------|
| 0 Standard | single-tap sin() LFO per channel (L/R phase-rotated by Offset) → Lagrange-5th delay + Color bloom LP + Tone input HP + M/S width. The reference; the original 5 tests pin it. |
| 1 Subtle | transparent micro-detune spatial doubler: parabolic (1-cos) LFO, LOW excursion (2..6 ms), L/R decorrelated (different phase + a 2nd slower LFO), wet high-passed so lows/transients stay clean. |
| 2 Deep | cascaded TWO-STAGE (series) modulated delay lines: rounded-triangle LFO, 2 taps/channel, damped FEEDBACK in the loop (scaled by Color, always < 1 so it decays) + bloom LP + input HP. |
| 3 Vintage | analog BBD-style: asymmetric (non-50% duty) "warble" LFO, pre-delay HP + dark post-delay LP (both tied to Tone), tanh soft-sat, slow companding VCA in the loop. |
| 4 Wide | quadrature multi-tap: 4 LFO phases (0/90/180/270), 4 delay taps cross-mixed L/R with complementary polarity (Dimension-style) → maximally wide in stereo yet mono-safe (L-R cancels). |
| 5 Ensemble | classic 3-voice tri-chorus per channel: 3 parallel taps, each riding its OWN incommensurate voice LFO (sqrt-2-spaced rates, `ensVoiceInc_` — they never phase-lock) summed with 1/3 normalisation, plus a shared subtle ~4-8 Hz vibrato. |
| 6 Organic | non-cyclic random-walk chorus: 2 slow band-limited walks over one shared 1024-entry table (fixed seed 0x5EED, 64-entry moving-average smoothed, renormalised to peak 1) at golden-ratio-spaced speeds + 1 fast jitter walk scaled by Color; Offset = smoothed right-channel table-index lead that decorrelates L/R. Sustained chords never reveal a repeating pattern. |
| 7 Rotary | dual-band Leslie: an LR2-style crossover (Q = 0.5, Tone shifts it 400..1600 Hz) splits the signal — HIGH "horn" gets a fast quadrature (0/90°) Doppler delay mod + subtle AM tremolo + Color brightness tilt; LOW "drum" gets a slower COUNTER-rotating LFO + tanh warmth (Color). Rate scales both rotors; Offset decorrelates the drum L/R phases. |
| 8 Shimmer | chorus tap + full-ring-revolution pitch shifter: each reader's delay spans one full ring revolution (`psR_ = bufferSize_`) falling 1 sample/sample (2× read speed → +12) or 0.5 (1.5× → +7), so the sweep wrap is circularly continuous (no zipper; a shorter sweep would jump the read back and cancel the doubling). Color gates the +7 fifth and scales the damped feedback (4 kHz one-pole, gain 0.15..0.6, always < 1 → unconditionally stable); the Tone LP tames the sparkle. |
| 9 Throaty | through-zero comb flanger: a cubic-warped sine (`lfoValue` shape 4) sweeps the wet tap toward ~0 delay against a fixed 2.5 ms dry compensation → jet-flanger comb. A fixed offset folded into the centre keeps the read delay ≥ 4 samples behind the write head at EVERY Delay/Depth, so the sweep needs NO sign inversion (the old polarity flip at each zero crossing clicked twice per LFO cycle). Feedback is BIPOLAR: Color 0.5 = zero, < 0.5 negative (hollow phase cancellation), > 0.5 positive (jet resonance); \|gain\| ≤ 0.7 with ~5 kHz one-pole damping → unconditionally stable. |

All modes share one Lagrange-5th fractional read (`readLagrange`, 6-tap forward stencil i0-2..i0+3) over a pool of ring buffers, and one common tail in `process()`: click-free mode-switch crossfade, M/S width (side gain), output gain, constant-power pan, and a finite/clamped safety guard (±10, NaN → 0).

## Audio-defect fixes (regression-pinned)

Four audible defects found in the 6-mode version were fixed in place, each pinned by a regression test that fails on the pre-fix code:

- **Wide noise** — the kernel used to pre-write the whole block before reading, so every tap anchored to the block END (the output replayed a slice near the block end and jumped n samples at every block boundary; max |delta| 3.2, artifact probes -1 dB rel carrier). Now the write and read are interleaved per sample, and ONE HP'd copy per sample feeds all 4 rings (filtering once per ring had advanced the filter state 4×/sample and gave the quadrature taps four different signals).
- **Deep noise** — the loop feedback used a block-local `(i > 0)` gate that cut the recirculated signal at every `process()` boundary; the step was read back d2 samples later as a discontinuity (max |delta| 0.34, 20-47 clicks/s). The feedback source is now `deepFbMem_`, the previous sample's output kept on the object across blocks.
- **Throaty clicks** — the wet delay used to be SIGNED and the kernel flipped the wet polarity at every zero crossing (a ~2×-signal jump twice per LFO cycle; 159-223 jumps/s at low Delay). The centre now folds in a fixed offset so the read stays ≥ 4 samples behind the write head; the comb character survives as interference against the fixed dry compensation.
- **Ensemble ring-mod** — the 3 voices used to share ONE LFO phase with 120° offsets, but the sum of three sines 120° apart is identically zero, so only 3rd-order products survived (main-LFO sideband at -57.7 dB rel carrier, comb locked at 3× the LFO rate with components STRONGER than the carrier = metallic ring-mod character). Each voice now runs its own sqrt-2-spaced incommensurate LFO (sideband -42 dB after the fix). A related global fix: the phase accumulators work in CYCLES, so the per-sample increment is `rateHz / sr` — the old `2*pi*rateHz/sr` ran EVERY mode's LFO 2π× too fast (Ensemble's "6 Hz" vibrato actually ran at ~39 Hz, a root cause of the ring-mod character). The global rate law is the documented log sweep 0.01..20 Hz (`rateHz = 0.01 * 2000^rate`).

## Parameters (12 stored, all normalised 0..1)

Stored positionally in the block (`ChainBlock.h`, order must match `StudioChorus::Params`) and mirrored in the JSON chain state (`ChainState.cpp`), the VST parameter rows (`ProcessorChain.cpp`) and block state (`ProcessorState.cpp`):

| Param | Default | Face |
|-------|---------|------|
| `studioChorusMode` | 0 | preset loader (0..9, written separately by the UI) |
| `studioChorusRate` | 0.30 | log 0.01..20 Hz (`studioChorusRate()` KnobScale) |
| `studioChorusDepth` | 0.50 | fraction (LFO amplitude + excursion) |
| `studioChorusOffset` | 0.50 | 0..180° L/R phase rotation |
| `studioChorusWidth` | 0.70 | M/S side gain 0..2.0 |
| `studioChorusColor` | 0.50 | bloom darkness / Deep+Shimmer feedback / Vintage saturation / Rotary tilt+sat / Throaty bipolar feedback |
| `studioChorusTone` | 0.50 | log 80..8000 Hz input HP (also Rotary crossover 400..1600 Hz, Shimmer sparkle LP) |
| `studioChorusInput` | 0.50 | 0..2.0 input gain (0.5 = unity) |
| `studioChorusOutput` | 0.50 | 0..2.0 output gain (0.5 = unity) |
| `studioChorusPan` | 0.50 | -1..1 constant-power pan |
| `studioChorusDelay` | 0.50 | log 2..35 ms base/centre delay (`2*17.5^u` ms) |
| `studioChorusHpf` | 0.0 | log 20..500 Hz wet high-pass (0 = 20 Hz = bypass) |

The **Delay** and **HPF** knobs are new in this port: Delay gives each mode its natural base delay (preset law: Standard/Vintage/Ensemble 8 ms → 0.5, Subtle 2 ms → 0.0, Deep 12 ms → 0.63, Wide 10 ms → 0.56, Organic/Rotary ~8.2 ms → 0.48, Shimmer ~7.4 ms → 0.45, Throaty ~2.7 ms → 0.10 for a tight through-zero flange); HPF replaces the old Subtle-only hardcoded 120..500 Hz wet HP — at 0 it is a no-op for every mode, preserving existing sound.

## Preset-loader mode interface (reverb-style) + family menu

The mode combo is a **preset loader**: picking a character pushes `StudioChorus::presetForMode(m)`'s 11 continuous values into the knobs via `setBlockParam`, exactly like the RackReverb/StudioReverb preset interfaces. `presetForMode` is a 10-entry table (`kPresets[kNumModes][11]`) and sets Hpf = 0.0 (bypass) for every mode. Both UI surfaces load the preset: the gallery tile's mode combo (EffectTile.cpp `pushPreset`) and the node view's mode menu (NodeView.cpp `openModeMenu`), which additionally presents the 10 modes as a **3-column family menu** — Digital (Standard/Subtle/Deep/Wide/Ensemble), Analog (Vintage/Rotary), Studio FX (Organic/Shimmer/Throaty) — with a per-mode hover description (`sc[]` table) in the same Rack Reverb family-column layout.

## Audio-thread safety and click-free mode switching

`prepare()`/`reset()` pre-allocate everything: a pool of **6 ring buffers** sized to `kMaxRingSize = 8192` (40 ms @ 192 kHz + the 6-tap interpolation window; the heaviest mode is Ensemble at 3 taps × 2 channels), **4 LFO phase accumulators** (`kNumLfoPhases = 4`) + 1 vibrato phase, per-channel IIR filters (including the Rotary LR2 crossover pair, whose real coefficients are swapped per Tone in `setParams()`), the Organic random-walk table (one deterministic fill in `prepare()`, never re-filled in `process()`/`reset()`), the per-mode feedback memories (`deepFbMem_`, `shFbMem_`, `throFbMem_`), and pre-sized wet scratch vectors. `process()` performs ZERO allocations (scratch grows defensively only if a caller hands an oversized block). Mode switches crossfade the wet output over ~8 ms against the last-held sample (`switching_`/`fade_`/`heldL_`/`heldR_`) and keep LFO phase continuous (phases are never reset in `setParams`), so there are no clicks mid-playback. The centre delay is one-pole smoothed per sample (~3 ms, `centreAlpha_`) to kill read-pointer zippers.

## UI wiring and icon

Registration follows the standard effect plumbing: `AddTile.cpp` display name "Studio Chorus", `AddMenuCategories.h` → `help::Key::addEffectStudioChorus`, full Help tooltip set (`studioChorusMode`..`studioChorusPan`, with the mode tooltip naming all 10 characters), gallery `paramsFor` list with log-scale faces for Rate/Tone/Delay/HPF (EffectParams.cpp), and a dedicated **ce-chorus** icon pair (`audio_icons::kCeChorus` gallery / `kCeChorusNode` node, registered as `{"ce-chorus", kCeChorus, kCeChorusNode}` in AudioIcons.h). The node-view strip lays the block out as trio (Mix/In/Out) + 11 effect knobs = 14 in a 2-row grid of 7 (`studioChorusStrip` branch: row 1 Mix In Out Rate Depth Delay Offset, row 2 Color Tone HPF Input Output Width Pan — Delay next to Depth, HPF next to Tone); `resized()` budgets the 2nd row's height (`scBand`) so the strip cannot clip it behind the gate deck.

## Session-wide width convention ("scheme (a)") and Spread rename

This repo also unified the stereo-width convention across effects: RackDelay, RackReverb, TapeEcho and ConvolutionReverb moved from "width=1.0 = native, 0 = mono" to **scheme (a): 0 = mono mid, 0.5 = native stereo (image unchanged), 1 = extended (2x side gain)**, with defaults changed 1.0 → 0.5 (the M/S side gain becomes `w = 2*width`, so the guard skips the fold exactly at 0.5, bit-identical to the no-width original). The gallery face label for Haas-style interaural-offset width knobs was renamed **"Width" → "Spread"** (BBD Delay, Studio Reverb), with tooltips reworded to describe the Haas time-offset; the internal `width` parameter names are unchanged.

## Tests

`test/src/studio_chorus_tests.cpp` (22 gtest cases, `StudioChorusTest`): wet-only/bounded/no-dry-passthrough, Offset sets stereo width, no-NaN at 192 kHz, param clamp + zero latency, depth modulates the delay, **SixModesProduceDistinctOutputs**, no-NaN across sample rates for all modes, **ModeSwitchIsClickFree**, WideSumsToMonoCleanly, params move the sound in multiple modes, DeepFeedbackIsStableAtHighColor, **DelayMovesTheSoundInAllModes**, **HpfLowCutsTheWetAndBypassesAtZero**, NoNanAtNewKnobExtremesAllRates, plus the mode-expansion tests **OrganicNeverRepeatsAndSignatureParamsMoveIt**, **RotaryCrossoverShiftsByToneAndRateScalesBands**, **ShimmerHasOctaveUpEnergyAndStableFeedback**, **ThroatyThroughZeroCombAndBipolarFeedback**, **FeedbackModesBoundedAtMaxColorMono**, and the three audio-defect regression tests **WideAndDeepAreFreeOfNoiseAndDiscontinuities**, **ThroatySweepThroughZeroDoesNotClick**, **EnsembleVoicesStayIndependentNoRingMod** (each fails on the pre-fix code — they bound max |delta| by the natural Doppler slope and put far-from-carrier probe power at the numerical floor).
