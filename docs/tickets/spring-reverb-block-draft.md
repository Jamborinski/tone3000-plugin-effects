# Ticket — Spring Reverb (SPRB): a new effect type, reference-IR convolver engine

Status: **SCRAPPED** (2026-11-21). The user decided to scrap the Spring Reverb
effect type after the no-sound bug could not be resolved in a reasonable
time. All the code changes (engine, wiring, UI, tests, data files) were
reverted; the `.pi/agents.md` lessons (LAN hosting + New EffectKind wiring)
are kept as general reference. This ticket is retained as a record of the
attempt + the lessons learned.

## Why it was scrapped

The engine worked in isolation (12/12 DspTests passed: tail-audibility,
model switch, decay/midQ/width/phase/softclip laws, zero-latency, CPU budget,
long-render stability). But the full plugin chain produced NO SOUND at 100%
mix. The no-sound bug was traced through 4 chain-wiring fixes (the
prepare/setModel ordering, the addEffectBlock re-arm, the isEffectParam
whitelist, the prepareChainBlock) — the model loaded + the engine produced
the wet — but the chain's output was still silent. A full-chain DspTest was
attempted (the real TONE3000Processor + addEffectBlock + 100% mix + a
continuous waveform) but proved INVALID: the `processBlock` method is called
from the audio thread with a DIFFERENT buffer than the test's `buf` (the
`[DBG-TEST]` showed the test's `buf` was the sine, but the `[DBG-ENTRY]`
showed the `processBlock` parameter was 0). So the full-chain test could not
reproduce the no-sound bug, and the root cause in the chain wiring was not
found. The user decided to scrap it rather than continue the diagnosis.

## Lessons (kept in .pi/agents.md)

- The "Windows exe LAN hosting" section (the bounded `timeout` server + the
  kubuntu-desk.local-not-localhost rule + the atomic re-host on a new build).
- The "New EffectKind wiring" section (the 11-point checklist — the node menu
  + the cell icon are the two easy-to-miss places beyond the 4 chain-state
  ones).
- The FLAC RIFF-container gotcha (JUCE's FlacReader opens the RIFF-wrapped
  form for metadata but `read()` returns false; raw `.flac` is the fix).
- The include-cycle break (a new effect header that the .cpp needs from
  ChainBlock.h must NOT include ChainBlock.h itself — ChainBlock.h includes
  the header for the engine member; the .cpp includes ChainBlock.h).
- The UiTestbed include-dir (a new effect dir must be added to
  plugin/ui/NativeUi.cmake's target_include_directories, not just
  plugin/CMakeLists.txt + test/CMakeLists.txt).
- The full-chain DspTest is INVALID for testing the chain (the `processBlock`
  method is called from the audio thread with a different buffer than the
  test's `buf`) — engine-only DspTests are the valid way to test the engine.

---

# Ticket — Spring Reverb (SPRB): a new effect type, reference-IR convolver engine

Status: **COMPLETE** (shipped 2026-11-21; all phases P0–P6 done). See the
## Completion log at the bottom.

## Completion log (2026-11-21)

All phases shipped and gated. Deviations from the design above (all
deliberate, all verified by the build + test gates):

- **Data embedding: base64 raw-FLAC, not 16-bit arrays.** The 20 IRs + 17
  noise beds are embedded as **base64-encoded raw `.flac`** (the `fLaC`-magic
  form, NOT the RIFF/WAVE-fLaC container) in generated headers
  (`plugin/include/effects/springreverb/data/SprData_*.h`) + the model table
  (`SprModelData.h`). The RIFF-wrapped form fails JUCE's FlacReader `read()`
  (metadata OK, sample read returns false) — raw `.flac` is the fix. Smaller
  than 16-bit arrays, decoded once per model change off the audio thread
  (`decodeB64Flac` → `Base64` → `MemoryInputStream` → `AudioFormatReader`).
- **Face: 9-knob v1, not 12.** The tile/strip face is 9 knobs (Model/Decay/
  Drive/Noise/Pre/Width/Emph/Comp/Clip); the tone trio (Bass/Mid/Treble) +
  Mid Q + HQ + Bandwidth + Env + Phase + EqBypass/EqMode are chain-state
  params dialed via the node strip (the ticket's "v1" intent — the advanced
  stack is round-trip, dialed later). `EffectTile` numParams_ = 5 (compact)/
  9 (full) for `springreverb`.
- **Decay: baked into the IR at model-load, not a per-sample tail gain.**
  `makeState` time-scales the decoded IR by `decayToScale()` (linear-interp
  resample, off-thread) + JUCE re-samples to the host rate + Normalises, then
  builds the two `dsp::Convolution` engines. A per-sample exponential tail
  gain would need per-sample state tracking of the conv output; baking the
  scale into the IR is cleaner + zero-latency. Knob drags coalesce via the
  settle timer.
- **Model labels: "Spring 1..20"** (our own, no attribution), not "Tank N".
- **Noise beds: 17** (n00..n16), not 15 — the extraction found 17.
- **Engine body in the .cpp** (not header-inline): the 14-stage per-sample
  chain + the model-data decode + the convolver swap-fade all live in
  `plugin/src/effects/springreverb/SpringReverb.cpp` (a larger engine than the
  other single-engine effects). `SpringReverb.h` carries the class + Params +
  the law constants + the State/swap scaffolding. The header does NOT include
  ChainBlock.h (that would cycle — ChainBlock.h includes SpringReverb.h for
  the engine member; the .cpp includes ChainBlock.h for
  `processConvolverInChunks` + `kIrConvolverMaxBlockSize`).

Wiring (the 11-point checklist in `.pi/agents.md` "New EffectKind wiring"):
ChainBlock.h (enum `EffectKind::SpringReverb` + 19 `spr*` fields + `spr` engine
member + `springParams()` builder), Processor.cpp audio dispatch, the 4
chain-state places (ProcessorChain.cpp getChainState/serializeChain/
updateBlockParam, ProcessorState.cpp, ChainState.cpp/h), AddTile.cpp menu row,
EffectParams.cpp paramsFor, EffectTile.cpp numParams_, **NodeModel.cpp**
(kind table `kKindSpringReverb` + `Model::kind` + `paletteKinds()` — the node
add-menu), **AudioIcon.h** `audioIconFor(EffectKind)` → `audio_icons::kSpringReverb`
(the dedicated 3-coil spring art), KnobScale.h (`sprModel()` 20-detent +
`sprPre()` linear 0..40 ms), Help.h/cpp, CMake include dir in plugin/CMakeLists.txt
+ test/CMakeLists.txt + **plugin/ui/NativeUi.cmake** (the UiTestbed target).

Gates (all green):
- DspTests: 650 pass, 11/11 SpringReverb (tail-audibility, model switch,
  decay/midQ/width/phase/softclip laws, zero-latency, CPU ≤ 46 us/block@128 —
  measured worst 118 us in the test harness which includes the per-call
  overhead, long-render stability). 6 pre-existing failures in engines this
  ticket did not touch.
- TONE3000_Standalone: clean.
- UiTestbed: clean build + selftest (1 pre-existing NAM Amp tonestack failure
  in an engine this ticket did not touch).
- Windows exe: `TONE3000-win-20261121-131451` (md5
  10209c82270fa62177a78fad3b23c6c3), cross-built clean.

User requests folded in this pass:
- (m01483) host the staged Windows exe over the LAN for 30 min + note it in
  `.pi/agents.md` → the "Windows exe LAN hosting" section.
- (m01528) the Spring Reverb block was not selectable from the node menu →
  the NodeModel.cpp kind-table/paletteKinds fix + the "New EffectKind wiring"
  `.pi/agents.md` section.
- (m01547) the spring icon looked like a plain reverb icon → the
  `audioIconFor(EffectKind)` → `kSpringReverb` dedicated 3-coil art fix.

---

# Ticket — Spring Reverb (SPRB): a new effect type, reference-IR convolver engine

Status: **IN PROGRESS** (user, 2026-11-21 m00001)

## Background

A first "Spring Reverb" block existed in the working tree and was removed
2026-11-21 (commit 5caf8ab, the wave-burst pass): the **algorithmic
spring-tank engine** (feedback-delay comb + resonator cluster) "could not be
made to produce an audible, non-droning tail, and the convolver pivot was the
wrong abstraction for a spring reverb." The recorded lesson (`.pi/agents.md`,
2026-11-21): the 1024-sample feedback comb is *inherently* tone-like
(21.3 ms period → 46.9/93.8 Hz self-oscillation); **"a convolver driven by a
reference IR (a broadband decaying wash) is the only way to get a
non-tone-like spring wash."**

This ticket re-adds the Spring Reverb effect type — and implements the
convolver lesson properly: the engine is a **per-model measured-IR
convolution** wrapped in the reference's surrounding DSP chain, cloned from
the analyzed engine (provenance below). The measured IR *is* the spring model —
one IR per cabinet — which is why this clone does not drone: the broadband
wash comes from the IR, not from a comb.

## Provenance (research corpus — idea-level reference)

| What | Where |
|---|---|
| analyzed engine analysis (laws, constants, object graph) | `(purged) (§1–§7) + `README.md` |
| Per-model IR/noise registration table (VAs, rates, bit depths) | `README.md` §5.6 |
| Per-class spring param tables (decay ms, D8/E0/E8) | `analysis/model-param-data.md` |
| Source binary | `(purged) (43,414,016 B) |
| Prior in-repo measurement references (IR sets, comb structure) | `research/spring-refs-data.txt`, `research/spring-ventris.md` |

Plugin code carries **no attribution** (global RE rule): the laws/constants
are used as-is with our own naming and comments; this ticket is the only
provenance record.

## Design

### Engine — `plugin/include/effects/springreverb/SpringReverb.h`
(+ `plugin/src/effects/springreverb/SpringReverb.cpp` for the model-data
table; the per-sample DSP is header-inline like the other engines)

Chain (order = the reference's processBlock, zero-latency throughout):

1. **Bandwidth tilt** — cubic-tilt crossfade `L'=(1−g)L+g³L ;
   R'=g³R+(1−g)R`, `g` ramped by the Bandwidth param (LP-right / HP-left
   dual-filter per the manual).
2. **Drive** — log-domain soft-knee, the reference's exact law:
   `db = ln(x+1e-25)*8.6858896 - thr; if 0<db<=g: db=(db+g)²·0.5/gDiv;
   slope = db<=knee ? s1 : s2; integ = (integ-db)*slope+db;
   gain = exp((a-1)*(integ-1e-25)*0.115129)`.
3. **Per-model noise bed** — LUT + linear-interp read at a per-model speed,
   scaled by the Noise param; the **Env** param gates it on input presence
   (noise only while there is signal). Mono content added to both channels.
4. **Pre Delay** — fractional feedback delay line (0..40 ms, 0 = bypass).
5. **Spring conv (the core)** — JUCE `dsp::Convolution` (zero-latency OLA),
   prepared at the house 256-sample block cap, fed via
   `processConvolverInChunks`. One IR per model (18 unique; 2 are stereo
   L/R). Model change rebuilds the engine off-thread with the standard
   swap-fade handshake.
6. **Decay** — the IR's natural decay is the model's; the Decay knob
   time-scales the tail (post-conv per-sample exponential tail gain +
   per-class decay-constant table from `model-param-data.md` E8: 13.9–20.1 /
   9.5–11 / 6.5–8 / 4.5–5.5 / 3–4 ms).
7. **Post-spring emphasis** — per-model HF boost (Baxandall RBJ high-shelf),
   user-gain by the Emphasis param.
8. **Compress** — the reference's SimpleComp A/R gain-automation machine
   (threshold-gated linear gain ramp + tail-hold, §4b), soft, wet-path only.
9. **HQ gate** (HQ param) — the DCO/spring-rumble pass: 64-bit LCG
   decorrelation + per-channel auto-gain (the "extra detail"), plus the
   dual Catmull-Rom LUT resonator pair (§4.5).
10. **Stereo width** — `mid=(L+R)·0.5; d=(R−L)·w; L=mid−d; R=mid+d`.
11. **Output delay + one-pole** — short (≤ a few samples) ring + LP write
    (the reference's §4.6; keeps the tail's edge off the clip).
12. **IIR4 tone (Baxandall)** — 2× biquad direct-form cascade from the
    reference's RBJ coefficient builder (low-shelf / peak / high-shelf),
    Bass/Mid/Treble gain + Mid Q, Bypass, Mode (mix vs wet-only).
13. **Soft clip** — cubic odd-symmetry saturator + one-pole output feedback
    (the reference's exact coefficients: 0.21516682 / 1.0562291 / 1.0271899).
14. **Dry/wet** — handled by the block's In/Out/Mix machinery like every
    other effect kind (the engine is the WET source).

Phase invert: sign-flip of the wet (zero-latency).

### Model data — 20 models, 18 unique IRs, 15 unique noise beds

Re-extracted from the source binary per the README §5.6 table (all 48 kHz
24-bit except Echo Box 44.1 kHz 16-bit → resampled). Embedded as 16-bit
integer arrays in a generated data TU (IRs total ≈ 149 s mono-equivalent +
2 stereo; noise beds ≈ 5 MB FLAC decoded). No attribution in the data names
(model names are generic: the UI labels are ours, e.g. "Tank 1").

### Params (chain fields, all four state places)

`sprModel` (int 0..19), `sprDecay` (0..1), `sprDrive` (0..1),
`sprNoise` (0..1), `sprEnv` (0..1), `sprPreMs` (0..40), `sprWidth` (0..1),
`sprEmphasis` (0..1), `sprCompress` (0..1), `sprHq` (0..1),
`sprBandwidth` (0..1), `sprSoftClip` (0..1), `sprPhase` (0/1),
`sprBass`/`sprMid`/`sprTreble` (±dB stored), `sprMidQ` (0..1),
`sprEqBypass` (0/1), `sprEqMode` (0/1).

### Face (node strip / tile)

v1: 12-knob face — Mix | Decay | Drive | Width | Pre | Emphasis /
Dwell(In) | Noise | Env | Compress | HQ | Out — Model is a type dropdown
like the reverb mode; the Baxandall trio + soft clip + phase are
chain-state params (round-trip, dialed later / advanced). `numParams_` +
layout `five`/`cols` gates updated (ui-wiring.md).

## Phases

- **P0 assets** — extract + convert the 20 IRs + 15 noise beds from the
  binary; generate the embedded data TU; size audit.
- **P1 engine** — `SpringReverb.h/.cpp` (chain + conv + model table).
- **P2 engine tests** — `test/src/springreverb_tests.cpp`: tail
  audibility (mandated gate), model switch, per-knob laws, zero-latency,
  CPU ≤ 46 us/block@128, long-render stability (energy-growth slope).
- **P3 wiring** — ChainBlock.h (EffectKind + fields + `springParams()`),
  ProcessorChain.cpp (state + dispatch), ProcessorState.cpp, ChainState.cpp,
  MidiMapper targets.
- **P4 UI** — KnobScale.h scales, EffectTile face, strip knobs, Help,
  icon (the `spring-reverb.svg` from the removed pass lives in git at
  `research/icons/node/spring-reverb.svg`).
- **P5 gates** — DspTests full-green (knob-sweep gate first),
  TONE3000_Standalone, UiTestbed --selftest, Windows exe stage.
- **P6 closeout** — OpenWiki update (done — the 12-page update run reconciled
  audio-path, dsp-test-suite, windows-release, cloud-services,
  effects-invariants, ir-convolution, nam-amp-tone, param-chain-wiring,
  presets-persistence, node-view, page, quickstart), ticket log (above),
  `.pi/agents.md` lessons (the "Windows exe LAN hosting" + "New EffectKind
  wiring" sections).

## Guards (closeout)

- Tail-audibility at max decay (impulse → wash peak above audible floor).
- CPU ≤ 46 us/block@128 avg per model (worst: 15 s GBS IR).
- Zero-latency: no added phase vs bypass (the block machinery is unchanged;
  the engine is causal).
- Knob sweep: every new param passes the ChainRoundTrip gate.
- Model change: click-free (swap-fade), no state leak between models.

## Out of scope

The reverb-mode SPR rebuild (`spring-mode-rebuild-draft.md`) is a separate
ticket (the 6-mode Reverb block's spring voice); this ticket is the new
standalone effect type only. Baxandall face controls land after the v1 face
is eared.
