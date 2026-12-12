---
type: "Reference"
title: "Rack Delay"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-12T19:16:20.376Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T19:16:20.376Z
sources:
  - id: openwiki-source-049a1a9d6c7ec69906f355f6
    resource: repo://plugin/include/effects/rackdelay/RackDelay.h
  - id: openwiki-source-135fd5475ae3ef858ee7c33d
    resource: repo://test/src/rack_delay_tests.cpp
  - id: openwiki-source-d4bd04f9a0c0694509e3ef11
    resource: repo://THIRD-PARTY-NOTICES.md
---

# Rack Delay

`EffectKind::RackDelay` — the house rack-style delay: three taps, an
18-knob strip, and vintage latches. Engine:
`plugin/include/effects/rackdelay/RackDelay.h`; the shared wet-delay
buffer and its license notice live in `WetDelayBuffer.{h,cpp}` (the
"yonie" naming there was genericized; the MIT notice ships at
`THIRD-PARTY-NOTICES.md`).

## Strip & controls

- **3 taps** (T1/T2/T3) + an **18-knob 2×9 layout** and a **6-button mode
  line**: 24k / Vint / T1 / T2 / T3 / 2x.
- Defaults: **Time 2 = 513 ms** under the base law
  `lround(10 + 1490·p)` — T1 270 ms / T2 513 ms / T3 743 ms, Fb 30 %,
  Depth 5 %.
- **Stereo Offset (Width)** uses the `w = 2·width` law **shared with
  Studio Delay** (0 = mono, 0.5 = unity/stock, 1 = extended) — the same
  curve family the JuneChorus/BbdChorus M/S law cites.

## Vintage latches

- **Vintage-first**: the Vint latch is **lit at boot** — the vintage
  character is the default state, not an opt-in.
- **24k mode** writes the inverted complement (`writeInv`); pinned by
  `VintOffClickLandsHiFiSetWithKnobCoherence` (knob coherence: toggling
  vint off lands the hi-fi set with knobs still coherent).

## De-branded history

The header's provenance history carries **no vendor delay names** — it
points at the "classic rack delay range" and at `WetDelayBuffer.h` + the
notices file (de-branding pass: the former vendor delay names were
genericized in code comments and UI strings alike — brand-free wiki law).

## Tests

**44 TESTs** in `test/src/rack_delay_tests.cpp` — all `RackDelayTest`:
after the 2026-12-12 wave-3 suite split the TapeEcho family moved to
`test/src/tape_echo_tests.cpp` and the JuneChorus families to
`test/src/junechorus_tests.cpp` (24 TESTs there; the file hosts only the
RackDelay family now).
