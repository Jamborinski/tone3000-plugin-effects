---
type: audio-effect
title: Studio Chorus
description: The Studio Chorus effect block — a modulated-delay (LFO) stereo chorus ported from the Choroboros "Classic" engine, with 6 genuinely distinct DSP topologies (Standard/Subtle/Deep/Vintage/Wide/Ensemble), 12 stored parameters including the Delay and HPF knobs, a reverb-style preset-loader mode interface, and a dedicated ce-chorus icon.
tags: [studio-chorus, chorus, modulated-delay, lagrange-interpolation, multi-mode, node-strip]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-04T19:10:27.416Z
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
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-f86508f43b660a411b21ae42
    resource: repo://test/src/studio_chorus_tests.cpp
generated: { by: "pi", at: "2026-12-04T19:10:27.416Z" }
---

# Studio Chorus

Studio Chorus is a `ChainBlockType::EFFECT` block (`EffectKind::StudioChorus`, persisted kind string `"studioChorus"`) implementing a self-contained modulated-delay (LFO-modulated) stereo chorus, ported from the Choroboros "EsotericShadow", GPLv3, "Classic" (Lagrange 5th-order) engine. Like the other model-less effects it is **wet-only**: `process()` writes WET ONLY to the buffer and the block's surrounding input-gain / Mix / Out-gain machinery blends it against the dry copy the chain already made. `latencySamples()` is 0; `setLane()` and `setHostBpm()` are no-ops (the effect is not tempo-synced and has no lane law).

## 6 distinct topologies, not one pipeline

The 6 modes (`studioChorusMode`, 0..5) run **genuinely distinct DSP topologies** — mirroring how RackReverb's `loadPreset()` switches sub-algorithms — rather than one fixed pipeline with a preset loader changing only knob values. `setParams()` CONFIGURES the active topology from `params.studioChorusMode`; `process()` branches on `activeMode_` to run the right kernel (`processStandard` / `processSubtle` / `processDeep` / `processVintage` / `processWide` / `processEnsemble`). `presetForMode(m)` only supplies default knob positions.

| Mode | Topology |
|------|----------|
| 0 Standard | single-tap sin() LFO per channel (L/R phase-rotated by Offset) → Lagrange-5th delay + Color bloom LP + Tone input HP + M/S width. The reference; the original 5 tests pin it. |
| 1 Subtle | transparent micro-detune spatial doubler: parabolic (1-cos) LFO, LOW excursion (2..6 ms), L/R decorrelated (different phase + a 2nd slower LFO), wet high-passed so lows/transients stay clean. |
| 2 Deep | cascaded TWO-STAGE (series) modulated delay lines: rounded-triangle LFO, 2 taps/channel, damped FEEDBACK in the loop (scaled by Color, always < 1 so it decays) + bloom LP + input HP. |
| 3 Vintage | analog BBD-style: asymmetric (non-50% duty) "warble" LFO, pre-delay HP + dark post-delay LP (both tied to Tone), tanh soft-sat, slow companding VCA in the loop. |
| 4 Wide | quadrature multi-tap: 4 LFO phases (0/90/180/270), 4 delay taps cross-mixed L/R with complementary polarity (Dimension-style) → maximally wide in stereo yet mono-safe (L-R cancels). |
| 5 Ensemble | classic 3-voice tri-chorus per channel: 3 parallel taps with 120-degree-offset main LFOs summed, plus a secondary fast ~5-6 Hz vibrato LFO on all 3 voices. |

All modes share one Lagrange-5th fractional read (`readLagrange`, 6-tap forward stencil i0-2..i0+3) over a pool of ring buffers, and one common tail in `process()`: click-free mode-switch crossfade, M/S width (side gain), output gain, constant-power pan, and a finite/clamped safety guard (±10, NaN → 0).

## Parameters (12 stored, all normalised 0..1)

Stored positionally in the block (`ChainBlock.h`, order must match `StudioChorus::Params`) and mirrored in the JSON chain state (`ChainState.cpp`), the VST parameter rows (`ProcessorChain.cpp`) and block state (`ProcessorState.cpp`):

| Param | Default | Face |
|-------|---------|------|
| `studioChorusMode` | 0 | preset loader (0..5, written separately by the UI) |
| `studioChorusRate` | 0.30 | log 0.01..20 Hz (`studioChorusRate()` KnobScale) |
| `studioChorusDepth` | 0.50 | fraction (LFO amplitude + excursion) |
| `studioChorusOffset` | 0.50 | 0..180° L/R phase rotation |
| `studioChorusWidth` | 0.70 | M/S side gain 0..2.0 |
| `studioChorusColor` | 0.50 | bloom darkness / Deep feedback / Vintage saturation |
| `studioChorusTone` | 0.50 | log 80..8000 Hz input HP |
| `studioChorusInput` | 0.50 | 0..2.0 input gain (0.5 = unity) |
| `studioChorusOutput` | 0.50 | 0..2.0 output gain (0.5 = unity) |
| `studioChorusPan` | 0.50 | -1..1 constant-power pan |
| `studioChorusDelay` | 0.50 | log 2..35 ms base/centre delay (`2*17.5^u` ms) |
| `studioChorusHpf` | 0.0 | log 20..500 Hz wet high-pass (0 = 20 Hz = bypass) |

The **Delay** and **HPF** knobs are new in this port: Delay gives each mode its natural base delay (preset law: Standard/Vintage/Ensemble 8 ms → 0.5, Subtle 2 ms → 0.0, Deep 12 ms → 0.63, Wide 10 ms → 0.56); HPF replaces the old Subtle-only hardcoded 120..500 Hz wet HP — at 0 it is a no-op for every mode, preserving existing sound.

## Preset-loader mode interface (reverb-style)

The gallery tile's mode combo (header-left) is a **preset loader**: picking a character pushes `StudioChorus::presetForMode(m)`'s 11 continuous values into the knobs via `setBlockParam` (EffectTile.cpp `pushPreset`), exactly like the RackReverb/StudioReverb 5-preset interfaces. `presetForMode` sets Hpf = 0.0 (bypass) for every mode. The node view shows the same mode list as a mode-table entry (`StudioChorus::kNumModes`, `"studioChorusMode"`) plus a per-mode one-line character description (`sc[]` table in NodeView.cpp).

## Audio-thread safety and click-free mode switching

`prepare()`/`reset()` pre-allocate everything in `setParams()`-visible state: a pool of **6 ring buffers** sized to `kMaxRingSize = 8192` (40 ms @ 192 kHz + the 6-tap interpolation window; the heaviest mode is Ensemble at 3 taps × 2 channels), **4 LFO phase accumulators** + 1 vibrato phase, per-channel IIR filters, and pre-sized wet scratch vectors. `process()` performs ZERO allocations (scratch grows defensively only if a caller hands an oversized block). Mode switches crossfade the wet output over ~8 ms against the last-held sample (`switching_`/`fade_`/`heldL_`/`heldR_`) and keep LFO phase continuous (phases are never reset in `setParams`), so there are no clicks mid-playback. The centre delay is one-pole smoothed per sample (~3 ms, `centreAlpha_`) to kill read-pointer zippers.

## UI wiring and icon

Registration follows the standard effect plumbing: `AddTile.cpp` display name "Studio Chorus", `AddMenuCategories.h` → `help::Key::addEffectStudioChorus`, full Help tooltip set (`studioChorusMode`..`studioChorusPan`, Help.cpp:407-418), gallery `paramsFor` list with log-scale faces for Rate/Tone/Delay/HPF (EffectParams.cpp), and a dedicated **ce-chorus** icon pair (`audio_icons::kCeChorus` gallery / `kCeChorusNode` node, registered as `{"ce-chorus", kCeChorus, kCeChorusNode}` in AudioIcons.h). The node-view strip lays the block out as trio (Mix/In/Out) + 11 effect knobs = 14 in a 2-row grid of 7 (`studioChorusStrip` branch: row 1 Mix In Out Rate Depth Delay Offset, row 2 Color Tone HPF Input Output Width Pan — Delay next to Depth, HPF next to Tone); `resized()` budgets the 2nd row's height (`scBand`) so the strip cannot clip it behind the gate deck.

## Session-wide width convention ("scheme (a)") and Spread rename

This session also unified the stereo-width convention across effects: RackDelay, RackReverb, TapeEcho and ConvolutionReverb moved from "width=1.0 = native, 0 = mono" to **scheme (a): 0 = mono mid, 0.5 = native stereo (image unchanged), 1 = extended (2x side gain)**, with defaults changed 1.0 → 0.5 (the M/S side gain becomes `w = 2*width`, so the guard skips the fold exactly at 0.5, bit-identical to the no-width original). The gallery face label for Haas-style interaural-offset width knobs was renamed **"Width" → "Spread"** (BBD Delay, Studio Reverb), with tooltips reworded to describe the Haas time-offset; the internal `width` parameter names are unchanged.

## Tests

`test/src/studio_chorus_tests.cpp` (14 gtest cases, `StudioChorusTest`): wet-only/bounded/no-dry-passthrough, Offset sets stereo width, no-NaN at 192 kHz, param clamp + zero latency, depth modulates the delay, **SixModesProduceDistinctOutputs**, no-NaN across sample rates for all modes, **ModeSwitchIsClickFree**, WideSumsToMonoCleanly, params move the sound in multiple modes, DeepFeedbackIsStableAtHighColor, **DelayMovesTheSoundInAllModes**, **HpfLowCutsTheWetAndBypassesAtZero**, NoNanAtNewKnobExtremesAllRates. The first five pin the original Standard-mode engine; the rest cover the new topologies and knobs.
