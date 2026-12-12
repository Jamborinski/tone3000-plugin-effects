---
type: "Reference"
title: "Tape Echo"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-12T19:16:20.376Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T19:16:20.376Z
sources:
  - id: openwiki-source-b1ce19049c4177b4bbd6b633
    resource: repo://plugin/include/effects/tapeecho/TapeEcho.h
  - id: openwiki-source-a30eb182b4a0f7aa927011d0
    resource: repo://plugin/src/effects/tapeecho/TapeEcho.cpp
  - id: openwiki-source-d806f0d9a2546c7efd4d27ac
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
---

# Tape Echo

`EffectKind::TapeEcho` — the tape-echo effect kind with a **parallel
SpringReverb tank**. Engine:
`plugin/include/effects/tapeecho/TapeEcho.h`.

## Engine

The tape laws live in the tapeecho engine (the house tape stack that
other effects borrow: `tapeCoreStep` saturation, the 3-LFO wow model,
the hiss bed, and the soft-clip LUT — Studio Delay's Tape-family modes
and BbdDelay's variants all cite this source). Alongside the tape path
runs a **parallel spring tank** (SpringReverb) for the metallic
character.

The lane law stated canonically in JuneChorus's header is **mirrored by
TapeEcho** (2ch = mono-chain mode, 1ch = stereo lane via setLane).

### Treble law (Wave-1: rate-aware, fully reachable)

The treble corner spans **3 kHz → 0.22·sr** — sample-rate aware and
FULLY reachable: `poleCoef(3000.0 + max(0, 0.22·sr − 3000)·treble, sr)`
(TapeEcho.cpp:133-141), while `poleCoef` clamps its input to 0.24·sr
(:15). Pre-fix, the old fixed span (3000 + 40000·treble) rode past that
clamp from treble ~0.19/0.21/0.50 at 44.1/48/96 kHz — at 48k the top
~79% of the knob travel was **bit-dead** (dead above ~21%). Pinned by
`TrebleKnobIsLiveAtEveryStep` (tape_echo_tests.cpp:424 — 25 steps at
44.1k+48k, 8 kHz Goertzel monotone growth).

### Spring return (TapeEcho side)

The `spring` knob drives SpringReverb as a REAL reverb tank:
`sp.mode = kClassic` with `tapeClamps = (spring ≥ 0.5)` and the
real-tank window (`kTapeTankWindowMinSmp/MaxSmp` = 1500/4000 @48k);
the return carries `kSpringReturnMakeup = 2.0` (TapeEcho.cpp:153-154,
:211-236). The full integration law, the shared-recipe motivation, and
the ClassicTapeClamps gate live on the
[spring-reverb](spring-reverb.md) page.

## UI

- **10-knob gallery face** (mode stays off the face; all 0..1 fraction
  knobs except Age, which stores the 0/1/2 int New/Used/Old on the
  3-detent `tapeEchoAge` scale); **Noise is the 10th param** and rides
  the node strip on the full tile — the **6-col face has 9 effect
  cells** (`plugin/ui/views/gallery/EffectParams.cpp:172-181`, params
  arrive via `paramsFor()` :69).
- Node strip: tapeEcho rides the **srStrip band family**
  (NodeView.cpp:1586-1593 — shared with springReverb / oceanReverb /
  fetCompressor / studioCompressor / rackDelay / rackreverb; the icon
  is the SE-style tape-echo node art, :316).

## Tests

**7 TESTs** in `test/src/tape_echo_tests.cpp` (moved out of
`rack_delay_tests.cpp` in the 2026-12-12 wave-3 suite split):
`TapeEchoDetuneTest` ×4 (default bit-identical, right-of-center
lengthens the repeat, left-of-center shortens it, feedback
accumulates detune per generation), `TapeEchoSpringReturnTest` ×2
(return audible/decays/live, default tank decays for seconds not
milliseconds), `TapeEchoToneTest` ×1 (`TrebleKnobIsLiveAtEveryStep`
:424).
