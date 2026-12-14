---
type: "Reference"
title: "Tape Echo"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-14T04:09:27.739Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-14T04:09:27.739Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-b1ce19049c4177b4bbd6b633
    resource: repo://plugin/include/effects/tapeecho/TapeEcho.h
  - id: openwiki-source-a30eb182b4a0f7aa927011d0
    resource: repo://plugin/src/effects/tapeecho/TapeEcho.cpp
  - id: openwiki-source-d806f0d9a2546c7efd4d27ac
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-4edc431062e4a4f432089914
    resource: repo://test/src/tape_echo_tests.cpp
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
TapeEcho** (2ch = mono-chain mode, input averaged and written identically
to both channels, never split; 1ch = stereo lane via `setLane`,
TapeEcho.h:217-219 — the lane picks the L/R share of the panned returns).

The tape spine — 3-LFO wow/flutter (0.05 Hz wow + 0.7 Hz + 4.3 Hz flutter,
weights 0.5714/0.2857/0.1429), tape-speed detune that accumulates per
generation under feedback, the Age-driven feedback-loss LPF (8 kHz →
2.5 kHz), tanh record + feedback saturation, the intensity² regeneration
law reaching 1.2× at max (self-oscillation intentional at the top end,
guarded only by the ±10 isfinite safety clamp), three-head playback at
1×/1.9×/2.75×, random splice dropouts, and the aging-dependent noise bed
(50/60 Hz hum + rumble + hiss) — is **unchanged in every mode**: the
mode wave and the ping-pong toggle ADD on top, they never replace the
spine.

### Treble law (Wave-1: rate-aware, fully reachable)

The treble corner spans **3 kHz → 0.22·sr** — sample-rate aware and
FULLY reachable: `poleCoef(3000.0 + max(0, 0.22·sr − 3000)·treble, sr)`
(TapeEcho.cpp:276-286), while `poleCoef` clamps its input to 0.24·sr
(:15). Pre-fix, the old fixed span (3000 + 40000·treble) rode past that
clamp from treble ~0.19/0.21/0.50 at 44.1/48/96 kHz — at 48k the top
~79% of the knob travel was **bit-dead** (dead above ~21%). Pinned by
`TrebleKnobIsLiveAtEveryStep` (tape_echo_tests.cpp:432 — 25 steps at
44.1k+48k, 8 kHz Goertzel monotone growth).

### Spring return (TapeEcho side)

The `spring` knob drives SpringReverb as a REAL reverb tank:
`sp.mode = kClassic` with `tapeClamps = (spring ≥ 0.5)` and the
real-tank window (`kTapeTankWindowMinSmp/MaxSmp` = 1500/4000 @48k,
applied at TapeEcho.cpp:379-380); the return carries
`kSpringReturnMakeup = 2.0` (TapeEcho.cpp:296-297). The full
integration law, the shared-recipe motivation, and the ClassicTapeClamps
gate live on the [spring-reverb](spring-reverb.md) page.

## Mode wave (2026-12)

`TapeEcho::Mode` (TapeEcho.h:56-83) is an **append-only save contract**
(`tapeEchoMode`, int 0..8, `kNumModes = 9`) replicating the RackDelay
mode-wave pattern ([rack-delay](rack-delay.md) is the pattern source;
the five persistence carriers are documented on
[presets-persistence](presets-persistence.md)):

| # | Name | Family | Law (hard-skipped when inactive) | Entry seed (live edge only) |
|---|------|--------|----------------------------------|------------------------------|
| 0 | Standard | — | the pre-wave law, **bit-identical** (golden digest `0x528B23C4`) | none |
| 1 | Warped | Transport | random-walk wow drift (`kDriftHz = 0.21`, 1024-entry 64-MA organic table) layered at 0.25× wobbleDepth on the 3-LFO sum | wow 1.0, age 1.0, input 0.7 |
| 2 | Doubler | Transport | per-head decorrelation — wow phase offsets (+⅓, +⅔) + ±0.3 % ratio detune | rate 0.65, wow 0.3 (head auto-set REMOVED in tuning round 1 — user routing kept) |
| 3 | Dirty | Transport | driven record path: slope-preserving early-saturating record tanh (`kDirtyRecDrive = 1.5`); feedback law byte-identical to Standard (must not ease self-oscillation) | input 0.9, age 1.0 |
| 4 | Chrome | Character | chrome-knee saturation (knee 1.0/0.8, ceiling 1.6) whole-term swapped into record AND feedback tanh; noise bed halved (`kQuietNoiseBase = 1e-5`) | age 0, noise 0, treble 0.75, wow 0.1 |
| 5 | Spliced | Character | dropout rate ×4 + deeper notches (floor −20 dB) + print-through ghost (0.06 × previous generation pre-echoing on the record write) | age 1.2, noise 0.35, wow 0.4 |
| 6 | Pump | Character | compandor-style slow comp cell (`kPumpHz = 0.8`, `kPumpDepth = 0.35`, downward-only) modulating the feedback gain, click-free per-sample | intensity 0.55, input 0.75 |
| 7 | Clean | Standard | less-modulated tape: wobble depth ×0.35 (`kCleanDepthScale`), noise bed halved, dropouts ×0.25 (`kCleanDropScale`) — whole-term constant swaps | wow 0.1, age 0, noise 0, hum 0, treble 0.65 |
| 8 | Warm | Standard | record-path warmth LPF (`kWarmLpfHz = 6000`) + subtle smoothed S&H grain (`kWarmGrainDepth = 0.06`) | age 1.5, wow 0.45, treble 0.4, noise 0.25, input 0.75 |

Laws that hold for the whole wave:

- **Hard-skip gating:** every mode stage is a whole-term branch swap with
  the ORIGINAL code in the else path — never multiply-by-0. Mode 0 renders
  the pre-wave chain bit-identically (digest-pinned, churn-isolation
  tested).
- **Index 3 was `kBurning` in the pre-ship draft** and is renamed `kDirty`
  at the SAME index — save-safe because nothing ever shipped or persisted
  a `tapeEchoMode` (the append-only law protects saved projects; there are
  none yet). Display names and the UI families (Standard {0,7,8} /
  Transport {1,2,3} / Character {4,5,6}) live only in the `modeName()`
  table and the menu columns — display-only, never the contract.
- **Entry seeds fire on the live mode-change edge only:** `setParams`
  checks `modeChanged` against the `lastMode_` latch (TapeEcho.cpp:218),
  applies `applyEntrySeed` (TapeEcho.h:148-208 — the single source of
  truth, mirrored field-for-field by the ProcessorChain setter), updates
  the latch AFTER the check (:237), and `reset()` re-syncs the latch so a
  cold engine never fires a seed. The restore funnel
  `setParamsFromState` (:420-424) pre-syncs `lastMode_` before
  `setParams`, so state loads and same-mode reselects never fire a seed.
- **Wrapper-side level parity:** `kTapeEchoModeTrimDb`
  (ChainBlock.h:1341-1363) under the surgical law (every entry exactly 0
  or ≤ −3 dB; the shipped table trims only Chrome at −4.0 dB — measured
  raw deltas {0, −0.45, +0.41, −1.91, +3.70, +0.31, −0.09, +0.61, −2.67}
  dB), smoothed at 0.05 s and applied post-engine/pre-mix in
  Processor.cpp:1890-1891 with snap-on-prepare (:803-805). Engine renders
  never see trims, so the digest stays pinned.
- **User-facing naming rule:** tooltips/help blurbs carry no third-party
  product names (Pump describes "a classic compandor-style comp cell").

## Ping-pong toggle (2026-12 — UI-hidden, law intact)

`tapeEchoPingPong` (0/1; engine `Params::pingPong` appended AFTER mode —
positional packer order `[..., width, detune, mode, pingPong]`).
**Status: the PP strip toggle was REMOVED on 2026-12-13** (commit
`e88b6ab0`, product call pending character tuning — the strip is back to
H1/H2/H3/Rev/Sync); the engine law, carriers, save/load, preset keys, and
all PP tests stay intact, and a saved project with PP=1 still bounces.
Defaults stay 0 everywhere.

**The law (post defect-fix, commit `9420f790`):** the ECHO component
routes between hard-L/hard-R per repeat period. Period = the longest
ACTIVE head delay **locked to the actual detuned read rate** (the nominal
cadence slipped +8.1 ms/generation under detune accumulation and parity
skipped at ~gen 30 — the limp bounce; TapeEcho.cpp:493). The flip gain
glides with `kPpGlideMs = 5.0` / `kPpSnapEps = 1e-4` (:59-60) under an
**equal-power cos/sin** law — the as-shipped linear (1-g)/g crossfade
dipped −4.5 dB per flip (the amplitude pumping; wet sum :814-815 vs the
non-PP constant-power pan :819-820). A `ppArmed_` latch **phase-seeds**
the counter to half a period (:506-514) so every flip lands at (k+0.5)T —
in the gap BETWEEN arrivals (flips landing on arrivals swept each note's
attack across both ears, 81-88% split — the chopped/staccato/gated
signature); re-armed by `reset()` (:133/:174), the mode change (:237),
and PP-off. With PP on the echo IGNORES `echoPan` (the bounce IS the side
routing); the reverb return and noise bed keep their pans. **Mono:**
per-period polarity inversion on the feedback WRITE path
(`fb *= ppMonoSign_`, |sign| ≤ 1 so loop gain is unchanged —
:681-683). PP-off is bit-identical (digest-verified); PP is orthogonal to
all 9 modes.

**Measured context findings (round 3 — motivated the product call):** PP
is a MONO-CHAIN-MODE feature — in stereo/dual-lane chain mode each lane
gets a 1ch buffer and no image bounce is possible (0.0 dB interaural).
The dry-dominance trap: the chain mix law is `dry·(1−m) + wet·m²`, so at
the factory mix 0.5 the wet is only 25% — echoes sit −6..−9 dB under the
centred dry and the bounce reads as ≤3 dB image wobble; audition at
mix ≥ 0.75. Character options parked for the re-enable decision
(measured): glide length 10-20 ms; ghost-spread endpoints θ∈[30°,60°]
(−1.2 dB opposite-ear ghost); short-period floor ≥90-120 ms (the ~46 ms
glide settle wobbles below T≈90 ms: dominance 0.898 @ T=40 ms, 0.662 @
T=10 ms); bed/reverb glide-following; echoPan-biased endpoints.

## UI

- **10-knob gallery face** (the mode axis and PP stay OFF the face; all
  0..1 fraction knobs except Age, which stores the 0/1/2 int New/Used/Old
  on the 3-detent `tapeEchoAge` scale); **Noise is the 10th param** and
  rides the node strip on the full tile — the **6-col face has 9 effect
  cells** (`plugin/ui/views/gallery/EffectParams.cpp:172-181`, params
  arrive via `paramsFor()` :69).
- Node strip: tapeEcho rides the **srStrip band family**
  (NodeView.cpp:1628 — shared with springReverb / oceanReverb /
  fetCompressor / studioCompressor / rackDelay / rackreverb). The strip
  carries FIVE toggles — H1 / H2 / H3 / Rev / Sync (button slots
  tapA-tapD + tapeSync, non-inverse, lit at ≥ 0.5;
  NodeView.cpp:2038) — plus the mode-cycle button and the mode line
  leading with `modeName()` (modeTable entry NodeView.cpp:3816;
  per-mode blurbs in the `te[]` table :270). The mode menu shows the
  display-only family columns (Standard / Transport / Character) with the
  true mode int on each item. The **PP toggle came off the strip on
  2026-12-13** (commit `e88b6ab0`, product call pending character tuning)
  — see the ping-pong section.
- **Preset bar:** the tapeEcho branch of `refreshModeLine` reveals the
  four preset buttons itself (:2065-2080 — the shared reveal branch never
  sees it); factory presets Fresh/Vintage + user presets persist via
  `tapeEchoPresets.json` (full contract on
  [presets-persistence](presets-persistence.md)).

## Tests

**32 TEST declarations** in `test/src/tape_echo_tests.cpp` (moved out of
`rack_delay_tests.cpp` in the 2026-12-12 wave-3 suite split):

- Legacy law tests ×9: `TapeEchoDetuneTest` ×4 (default bit-identical,
  right-of-center lengthens the repeat, left-of-center shortens it,
  feedback accumulates detune per generation), `TapeEchoSpringReturnTest`
  ×2 (return audible/decays/live, default tank decays for seconds not
  milliseconds), `TapeEchoToneTest` ×1 (`TrebleKnobIsLiveAtEveryStep`
  :432), `TapeEchoWidthTest` ×1, `TapeEchoNoiseTest` ×1.
- Mode-wave battery `TapeEchoModeTest` ×12 (:600-1147):
  `StandardGoldenDigestPinned` (:600 — the `0x528B23C4` FNV-1a pin),
  `StandardDigestSurvivesModeCycling` (churn isolation),
  `AllModesPairwiseDistinct` (36 pairs, min nrmsd 0.0841),
  `AllModesAreBoundedAndFinite`, `ModeClampAndNames` (kNumModes == 9 pin),
  `ModeEntrySeedFiresOnLiveChangeOnly`,
  `ModeEntrySeedNeverFiresOnRestore`,
  `ModeEntrySeedMirroredThroughCarrier`, `ModeTrimTableIsSurgical`,
  `ModeLevelParityAtFactoryDials` (±3 dB band), `ModeChangeIsClickFree`
  (maxJump gate 0.1511), `FactoryPresetsSeedsApplyAndRender`.
- PP battery `TapeEchoPingPongTest` ×11 (:1372-1856): `OffIsGoldenDigest`,
  `EngineClampsToZeroOne`, `OnMovesStereoSides`,
  `BouncePeriodIsLongestActiveHead`, `FlipIsClickFreeAndBounded`
  (maxJump 0.0960), `MonoInvertsFeedbackWithLoopGainUnchanged`,
  `CarrierRoundTripDefaultsAndClamps`,
  `ModeChangeWithPPStaysClickFreeAndOrthogonal`, plus the defect-fix
  gates `FlipEnergyParityIsConstantPower` (:1663),
  `FlipCadenceLocksToDetunedReadRate` (:1744), and
  `AttackLandsOnSettledEar` (:1856) — each proven to fail on the old law.

**Deterministic-render discipline:** the spring tank is TIME-SEEDED, so
every digest/deterministic render MUST call `fx.reseedSpring(0x5EED1234u)`
first (unseeded renders vary ±1.5 dB). Lesson pinned by the wave: never
parse the same `juce::var` twice into two objects (double-parse
use-after-free corrupted a test tree; fresh tree per parse).
