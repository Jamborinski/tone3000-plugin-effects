---
type: "System"
title: "EP Tape"
description: "The EP Tape stereo tape-echo effect: a two-transport (MAIN/AUX) tape-delay engine with a tape preamp stage, fractional multi-head delay line, varispeed wobble, sound-on-sound loop, ducking and hum/noise bed."
tags: [eptape, tape-echo, delay, effects, dsp]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-21T06:20:30.319Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-9b7dbfaee199654bc5e74661
    resource: repo://plugin/include/effects/eptape/EpTapeDSP.h
  - id: openwiki-source-2e2cfd5107bb07a7fcace0bc
    resource: repo://plugin/include/effects/eptape/EpTapeRanges.h
  - id: openwiki-source-9db8ce7bdfc42d195ba2ff58
    resource: repo://plugin/src/effects/eptape/EpTapeDSP.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-0490e4977561f96691e5608f
    resource: repo://plugin/ui/core/AddMenuCategories.h
  - id: openwiki-source-2cc0983ddb88288e69accf75
    resource: repo://plugin/ui/core/KnobScale.h
  - id: openwiki-source-91b4ff9757dfba3f149ba6d5
    resource: repo://plugin/ui/testbed/SelfTests.cpp
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-c181f978df7f65c97221e13e
    resource: repo://test/src/all_params_sweep_tests.cpp
  - id: openwiki-source-34942db957942a87aa1908e9
    resource: repo://test/src/chain_load_param_restore_tests.cpp
  - id: openwiki-source-6caf4824b4a9ad64edc14c71
    resource: repo://test/src/eptape_tests.cpp
generated: { by: "unknown", at: "2026-12-21T06:20:30.319Z" }
---

# EP Tape

**EP Tape** (`EffectKind::EpTape`, kind string `"eptape"`, display name
"EP Tape") is the stereo tape-echo effect added 2026-12-20 — the 36th and
current tail of the EffectKind enum. It is distinct from the older
TapeEcho block ([tape-echo](tape-echo.md)): a different engine
(`effects/eptape/` vs `effects/tapeecho/`), a different parameter pack
(`epTape*` vs `tapeEcho*`), and both live side by side.

## Engine

`plugin/include/effects/eptape/EpTapeDSP.h` + `EpTapeRanges.h`,
implementation `plugin/src/effects/eptape/EpTapeDSP.cpp`. A
**two-transport** design: MAIN echoes input-L, AUX echoes input-R (in mono
only MAIN runs); each mechanism carries its own preamp, tape ring,
transport kernel and feedback state. Signal path per transport:

1. **TapePreamp** — the record-stage colour, NINE characters (the
   `preampType` axis, append-only): **Early** (~2.2 kHz pre-emphasis lift into an
   asymmetric soft-clip) or **Late** (darker, gentler symmetric
   saturation) — the two legacy characters, bit-exact — plus the appended
   **FET / Tube / Clean / Grit / Modern / Fat / Air** (`kEpPreampVoicings`
   calibration rows in `EpTapeRanges.h`). A DC blocker precedes everything; the output passes a
   fixed −5 dB loop-capture stage and the RECORD write gain through a
   ~0.5 ms capture smoother into the tape ring.
2. **TapeDelayLine** — one power-of-two circular ring per mechanism, read
   at fractional positions (linear interpolation) behind per-head
   one-pole read-pointer smoothers (the head-gap glide, ~20 ms): click-free
   on every delay/speed move. **Up to 3 playback heads share one write**:
   H1 reads the base delay law, H2/H3 are fixed multipliers of it
   (`kEpHeadMult = {1.0, 1.9, 2.75}`, `EpTapeRanges.h:242`); each head
   toggles by 0/1 routing. The wet output is the UNWEIGHTED head sum; the
   sum feeding the feedback path is normalized by the active-head count
   (the head-count loop-gain law, `derivedHeadNorm() = 1/N` — exactly 1.0
   with one head, so the factory H1-alone default is bit-identical to the
   pre-heads engine).
3. **Transport kernel** — varispeed wobble (a slow wow + fast flutter LFO
   on the read rate; VARISPEED maps 3..15 IPS, factory 6.2) plus a phase
   counter that wraps on `kEpPhaseCapSamples = 10000` and re-seeds the AGE
   jitter pair on every wrap (AGE = 100 % is freshly aligned: jitter and
   wobble depth scale to zero — a clean tape does not wobble). The WOW knob
   scales the wear-wobble law only; the FLUTTER knob adds a separate
   8 Hz-sine + lowpassed-LCG-noise read-path shimmer layer (0 = off,
   0.25 factory). Each head's wear-wobble sine carries a fixed phase
   offset (`kEpHeadWowPhaseOff`) — what makes the heads ensemble.
4. **Feedback loop** — the read returns through an in-loop bandpass and a
   tape-saturation stage, scaled by the SUSTAIN law (feedback 0..10 on the
   engine axis; self-oscillation lands near 5 at the factory record level),
   times the per-mode `loopGainScale` from the mode's `kEpModeVoicings` row.
   Since the 9×9 expansion wave the loop also carries a per-mode **`loopLpHz`
   one-pole HF-loss corner** (`EpTapeDSP.cpp`): every lap loses its top, so
   high-gain character modes decay dark instead of ringing. `loopLpHz == 0`
   (every legacy row + Studio/Vintage/Worn/Slap) leaves the loop
   bit-identical. A hard safety clip inside the loop and a NaN guard (`guard()`:
   non-finite state words forced to zero) on every feedback state word —
   bounded feedback by law.
5. **Tone bank** — per channel: bass shelf (−15..+15 dB @ 100 Hz), mid
   peaking bell (−12..+12 dB; at 0 dB the DF-I coefficients reduce to the
   exact passthrough set — centre = transparent), treble shelf
   (−15..+15 dB @ 3.3 kHz), then the pan cross-matrix (MAIN → L-biased + R
   cross leg, AUX → R-biased + L cross).
6. **Sound-on-sound stage (mode 2)** — a second ~20 s stereo loop buffer
   (ring capacity the next power of two strictly above the loop length L);
   the wet return writes in, read passes attenuate ~1 dB per loop
   (`sosLoopGain_`) and REPLACE the wet.
7. **Output chain** — engine wet/dry mix (2-pole smoothed), IN/OUT trims
   (±48 dB, smoothed), hum/noise bed injection (NOISE > 0: 60 Hz hum table
   + ~1 s lowpassed tape hiss), then out. ECHO VOLUME ≤ 0.001 gates the wet
   path (dry-only direct). A momentary ERASE (`erase()`) zero-fills the
   rings + loop buffer.

**Ducking**: one detector for the pair — an envelope follower on the dry
input whose curve `(16^d − 1)/15` (capped 0.33) pulls the wet down under a
hot input by the DUCKING amount and scales an envelope-driven feedback
injection term.

## Modes and axes (the save contract)

Ten echo-mode ints (`kEpNumModes = 10`, append-only; `epModeName()`): the
three legacy TOPOLOGIES (ints 0–2 never move) plus seven appended CHARACTER
voicings (ints 3–9, all Echo topology):

- **0 Echo** — the classic single-echo tape delay (SUSTAIN active).
- **1 Off** — the delay out of the circuit: preamp + tape colour only; the
  rings drain (record write gated off).
- **2 SoundOnSound** — the looping tape-recorder topology; SUSTAIN is NOT
  operative (the loop runs at its ring gain). Hidden from the UI selectors;
  a legacy project saved in it still loads.
- **3 Studio / 4 Vintage / 5 Worn / 6 Slap / 7 Dub / 8 Cosmic / 9 Punch** —
  character voicings, each a `kEpModeVoicings` row (tone-bank tilt, wear
  wobble, noise bed, feedback law, wet trim, `loopGainScale`, `loopLpHz`)
  applied over the EXISTING mechanisms only — no new DSP blocks. Punch is
  the mid-forward / snappy / tight-decay row `{0, +2.5 mid, 0, +0.25, 0.4,
  0.4, 0, 0.95, −2.50, 1500}`. The oscillation-audit retune moved Dub
  `loopGainScale` 2.2 → 1.15 + 500 Hz in-loop loss and Cosmic 1.5 → 1.05 +
  650 Hz: the pre-retune rows self-oscillated at rest; the retune bounds
  every mode at the factory point (pinned by `OscillationAuditBoundedAtFactory`,
  swept 80 Hz..15.5 kHz).

A TOPOLOGY transition re-inits both transport kernels and snaps the wet mix
smoother onto its target (no ramp across a topology change); between two
character modes the re-init law does NOT fire (`epModeIsCharacter`). Nine
preamp characters (`preampType`: 0 Early / 1 Late legacy + appended FET /
Tube / Clean / Grit / Modern / Fat / Air, `kEpPreampVoicings`). Factory
defaults: mode Echo, preamp Early, delay 270 ms, sustain face 0.30, record
0.707 (−3 dB), varispeed 6.2 IPS.

The `Params` aggregate is POSITIONAL — the field order is the save
contract; `ChainBlock::epTape*` fields, the ProcessorChain state places and
the ProcessorState restore mirror it exactly (the 18-carrier positional
pack; reorder = corrupt). Every 0..1 face → real-unit law lives in
`EpTapeRanges.h` (the `kEp*` `EpParamRange` table) so engine, processor
state and UI readouts can never drift; `KnobScale.h` static_asserts the
table.

## Threading and latency

The AmpSpringDSP contract: `prepare()` arms the engine and does ALL
allocation (tape rings, SOS loop rings, hum/noise tables); `setParams()`
runs on the message thread under the chain mutex; `process()` allocates
nothing and takes no locks. Every coefficient is recomputed from the sample
rate in prepare/setParams — fully sample-rate independent. **Latency 0**:
every stage is a causal streaming read (the echo time is an artistic delay,
not engine latency); the prepare/latency arm rides at
`Processor.cpp:541` and the process dispatch at `Processor.cpp:2012`.

## Wiring

- `plugin/include/ChainBlock.h` — `EffectKind::EpTape` tail entry
  (`:65`), kind strings both directions (`:101`/`:139`), the `epTape*`
  block fields (`:1644+`, defaults from the `eptape::` faces), engine
  instance.
- `plugin/src/ProcessorChain.cpp` — default seeding must match
  ChainBlock.h + EpTapeDSP.h (house quiet/unity rule, `:2151`), the
  post-splice re-arm preserves `epTapeRecord` (`:574`), the 18-carrier
  serialization.
- `plugin/src/ProcessorState.cpp` — the 18-carrier restore pack
  (`:544`, `:1272`).
- UI: gallery tile 8-col face (`epTapeFull` branch, `EffectTile.cpp:3349`),
  header mode combo (skips ONLY int 2 SoundOnSound; lists the 9 visible
  modes) + preamp popup (all 9 characters), `EffectTile.cpp:1346+`),
  node-strip specs (`eptapeStripSpecs`,
  `NodeView.cpp:3432` — the MODE + PREAMP axes ride the two-column header
  mode menu, with per-mode/per-voicing blurbs),
  palette kind `kKindEpTape` (`NodeModel.cpp:26`), Add-menu Delays leaf
  with dedicated help key `addEffectEpTape` (`AddMenuCategories.h:44`,
  `Help.cpp:581`), KnobScale display laws (`KnobScale.h:425+`; the axis
  static_assert now pins `kEpNumModes == 10 && kEpNumPreampTypes == 9`),
  13 factory preset rows (`kEpTapePresets`, `NodeView.cpp:7354+` — the
  legacy Default/Slap/Dub/Loop/Worn/Colour six + one appended row per
  character mode, zero-seed law), tile icon
  + `goldens/eptape.png` golden.

## Tests and gates

- `test/src/eptape_tests.cpp` — 33 behavioral tests (`EpTapeTest.*`):
  control-law tables, unity-at-defaults per mode, mode-switch level
  matching, preamp-switch level matching, bounded factory feedback,
  pairwise-distinct modes, echo onset vs derived delay, varispeed scaling,
  self-oscillation bounded, SOS per-lap decay + accumulation, no-allocation
  in process, choice clamping, non-finite input guard, zero latency,
  chunking invariance, meters, erase, per-mode wet-leg response, mid-bell
  centre transparency, wow/flutter laws, head carrier defaults, head
  multipliers, head routing, plus the expansion-wave guards
  `AppendOnlyAxesKeepTheLegacyEntries` (legacy entries + engine behavior
  bit-exact), `PunchIsMidForwardVersusEcho`, and
  `OscillationAuditBoundedAtFactory` (per-mode boundedness swept
  80 Hz..15.5 kHz, incl. the Punch arm).
- Gate pins: `all_params_sweep_tests.cpp` (`T3K_SWEEP_KIND_TEST(EpTape)`,
  mode axis 10 × preamp axis 9 — modeCount/toggleCount 10/9),
  `node_model_tests.cpp`
  (palette pin 37, `eptape` in Delays, `:90`/`:100`),
  `SelfTests.cpp` inventory pins `{2, 6, 8, 11, 4, 4, 2}` total 37
  (`:1404`/`:1428`/`:1469`),
  `chain_load_param_restore_tests.cpp` (`EpTapeAxisCarriersRoundTrip` — a
  non-default Dub mode + Modern preamp survive save → restore bit-exact),
  `preset_tests.cpp`.

## Invariants

- WET ONLY inside the engine: `process()` replaces the buffer with the wet
  sum; the block-level Mix owns the dry blend (the tape-delay precedent);
  the engine's own MIX param is a state carrier only (the engine pins fully
  wet).
- Feedback is bounded by law (in-loop clip + NaN guard + the per-mode
  `loopGainScale`/`loopLpHz` retune), never NaN/Inf; the factory-point
  boundedness of every mode is pinned by `OscillationAuditBoundedAtFactory`.
- Mode/preamp ints are append-only save axes (0–2 modes and 0–1 preamps
  never move; the legacy rows are bit-exact); the Params field order is
  the save contract.
- H1-alone factory default is bit-identical to the pre-heads engine
  (headNorm == 1.0).
- Zero latency; no allocation and no locks in `process()`.
