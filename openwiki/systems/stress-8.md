---
type: "Reference"
title: "Stress-8 — dynamics compressor (dual-axis modes, presets, 3-band EQ)"
description: "The EffectKind::Stress8 stereo compressor block: feedforward detector engine, six oversampled color modes, five dynamics laws, the Stress8Ranges.h face-to-unit law table, unity normalization, metering/latency, persistence, UI surfaces, the 7-row factory preset set, and the 34-test battery."
tags: [stress-8, compressor, dynamics, saturation, presets, effects]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-19T05:17:49.516Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-52361dc5b074aafcc8eb21e9
    resource: repo://plugin/include/effects/stress8/Stress8DSP.h
  - id: openwiki-source-1984c0eb539f303bd848f167
    resource: repo://plugin/include/effects/stress8/Stress8Ranges.h
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-2cc0983ddb88288e69accf75
    resource: repo://plugin/ui/core/KnobScale.h
  - id: openwiki-source-44f6dfbbe93c22f4f01d2fc3
    resource: repo://plugin/ui/model/ChainState.h
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-c181f978df7f65c97221e13e
    resource: repo://test/src/all_params_sweep_tests.cpp
  - id: openwiki-source-949fdcdad6535ec560064216
    resource: repo://test/src/node_model_tests.cpp
  - id: openwiki-source-516382708e1f276d1246a3d4
    resource: repo://test/src/stress8_tests.cpp
generated: { by: "closeout", at: "2026-12-19T05:17:49.516Z" }
---

# Stress-8 — dynamics compressor

`EffectKind::Stress8` — the **'Stress-8' stereo compressor/limiter**: a
feedforward level-detector compressor around a driven input stage, with six
selectable saturation colors, five dynamics laws, eight detector shapes, a
tunable audio-path high-pass and a three-band post EQ. Engine:
`plugin/include/effects/stress8/Stress8DSP.h` +
`plugin/src/effects/stress8/Stress8DSP.cpp`; shared law table:
`plugin/include/effects/stress8/Stress8Ranges.h`. Appended to the enum tail
2026-12-18 (kind string `"stress8"`); its kind-registry entry lives on
[effects-map](effects-map.md).

## Signal flow

```
input -> [IN drive] -> soft clipper (always on, gentle input-stage saturation) -> split:
  DETECTOR (feedforward — clones the driven, clipped input):
      [SC HPF 100Hz, optional] -> [band-emphasis peaking EQ, optional]
      -> level follower (attack/release envelope; dual-stage program-dependent
         release on the 10:1 character)
      -> soft-knee gain law (selected ratio + Threshold + selected dynamics
         law) -> gain
  AUDIO:
      the clipped input * gain * driveNorm -> [HPF knob, optional]
      -> [color shaper] -> [3-band post EQ] -> [MAKEUP]
```

The detector topology is selected by `detectorMode` (eight shapes); the
dynamics law (`dynamicsMode`) re-derives the gain computer; the color
(`audioMode`) selects the shaper. Stereo: the detector is **linked by
default** — both channels feed ONE envelope (the louder channel's level)
and ONE applied gain; the M/S detector shape is the exception (it detects
on the mid/side matrix and applies a gain per side).

## The law table (one spelling per concept)

`Stress8Ranges.h` is framework-free (no JUCE): every continuous control is
stored and moved as a normalised 0..1 **face**; the engine maps faces to
units there and the UI readouts invert the same laws (through `KnobScale`,
`plugin/ui/core/KnobScale.h`). The discrete-choice ints are the
save-compat contract and are append-only. Static_asserts at the bottom of
the table pin every endpoint to the engine's own constants, so a law that
drifts from the DSP fails the build.

| Control | Law | Range / notes |
|---|---|---|
| inputTrim | linear | −24..+24 dB; centre face = 0 dB; applied FIRST, ahead of drive |
| inputGain ("Gain") | linear | 0..+30 dB drive; factory default face = +14 dB (`kS8GainDefaultFace`) |
| threshold | linear | −40..0 dBFS; default face 0.55 = −18 dBFS |
| attack | log | 0.05..30 ms |
| release | log | 50..3500 ms |
| hpf | log w/ Off | face 0 = OFF; (0..1] → 20..500 Hz |
| outputGain (makeup) | linear | −24..+24 dB; centre = 0 dB |
| eq*Gain | linear | ±12 dB per band; 0.5 = flat (noon bypass) |
| eqLowFreq / eqMidFreq / eqHighFreq | log | 30..400 / 200..5000 / 2000..16000 Hz |
| eqMidQ | linear | 0.5..4.0 |

## Ratio, detector, color, and dynamics axes

- **Ratio** — 8-step table `{1, 2, 3, 4, 6, 10, 20, 100}` displayed
  `1:1 … 20:1 / NUKE` (`kS8RatioValues`/`s8RatioName`).
- **Detector shapes** (`s8DetectorModeName`, 8 detents on ONE knob):
  `Clean`, `SC HPF 100Hz`, `Band Emph 6kHz`, `Both` (sidechain filter
  detents), then the mutually-exclusive topology detents `SC LPF`
  (`kS8ScLpfHz` = 250 Hz), `RMS`, `M/S`, `Feedback` (the envelope taps the
  post-gain signal — an auto-leveling law). Detector-topology options live
  under the Detector control, not as extra selector axes.
- **Color modes** (`s8AudioModeName`, 6): `Clean` (passthrough, latency
  0), `Dist 2` (4×-oversampled asymmetric tanh + DC block), `Dist 3`
  (symmetric tanh), `Grit` (asymmetric clipper: bias kink at zero into a
  hard odd limit + DC block), `Transformer` (rational hysteresis-family
  curve with bias + drive-dependent low-end control), `Class A` (5th-order
  odd polynomial into a soft odd limit + one-pole stabilizing smoother).
  Every index ≥ 1 engages the 4× oversampled shaper (`s8AudioModeIsShaped`)
  and therefore reports non-zero engine latency.
- **Dynamics laws** (`s8DynamicsModeName`, 5): `Feed` (classic
  feedforward), `FET` (fast attack ladder, narrower knee, level-dependent
  release), `Program` (release stretches with reduction depth), `Lift`
  (inverted knee — quiet passages lifted, loud passages pass), `AtMod`
  (attack/release modulated by a slow LFO).

## Unity normalization (drive is an operating point)

The drive (`inputGain`) is not a level lift: the AUDIO path is divided by
the drive's small-signal gain (`driveNorm_`), so the quiet-signal output is
drive-independent and **the defaults render unity** (Out = 0 dB is true
0 dB; a loudness regression test pins it). The DETECTOR keeps the driven
level — higher drive still engages compression harder. Every shaped color
also runs a per-mode PRE-DRIVE into the waveshaper (the shapers sit
post-compressor, where the signal is ~linear at nominal levels) plus a
per-mode output level-match trim, so each color shows its own saturation
and switching colors does not jump in volume.

## Metering, latency, threading

The engine keeps its meters as per-block relaxed atomics: gain reduction in
dB, −60..0 (0 = idle, negative = reduction); input/output levels are peak
dBFS with a −60 floor. Reading them from the UI thread IS their design —
no locking. The processor's process arm stores the **negated reduction
amount** (0..60) on the block's `stress8GrMeterDb` atomic
(`plugin/include/ChainBlock.h:741`, `plugin/src/Processor.cpp:1983`) so the
UI store's 0-dB clip latch never fires on it; the gallery tile header
carries the GR meter. `latencySamples()` reports the oversampler's filter
latency (0 in Clean; the HPF and post EQ are streaming and add none) and
the chain sums it into the block's reported latency
(`plugin/src/Processor.cpp:532`). Threading follows the StudioCompressor
contract: `prepare()` from prepareToPlay does ALL allocation; `setParams()`
runs on the message thread under the chain mutex; `process()` on the audio
thread allocates nothing and takes no locks.

## Persistence

Every parameter rides as a `stress8*` block property
(`plugin/src/ProcessorState.cpp:498-515`): the eight continuous faces plus
`stress8Ratio`/`stress8DetectorMode`/`stress8AudioMode`/`stress8DynamicsMode`
ints. The fresh-insert NSDMI lives in `plugin/include/ChainBlock.h:1550+`
and **must match `Stress8DSP::Params` positionally**; the default faces are
pinned once in `Stress8Ranges.h` (the UI includes the same table —
`plugin/ui/model/ChainState.h`).

## UI surfaces

- **Gallery tile** — 7-column full face (the In trim + Gain drive + the
  generic Out rail joined the face; Out rides row 1 col 3 —
  `plugin/ui/views/gallery/EffectTile.cpp:3105`). Two-row mode selector:
  the COLOR combo (`modeCombo_`) and the DYNAMICS popup (`dynPopup_`),
  each with a mode tooltip (`EffectTile.cpp:1234`/`:1240`); typographic
  strings go through `CharPointer_UTF8` (the house trap documented in
  NodeView — JUCE 9 `String(const char*)` is ASCII-only). The Detector is a
  detent knob over the 8 shapes.
- **Node view** — the same two-axis Color/Dynamics selector on the node
  strip; kind color/glyph `kKindStress8` (`NodeModel.cpp:85`); node icon
  `kStress8Node` and gallery faceplate icon `kStress8`
  (`plugin/ui/core/AudioIcons.h:599`/`:283`).
- **Add menu** — Dynamics category, fourth leaf, label `Stress-8`
  (`AddTile.cpp:42`), dedicated help key `addEffectStress8`
  (`AddMenuCategories.h:68`, `Help.h:113`); per-category and palette pins
  updated with the leaf (see [effects-map](effects-map.md)).

## Factory presets

Seven rows in `kStress8Presets` (`plugin/ui/views/nodeview/NodeView.cpp:6576`),
key order mirroring the preset-capture branch (the mode axes lead):
**Default** (the EXACT fresh-insert NSDMI — the Default-row law: trim 0 dB
centre, drive +14 dB, thr −18 dBFS, makeup 0, HPF Off, EQ flat, 1:1, both
mode axes at their first entry), then five playing positions — **Vocal
Comp** (4:1 over −20 dBFS, SC HPF detection, ~90 Hz HPF, gentle low cut +
presence lift), **Drum Bus** (10:1 over −16 dBFS, band-emphasised
detection, ~35 Hz HPF, flat EQ — the glue position), **Slow Opto** (the
10:1 dual-stage release at its slowest, deep threshold, a touch of low
lift), **Nuke Limit** (NUKE over −30 dBFS, both detector shapes, hot
drive), **Grit Rhythm** (3:1 into Dist 2 with a presence peak), **Clean
Lift** (gentle 2:1 with a ~130 Hz HPF and positive makeup). Applying a row
drives every value through `setBlockParam`; the engine's `setParams` is
stateless per call, so there is no re-seed law to order around.

## Tests

**34 TESTs** in `test/src/stress8_tests.cpp` (single `Stress8Test` suite):
engine laws (gain law, knee, ratio table, detector shapes, dynamics modes),
the six color modes' harmonic behaviour and level matching, unity-at-
defaults, latency reporting, preset application, and the persistence
round-trip. The family rows: `all_params_sweep_tests.cpp:303` adds the
Stress8 sweep entry (COLOR axis 6 × DYNAMICS axis 5, with the
attack/release/detector sweeps gated on `stress8Ratio` = 5 so compression
is actually engaged); `chain_load_param_restore_tests.cpp` pins the
`stress8*` property restore; `node_model_tests.cpp` pins the 35-kind palette
with `stress8` at p[28] and `paletteLabel` "Stress-8".
