---
type: "Reference"
title: "Quickstart"
description: "Build, run, test, and ship entry points for TONE 3000 — with this machine's constraints and the per-system task-routing map."
tags: [quickstart, build, test, ship, routing]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-21T01:36:00.016Z
sources:
  - id: openwiki-source-5f5b95b3d6a215fa02ceb945
    resource: repo://.env.example
  - id: openwiki-source-fb4bfa6c09fbf21185eb72ea
    resource: repo://.github/workflows/dsp-ci.yml
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-23775c3de52f3ab95a13cb8b
    resource: repo://README.md
  - id: openwiki-source-fbe20d668cd183c9fb53adb2
    resource: repo://script/test-dsp.sh
  - id: openwiki-source-2e86156505dd09c0183e033d
    resource: repo://script/win-standalone.sh
generated: { by: "pi", at: "2026-12-21T01:36:00.016Z" }
---

# Quickstart

Build, run, test, and ship entry points — with this machine's constraints.

## Identity (one paragraph)

TONE 3000 is a **JUCE-based guitar/bass plugin** (VST3 / AU / CLAP / LV2 /
Standalone) that loads **Neural Amp Modeler (NAM) captures** and **IRs**
alongside a built-in effects suite (**36 EffectKinds**,
`plugin/include/ChainBlock.h:65` — EpTape appended 2026-12-20, after
AmpSpring the same day, which followed Stress8 2026-12-18, which followed
C1Chorus the day before; earlier growth:
35 with AmpSpring, 34 with Stress8, 33 with C1Chorus, 32 with
AutoWah, 31 with Phaser, 28 with AmpTremolo, 25 with Imperator, Timotheos,
and EchoBoost) with a native
JUCE UI. Attributions for
third-party code ship in `THIRD-PARTY-NOTICES.md`.

## Navigate

- **`/openwiki/quickstart.md`** — this page.
- **`/openwiki/architecture/`** — audio-path, param-chain-wiring (+ index).
- **`/openwiki/build-and-ops/`** — dsp-test-suite, ui-testbed,
  windows-release (+ index).
- **`/openwiki/systems/`** — every effect kind, the UI pages, and the
  cross-cutting law pages (effects-map, effects-invariants,
  stereo-width-lanes, presets-persistence, cloud-services). **Spring
  questions start at spring-reverb** (the 4-mode SpringReverb system);
  the reverb-family overview lives on reverb-families. **Vintage Spring
  questions start at vintage-spring** (the model-based stereo spring-tank
  DSP — 8 tank characters × 5 preamp voices × 3 mix modes, a bipolar Dwell
  input, and a user drift modulator); the second spring block alongside
  spring-reverb. **Ocean
  questions start at ocean-reverb** (the six-mode system — Hall/Tape/
  Gated/Shimmer/Surf/Swell (display names; enums kSpringBed/kTankBed and
  indices 4/5 unchanged) — on a 16-line Hadamard FDN wash;
  one factory preset per mode, plus the leading Default row). **Amp Tremolo
  questions start at amp-tremolo** (the three-style vintage tube-amp
  tremolo system — Optical bulb/LDR / Bias-vary tanh / Harmonic dual-band
  (the display names; the stored style ints keep the historical
  Blackface/Tweed/Brownface annotations in engine comments); engine DSP, LFO laws, depth-0 pass-through, and style
  crossfade); its kind-registry entry lives on effects-map, its preset
  wiring and the preset-bar reveal law on presets-persistence +
  ui/node-view, NAM/IR local-load routing guards on nam-amp-tone, and its
  testbed pins / gate coverage on ui-testbed. **Vibrato questions start at
  vibrato** (the four-mode dedicated pitch-vibrato system — Classic/Tape/
  Modern/Random wet-only delay-line engine, capped 0.9 feedback, fixed-seed
  PRNGs, no-trim level law); its kind-registry entry lives on effects-map,
  its preset branch and the preset-bar reveal law on
  presets-persistence + ui/node-view, and the mode-wave contract it rides
  on effects-invariants. **Phaser questions start at phaser** (the
  four-mode allpass-chain phaser system — Classic/Deep/Modern/Drift,
  bipolar feedback with noon = purest notches, exponential log sweep,
  control-rate coefficient rebuild + slew-limited glide (no τ in the loop
  feed), stability envelope with measured proofs; wet-only, fresh inserts
  100% wet); its kind-registry entry lives on effects-map, its Default+6
  preset table on presets-persistence, and the mode-wave contract it rides
  on effects-invariants. **AutoWah questions start at autowah** (the
  four-mode envelope filter — Vowel/Throat/Quack/Swell × Up/Down, Cytomic
  TPT SVF behind a 150 Hz detector high-pass, the LOG sensitivity drive law
  that replaced the dead linear drive, Quack default + fresh inserts 100%
  wet, CycleToggle direction with the preset-bar shift); its kind-registry
  entry lives on effects-map, its Default+5 preset table on
  presets-persistence, and the mode-wave contract it rides on
  effects-invariants. **C-1 Chorus questions start at c1-chorus** (the
classic 512-stage BBD chorus ensemble — the 2026-12 eight-mode lineup
(Chorus 0/2/3/4, Vibrato 1/5/6/7) behind a display-only two-family menu, the
single-intensity-knob law, vibrato dry-mute, hard dry-left/wet-right
spread, continuous Spread knob; its kind-registry entry lives on effects-map, its
carrier rows + backward-compat defaults and the factory Default/
Classic/Ensemble/Spin rows on presets-persistence). **Stress-8 questions
start at stress-8** (the dual-axis dynamics compressor — six oversampled
color modes × five dynamics laws, eight detector shapes under one Detector
detent knob, tunable HPF + 3-band post EQ, unity-at-defaults drive law, 7-row
factory preset set; its kind-registry entry lives on effects-map, the GR
meter / latency wiring on the stress-8 page's metering section). **EP Tape
questions start at ep-tape** (the stereo tape echo — two-transport
MAIN/AUX tape-delay engine: tape preamp Early/Late, fractional multi-head
delay line 1/1.9/2.75 with phase-offset ensemble, varispeed wobble,
sound-on-sound loop, ducking, hum/noise bed, AGE wear; three modes Echo /
Off / SoundOnSound; distinct from the older TapeEcho block — its
kind-registry entry lives on effects-map). **Preset-selector questions** — including the
  2026-12-15 Default-row law (every selector kind's first "Default" row ==
  exact fresh-insert NSDMI), the Factory/Standard/Fresh renames, the
  rackDelay/studioreverb reachability repairs, and the rackReverb vint
  determinism ruling — start at presets-persistence. Note: UniMod's internal "Vibrato" mode (index 1)
  is a different thing — that lives on uni-mod. The NAM/amp
  block has two dedicated pages: **nam-amp-tone** (capture loading,
  baked-latency & polarity compensation, load robustness, power-tone law)
  and **amphead-tonestack** (closed-form circuit models, noon-relative
  ratio fitting, exact-factor stripping, stability gates, raw fallback,
  noon transparency, direction guard).

## Build

```bash
cmake -B build && cmake --build build --parallel 12
```

**Machine law: never bare `-j`/`-j32`** — 32× cc1plus on JUCE-class code
OOM-kills the cgroup. `script/win-standalone.sh` caps itself at `-j12` by
default (override with `T3K_BUILD_PARALLEL`, e.g. a bigger CI box) — the
old `taskset -c 0-11` nproc-shim workaround is retired.

## Test

```bash
./script/test-dsp.sh                   # DEFAULT: full functional suite minus
                                       # BENCHMARK/KNOWN-BAD tiers — expect
                                       # EXACTLY 0 failures (green baseline);
                                       # sharded (auto = 6, --jobs N)
BENCHMARK_TESTS=1 ./script/test-dsp.sh # opt-in benchmark tier
```

Filtered targeted runs stay sequential; wrap long runs in `timeout` and keep
filters tight (never the unfiltered suite during active development).
Suite layout note (2026-12-12 wave-3 split): TapeEcho tests live in
`test/src/tape_echo_tests.cpp`, JuneChorus in
`test/src/junechorus_tests.cpp` (`rack_delay_tests.cpp` keeps only the
RackDelay family); Vibrato's 34-test battery lives in
`test/src/vibrato_tests.cpp`; Phaser's 36-test battery (7 suites, +
PhaserRateScale in effect_ui_scale_tests.cpp) lives in
`test/src/phaser_tests.cpp`; AutoWah's 40-test battery (7 suites in
autowah_tests.cpp + AutoWahSkewedFaces in effect_ui_scale_tests.cpp) lives
in `test/src/autowah_tests.cpp`. CI excludes the BENCHMARK tier by name (the
`dsp-ci.yml` EXCL pattern — `script/test-dsp.sh` `BENCHMARK_TESTS` is the
single source of truth), so bench ceilings never redden the PR gate.
UI testbed: `xvfb-run` + `UiTestbed --selftest` / `TileShot --dump
--size` (goldens need human re-approval).

## Ship

Windows standalone: the `generate-windows-build-and-host-via-lan` flow —
build into `dist-win/TONE3000-win-<ts>/`, host `dist-win/` over the LAN
(fixed port 8799, detached `python http.server`, pid file — **never kill
an existing listener**), verify with curl, hand the direct exe link.
`.env.example` carries the cloud/staging vars (`T3K_PUBLISHABLE_KEY`
required, `T3K_API_DOMAIN`, `T3K_UPDATE_NOTICE` off; Windows staging
`T3K_TOOLCHAIN`, `T3K_SIGN*` off).
