---
type: system
title: Stereo width/spread lane system
description: How the plugin produces real stereo from its one-channel-per-lane chain — the setSpreadLane() lane-desync pattern, which effects use it, and the Haas-lane vs per-lane-flip vs M/S mechanisms.
tags: [stereo-width, spread, lane-desync, haas, chain]
verified:
  - by: openwiki/0.9.0
    at: 2026-11-27T00:27:56.399Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-98413be46f92c72f6215e812
    resource: repo://plugin/include/effects/conv/ConvolutionReverb.h
  - id: openwiki-source-a96c3e6a6062309e86c426ba
    resource: repo://plugin/include/effects/oceanreverb/OceanReverb.h
  - id: openwiki-source-329a4a1c047ef8ee5e5ee079
    resource: repo://plugin/src/effects/bbd_delay/BbdDelay.cpp
  - id: openwiki-source-ea828d00b4f74274b7938b3b
    resource: repo://plugin/src/effects/chorus/Chorus.cpp
  - id: openwiki-source-d8041e84a03828e0d221b0ce
    resource: repo://plugin/src/effects/conv/ConvolutionReverb.cpp
  - id: openwiki-source-0863da961afe27f7704110e8
    resource: repo://plugin/src/effects/oceanreverb/OceanReverb.cpp
  - id: openwiki-source-a301af578b480472c83fab60
    resource: repo://plugin/src/effects/springreverb/SpringReverb.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
generated: { by: "pi", at: "2026-11-27T00:27:56.399Z" }
---

# Stereo width/spread lane system

The TONE3000 chain runs each effect block as **two 1-channel instances** — one per lane (L and R) — so a naive "width" knob that only scales a cross-feed does nothing: the two lanes are mono and read the same position. Real stereo comes from a **per-lane desync hint**: `ChainBlock::setSpreadLane(lane)` stamps a 0/1 lane into each spread-family effect, and each effect's engine uses that hint to make its L and R lanes produce genuinely different output.

## The setSpreadLane() wiring

`setSpreadLane(int lane)` (ChainBlock.h) stamps the lane hint into all 10 spread-family members:

```
delay, chorus, tremolo, bbdDelay, oceanReverb, springReverb,
studioDelay, reverb, retroReverb, conv
```

Each effect's `setLane(int lane)` stores `lane_ = (lane > 0) ? 1 : 0`. The chain calls `setSpreadLane(0)` on the left instance and `setSpreadLane(1)` on the right, so the two lanes carry opposite hints.

## The per-effect lane mechanisms

Effects make the lane hint audible in one of three ways:

- **Haas sample-offset** — the lane reads its signal shifted by a few samples, so L and R differ by a sub-millisecond time offset (inside the Haas precedence window). Used by **BBD** (`±haasOff` read shift), **Conv** (a dedicated small Haas ring), **Retro Reverb** (an offset on the 1-ch output), and the generic **Reverb** (a 1-ch-only last-stage Haas).
- **Per-lane tap/coupling/phase flip** — the lane selects a different delay tap, flips a coupling sign, or inverts phase, so the two lanes carry a correlated-but-different signal. Used by **Delay**, **Chorus**, **Tremolo**, **Spring Reverb**, and **Studio Delay** (pre-existing spread machinery).
- **2-channel M/S pan** — the lane flips a per-pair pan gain. This is a **no-op in 1-ch mode** (the L gains always sum to 1.0), so it only produces real stereo on a true 2-channel input. Used by **Ocean Reverb**.

## Why the hint matters

In 1-ch-per-lane mode the only thing that distinguishes the two instances is the lane hint; without it, L and R are bit-identical and "width" is dead. The hint is what makes the width/spread knobs real in stereo-chain mode. The Haas mechanisms add genuinely new L/R content in 1-ch (a time offset), while the flip mechanisms reshape an already-correlated pair.
