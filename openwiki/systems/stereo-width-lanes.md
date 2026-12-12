---
type: "Reference"
title: "Stereo width & lanes"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T19:16:20.376Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-3298ff36d854c63ed1ba12d5
    resource: repo://plugin/include/effects/junechorus/JuneChorus.h
  - id: openwiki-source-049a1a9d6c7ec69906f355f6
    resource: repo://plugin/include/effects/rackdelay/RackDelay.h
  - id: openwiki-source-20ccbc7b2e0e740ecdc75d17
    resource: repo://plugin/include/effects/studio_delay/StudioDelay.h
  - id: openwiki-source-b1ce19049c4177b4bbd6b633
    resource: repo://plugin/include/effects/tapeecho/TapeEcho.h
---

# Stereo width & lanes

How stereo imagery is produced across the chain: the lane processing
model, and the house width/offset laws that every effect shares.

## The lane model

A block sees a **2-channel buffer as the mono-chain mode** and a
**1-channel buffer as one lane of a stereo chain** (the lane law is
stated canonically in JuneChorus's header and mirrored by TapeEcho):

- **Mono chain (2ch)**: the engine is fed the channels' **average** — the
  input is never routed or split. TapeEcho writes the result identically to
  both channels (a mono lane must never split into a stereo image);
  JuneChorus's 2ch wet is the exception — it legitimately splits via the
  house M/S width knob on the wet of the averaged input.
- **Stereo chain (1ch lanes)**: `setLane(lane)` picks the per-lane
  processing (L/R voice pair), so the two lanes of a stereo chain get
  complementary modulation — **that phase offset IS the stereo width**.

## The house width law (shared, de-branded)

Width/offset knobs are **face conversions of stored params** — describe
the house law, never reference units (de-branding law):

- **`w = 2·width`**: 0 = mono, 0.5 = unity (bit-identical to the
  pre-knob behavior), 1 = extended. This exact curve is shared by
  **Rack Delay's Stereo Offset** and **Studio Delay's Stereo Offset**
  (the latter added in the Wave-2 renames round; 0.5 is documented
  bit-identical, pinned).
- **BbdChorus's `width`** owns the M/S law — same three landmarks
  (0 = mono, 0.5 = stock/unity, 1 = extended). **JuneChorus** applies the
  same landmarks as a side gain on its 2ch WET, but its 2ch wet is
  decorrelated from an **averaged** input (two anti-phase voice pairs;
  the input is never split), not side-gained from split inputs. On its 1ch
  stereo-chain lanes the width is the two lanes' LFO phase offset instead.

## Cross-lane leakage (where it exists, deliberately)

Rack delay carries a **1 % channel crosstalk** fact in its 24 kHz line
model (with 8/12/16/24-bit `kLevels` quantisation + TPDF dither) —
leakage there is a character feature, not a bug. Everywhere else, lane
separation is respected: Studio Delay's global Stereo Offset at 0 is
true mono (pinned), and the mono-lane write law above prevents image
splitting.
