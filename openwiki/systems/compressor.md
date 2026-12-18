---
type: "Reference"
title: "Compressor (generic laws) & FetCompressor"
description: "The generic five-law compressor host (VCA/Tube/Opto/FET/Vari-Mu), Studio Delay's in-loop borrows of those laws, and the standalone FetCompressor effect — its three-axis circuit/detect/preset system (8 circuit modes, 5-detent Detect knob, 6 engine-pinned factory presets), the click-safety DSP audit fixes, and the append-only fetMode/fetDetect/fetPreset save contract."
tags: [compressor, fet-compressor, circuit-modes, detect-knob, presets, dsp-invariants]
openwiki_generated: true
generated: { by: "unknown", at: "2026-12-18T19:13:48.701Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-18T19:13:48.701Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-bf96acd1df7b85a128b0bb8a
    resource: repo://plugin/include/effects/compressor/Compressor.h
  - id: openwiki-source-9cc7733c08f886173795e627
    resource: repo://plugin/include/effects/compressor/fet/Compressor_Fet.h
  - id: openwiki-source-df3e253b53c8b831e0c3e8f4
    resource: repo://plugin/include/effects/compressor/opto/Compressor_Opto.h
  - id: openwiki-source-0d5f2e135e90a308ece9431c
    resource: repo://plugin/include/effects/fetcompressor/FetCompressor.h
  - id: openwiki-source-20ccbc7b2e0e740ecdc75d17
    resource: repo://plugin/include/effects/studio_delay/StudioDelay.h
  - id: openwiki-source-a85441fdc4db6201f83d500c
    resource: repo://plugin/src/effects/fetcompressor/FetCompressor.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-2cc0983ddb88288e69accf75
    resource: repo://plugin/ui/core/KnobScale.h
  - id: openwiki-source-20c83d572d97ba03f654862b
    resource: repo://plugin/ui/model/ChainState.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-9122ffeb8c7fc8e2457955ce
    resource: repo://test/src/effect_tests.cpp
  - id: openwiki-source-34a79a04e9ddbb2ab43b3d18
    resource: repo://test/src/effect_ui_scale_tests.cpp
  - id: openwiki-source-8e394cf3f5a70c9ed48b76f9
    resource: repo://test/src/fet_compressor_effect_tests.cpp
---

# Compressor (generic laws) & FetCompressor

Two things share the "compressor" name: the **generic five-law compressor
effect host** (`EffectKind::Compressor`) and the **standalone FET
compressor effect** (`FetCompressor`). The generic laws are also the DSP
source for Studio Delay's in-loop compressor voices.

## The five-law host

`plugin/include/effects/compressor/Compressor.h`:

- `kNumModes = 5`; `modeName(int)` labels by stored int: **0 VCA, 1 Tube,
  2 Opto, 3 FET, 4 Vari-Mu** (Compressor.h:103-112).
- An **11-field Params aggregate** (positional, like every engine).
- Per-mode laws live in `compressor/{vca,tube,opto,fet,varimu}/` and are
  included at the file end of the host header (the host-include pattern).
- `numTypes = 1` — the mode axis is an identity-wrapper type axis, not
  separate block types.

### The laws

- **VCA** — clean RMS detection, soft knee, plus the PUNCH 50/50 blend.
- **Tube** — third-dominant warmth; attack 50 ms / release 1000 ms feel.
- **Opto** — two-stage optical cell (program-dependent LED→cell stages,
  `optoSoftClip`, `tauVariMu`, `pVariMu`) operating **inside the feedback
  loop** — the downward-only stability contract applies.
- **FET** — fast-peak + slow-RMS detection, hard knee (JFET parabolic
  transfer shape).
- **Vari-Mu** — flux-core style, odd-only saturation, `compReleaseVariMu`
  release law.

Academic citations are kept by ruling: the optical-cell coloration is
"tuned to REAL-UNIT MEASUREMENTS (Moore, AAM…)" at Compressor.h:61 and
:517 — published-paper references, not product names.

## Studio Delay borrows these laws

Studio Delay's in-loop compressor voices are re-implementations of these
generic laws — never described by external product names:

- **Mode 4 (FET)** — the fast/slow dual-envelope + JFET-knee shape from
  `compressor/fet/Compressor_Fet.h` (`detectorFet`), in-loop downward-only
  with exact unity for small signals.
- **Modes 11 (Opto) and 18 (Opto Tape)** — share the optical cell from
  `compressor/opto/Compressor_Opto.h` verbatim (detector law, constants);
  mode 18 adds a wet-side-only tape transport on top, leaving loop gain
  ≤ 1.

## FetCompressor (standalone effect)

`plugin/src/effects/fetcompressor/FetCompressor.cpp` — a standalone FET
compressor. Its `fetSag` param was renamed from `fetTimeWarp` (2026-12-06,
naming-only) with a **dual-key persistence fallback**: save writes
`fetSag` (ProcessorState.cpp:623); load reads
`getProperty("fetSag", getProperty("fetTimeWarp", 0.0))` clamped to
`kMinParam..kMaxParam` (ProcessorState.cpp:1258-1262), so legacy projects
load unchanged.

### The three-axis system (2026-12-18, commit e52e637)

FetCompressor carries **three independent axes** on top of the eleven
user-facing knobs; none of the three is a `Params` positional field except
`detect` (which rides the builder, not the aggregate):

- **CIRCUIT axis — `fetMode`, 0..7** (`kNumCircuitModes = 8`,
  FetCompressor.h:85). APPEND-ONLY contract: new modes append at the END,
  never renumber. Engine-truth names (`circuitModeName`,
  FetCompressor.cpp:54): **0 Classic** (the shipped circuit,
  bit-identical), **1 Feed** (feedforward detection), **2 RMS**
  (squared-domain averaged detection — the `envSq` one-pole state),
  **3 Hard** (knee width 0), **4 Auto** (program-dependent release: at
  ≥ `kAutoRelDepthDb` = 12 dB of GR the release TIME stretches up to
  `kAutoRelStretch` = 6×, smooth `1/(1+(stretch−1)·depth)` law between the
  ends, FetCompressor.h:95-99), **5 Pre-Sat** (saturation before the gain
  cell), **6 Clean** (transparent hi-fi, sat bypassed), **7 Smooth**
  (gentle glue, sat bypassed). NOT a Params field: it rides its own
  `setCircuitMode(int)` setter (FetCompressor.h:268), pushed at every
  engine-contact site beside `setParams` via
  `ChainBlock::pushFetCompressor()` (ChainBlock.h:1850) — a no-op when the
  mode is unchanged, so knob drags never re-seed.
- **DETECT axis — `fetDetect`, 0..1, 5 detents**. The detector topology
  was previously hidden; it is now the strip's DETECT knob
  (Linked/Dual/Reversed/Mid/Side — `detectModeName`, FetCompressor.cpp:47,
  the process() detect switch is authoritative). It rides the
  `fetCompressorParams()` BUILDER (`p.detect = fetDetect`,
  ChainBlock.h:1843-1848) — never the positional aggregate (the hidden
  tail `scBand`/`scBandGain` keeps its NSDMI). The UI scale
  `scales::fetDetect()` (KnobScale.h:1184) snaps stored values to k/4 —
  EXACTLY the engine's `detectIndexFromNorm` quantiser (`lround(n*4)`,
  FetCompressor.h:284); face labels are short (Lnk/Dual/Rev/Mid/Side) for
  the 32-px strip.
- **PRESET axis — `fetPreset`, 0..5** (`kNumPresets = 6`). The six factory
  presets are pinned IN THE ENGINE: `presetForMode()` returns a
  `Preset11` row (the eleven user-facing fields in Params order,
  FetCompressor.h:240; the hidden tail keeps its NSDMI so a preset row
  never touches the detect axis) and `presetName()` labels them
  **Studio / Vocal / Fat Bass / SnareSnap / Pump / AllFET**
  (FetCompressor.cpp:27-31). Preset 0 (Studio) IS the Params default,
  pinned by `PresetReseedContract`. The engine stores NO preset state —
  the UI pushes the row's values through the normal params, and the axes
  are independent: picking a preset never touches the circuit mode or the
  detect knob, and vice versa.

### The click-safety DSP audit fixes (same commit)

- **Applied-gain glide** — `kGainSmoothSec = 0.002` (~2 ms one-pole on the
  APPLIED linear gain, FetCompressor.h:162): ratio/attack/release are
  detent-quantised and the applied gain used to step by up to ~12 dB in
  ONE sample on a detent change (an audible click at high over-level). The
  one-pole is FASTER than every release coefficient (fastest release
  10 ms), so real compression dynamics pass through untouched — only the
  discontinuity is absorbed. The same coefficient drives the saturation
  bypass-boundary crossfade and the circuit-axis level step.
- **Mode-entry detector reseed** — `Detector::reseed()`
  (FetCompressor.h:383) clears the detector MEMORY (envelope, squared
  envelope, sag, feedback tap, SC filter history via `clearHistory()`)
  while KEEPING the live biquad coefficients. The envelope starts at its
  silence floor (−140 dBFS in the GR law → zero GR), so the attack ramps
  the gain in instead of spiking from a frozen value. Called on circuit
  changes (`setCircuitMode`) and on bypass/All re-entry.
- **Same-detent ratio re-base guard** — a ratio change re-bases the
  threshold to the detent's internal baseline (4:1 → −24 dB, 8:1 → −18,
  12:1 → −12, 20:1 → −6); ProcessorChain's `fetRatio` branch
  (ProcessorChain.cpp:5007-5020) re-bases ONLY when the quantised detent
  index actually changes, so a same-detent drag write cannot clobber the
  user's threshold fine-tune.

### The save contract (append-only)

`fetDetect` (double, 0..1), `fetMode` (int 0..7) and `fetPreset` (int
0..5) are ChainBlock/ChainItem fields appended AFTER the eleven `fet*`
knob keys — the numbers are never renumbered. Save writes them
(ProcessorState.cpp:632-634); load clamps with default 0
(Classic / Linked / Studio), so a state saved before the axes existed
parses at the defaults (ProcessorState.cpp:1273-1275; the UI mirror parses
the same way at ChainState.cpp:702-708). `ProcessorChain::setBlockParam`
accepts `fetMode`/`fetDetect`/`fetPreset` as named params (discrete
handling for `fetMode`/`fetPreset`), and the engine always receives the
whole block through `pushFetCompressor()`.

## Tests

- 41 TESTs in `test/src/fet_compressor_effect_tests.cpp` for the
  standalone effect — the 2026-12-18 wave added the click-safety pins
  (`DetentGainStepIsSmoothed`, `ModeReentryClearsFrozenDetector`,
  `CircuitModeSwitchIsClickSafe`), the axis pins
  (`CircuitModesDifferFromClassic`, `CircuitModeNamesBlurbsAndClamp`,
  `DetectScaleMatchesEngineQuantiser`, `PresetReseedContract`), and the
  chain-plumbing pins (`ChainFetModeReachesEngineCircuit`,
  `ChainFetDetectReachesEngineDetector`, `ChainPresetPushLandsEveryRowValue`,
  `FactoryRowsLandInRowOrder`, `ChainModeAndPresetAxesAreIndependent`,
  `StateRoundTripModePresetNonLatching`).
- The re-base-safe preset push order is pinned by
  `ChainRoundTrip.FetCompressorPresetPushOrderingIsRebaseSafe`
  (`test/src/effect_ui_scale_tests.cpp:885`) — Pump's 3/9 threshold is the
  discriminator.
- The generic laws are covered by the `CompressorTest` family in
  `test/src/effect_tests.cpp`.
