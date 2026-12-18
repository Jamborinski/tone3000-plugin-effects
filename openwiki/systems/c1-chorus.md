---
type: "Systems"
title: "C-1 Chorus — classic 512-stage BBD chorus ensemble effect block"
description: "The EffectKind::C1Chorus block: a functional model of the classic early-'80s Boss-style CE-1 chorus/ensemble signal path — level-driven preamp soft-clip, pre-emphasis/anti-imaging filtering into a 512-stage-BBD-class modulated fractional delay line (Lagrange-3) and reconstruction LP, the single-intensity-knob law, the eight-mode 2026-12 lineup (Chorus family 0/2/3/4, Vibrato family 1/5/6/7) behind a display-only two-family menu, the vibrato dry-mute gate riding through the pan (keepWet = 1 − spread·gate), the continuous dry-left/wet-right stereo spread knob, five-carrier wiring, the factory Default/Classic/Ensemble/Spin rows, and the 24-test verification battery with per-mode pinned digests (modes 0/1 bit-locked). The Peak meter was removed 2026-12-17 per user ruling (the block carries no meter; the icon's LED dot is artwork only)."
tags: [effects, c1-chorus, chorus, vibrato, bbd, modulation, dsp, mode-wave, presets]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-18T04:49:35.592Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-f3cd32295afbe764312069d6
    resource: repo://plugin/include/effects/c1chorus/C1Chorus.h
  - id: openwiki-source-19f8a1586a6047af686d90f9
    resource: repo://plugin/src/effects/c1chorus/C1Chorus.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-0490e4977561f96691e5608f
    resource: repo://plugin/ui/core/AddMenuCategories.h
  - id: openwiki-source-2901ea56ec500847a7febc71
    resource: repo://plugin/ui/core/AudioIcons.h
  - id: openwiki-source-2cc0983ddb88288e69accf75
    resource: repo://plugin/ui/core/KnobScale.h
  - id: openwiki-source-20c83d572d97ba03f654862b
    resource: repo://plugin/ui/model/ChainState.cpp
  - id: openwiki-source-44f6dfbbe93c22f4f01d2fc3
    resource: repo://plugin/ui/model/ChainState.h
  - id: openwiki-source-91b4ff9757dfba3f149ba6d5
    resource: repo://plugin/ui/testbed/SelfTests.cpp
  - id: openwiki-source-d806f0d9a2546c7efd4d27ac
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-93e87918911a3134726c8ce6
    resource: repo://test/src/c1_chorus_ceiling_tests.cpp
  - id: openwiki-source-21f3e62c2571beacc2a9b026
    resource: repo://test/src/c1_chorus_tests.cpp
  - id: openwiki-source-949fdcdad6535ec560064216
    resource: repo://test/src/node_model_tests.cpp
generated: { by: "worker", at: "2026-12-18T06:34:00.000Z" }
---

# C-1 Chorus — classic 512-stage BBD chorus ensemble effect block

The **33rd EffectKind** (`C1Chorus`, appended at the enum tail after
`AutoWah` — `plugin/include/ChainBlock.h:62`, kind string `"c1Chorus"` at
`:95`/`:130`), landed 2026-12-17 in commit `a5310494`. Engine:
`plugin/include/effects/c1chorus/C1Chorus.h` + `plugin/src/effects/c1chorus/C1Chorus.cpp`
(+ `C1Denormals.hpp`, the per-effect FTZ|DAZ scoped-flush guard). Zero
latency (`latencySamples() == 0`), no engine mix param (the block Mix rides
the standard `params.mix` rail — the bbdChorus pattern).

Three follow-up commits corrected this feature record after it first
landed: **`0b514c17`** removed the Peak meter per user ruling, **`5fc8a22b`**
fixed the vibrato spread dead-ear defect (the `keepWet` law), and
**`61429bf0`** shipped the UI wave (live mode-inactive grey-out, continuous
Spread knob, Gain rename, pedal-panel icon). The **2026-12 eight-mode wave**
(`9bc81a73`, spec spc-1797570028259) then expanded the mode axis from the
Chorus/Vibrato pair to the approved eight-mode lineup behind a display-only
two-family menu. The page below describes the post-wave state.

## Functional architecture

The fixed ticket contract, all four stages in the engine header's own summary
(`C1Chorus.h:26-41`):

1. **Input preamp stage** — the `Gain` dial (display name; the carrier is
   still `c1ChorusLevel` — the Level→Gain rename is display-only,
   `61429bf0`) drives an asymmetrical soft clip:
   drive `1 + kPreDriveMax·level²` (kPreDriveMax 6 → 7× at Gain 1,
   `C1Chorus.cpp:332`), then `tanh(u) + kPreAsym·t²` with kPreAsym 0.22
   (`C1Chorus.cpp:342-343`) — even-order coloration that shifts the transfer
   off odd-symmetry, bounded and foldback-free.
2. **Post-preamp split** — Output A = dry passthrough in the **Chorus
   family** (modes 0/2/3/4), dry **MUTED** in the **Vibrato family** (modes
   1/5/6/7 — the smoothed hard gate, `dryLeg[c] = pre * gateSmooth_`,
   `C1Chorus.cpp:346`); Output B = the wet path.
3. **Wet path** — pre-emphasis one-pole HP (`kPreEmphHz` 150 Hz, LP-complement
   form) + 3rd-order anti-imaging LP (three one-poles, composite −3 dB
   `kAntiImageHz` ≈ 10 kHz, per-pole corner scaled by
   `kThreePoleScale` 0.50984) → **modulated fractional delay line**: total
   delay `3 + 7·depth·lfo01` ms — exactly 3–10 ms at full depth, ~4.75 ms
   center at the factory dial (`C1Chorus.cpp:314-329`, constants
   `kDelayBaseMs`/`kDelaySpanMs` `C1Chorus.h:189-190`); the line is the
   512-stage-BBD-class ensemble heart, read back with **Lagrange-3
   interpolation** (`readDelayCubic`), sized in `prepare()` for the full
   3–10 ms envelope + tap reach so the depth law never reallocates
   (`C1Chorus.h:134-137`, `C1Chorus.cpp:54-67`). **Ensemble (mode 2)** reads
   a second, slightly detuned voice from the SAME modulated line toward the
   head (`readDelayCubic(..., readBase + ensembleSpread_)`,
   `C1Chorus.cpp:371`, mixed at `kEnsembleVoiceGain` 0.7, `:372`); the line
   sizing deliberately does NOT enlarge — a longer line changes the write-head
   rounding and would break the mode-0/1 digest pins (`C1Chorus.cpp:54-61`).
   Wet-only BBD-class coloration: a very low-level odd-order subtractive
   cubic `wet − kColorCubic·wet³` (kColorCubic 0.07, `C1Chorus.cpp:376`) →
   **de-emphasis/reconstruction LP**: two cascaded one-poles, composite
   ≈ 10 kHz (`kReconHz`, `kTwoPoleScale` 0.64359, `C1Chorus.cpp:378-380`).
4. **LFO** — slightly asymmetrical triangle/sine hybrid: an uneven-split
   triangle (rises over `kTriRiseFrac` 0.46 of the cycle) mixed
   `kTriSineMix` 0.55 with a sine (`lfoWave`, `C1Chorus.cpp:224-236`).
   **Phase-continuous**: the phase is integrated per sample and the RATE is
   one-pole-smoothed (τ `kRateTauSec` 20 ms) — intensity moves never jump
   (`C1Chorus.cpp:263-268`, `:257`). Depth (τ 30 ms), level (τ 20 ms), gate
   (τ 5 ms) and spread (τ 30 ms) smooth the same way with per-sample
   coefficients derived from the sample rate in `prepare()`
   (`C1Chorus.cpp:257-261`). The **per-mode modulation source HARD-BRANCHES**
   off this LFO for the four added modes that own a distinct source
   (Warped/Random/Wide/Spin — `C1Chorus.cpp:270-311`); Ensemble and Swell
   reshape the same LFO's drive/read path instead (see the Modes section).

Per-channel output DC blockers (10 Hz, `kDcHz`) remove the preamp asymmetry's
DC term (`C1Chorus.cpp:406-413`).

## The single-intensity-knob law

One control — `Intensity` — scales the **Chorus-family** (modes 0/2/3/4) LFO
**rate (0.5→5 Hz) AND depth together** (`applyParams` else-branch,
`C1Chorus.cpp:213-220`; `kChorusRateMinHz`/`kChorusRateMaxHz`
`C1Chorus.h:200-201`). This is the task-specified product law and a
**deliberate deviation from the reference unit**, which used separate
intensity/rate controls — see Fidelity provenance below.

## Modes: the eight-mode lineup (the save contract)

`enum Mode` carries EIGHT modes, `kNumModes` 8 — append-only, ints never
renumbered; the mode is persisted as `c1ChorusMode` (`C1Chorus.h:63-73`; the
display-name table `modeName()` `:74-83` is display only — the mode INTS are
the save-compat contract). The 2026-12 wave (`9bc81a73`) added modes 2–7 to
the original Chorus/Vibrato pair:

| Mode | Name | Family | Law |
|---|---|---|---|
| 0 | Chorus | Chorus | the reference face: single-intensity-knob law (rate 0.5–5 Hz + depth together), dry passes |
| 1 | Vibrato | Vibrato | `Vib Rate` (0.5–8 Hz) + `Vib Depth` dials; dry hard-gated (the dry-mute law) |
| 2 | Ensemble | Chorus | the Chorus face plus a second, slightly detuned voice read from the SAME modulated line toward the head (`kEnsembleSpreadSamples` 14 samples @48 kHz, mixed at `kEnsembleVoiceGain` 0.7) |
| 3 | Wide | Chorus | per-channel LFO phase offset of a quarter cycle — the right channel's modulation runs 90° ahead |
| 4 | Warped | Chorus | a second LFO at the golden-ratio rate (`kWarpedGoldenRatio` 0.6180339887) summed into the modulation at equal weight (`kWarpedMix` 0.5) — incommensurate rates → non-repeating warble |
| 5 | Spin | Vibrato | per-channel quadrature: sine left / cosine right of the same phase — the image rotates |
| 6 | Swell | Vibrato | half-rate law (`kSwellRateScale` 0.5) + depth floor (`kSwellDepthFloor` 0.55 — the modulation never drops below it; measured floor ratio 0.5507) |
| 7 | Random | Vibrato | seeded xorshift sample-and-hold walk over the LFO period (`kRandomSeed` 0xC15EED07 — FIXED, never time-seeded), one-pole smoothed (`kRandomTauSec` 0.025) so the steps never zipper |

The two **FAMILIES** are the product law: **Chorus family {0, 2, 3, 4}** =
intensity-driven ensemble voices (the dry passes); **Vibrato family {1, 5,
6, 7}** = the `vibRate`/`vibDepth` dials drive the LFO and the dry path is
hard-gated. `C1Chorus::isVibratoFamily()` (`C1Chorus.h:85-88`) is the ONE
spelling — the engine, the grey-out maps and the tests all read it (a new
vibrato-family mode joins by listing it there; append-only).

The mode selects WHICH dials drive the LFO: Chorus family = Intensity
(single-knob law); Vibrato family = `Vib Rate` (`kVibRateMinHz`..
`kVibRateMaxHz` 0.5–8 Hz, `C1Chorus.h:202-203`) + `Vib Depth`
(`applyParams`, `C1Chorus.cpp:199-211`; Swell adds the half-rate scale +
depth floor). **Vibrato dry-mute law**: `gateTarget_ = 0` hard-gates the dry
path for the whole family, smoothed over τ 5 ms (`kGateTauSec`) so mode
switches never click — the repo's task law, not the reference unit's
behavior.

**The per-mode modulation source HARD-BRANCHES** (`C1Chorus.cpp:270-311`):
modes 0/1 never evaluate a later mode's term, so their renders stay
BIT-IDENTICAL (the whole term branches — no mode ever multiplies another's
contribution by zero). That is the proof the eight-mode wave did not move
the mode-0/1 digest pins.

**ZERO entry seeds** — a mode change re-aims smoothed targets only, never
re-seeds a dial. The one exception is Random's sample-and-hold:
`resetModeDynamics()` (`C1Chorus.cpp:172-194`) is NO LONGER empty — it
restarts the xorshift from the FIXED seed, draws the first hold immediately
(the dead-time law) and seeds the one-pole from `lastMod_` so the switch
GLIDES from the live value (phase-continuous entry). Warped's second phase
is deliberately NOT reset (continuity across the switch). Contrast
BbdChorus/JuneChorus, whose reset is empty. `setParamsFromState()` pre-syncs
the mode latch so a restored Vibrato-family state does NOT fire the live
mode edge over saved values (`C1Chorus.h:104-109`; the JuneChorus/BbdChorus
precedent).

**The mode clamp widened** with the wave: `ChainState.cpp:420-422` parses
`c1ChorusMode` into `0..kNumModes-1` (the BbdChorus idiom) — old-world 0/1
load unchanged, and out-of-range ints clamp to the new envelope instead of
silently folding every mode > 1 back into Vibrato (the pre-wave clamp was
`0..1`). `ProcessorState.cpp:1122` clamps the same envelope on load.

**The digest-pin append-only law**: every mode carries a pinned FNV-1a-64
render digest (`kC1DigestCases`, `c1_chorus_tests.cpp:1179-1206`). Modes 0/1
are BIT-LOCKED — `0xa21a69059a378731` (Chorus) / `0x565f78003e196243`
(Vibrato) — unchanged by the wave (the hard-branch law above is the proof);
modes 2–7 APPEND new pins. A pin is never renumbered or re-baselined except
through the sanctioned protocol (explicit approval + commit body). A
compile-time `static_assert` ties the digest table's size to `kNumModes`
(the coverage law — plain C array, no tautological sizing).

**The Family menu (display-only)**: the strip mode button opens a 2-column
family menu — Chorus {0, 2, 3, 4} / Vibrato {1, 5, 6, 7}
(`NodeView.cpp:4896-4920`, the juneChorus/uniMod family layout, the
RackDelay idiom). The category grouping is DISPLAY-ONLY: `makeItem` carries
the true mode int, so the enum order and the save contract never move. The
split IS the engine's `isVibratoFamily` law, pinned by `ModeMenuFamilyWiring`
(`c1_chorus_tests.cpp:1470-1523`). The zero-seed wave means the plain
`setBlockParam` is the whole action — no knob is mirrored on a live mode
switch. The mode blurb table (`NodeView.cpp:379-398`) carries the display
names + blurbs only.

## Stereo spread law (the `keepWet` combine)

`stereoSpread` (0..1 **continuous**, **default 1**): 1 = hard-panned
**dry-LEFT / wet-RIGHT** render on a 2-channel buffer; 0 = summed dry+wet on
both channels. The stereo combine is NOT a plain pan
(`C1Chorus.cpp:394-410`):

```
keepWet = 1 − spreadSmooth_ · gateSmooth_
outL = dryLeg[0] + keepWet · wetLeg[0]
outR = wetLeg[1] + keepWet · dryLeg[1]
```

The dry-mute law **rides through the pan**: where the vibrato gate has
silenced a dry leg, its pan slot fills with the wet instead of going dead.
This is the 2026-12-17 dead-ear fix (`5fc8a22b`): the original combine
(`outL = dryLeg[0] + (1−spread)·wetLeg[0]`) left Vibrato at spread=1 with L
EXACTLY silent (measured RMS 0.000 while R carried the wet at 0.455) —
toggling spread in Vibrato collapsed the volume into one ear. The dry
itself is still fully muted at its source (`dryLeg = pre * gateSmooth_`,
untouched), so the vibrato dry-mute law is preserved.

Law interactions:

- **Chorus is BIT-IDENTICAL**: steady Chorus snaps `gateSmooth_` to exactly
  1.0f (reset law + smoother fixed point), so `keepWet` collapses to
  `1 − spreadSmooth_` exactly — the mode-0 digest pin
  `0xa21a69059a378731` is unchanged, the proof.
- **Spread is behaviorally INERT in the Vibrato family under this law
  (intended)**: with the gate at 0, `keepWet` is 1 regardless of spread — the
  wet rides every pan configuration and the toggle is exact by construction.
  The UI wave (`61429bf0`, extended to the families by `9bc81a73`) therefore
  greys the Spread knob out across the Vibrato family.
- **Rejected alternative** (recorded in `5fc8a22b`): a wet-substitution
  formula was considered and rejected — it double-counts (+6 dB at vibrato
  spread=0) and fails the parity law; the `keepWet` scaling keeps every
  spread position level-correct.

A 1-channel buffer renders summed dry+wet — the spread is a stereo-buffer
behavior; the class has no `setLane` (it is channel-pair aware via
`buffer.getNumChannels()`, `C1Chorus.h:110-113`). The spread ramp smooths
over τ 30 ms. Consequence for tests: L/R-panning blocks must run in MONO
chain mode (`setStereoMode(false)`) — stereo chain mode hands the block 1
channel per lane and the pan dies (the BbdChorus width law).

## Peak meter — REMOVED (2026-12-17 user ruling)

The original feature brief (a5310494) carried a preamp Peak-LED meter;
user decision 2026-12-17 ruled the C-1 block does NOT need it, and
`0b514c17` removed the whole feature cleanly: the engine peak-hold, the
`c1ChorusPeakMeterDb` ChainBlock atomic, the kind-scoped `"peak"` payload
field in `getMeterLevels`, the `MeterLevels` peak field + JSON parse,
`MeterStore::blockPeakId`, the `GrMeter` peak-scale parameterization
(restored to its pre-a5310494 state), the NodeView strip attach/resets, and
the `PeakLedTriggerLaw` test. **The audio path was never fed by the meter**,
so the digest pins were verified unchanged by the removal (mode0
`0xa21a69059a378731`, mode1 `0x3ad7f9bb2233f82a` at that point — the mode1
pin then moved in `5fc8a22b`, see below). The block simply has no meter
now; the pedal-panel icon retains a peak-LED **dot as artwork only**
(`61429bf0`).

## Five-carrier wiring map

A param of this kind must exist in all five places (house law):

1. **ChainItem (UI model)** — six `c1Chorus*` fields with defaults
   0.5/0.5/0.5/0.5/spread 1.0/mode 0 (`ChainState.h:385-390`; the mode
   comment now names the families); `parseItem` missing-key→factory-default
   fallbacks (`ChainState.cpp:407-422`; spread parses as a **continuous
   clamped 0..1 fraction** — the old 0/1 detent quantization was REMOVED with
   the continuous-knob wave, `61429bf0`; the mode clamp widened to
   `0..kNumModes-1` at `:420-422` with the eight-mode wave).
2. **ChainBlock (audio block)** — matching fields + the positional
   `c1ChorusParams()` funnel whose ORDER MUST MATCH `C1Chorus::Params`
   (`ChainBlock.h:1510-1526`; mode appended LAST, `:1515`); the engine member
   at `ChainBlock.h:2192`.
3. **ProcessorChain rows** — row fields (`ProcessorChain.cpp:2081-2084`),
   block→row sync (`:2530-2536`), row→ValueTree params (`:3064-3069`). Insert
   re-arm rides the LEVEL carrier (there is no `c1ChorusMix` param to re-arm,
   `ProcessorChain.cpp:493,548`).
4. **ProcessorState save/load** — `ProcessorState.cpp:490-495` (save) /
   `:1121-1127` (load, clamped; mode clamped to `kNumModes-1` at `:1122`).
5. **setBlockParam string carrier** — the runtime param path every UI
   control drives (e.g. the Spread knob, `NodeView.cpp:3039`); the
   dispatch/prepare arms are `Processor.cpp:1963-1967` (process) and `:899`
   (prepare) — an explicit branch BEFORE the Tremolo fallback, per the
   effects-map dispatch law. The carriers (`c1ChorusLevel`,
   `c1ChorusStereoSpread`) were NOT touched by the UI wave — display label
   and face only.

## UI surfaces

- **Gallery tile (tapA, 5-knob face)** — Gain / Intensity / Vib Depth /
  Vib Rate (0.5–8 Hz face, `scales::c1VibRateHz()`, `KnobScale.h:2171`) /
  Stereo Spread on a **continuous `%` face** (`scales::c1Spread()`,
  `KnobScale.h:2195` — identity 0..1 storage, fraction01 sibling convention;
  `EffectParams.cpp:401-424`; face size 5 at `EffectTile.cpp:327-328`; knob
  order is the position-map contract).
- **Node strip (8 knobs, one row)** — Mix / In / Out trio + the 5 continuous
  dials INCLUDING Spread (`c1ChorusStripSpecs`, `NodeView.cpp:3020-3041`;
  `kMaxKnobs` 8 in the single-row default layout — the delay/tremolo 8-knob
  precedent, `NodeView.cpp:3133-3139`). The tapA On/Off toggle hack is GONE
  (`61429bf0`); the resync path iterates the same table (build/resync/labels
  can't drift).
- **Mode-inactive grey-out (live, FAMILY-based)** — the **Chorus family**
  dims Vib Depth + Vib Rate (Vibrato-family-only dials); the **Vibrato
  family** dims Intensity (the vibRate/vibDepth pair takes over) AND Spread
  (behaviorally inert under the `keepWet` law). The 2026-12 eight-mode wave
  (`9bc81a73`) extended the law from the mode pair to the FAMILIES via
  `C1Chorus::isVibratoFamily` — the one spelling the engine reads. Both
  faces: the node strip (`setEnabled(false)` + `theme::kDisabledOpacity` in
  `refreshModeLine` `NodeView.cpp:2158-2174` + the `rebuildStripKnobs` tail
  `:3420-3438` — the Germanium both-places rule) and the gallery tile
  (`EffectTile` syncKnobs, 0.35 alpha, the overdrive no-tone precedent,
  `EffectTile.cpp:1929-1945`; resyncs live on chain revision).
- **Gain rename (display-only)** — the strip + gallery knob labels and the
  Help text read "Gain"; the carrier `c1ChorusLevel` and the help KEY names
  are unchanged (no state/wiring churn).
- **Mode line + menu** — the active mode name via `C1Chorus::modeName()`
  (`NodeView.cpp:2152-2154`; the `modeTable` entry `:4528-4530`). The mode
  button opens the 2-column **family menu** (Chorus/Vibrato — see the Modes
  section); the mode blurb table (`NodeView.cpp:379-398`) carries the
  display names + blurbs only.
- **Glyph — de-branded classic chorus-ensemble pedal panel** (`61429bf0`):
  `kC1Chorus`/`kC1ChorusNode` redrawn as a pedal-panel silhouette — rounded
  chassis, jack nubs at the top edge, a four-knob faceplate with the
  depth/rate linking bracket, a mono/stereo switch, a peak-LED dot (artwork
  only — there is no meter) and two footswitches; no vendor or product
  marks/lettering. The node variant simplifies to chassis + knob dots +
  bracket + footswitches for ~30px readability. Routed at `AudioIcon.h:101`
  /`:153`/`:213`; palette kind `kKindC1Chorus` reuses the JuneChorus colour
  (`NodeModel.cpp:54`). `AudioIcons.h` is hand-edited per the a5310494
  precedent (research/icons carries no c1Chorus.svg).
- **Add menu** — the 11th Modulation leaf, right after bbdChorus, with a
  dedicated help key `addEffectC1Chorus` (`AddMenuCategories.h:58`,
  `Help.h:106-107`); the UiTestbed inventory pin is `{2, 5, 7, 11, 3, 4, 2}`
  (`SelfTests.cpp:1403`) and the node palette pin 34
  (`node_model_tests.cpp:80-86`, old pin 33 recorded in-test).
- **Help keys** — all five knobs plus the block blurb. The eight-mode wave
  updated the copy: the Add-menu blurb reads "a two-family mode menu
  (Chorus / Vibrato, eight modes in total)"; the Vib Depth / Vib Rate keys
  are "Vibrato-family-only -- inert while a Chorus-family mode is selected";
  the Spread key notes "In the Vibrato-family modes the dry is muted, so the
  spread is inert there" (`Help.cpp:525-532`).

## Factory presets

FOUR rows in `presetFactoryTable("c1Chorus")` (`NodeView.cpp:6065-6102`;
`kC1ChorusPresets` `:6081-6086`, each with `mix` 0.5):

| Row | Mode | Level | Intensity | Vib Depth | Vib Rate | Spread |
|---|---|---|---|---|---|---|
| Default | 0 | 0.50 | 0.50 | 0.5 | 0.50 | 1.0 |
| Classic | 0 | 0.50 | 0.25 | 0.3 | 0.40 | 1.0 |
| Ensemble | 0 | 0.50 | 0.85 | 0.6 | 0.55 | 0.0 |
| Spin | 5 | 0.50 | 0.50 | 0.7 | 0.40 | 1.0 |

The eight-mode wave APPENDED the **Spin** row (mode 5 — the quadrature
vibrato; the dry is muted, so the audition is pure modulated wet). It could
NOT be named "Ensemble" — that name belongs to the mode-0 wash row (the
table comment records the collision). The **Default row == the exact
fresh-insert NSDMI** (byte-exact; the 2026-12-15 default-row law; pinned by
`FactoryDefaultRowMatchesFreshInsert`, `c1_chorus_tests.cpp:1062`), and the
character rows are pairwise-distinct in the 100%-wet audition regime
(`CharacterRowsPairwiseDistinct` `:1119` — Default excluded from the
pairing; Ensemble peaks +1.36 dBFS under the 0.4-amplitude broadband
stimulus). Classic = the subtle ensemble (low intensity, spread ON);
Ensemble = the wide wash (high intensity, spread OFF); Spin = the quadrature
vibrato face. `kC1FactoryRows` (`c1_chorus_tests.cpp:324-337`, `static_assert`
== 4 at `:339`) mirrors the shipped table verbatim; `renderPresetRow`
(`:346+`) drives both law tests and the carrier round-trip.

## Test battery (24 tests)

`test/src/c1_chorus_tests.cpp` (22 tests) + `test/src/c1_chorus_ceiling_tests.cpp`
(2 CPU tests, BENCHMARK tier — registered in `script/test-dsp.sh`), plus two
carrier round-trip tests appended to `test/src/effect_ui_scale_tests.cpp`
(`C1ChorusKnobsWrittenViaUiScaleSurviveResync` `:1558` — loops ALL
`kNumModes`; `C1ChorusFaceEndpointsLandOnStorageExtremes` `:1597`). The
eight-mode wave (`9bc81a73`) grew the battery from 18 to 24 (six new tests:
level parity, decorrelation, Random continuity, Swell law, family-menu
wiring, legacy compat) and re-baselined the CPU cap. Highlights:

- **Render-digest pins** (`ModeGoldenDigestPinned`, `c1_chorus_tests.cpp:1210-1242`;
  `kC1DigestCases` `:1179-1206`): FNV-1a-64 over the interleaved
  (L, R) render — ONE pin per mode, determinism checked first, then the pin.
  Modes 0/1 are BIT-LOCKED: mode0-house-default `0xa21a69059a378731`
  (unchanged since the first pin AND through the meter removal AND through
  the eight-mode wave — the Chorus bit-identical proof) and mode1-vibrato
  `0x565f78003e196243` (the `5fc8a22b` sanctioned re-baseline of the old
  `0x3ad7f9bb2233f82a` silent-left pin — the new pin carries the wet on BOTH
  ears with the dry still muted). Modes 2–7 APPEND: Ensemble
  `0x3796ec832fc3dae7`, Wide `0xef51f66e86baaff1`, Warped `0x910ab21c3f74e654`,
  Spin `0x1a083b1374754290`, Swell `0xa4fef8c8f969c20f`, Random
  `0xa709a35672770c83`. Re-baseline only through the sanctioned protocol —
  explicit approval + commit body. A compile-time `static_assert` ties the
  digest table's size to `kNumModes` (the coverage law — plain C array, no
  tautological sizing; the P2 lesson).
- **Level parity of the new faces** (`LevelParityEnsembleAndWarpedWithin3dB`,
  `:1256-1290`): modes 2 & 4 vs the mode-0 reference at matched params, BOTH
  spread faces, the ±3 dB law on L/R/comb. Measured (this page is the
  sanctioned provenance surface): Ensemble +0.49 dB at spread=0 (L/R/comb)
  and +1.56 dB on the R leg at spread=1 (the dry-mute face), comb +0.49 dB —
  the `kEnsembleVoiceGain` 0.7 trim keeps it inside the cap; Warped ≤0.0014
  dB everywhere (the equal-weight blend is level-neutral by construction).
- **Channel decorrelation of the new faces** (`WideAndSpinDecorrelateChannels`,
  `:1292-1319`): modes 3 & 5 on a mono source at spread=0 must decorrelate
  (`maxAbsDiff` > 1e-3 — measured 1.29 / 1.31) while the mode-0 control stays
  bit-identical (L == R).
- **Random rate-step continuity** (`RandomRateStepIsPhaseContinuous`,
  `:1321-1383`): a live `vibRate` step across the S&H walk must stay
  phase-continuous (second-difference probe, 3× gate).
- **Swell law** (`SwellHalfRateAndDepthFloor`, `:1385-1468`):
  instantaneous-frequency series — the Swell face runs at HALF the Vibrato
  rate (±1 Hz; measured 8.11 → 4.06 Hz) and the depth floor holds (ratio
  dev(dial 0)/dev(dial 1) ∈ [0.35, 0.80] — measured 0.5507 vs the 0.55
  floor); the Vibrato control stays flat at dial 0.
- **Family-menu wiring** (`ModeMenuFamilyWiring`, `:1470-1523`): the shipped
  2-column family table duplicated verbatim — (a) every mode appears exactly
  once, (b) family membership == `isVibratoFamily`, (c) display-name pins,
  (d) the write path at EVERY mode through `setBlockParam` + ChainState
  resync parse.
- **Legacy compatibility** (`LegacyModeZeroOneStatesLoadUnchanged`,
  `:1525-1592`): old-world mode 0/1 parse unchanged; out-of-range ints clamp
  to the new envelope; the full save path is pinned by the bit-identical
  round-trip at BOTH old-world modes.
- **Spread-toggle level parity** (`SpreadToggleLevelParity`, `:989-1060`):
  the no-silent-ear inequality (`min(rmsL, rmsR) > 0.1·max`) in BOTH
  families at BOTH spread ends — the check the dead-ear defect failed — plus
  per-ear spread-toggle RMS parity: Vibrato pinned EXACT (1.0, toggle-inert
  by construction), Chorus pinned at the measured dry+wet comb-sum deltas
  L=1.14782 / R=1.27713 (house measure-then-pin).
- **36 corner extremes** (`CornerExtremesAreFinite`, `:576-625`: 16 global
  corners — 8 modes × all-0/all-1 — + 5 params × 2 extremes × 2 reference
  modes; the `static_assert` == 36 at `:620` is the coverage law).
- **Knob-liveness curve probes** (`:643-667`) — 21 positions (≥ 20 law)
  through the real `setBlockParam` carrier at factory defaults, fresh
  processor per position, BOTH channels measured (a wet-side knob cannot
  move L at spread=1); the mode axis is armed PER KNOB — the vibrato dials
  ride mode=1 (they are inert in the Chorus family BY DESIGN).
- **Block-size invariance** 32..4096 (`BlockSizeInvariance` `:669`); **rate
  lifecycle** 44.1k/48k/96k/192k (`SampleRateLifecycle` `:717`) + the
  vibrato rate-invariance (rateScale) probe (`VibratoRateIsRateInvariant`
  `:765`); **vibrato dry-mute** (`VibratoMutesDry` `:861`); **spread pan
  law** (`StereoSpreadLaw` `:911`); **state round-trip bit-identical**
  (`StateRoundTripIsBitIdentical` `:504`).
- **Sweep**: the all-params sweep's C1Chorus mode axis went 2 → 8
  (`all_params_sweep_tests.cpp:200-215` — all 8 modes pairwise-audible per
  the digest pins; the vibDepth/vibRate companions ride `c1ChorusMode=1`,
  `:322`).
- **CPU**: medians RE-BASELINED for all eight modes (`c1_chorus_ceiling_tests.cpp:47-61`,
  blk128 stereo 48 kHz, 440 Hz @0.2, median-of-3-passes-of-256,
  warm; protocol run twice, the second pinned): Chorus 4.93, Vibrato 4.92,
  Ensemble 6.72, Wide 5.15, Warped 5.29, Spin 4.84, Swell 4.93, Random 4.39
  µs/block — observed span 4.38–6.73 across the two protocol runs. Cap
  `kC1ChorusCeilingUs` **20.5 µs** (3×-worst law: the worst is Ensemble
  6.72 — the second-voice read adds one Lagrange-3 tap per channel per
  sample; 3 × 6.72 = 20.16 → 20.5, rounded past the ~3% run-to-run spread;
  the StudioComp 3×49.87 → 150.0 precedent). Guard `CpuGuardPerMode` `:146`
  skips on the 0.0 placeholder. The reference pair drifted UP from the
  2026-12-17 first-pin run (Chorus 4.42 / Vibrato 4.29 at `7755a1c9`) —
  run-to-run drift across the intervening C-1 lanes, not a code change; the
  re-baseline is on the current tree per house policy.

## Fidelity provenance

**This page (and commit bodies only) is the sanctioned
measurement-provenance surface** — vendor/product/chip names may appear here
and nowhere else; shipped code stays de-branded by house law (2026-12-13):
every code comment describes FUNCTION, never provenance (`C1Chorus.h:6-9`),
and the internal designation is "C-1 Chorus". The `61429bf0` icon obeys the
same law: the pedal-panel silhouette is a layout homage with NO vendor or
product marks/lettering.

The block functionally emulates the classic **early-'80s Boss CE-1**
chorus/ensemble signal path: the preamp staging is TA7136P-class, the
512-stage bucket-brigade delay is MN3002-class clocking, with pre-emphasis
in / de-emphasis out filtering and the CE-1's dry-LEFT / wet-RIGHT output
routing. Verified research sources: the CE-1 service manual
(stompboxelectronics.com, `BOSS-CE1_ServiceNotes.pdf`) and the Archive.org
`boss_CE-1_SCHEMATICS` schematic collection.

**DOCUMENTED CORRECTION (product-law deviation):** the reference unit uses
**SEPARATE intensity/rate controls**; this repo ships the task-specified
**SINGLE-intensity-knob law** (Intensity scales LFO rate 0.5–5 Hz AND depth
together) as a deliberate product decision — recorded here as the rationale,
per the commit body of `a5310494`. Likewise the **vibrato dry-mute** is the
repo's task law (a pure wet-only vibrato face), not a behavior of the
reference unit. The **eight-mode lineup** (`9bc81a73`) is the repo's approved
2026-12 product expansion (spec spc-1797570028259), not a fidelity claim
about the reference unit — the fidelity provenance above covers the original
signal path only.

## Cross-references

- [Effects systems map](effects-map.md) — the kind-registry entry (33 kinds,
  Chorus & modulation family row).
- [Presets & persistence](presets-persistence.md) — the carrier rows,
  missing-key→default backward compat, and the factory table.
- [Quickstart](../quickstart.md) — task routing.
- Family neighbors: [bbd-chorus](bbd-chorus.md) (the save-contract +
  width-law precedent), [june-chorus](june-chorus.md) (mode-edge law
  order), [studio-chorus](studio-chorus.md), [vibrato](vibrato.md) (the
  dedicated pitch-vibrato system — a different thing), 
  [stereo-width-lanes](stereo-width-lanes.md) (shared width laws).