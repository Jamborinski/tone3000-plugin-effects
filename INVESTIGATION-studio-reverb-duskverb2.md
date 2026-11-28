# Investigation: adding DuskVerb 2 as a "Studio Reverb" effect block

> **DEV-ONLY WORKING DOC — do not ship.** It names the source plugin for reference. The shipped
> `StudioReVerb.*` code carries **zero** reference to the source plugin/vendor (see §7).

**Status:** investigation only (codebase is being written by another session — no source edits made).

**DECISION (2026-11-27):** reimplement in our codebase — port the DuskVerb 2 DSP engine core +
coefficient/voicing tables **verbatim, under our own naming**; rewrite only the plugin-glue layer to
the house contract; curate the UI. **No attribution** in shipped code. See §4 + §7.

**Source under study:** `github.com/dusk-audio/dusk-audio-plugins` → `plugins/DuskVerb`
(DuskVerb 2 = the `core/` dv2 path).

**Reference integration:** `EffectKind::RetroReverb` (kind `"retroreverb"`).

---

## TL;DR

Technically the integration is **mechanical and well-trodden** — tone3000 already has 7
reverb-family effect blocks (RetroReverb, PlateReverb, SpringReverb, OceanReverb, Reverb,
Convolution, Cabinet) that all follow one identical pattern, and DuskVerb 2 is a clean,
framework-free, zero-latency DSP with a stable `processBlock` interface. Wiring a new block
is ~12 files, most of them one-line additions.

**Decision made (2026-11-27):** the license question is closed by choosing to **reimplement in
our codebase** rather than port/link DuskVerb 2's files. We take the DSP engine core + its
coefficients/voicing tables **exactly** (the source is right here and readable — no RE-extraction
needed), in our own files under our own naming, and **rewrite the plugin-glue layer** to the house
effect-block contract. **No attribution** anywhere in the shipped code. (For the record: DuskVerb 2
is GPL v3+ and tone3000 is MIT — a verbatim *port* or *link* would be a GPL derivative; "reimplement
in our codebase" is what avoids that.)

The one real product decision left is the **control surface**: DuskVerb 2 exposes 92 parameters +
~45 presets; tone3000's house idiom is a 2-row set of ~10 0..1 knobs + a `mode` combo. The natural
move (what RetroReverb already does with a 224-fader unit) is a curated surface — a `mode` axis over
the voices + the ~10-12 most musical knobs — and expose the rest later or not at all.

---

## 1. DuskVerb 2 technical profile

Location: `/tmp/dusk-audio-plugins/plugins/DuskVerb/` (shallow clone). The **dv2** engine lives in
`core/` (`DuskVerbDSP.*` + `dsp/SectionReverbEngine.*` + `dsp/NonLinBurstEngine.*`); `src/dsp/` is
the legacy DuskVerb 1 engine (DattorroTank, FDNReverb, …) that dv2 reuses verbatim.

### Interface (the part a tone3000 wrapper would drive)
`core/DuskVerbDSP.hpp` → `class DuskVerbDSP`:

- `explicit DuskVerbDSP(const EarlyFieldConfig* = nullptr, const OctaveTrimGains* = nullptr, const BandLimitSetting* = nullptr)`
- `void prepare(double sampleRate, int maxBlockSize)` — may be called repeatedly (rate/block-size changes).
- `void releaseResources()` / `void reset()` / `void clearState()` — host deactivate / hard flush / realtime reset.
- `void processBlock(const float* const* in, float* const* out, int numChannels, int numSamples)` — **raw pointer I/O**, in-place safe, `numChannels` 1 or 2 (stereo internal). Also a 5-arg overload.
- `void setParameter(int index, float plainValue)` / `float getParameter(int index)` — **indexed**, lock-free (relaxed atomics).
- `void applyFactoryPresetConfig(const FactoryPreset&)` — message-thread preset install.
- `int getLatencySamples() const { return 0; }` — **zero latency** (matches the house contract).
- Metering: `getInputLevelL/R()`, `getOutputLevelL/R()` (dBFS atomics).

### Parameters — 92 of them
`core/DuskVerbParamTable.hpp`: `enum ParamId` `Algorithm=0 … TonalCorrection=91, kNumParams`
(i.e. **92 params**). Each has a `ParamDesc {id, name, unit, min, max, interval, skew, def,
integer, enumLabels}`. Domains are **plain physical units** (Hz, s, dB, 0..1), some skewed.
Key ones: `Algorithm`(choice, 32 slots), `Mix`, `BusMode`, `Bypass`, `Predelay`(0–250 ms),
`Decay`(0.2–30 s), `Size`, `ModDepth`/`ModRate`, `BassMult`/`MidMult`/`Damping`,
`Crossover`/`HighCrossover`, `Diffusion`, `ErLevel`/`ErSize`, `LoCut`/`HiCut`, `Width`,
`Freeze`, `GainTrim`, `MonoBelow`, `Duck`, `Tone`, `Character`, plus a large tail of
post-tank EQ / EDT / bass-shelf / DPV params. There is an explicit JUCE `NormalisableRange`
transcription (`rangeTo01`/`rangeFrom01`/`cvTo01`/`dspFromHost`) — the param math is
deliberately bit-strict to the JUCE build.

### Algorithms — 32 slots (20 real + 12 reserved)
`core/DuskVerbAlgorithms.hpp`: `kNumSharedAlgorithms=16`, own engines at
`kNonLinAlgorithm=16` (Nonlinear), `kRoomAlgorithm=17` (Room), `kChamberAlgorithm=18`
(Chamber II), `kSectionPlateAlgorithm=19` (Vintage Plate II); `kNumAlgorithmSlots=32`.
Shared 16: Plate, Vintage Plate, Smooth Plate, Chamber, Studio, Spring, Gated, Shimmer,
Vintage Hall, Reverse, Hall, Sparse, Concert Hall, Tiled Room, Dense Hall, Parallel Hall.

### Presets — ~45, category-grouped
`src/FactoryPresets.h` `struct FactoryPreset { name, category, algorithm, mix, busMode,
predelay, predelaySync, decay, size, modDepth, modRate, damping, bassMult, crossover,
diffusion, erLevel, erSize, loCut, hiCut, width, freeze, gainTrim, … }` +
`collectParameters(SetFn)`. 41 shared presets + 4 Nonlinear (`core/DuskVerbPresets.hpp`).
Categories: **Plates** (Vocal Plate, Vintage Vocal Plate, Drum Plate, Vintage Gold Plate),
**Springs** (Surf '63 Spring), **Halls** (Bright Hall, Vocal Hall, Cathedral Large Hall,
Blade Runner 224), **Chambers** (79 Vocal Chamber, Large Chamber), **Rooms** (Small/Medium
Drum Room, Live Room, Tiled Room, Ambience, 1981 Gated Snare, Reverse Taps), **Shimmer**
(Black Hole, Deep Blue Day), **Nonlinear** (Small/Medium/Large/Huge).

### Internals (why it's heavy)
Two `DuskVerbEngine` (A/B) with equal-power **preset crossfade**, an early field per engine,
an octave trim, a band limit, a `ReverbDucker`, a SixAP brightness state, and per-preset
voicing tables (`DuskVerbDv2Voicing.hpp`, 921 lines). It is a full professional reverb, not a
single-algo block.

---

## 2. tone3000 effect-block pattern (the RetroReverb reference)

Every built-in effect is a **self-contained DSP module** with no model load/stream. The exact
touchpoints, in order, are (line numbers from the current tree):

### DSP class contract
`plugin/include/effects/retroreverb/RetroReverb.h` → `class RetroReverb`:
- `struct Params { int mode; double decay, pre, diffusion, crossover, treble, mid, bass,
  modRate, modDepth, dirt, width; }` — **all 0..1** (+ one `mode` int).
- `void prepare(double sampleRate)`
- `void reset()`
- `void setParams(const Params&)`
- `void setLane(int lane)` (stereo-chain L/R differentiation)
- `void process(juce::AudioBuffer<float>& buffer)` — **JUCE buffer**, in-place.
- `int latencySamples() const { return 0; }`
- `const Params& params() const;  bool ready() const;`

### Backend touchpoints
1. **`plugin/include/ChainBlock.h:42`** — add `StudioReverb` to `enum class EffectKind`.
2. **`plugin/include/ChainBlock.h:43-61`** — `effectKindToString`:
   `if (kind == EffectKind::StudioReverb) return "studioReverb";`
3. **`plugin/include/ChainBlock.h:62-80`** — `effectKindFromString`:
   `if (s == "studioReverb") return EffectKind::StudioReverb;`
4. **`plugin/include/ChainBlock.h` (struct fields, ~line 1578 region)** — add the per-block
   param doubles (e.g. `studioReverbMode`, `studioReverbDecay`, …). House convention: 0..1.
5. **`plugin/include/ChainBlock.h:468`** — add `StudioReverb::Params studioReVerbParams() const`
   (positional order must match the `Params` struct).
6. **`plugin/include/ChainBlock.h:797`** — add engine member `StudioReVerb studioReverb;`
   (next to `RetroReverb retroReverb;` / `PlateReverb plateReverb;`).
7. **`plugin/src/effects/studioreverb/StudioReVerb.{h,cpp}`** — the new DSP module.
8. **`plugin/src/ProcessorChain.cpp`** — param serialization (get/set chain state) + the
   `setParams(block->studioReverbParams())` application (the RetroReverb sites are ~line 3025).
9. **`plugin/src/Processor.cpp:704`** — in `prepareBlockForChainRate`: `block.studioReverb.prepare(chainRate);`
10. **`plugin/src/Processor.cpp:1569`** — in the process switch:
    `else if (block->effectKind == EffectKind::StudioReverb) block->studioReverb.process(buffer);`
11. **`plugin/CMakeLists.txt:412-424`** — add `include/effects/studioreverb/StudioReVerb.h` +
    `src/effects/studioreverb/StudioReVerb.cpp`; **`CMakeLists.txt:519+`** — add the include dir.

### UI touchpoints (native JUCE, `plugin/ui/`)
1. **`plugin/ui/model/ChainState.h`** — param fields (mirrors the ChainBlock struct).
2. **`plugin/ui/views/gallery/AddTile.cpp`** — the "+ add" gallery tile
   (`.label = "Studio Reverb"`, `.onSelect = onAddEffect(blockId(), "studioReverb")`, `.svg`).
3. **`plugin/ui/views/gallery/EffectParams.cpp:168`** — the knob list (the RetroReverb/
   PlateReverb/SpringReverb blocks each return a `fraction01` 0..1 knob list, ~10-11 knobs,
   2 rows).
4. **`plugin/ui/views/gallery/EffectTile.cpp`** — the tile face layout (mode combo header-left
   + two knob rows).
5. **`plugin/ui/views/nodeview/NodeModel.cpp`** — add `"studioReverb"` to the effect kind list.
6. **`plugin/ui/core/Help.cpp`** — `Key::addEffectStudioReverb` + `Key::effectStudioReverb`
   help text (and per-knob keys).
7. **`plugin/ui/views/nodeview/NodeView.cpp`** — node-view handling (optional; only needed for
   block-specific chrome like the il-only preset bar).

### The wrapper (the only non-trivial new code)
`StudioReVerb.cpp` adapts DuskVerb 2's API to the house contract:
- `process(juce::AudioBuffer<float>&)` → build a `float* const*` stereo view of the buffer and
  call `DuskVerbDSP::processBlock`.
- `setParams(Params)` → map the small 0..1 struct onto `DuskVerbDSP::setParameter(index, …)`
  (and/or `applyFactoryPresetConfig` for the `mode`→preset axis), using the param table's
  `rangeTo01`/`cvTo01` to convert 0..1 → plain units.
- `mode` → a DuskVerb 2 **preset** (or **algorithm** slot). This is the key mapping decision
  (see §4).
- `prepare(sampleRate)` → `DuskVerbDSP::prepare(sampleRate, maxBlockSize)`.
- Threading matches the house: `prepare()` from prepareToPlay, `setParams()` on the message
  thread under `chainMutex`, `process()` on the audio thread, zero allocation.

---

## 3. The three challenges

### (A) License — RESOLVED by the decision
MIT product vs GPL v3+ code. Closed by choosing to reimplement in-tree (no port, no link) — see §4.

### (B) Interface mismatch — mechanical
| | DuskVerb 2 | tone3000 house |
|---|---|---|
| process I/O | `processBlock(float* const*, float* const*, ch, n)` | `process(juce::AudioBuffer<float>&)` |
| params | `setParameter(int index, float plain)`, 92, physical units + skew | `Params` struct, ~11, all 0..1 |
| program axis | `FactoryPreset` (~45) / algorithm slot (32) | `mode` int + `setParams` |
| prepare | `prepare(sr, maxBlockSize)` | `prepare(sr)` |

All bridged in the `StudioReVerb.cpp` wrapper. No DSP changes needed.

### (C) UI scale — a product decision
DuskVerb 2 is 92 params + ~45 presets; tone3000 effect blocks are 2 rows of ~10 small knobs +
a mode combo. The realistic move is a **curated control surface** (a mode/preset combo + the
~10-12 most musical knobs: Decay, Predelay, Size, Diffusion, Lo/Hi cut, Tone, Width, Mod, Duck,
Mix) and expose the rest later or not at all. This is exactly how RetroReverb already collapses a
224-fader vintage unit to 11 knobs.

---

## 4. Chosen approach: reimplement in-tree (no port, no link)

DuskVerb 2's source is available and readable in the repo clone, so "use as much as possible,
including coefficients/values/algorithms exactly" is straightforward — read the exact tables and
port the engine math; no RE-extraction required. The work splits into a clean **take / rewrite**
boundary:

### Take verbatim (our files, our naming — the sound)
- **Engine core** — the actual reverb math:
  - `core/dsp/SectionReverbEngine.{h,cpp}` + `core/dsp/SectionReverbTables.hpp` (the Room /
    Chamber / Vintage-Plate II section engine).
  - `core/dsp/NonLinBurstEngine.{h,cpp}` (the Nonlinear burst).
  - the shared `src/dsp/` engines they build on: `DattorroTank`, `FDNReverb`, `QuadTank`,
    `SixAPTankEngine`, `ParallelMultibandTank`, `MultibandFDN`, `DenseHallReverb`,
    `EarlyReflections`/`DenseEarlyField``/SparseEarlyField`, `OutputDiffusion`, `VelvetTail`,
    `DattorroPlateVintage`, etc. — **including every coefficient, delay tap, and table**.
- **Voicing / calibration tables** — the "what each voice sounds like":
  - `core/DuskVerbDv2Voicing.hpp` (per-preset early-field / octave-trim / band-limit / engine-patch),
  - `core/DuskVerbPresetEngineConfig.cpp` (2486 lines: PostTankEQ bands, modulation topology,
    FDN base delays per preset),
  - `src/FactoryPresets.h` (the ~45 preset param values) + `core/DuskVerbPresets.hpp`
    (the decay-calibration + per-preset override tables).
- **Param → engine mapping math** (`DuskVerbParamTable.hpp` range/skew functions) as needed to
  turn a 0..1 knob into the exact engine value.

### Rewrite (the house contract — the wrapper)
- `StudioReVerb` class implementing the house `Params` struct / `prepare(sr)` /
  `setParams()` / `process(juce::AudioBuffer<float>&)` / `setLane()` contract (§2).
- **Drop the plugin-glue we don't need**: the two-engine A/B preset **crossfade** state machine,
  the 92-param APVTS transcription, the metering atomics, the preset-swap
  `applyFactoryPresetConfig`/`restorePresetIdentity` path, and the tuning-hook override fields.
  tone3000 already has its own model/mode switching + wet fades + per-block mix.
- **Curate the param surface**: a `mode` axis over the ~45 voices (or a curated subset) + a
  2-row knob set (Decay, Predelay, Size, Diffusion, Lo/Hi cut, Tone, Width, Mod, Duck, Mix).
  The `mode` selects a voice = one of the preset param sets; the knobs override the individual
  params of the active voice.
- **Naming**: our own identifiers throughout; the engine math is a faithful port but under our
  names, no source references (see §7).

### Sound target
The ~45 factory presets are the acceptance reference: porting the engines + tables exactly and
mapping `mode` → preset param values reproduces DuskVerb 2's actual voices. Verify per-voice
against a DuskVerb 2 render (null/correlation test) the way the RetroReverb block is checked.

---

## 5. File-level checklist (reimplement-in-tree approach)

New (our tree, our naming — no source references):
- `plugin/include/effects/studioreverb/StudioReVerb.h` — house effect class (§2 contract)
- `plugin/src/effects/studioreverb/StudioReVerb.cpp` — wrapper + param mapping
- `plugin/src/effects/studioreverb/engine/` — the ported DSP engine core + coefficient/voicing
  tables (our naming), split into headers the way `retroreverb/engine/` + `retroreverb/xl/` are

Edit (backend): as §2 items 1-11 — `ChainBlock.h` (enum, 2 string maps, param fields,
`studioReVerbParams()`, engine member), `ProcessorChain.cpp` (de)serialization + `setParams`,
`Processor.cpp` prepare + process switch, `CMakeLists.txt` sources + include dir.

Edit (UI): as §2 UI items — `ChainState.h`, `AddTile.cpp`, `EffectParams.cpp`, `EffectTile.cpp`,
`NodeModel.cpp`, `Help.cpp`, `NodeView.cpp` — curated 2-row knob set + `mode` combo over voices.

Tests: `test/src/studio_reverb_effect_tests.cpp` (drive the engine directly, mirror
`spring_reverb_effect_tests.cpp`) + a `node_model_tests.cpp` entry for the `"studioReverb"` kind +
a per-voice render check against DuskVerb 2 reference renders.

---

## 6. No-attribution rule (shipped code)

Per the established RE-workflow rule: the shipped `StudioReVerb.*` code and everything it pulls in
carries **no** reference to the source plugin, vendor, or library — no names in code, comments,
help strings, README, or commit messages. Our own identifiers throughout. (This dev doc names the
source for reference only and is not shipped.)
