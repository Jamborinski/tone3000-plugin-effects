---
type: "Reference"
title: "Tape Echo"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-b1ce19049c4177b4bbd6b633
    resource: repo://plugin/include/effects/tapeecho/TapeEcho.h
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

## UI

- **10-knob face**; node-strip params arrive via `paramsFor()`
  (`plugin/ui/views/gallery/EffectParams.cpp`).
- Node strip uses the **6-column variant** (`resized()` — the compact
  layout family shared with BbdDelay's tape echo strip).
