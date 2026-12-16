---
type: "Reference"
title: "Amp Tremolo — vintage tube-amp tremolo effect"
description: "The AmpTremolo effect block: three vintage tremolo mechanisms (Optical bulb/LDR, Bias-vary tanh, Harmonic dual-band), the shared asymmetric LFO, parameter/smoothing/crossfade laws, depth-0 pass-through rules, UI surfaces, and the test battery."
tags: [effects, tremolo, amp, dsp, lfo, presets]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-15T23:48:46.680Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-6f913a0b436598a64ba8b5e5
    resource: repo://plugin/include/effects/amptremolo/AmpTremolo.h
  - id: openwiki-source-662a719979ab4536c76a7da5
    resource: repo://plugin/ui/core/AudioIcon.h
  - id: openwiki-source-67d1c6a3791e9dfb646b1a31
    resource: repo://plugin/ui/core/CustomIcons.h
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-f1a3664be5a7f8171ca3069a
    resource: repo://test/src/amptremolo_tests.cpp
  - id: openwiki-source-34942db957942a87aa1908e9
    resource: repo://test/src/chain_load_param_restore_tests.cpp
generated: { by: "pi", at: "2026-12-15T23:48:46.680Z" }
---

# Amp Tremolo — vintage tube-amp tremolo effect

`EffectKind::AmpTremolo` (kind string `"ampTremolo"`, appended at the END of
the append-only enum — the persistence law) is a stereo effect block that
models vintage tube-amp tremolo **mechanisms**, not linear amplitude
modulation. The engine is header-only at
`plugin/include/effects/amptremolo/AmpTremolo.h` and follows the repo's
duck-typed engine contract (`prepare(double)` / positional `Params`
aggregate / RT-safe `setParams` / `setLane(int)` /
`process(AudioBuffer<float>&)`), with the Tremolo engine
(`plugin/include/effects/tremolo/Tremolo.h`) as its structural template.

## The shared vintage LFO

One phase-coherent oscillator serves all three styles — never two
free-running LFOs (the Harmonic style uses the inverted copy of the same
wave). A single `phase_` accumulator advances once per sample; phase state
is tracked per channel so `setLane` works, and the stereo phase offset is
**0.0f** by design (authentic amp behavior — vintage tremolos are mono),
pinned by `IdenticalStereoInputStaysMono`.

The wave is a smooth, slightly asymmetric, C¹-continuous warp of a sine
(`kOscAsym = 0.25`, `AmpTremolo.h:84`; warp expression at `:246`) normalized
to exactly `[0,1]` with no hard clipping — research: vintage tremolo
oscillators are "mildly distorted sinusoidal" (Strymon amplifier-tremolo
white paper); the vintage LFO band is ~4–10 Hz.

## Style 0 — Optical (Blackface): bulb/LDR tremolo

Models the neon-bulb + LDR (photocell) optical circuit. Research grounding:
photocell time constants run ~10 ms (CdSe) to ~100–140 ms (CdS) with attack
faster than release; the "rounded-square" chop character of classic
photo-trem comes primarily from the neon lamp's strike threshold (~90 V),
not from LDR smoothness.

Engine law: the unipolar LFO passes through a one-pole envelope smoother
with asymmetric time constants — **attack 12 ms** (`kBlackfaceAttackS =
0.012`, `:88`), **release 50 ms** (`kBlackfaceReleaseS = 0.050`, `:89`) —
then a nonlinear response `std::pow(env, 1.8f)` (`kBlackfacePow`, `:90`),
then gain `1 − depth · shaped` applied per sample with an asymmetric
compare. The neon-strike knee was deliberately NOT modeled (the spec formula
stays dominant); it remains a documented candidate character upgrade.

## Style 1 — Bias (Tweed): bias-vary tremolo

Models bias-modulation of the gain stage: swinging the control-grid/power-tube
DC bias produces both amplitude variation and even-order harmonic grit
(class-A center-point-shift mechanism).

Engine law: a soft-clipping tube stage `tanh(drive · x + bias)` with
**drive 2.0** (`kTweedDrive`, `:98` — modest, so depth peaks push into
gentle saturation rather than hard clipping) and the bias swung by the LFO
scaled by depth: `bias = kTweedBias(1.1) · depth · (2·lfo01 − 1)`
(`:258`). A **per-channel first-order DC blocker at 15 Hz**
(`kTweedDcBlockHz`, `:102`; `r = exp(−2π·15/sr)`, `:144`) follows the
waveshaper so the moving bias offset never reaches the output. A static wet
trim (`kTweedWetTrim = 0.5`, `:100`) cancels the tanh small-signal slope for
cross-style loudness parity — research context: published optical-trem
depth swings ~14–15 dB; `LevelParityAtDefaults` pins styles within 3 dB.

## Style 2 — Harmonic (Brownface): dual-band complementary tremolo

Models the two-band harmonic tremolo circuit (bass + treble driven in
antiphase; Fender silverface/brownface lineage). Research grounding:
measured harmonic-trem HPF corners ≈636 Hz with gentle slopes; per-band
depth ~±9.5 dB at full depth.

Engine law: each channel is split by a phase-coherent
`juce::dsp::LinkwitzRileyFilter` **LR4 @ 600 Hz**
(`kBrownfaceCrossoverHz`, `:104` — center of the 550–650 Hz design window;
JUCE 9's fixed-order TPT dual-output `processSample(ch, in, &lo, &hi)`,
where lo+hi is an exact allpass), with SEPARATE filter instances per
channel. Low band gain `1 − depth·lfo01`, high band gain
`1 − depth·(1 − lfo01)`, bands summed. Each block calls `snapToZero()` on
both crossovers (denormal protection for sample-at-a-time TPT usage).

## The depth-0 pass-through law

At `depth == 0` the output must equal the input (test tolerance 1e-5).
Optical and Bias are exact from sample 1 (Bias blends dry↔shaped by depth,
so the tanh path drops out entirely at depth 0). Harmonic carries a
documented **0.25 s settling window**: its depth-0 state is gated through an
80 ms bypass crossfade (`kBrownfaceBypassS = 0.080`, `:109`) because the
pure band-sum showed ~6 dB crossover cancellation in phasor measurement —
a sanctioned deviation, with the rationale recorded in the test
(`FlatPassThroughAtDepthZero`).

## Parameters, smoothing, and reset laws

Stored parameters (positional `AmpTremolo::Params`, `:159-164`; funnel
mirror law in the param-chain-wiring page):

- `style` int 0..2 (`kNumStyles = 3`, `:75`) — stored values are the
  historical order; the 2026-12-15 rename Blackface/Tweed/Brownface →
  **Optical/Bias/Harmonic** is DISPLAY-ONLY (see "Names" below).
- `rateHz` — REAL Hz, 0.5..12 (`kMinRateHz/kMaxRateHz`, `:70`).
- `depth` — 0..1 (`:71`).
- `outputGainDb` — REAL dB, **±24** (`kMinGainDb/kMaxGainDb`, `:72`) —
  the same window as the block In/Out knobs (the `(norm−0.5)·48` law).

Smoothing (zipper-noise prevention): depth one-pole **10 ms**
(`kDepthRampS`, `:114`), gain one-pole **20 ms** (`kGainRampS`, `:115`);
rate is applied instantly to the phase increment — phase is continuous
across rate steps, so there is no amplitude discontinuity to zip (the
Tremolo precedent). Style switches crossfade over **70 ms** linearly
(`kStyleCrossfadeS`, `:112`) with both paths' states advancing — changing
modes while playing never clicks.

`process()` performs ZERO heap allocations (scalars, table functions, JUCE
TPT `processSample` only). `prepare()` resets every DSP state path (LFO
phase, per-channel envelopes, DC blockers, bypass gates, crossover states,
crossfade mixer, ramp coefficients) but PRESERVES style identity — the
restore funnel pushes params before `prepareBlockForChainRate` runs; see
the param-chain-wiring page for the full law and its boot-restore pin.

## UI surfaces

- **Node strip:** Style rides the generic mode-selector machinery — mode
  line + single-column mode menu via the shared `modeTable`/`openModeMenu`
  (BBD-Chorus pattern), selecting through the existing
  `setBlockParam("ampTremoloStyle", …)` dispatch with NO re-seed (the engine
  crossfades style switches itself). The strip also carries the preset bar
  (five rows at `plugin/ui/views/nodeview/NodeView.cpp:5315-5340`: Default
  0/4.0 Hz/0.50/0 dB — renamed from "Factory" per the 2026-12-15
  Default-row law, values unchanged and == the fresh-insert defaults;
  Slow Chop 0/1.5/0.70/0, Bias Grind 1/5.0/0.85/+3, Harmonic Pulse
  2/8.0/0.60/0, Clean Trem 0/4.0/0.30/−6) — the generic
  preset system's rules (zero-seed rows, style key first, user presets in
  `<appdata>/ampTremoloPresets.json`) live on the presets-persistence page.
- **Gallery tile:** three knobs — row 1 `Mix | Rate | Depth | Gain`, row 2
  `In | — | — | Out` (`numParams_ = 3`; Style left the tile when it became a
  mode selector). Mix defaults to **100%** via the fully-wet kind list
  (param-chain-wiring page).
- **Icon:** its own `kFxAmpTremolo` glyph (`plugin/ui/core/CustomIcons.h` —
  a combo-cab silhouette with three UNEVEN pulse bars, the middle tallest:
  amp + amplitude-pulsation, the uneven bars echoing the optical
  fast-attack/slow-release envelope), wired at all four sites (AudioIcon.h
  gallery/node/nodeKindGlyph + NodeView kindSvg).
- **Knob scales:** `ampTremoloStyle()` is the SINGLE names source (3 detents,
  feeding both mode line and menu); `ampTremoloRate()` is log-skewed over
  0.5–12 Hz; `ampTremoloGain()` uses the signed-face `chorusTone()`
  `(n−0.5)·48` pattern — the face-domain law (every Knob face is normalized
  0..1) with its range pin, documented on the dsp-test-suite page.

## Names law (persistence)

Stored style values are 0/1/2 forever; display names are Optical/Bias/
Harmonic and were once Blackface/Tweed/Brownface — renames touch only
`KnobScale::ampTremoloStyle()` (and the mode blurbs), never the enum, the
Params struct, the saved states, or the engine constants (whose internal
comments keep the historical names linked as "Optical (Blackface)"-style
annotations).

## Test battery

`test/src/amptremolo_tests.cpp` — 8 tests: `FinitenessAcrossExtremes`
(full style × rate × depth × gain matrix at 44.1k/96k, every sample
finite), `MidStreamStyleSwitchIsClickFree`, `TweedDcBlockHoldsMeanNearZero`
(steady audio + silence, 1e-4 mean tolerance, non-vacuous silence guard),
`FlatPassThroughAtDepthZero` (1e-5; Harmonic settling window),
`StylesAreDistinctAtDefaults` (no-op-engine catcher), `LevelParityAtDefaults`
(≤3 dB), `IdenticalStereoInputStaysMono`, and
`FactoryPresetSeedsApplyAndRender` (the preset law test — its private row
copy was renamed in lockstep with the 2026-12-15 Default-row law: the row
string is now "Default" while the test function name stays, and the
in-test assertion "Default row must equal the engine defaults at style 0"
(`amptremolo_tests.cpp:377`) still passes). Companions:
`AmpTremoloGainScale.FullRangeAcrossTheKnobFace`
(`test/src/effect_ui_scale_tests.cpp`), `T3K_SWEEP_KIND_TEST(AmpTremolo)`
(mode-axis KindSpec), and the chain-load boot-restore pair (params +
style identity). Full inventory and the pin philosophy: dsp-test-suite page.

## Research provenance

Optical time constants and the neon-strike mechanism: Effectrode
Delta-Trem in-depth; Strymon amplifier-tremolo white paper. Harmonic-trem
crossover measurements (~636 Hz HPF, ±9.5 dB/band): TDPri "Exploring
Fender's Harmonic Tremolo" thread; Squelchy H-TREM module page. LDR
response nonlinearity (log-log power law): Marinho et al. 2019 (EJPT).
Level-parity context: published optical depth ~14–15 dB (McPherson amp
measurements); dry/wet gain-matching practice: Vector DSP.
