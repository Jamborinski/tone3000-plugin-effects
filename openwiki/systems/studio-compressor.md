---
type: "Reference"
title: "Studio Compressor"
openwiki_generated: true
verified:
  - by: openwiki/0.9.0
    at: 2026-11-29T06:33:45.566Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-5f850a5cffa7f7d6d88cb31b
    resource: repo://plugin/include/effects/studiocompressor/engine/MultiCompDSP.hpp
  - id: openwiki-source-d7453f8d409b0c39705afc9a
    resource: repo://plugin/include/effects/studiocompressor/StudioCompressor.h
  - id: openwiki-source-a85441fdc4db6201f83d500c
    resource: repo://plugin/src/effects/fetcompressor/FetCompressor.cpp
  - id: openwiki-source-ce158bb0e9ca475ffb4e6182
    resource: repo://plugin/src/effects/studiocompressor/engine/MultiCompDSP.cpp
  - id: openwiki-source-a8540157acb6ebd19a0b793f
    resource: repo://plugin/src/effects/studiocompressor/StudioCompressor.cpp
  - id: openwiki-source-0490e4977561f96691e5608f
    resource: repo://plugin/ui/core/AddMenuCategories.h
  - id: openwiki-source-e57b45326a18fab8a4fe2253
    resource: repo://plugin/ui/core/Help.cpp
  - id: openwiki-source-2cc0983ddb88288e69accf75
    resource: repo://plugin/ui/core/KnobScale.h
  - id: openwiki-source-a3e4d9d062f1758c81a9f4dc
    resource: repo://test/src/studio_comp_level_tests.cpp
  - id: openwiki-source-f2e6d828e262908a4f973421
    resource: repo://test/src/studio_comp_probe_tests.cpp
  - id: openwiki-source-8989d36d5c041a51b5fe50d9
    resource: repo://test/src/studio_compressor_tests.cpp
generated: { by: "pi", at: "2026-11-28T17:49:31.712Z" }
---

# Studio Compressor

The Studio Compressor (`EffectKind::StudioCompressor`, id `studioCompressor`) is a port of an
analyzed 8-mode multi-channel compressor engine, wired into the chain like every other effect.

## Effect architecture

The DSP core lives in `plugin/include/effects/studiocompressor/{engine,dsp,hardware}/` plus
`plugin/src/effects/studiocompressor/engine/MultiCompDSP.cpp` — a verbatim port of the
reference engine (include-path rewrites only, no DSP changes). The wrapper
`plugin/include/effects/studiocompressor/StudioCompressor.h` /
`plugin/src/effects/studiocompressor/StudioCompressor.cpp` follows the plain C++ effect API
(`prepare` / `reset` / `setParams` / `setLane` / `process` / `latencySamples`) used by
RetroReverb, and is wired through `ChainBlock`, `ProcessorChain` persistence, the gallery tile
(9 of the 15 params), the node strip (18-knob 2×9 face + mode selector), the add-effect menu,
help, and icons.

## Modes and per-mode param liveness

The 8 modes are **OPTO, FET BLACK, VCA, BUS, FET BLUE, STUDIO VCA, DIGITAL, MULTIBAND**.
Liveness is mode-dependent (measured, and encoded in the probe test):

- FET BLUE threshold is hardwired (−10 dB) — the knob is inert.
- VCA attack/release use a fixed-tau detector — stored but unread.
- STUDIO VCA release is gated behind its auto-release default.
- The sidechain HP is inert in FET BLACK / FET BLUE / STUDIO VCA — those engines never consume
  `P::SidechainHP`.
- The 4-band crossover (per-band compression) runs only in MULTIBAND; all other modes use the
  single global detector path.

## Wrapper params

`Params` has 17 fields in fixed order: `mode, threshold, ratio, attack, release, mix, knee,
drive, scHp, eqLowFreq, eqLowGain, eqMidFreq, eqMidGain, eqMidQ, eqHighFreq, eqHighGain,
zeroLatency` (all 0..1 normalized; the chain aggregate in `ChainBlock.h` mirrors this order).
The internal engine mix is hardwired to full-wet (100, including the per-mode
`BusMix`/`DigitalMix`/`MbMix` ramps); the block-level Mix is the single dry/wet blend control.

## Sidechain HP and 3-band post-EQ

- **SC HP** (`scHp`): 20–500 Hz log, detector-only, min = Off (true bypass). Reuses the
  engine's existing `sidechainHP` atomic; applied before the multiband crossover in MULTIBAND.
- **Post-EQ** (`eqLow*`/`eqMid*`/`eqHigh*`): low shelf 30–400 Hz, peaking 200 Hz–5 kHz
  (Q 0.5–4), high shelf 2–16 kHz, gains ±12 dB, built from the DuskFilters biquad designers.
  True noon bypass (biquads skipped when flat) with a click-free smoothed crossfade. Sits on
  the wet path after the per-mode level trim.

## Per-mode output level normalization

`kModeTrimDb` (wrapper) is an always-on per-mode output gain measured from a 2 s reference at
defaults, where the raw engine spread was **35.6 dB** (OPTO peak-clipping at +2.65 dBFS,
FET BLACK −23.8 dB under):

| mode | trim dB |
|---|---|
| OPTO | −11.80 |
| FET BLACK | +23.80 |
| VCA | +6.64 |
| BUS | −5.16 |
| FET BLUE | +11.69 |
| STUDIO VCA | +3.05 |
| DIGITAL | +9.75 |
| MULTIBAND | +6.38 |

Applied post-engine, pre-postEq, smoothed on mode switch (short tau, snapped in
`prepare`/`reset`). The analyzed engine DSP is untouched. Post-trim default spread is **< 0.2 dB**
across all 8 modes.

## Zero-latency pad param

The `zeroLatency` chain param (`studioCompressorZeroLatency`, 1.0 = pad OFF = zero latency,
the default) drives the engine's existing `setHostLatencyPadding` gate. Pad ON yields the
uniform host latency 73/79/91 samples at 44.1/96/192 kHz; pad OFF output is bit-identical to
pad ON shifted by the exact applied pad (73 − baseLatency(mode): 0 for OPTO, 6 for
anti-aliased modes, 73 for MULTIBAND) — verified by the `PadOffIsPureShift` test. It is an
internal measurement tool (settable via `setBlockParam` for sample-accurate A/B against the
reference) with no UI control.

## Test suites

- `test/src/studio_compressor_tests.cpp` — `StudioCompressorTest`: defaults bit-transparent,
  SC HP detector-only + multiband, EQ bands act / noon bit-bypass / no-click sweep /
  sample-rate change, zero-latency + pad-off tests.
- `test/src/studio_comp_probe_tests.cpp` — `StudioCompProbeTest`: 17-param live/inert sweep
  matrix aligned to measured truth.
- `test/src/studio_comp_level_tests.cpp` — `StudioCompLevelTest`: prints the per-mode
  RMS/peak table and asserts post-trim RMS within ±3 dB of the mean.

All 23 studio-comp tests pass in `DspTests`.
