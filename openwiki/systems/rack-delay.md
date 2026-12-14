---
type: "Reference"
title: "Rack Delay"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-14T04:09:27.739Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-14T04:09:27.739Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-049a1a9d6c7ec69906f355f6
    resource: repo://plugin/include/effects/rackdelay/RackDelay.h
  - id: openwiki-source-2ed73ffcbf62e8042da9452a
    resource: repo://plugin/include/effects/rackdelay/WetDelayBuffer.h
  - id: openwiki-source-e6ddc64cd6088d75af275ee4
    resource: repo://plugin/src/effects/rackdelay/RackDelay.cpp
  - id: openwiki-source-616d339e56c3fefe8c1e8815
    resource: repo://plugin/src/effects/rackdelay/WetDelayBuffer.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-135fd5475ae3ef858ee7c33d
    resource: repo://test/src/rack_delay_tests.cpp
  - id: openwiki-source-d4bd04f9a0c0694509e3ef11
    resource: repo://THIRD-PARTY-NOTICES.md
---

# Rack Delay

`EffectKind::RackDelay` — the house rack-style delay: three taps, an
18-knob strip, vintage latches, and a **9-mode axis**. Engine:
`plugin/include/effects/rackdelay/RackDelay.h` +
`WetDelayBuffer.{h,cpp}` (the "yonie" naming there was genericized; the
MIT notice ships at `THIRD-PARTY-NOTICES.md`). The rack delay ethos is
the core of every mode: internal-rate conversion, quantizer, 3-tap sum,
crosstalk, and one-pole tone stay; modes only reinterpret that chain.

## Strip & controls

- **3 taps** (T1/T2/T3) + an **18-knob 2×9 layout** and the **mode line
  of 6 buttons**: 24k / Vint / T1 / T2 / T3 / 2x, plus the
  mode-cycle control (categories Normal / Modulated / Comp are
  display-only grouping, per the OceanReverb column-menu precedent).
  The **PP toggle came off the strip on 2026-12-13** (commit `e88b6ab0`,
  product call pending character tuning; the `tapF_` slot it used was
  deleted) — see the ping-pong section below.
- Defaults: **Time 2 = 513 ms** under the base law
  `lround(10 + 1490·p)` — T1 270 ms / T2 513 ms / T3 743 ms, Fb 30 %,
  Depth 5 %.
- **Stereo Offset (Width)** uses the `w = 2·width` law **shared with
  Studio Delay** (0 = mono, 0.5 = unity/stock, 1 = extended).

## The 9-mode axis (append-only save contract)

`RackDelay::Mode` (`RackDelay.h:48-59`) is the **save contract**: enum
order is persisted order and the numbers are **never renumbered** — new
modes append (`kNumModes = 9`, `RackDelay.h:59`). The display-only
Crunch→Grit rename changed only the `modeName()` table
(`RackDelay.h:60-67`); the identifier `kCrunch` and index 8 are
untouched, so presets load identically:

| idx | name | law |
|----:|------|-----|
| 0 | Standard | the original rack law, **bit-identically** (default) |
| 1 | Smooth | cubic interpolation on resamplers + tap reads; entry preset auto-hi-fi |
| 2 | Drift | random-walk motion + tap detune fan + warm feedback; crosstalk 1 %→10 % |
| 3 | Tape | chrome-knee feedback saturation + 3-LFO transport + hiss bed (TapeEcho borrow) |
| 4 | BBD | S&H grain + clock noise + NE570-style pump in feedback (StudioDelay borrow) |
| 5 | Doubler | always-on two-voice ensemble locked to tap 1 (±0.7 %, own LFO phases) |
| 6 | FET | JFET-knee compressor cell **inside** the feedback loop |
| 7 | Opto | optical-cell compressor inside the feedback loop |
| 8 | Grit | ZOH resampling + extra drive + wavefold grit chain + quantized feedback write |

## The bit-identity law (mode 0)

Every mode's stages are **hard-skipped** when inactive — skipped exactly,
never multiplied by 0 — so `kStandard` renders the pre-mode-wave chain
bit-identically. The golden digest pins it:
`kStandardGoldenDigest = 0x59C46B7D` (`test/src/rack_delay_tests.cpp:2313`,
asserted by `StandardGoldenDigestPinned` at `:2399`, and re-checked
after each non-standard mode returns to 0 — mode isolation,
`StandardDigestSurvivesModeCycling` at `:2410`). Ping-pong-off Standard
must also equal the golden digest (`PingPongOffStandardIsGoldenDigest`,
`:2522`).

## Entry fidelity seeds (live change only)

`kModeEntersVintage[kNumModes]` (`RackDelay.h:80-90`): vintage floor for
Standard/Tape/BBD/Grit, hi-fi for Smooth/Drift/Doubler/FET/Opto. Seeds
fire **only on the live mode-change edge** (`lastMode_` latch,
`RackDelay.cpp:63-91`); the restore funnel pre-syncs the latch
(`RackDelay.cpp:30`) so loading a saved state never fires an entry
preset, and re-selecting the same mode never fires it.

## Vintage latches

- **Vintage-first**: the Vint latch is **lit at boot** — the vintage
  character is the default state, not an opt-in.
- **24k mode** writes the inverted complement (`writeInv`); pinned by
  `VintOffClickLandsHiFiSetWithKnobCoherence` (knob coherence).
- The Vint latch keeps working **unchanged in every mode**.

## Ping-pong (a param, not a mode — UI-hidden 2026-12-13)

`rackDelayPingPong` (0/1, default 0) is a separate parameter. **Status:
the PP strip toggle was REMOVED on 2026-12-13** (commit `e88b6ab0`,
product call pending character tuning — the `tapF_` slot infrastructure
added for it in `d3fbade5` was deleted); the param remains a full carrier
settable via saved states, and the engine law below stays intact for the
re-enable decision.

**Root cause of the "PP does nothing" report (measured):** the original
swap law (summed taps exchange L/R on ring wrap) was a mathematical NO-OP
in the default topology — the mono chain folds stereo input to ½(L+R)
dual-mono BEFORE the chain (`Processor.cpp:2487-2500` area), so swapping
equal channels changes nothing (PP-on/off NRMSd 0.011); in stereo chain
mode each lane gets a 1ch buffer and the mono law is perceptually nil.
PP was only ever audible on a merged Tail lane of a stereo rig.

**Current law (Option A, product-approved, commit `9420f790`):**
**stereo** routes the summed taps' **mid** HARD L / HARD R once per
`ppPeriod_` (the ring-wrap period, `WetDelayBuffer.cpp:573-595`) with an
equal-power cos/sin glide (`kPpQuarterPi`, `WetDelayBuffer.h:343`;
`theta = ppFlipGain_·kPpQuarterPi`) and the endpoint-exact snap
(`kPpSnapEps`). Routing is **OUTPUT-ONLY** — routing inside the feedback
loop cost −6 dB per recirculation (parity ratios decayed 0.4901→0.1361→
0.0388, ×0.25/gen); feedback reads pre-routing post-quant taps. A
`ppArmed_` latch (`WetDelayBuffer.cpp:206-213`) phase-seeds the counter to
`ppPeriod_/2` so every flip lands at (k+0.5)T — **between** arrivals —
keeping note attacks on a settled ear (re-armed by `resetModeState()` and
PP-off). **mono** keeps the alternate-repeat polarity-inversion law
(`WetDelayBuffer.cpp:354-370`; hard-L/R is physically impossible in a
1ch buffer — honest but subtle, a future-round candidate). PP-on still
**replaces** the static crosstalk law including Drift's 10 %.

**Gates:** `PingPongFlipIsConstantPower` (per-generation parity spread
0.0096 < 0.02), `PingPongBouncesInDefaultChainTopology` (full-path NRMSd
in the DEFAULT topology — the gate that would have caught the original
no-op; post-seed L 0.252 / R 0.223), `PingPongAttackLandsOnSettledEar`
(opposite-ear attack share < 0.05 every generation),
`PingPongOffStandardIsGoldenDigest` (PP-off bit-identical, `0x59C46B7D`).
Each new gate was proven to fail on the old law.

## Per-mode level parity (wrapper-side)

Mode level parity is a **wrapper-side** law, never an engine change:
`ChainBlock` holds `kRackDelayModeTrimDb[RackDelay::kNumModes]`
(`ChainBlock.h:1286`) applied through a smoothed gain
(`rackDelayModeTrimGain`, `ChainBlock.h:1308`; `processRackDelayModeTrim`
`:1315`), so engine renders stay digest-pinned while the
chain trims per-mode level.

## De-branded history

The header's provenance history carries **no vendor delay names** — it
points at the "classic rack delay range" and at `WetDelayBuffer.h` + the
notices file (de-branding pass: the former vendor delay names were
genericized in code comments and UI strings alike — brand-free wiki law).

## Tests

**81 TEST declarations** in `test/src/rack_delay_tests.cpp` — all
`RackDelayTest` families (RackDelay + RackDelayMode): golden digest, per-mode isolation,
pairwise distinctness across all 9 modes, bounded/finite at max
drive+feedback, PP click-free/endpoint-exact/constant-power/default-topology/attack
gates (`:2522`, `:2664`, `:2730`, `:2792`), mode clamp+name table
(`kNumModes == 9` pin, `:2508`), and the Smooth restore semantics.
After the 2026-12-12 wave-3 suite split the TapeEcho family lives in
`test/src/tape_echo_tests.cpp` and the JuneChorus families in
`test/src/junechorus_tests.cpp`.
