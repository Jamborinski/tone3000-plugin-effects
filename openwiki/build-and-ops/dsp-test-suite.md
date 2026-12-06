---
type: build-and-ops
title: DSP test suite (DspTests)
description: The GoogleTest suite under test/ that compiles the real plugin sources against shipped fixtures — the canonical ./script/test-dsp.sh loop, the gtest silent-0 comma-filter trap, the a2-amp / cab-ir / reverb-ir fixture set, the standing baseline-failure set with its flake-triage rule, and the GUI-exclusion fact that shapes UI-fix proof standards.
tags: [testing, dsp-tests, googletest, fixtures, script]
sources:
  - id: openwiki-source-6c72f2be6bf89ccc6f2c645f
    resource: repo://docs/tickets/juce-e2e-suite-draft.md
  - id: openwiki-source-c80500302f4c953f647993ed
    resource: repo://docs/tickets/plate-dat-rebuild-draft.md
  - id: openwiki-source-5186bd24a441e7b192a3ced3
    resource: repo://plugin/src/effects/rackreverb/RackReverb.cpp
  - id: openwiki-source-2967745298cd95aee61b0fdb
    resource: repo://plugin/src/effects/studio_delay/StudioDelay.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-3f6e8a6ed2edd60ef99f8565
    resource: repo://plugin/ui/testbed/CMakeLists.txt
  - id: openwiki-source-b5b2a6c9978bb54fa1923b60
    resource: repo://plugin/ui/testbed/e2e/conv-strip.js
  - id: openwiki-source-face5087f131b3d99de9f7e7
    resource: repo://plugin/ui/testbed/e2e/node-drag.js
  - id: openwiki-source-5ce252cfdcd91a240c635a5e
    resource: repo://plugin/ui/testbed/NodeViewE2E.cpp
  - id: openwiki-source-91b4ff9757dfba3f149ba6d5
    resource: repo://plugin/ui/testbed/SelfTests.cpp
  - id: openwiki-source-ddbfab857e6d7cadc2cf06f7
    resource: repo://plugin/ui/testbed/TileShot.cpp
  - id: openwiki-source-6879ab46df7ba08919406407
    resource: repo://plugin/ui/widgets/ContextMenu.cpp
  - id: openwiki-source-00540617e3b1abc188cb598f
    resource: repo://script/build-testbed.sh
  - id: openwiki-source-fbe20d668cd183c9fb53adb2
    resource: repo://script/test-dsp.sh
  - id: openwiki-source-c449bcbfb9687867fec13167
    resource: repo://script/tileshot-batch.sh
  - id: openwiki-source-4b8e7dce368774e92d99ea30
    resource: repo://test/CMakeLists.txt
  - id: openwiki-source-c181f978df7f65c97221e13e
    resource: repo://test/src/all_params_sweep_tests.cpp
  - id: openwiki-source-323fe87bd1df0bede6a732eb
    resource: repo://test/src/convolution_reverb_tests.cpp
  - id: openwiki-source-9122ffeb8c7fc8e2457955ce
    resource: repo://test/src/effect_tests.cpp
  - id: openwiki-source-a95d9a96cf87c30a610c9c3b
    resource: repo://test/src/processor_tests.cpp
  - id: openwiki-source-e978ad510517ea8df9f682c9
    resource: repo://test/src/rack_reverb_tests.cpp
  - id: openwiki-source-eb6e55b68712208f16dad484
    resource: repo://test/src/reverb_ceiling_p0_tests.cpp
  - id: openwiki-source-b821a1ed01429c1ecf769165
    resource: repo://test/src/reverb_mix_parity_tests.cpp
  - id: openwiki-source-cbee6d7a85a49f4ea2d7a315
    resource: repo://test/src/reverb_quality_p1_tests.cpp
  - id: openwiki-source-7d12488e442d24bacbfd43bf
    resource: repo://test/src/studio_delay_sonic_probe.cpp
  - id: openwiki-source-55bd89f0f26c0e7600b5552b
    resource: repo://test/src/uni_mod_drama_probe.cpp
  - id: openwiki-source-e64abcf08d0a00570997e629
    resource: repo://test/src/uni_mod_tests.cpp
generated: { by: "pi", at: "2026-12-05T23:52:38.436Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-05T23:52:38.436Z
---

# DSP test suite (DspTests)

TONE3000's DSP correctness lives in the GoogleTest suite
(`test/`), built as the `DspTests` target. It is the fast iteration loop for
every audio-side change — GUI sources are **not** compiled here (see the
real-source rule below and `/openwiki/systems/ui/`).

## Running it

The canonical entry point:

```bash
./script/test-dsp.sh                 # configure-if-needed → build --target DspTests → exec
./script/test-dsp.sh 'DelayTest.*'   # …with a gtest filter
```

`script/test-dsp.sh` is the whole recipe: configure the build directory if it
does not exist, `cmake --build ... --target DspTests`, then exec the
`DspTests` binary (with the staged-toolchain `LD_LIBRARY_PATH`) passing any
filter argument through.

You can also run the binary directly:

```bash
LD_LIBRARY_PATH=<stage lib dir> ./build/test/DspTests_artefacts/Release/DspTests 'DelayTest.*'
```

Full-suite runs take ~14 min under load; per-wave work uses isolated build
directories and targeted filters, with the full suite as the end-of-batch
gate.

## What it covers

One file per subsystem, all in `test/src/`: NAM/IR loading and classification
(`local_load_tests`, `ir_classification_tests`, `padless_wav_tests`), the
reverb quality probes (P0 CPU-ceiling guards `reverb_ceiling_p0_tests`,
P1 reference-IR baseline table `reverb_quality_p1_tests`, per-mode probe
suites), IR convolver cost and block-size law (`budget_convolver_cost_tests`,
`ir_block_size_tests`), the worker pool (`multicore_tests`,
`worker_pool_tests`), latency/PDC (`latency_tests`, `pitch_shift_tests`),
chain behavior (`branch_tests`, `duplicate_tests`, `dual_mono_tests`,
`swap_fade_tests`, `wave_chain_tests`), presets and state (`preset_tests`,
`factory_preset_tests`, `state_cache_tests`, `clipboard_tests`), MIDI
(`midi_map_tests`), host-program behavior (`host_program_tests`), and the
per-effect guard families:

| Effect | Test file(s) | TEST count (2026-12-05) |
| --- | --- | --- |
| Rack Delay | `rack_delay_tests.cpp` | 70 |
| Studio Chorus | `studio_chorus_tests.cpp` | 40 |
| UniMod | `uni_mod_tests.cpp` + `uni_mod_drama_probe.cpp` | 28 + 8 |
| BBD Delay | `bbd_delay_tests.cpp` | 35 |
| Rack ReVerb | `rack_reverb_tests.cpp` | 26 |
| Studio Delay | `studio_delay_tests.cpp` | 16 |
| BBD Chorus | `bbd_chorus_tests.cpp` | 12 |

`uni_mod_drama_probe.cpp` is the house diagnostic-probe style: sweep tables
go to `std::cout`, the asserted drama guards pin the tuned character
(notch depth, sweep ratio, throb depth, feedback-sweep behavior) so it
cannot regress silently. `all_params_sweep_tests.cpp` carries the
kind-by-kind liveness sweep (`AllParamsSweep.EveryEffectParamIsLive`),
including toggle params via a per-kind `toggleParam` spec — the single
standing gate that catches dead knobs and dead buttons at the param level.

**Real-source rule:** the suite compiles the *real* plugin sources
(`plugin/src/*.cpp`, `plugin/include` headers) against the fixtures — never
copies or mocks of the engines. In `test/CMakeLists.txt` the only UI file
pulled in is `plugin/ui/core/Labels.cpp` (the `KnobScale` readout formatter
the scale-contract tests link); all of `plugin/ui`'s GUI sources are excluded
(HEADLESS=1), so a green `DspTests` run does **not** prove the UI links or
that a UI-layer fix is live — verify UI changes with a GUI build target
(the plugin/TileShot compile) plus screenshots.

Because GUI sources are excluded, a **UI-layer revert is not gtest-visible**:
the established proof standard for UI-only fixes is a param-level contract
pin driven through the real `setBlockParam`/ChainState path plus a negative
control reproducing the pre-fix rule, with screenshots covering the
presentation layer (precedent:
`RackReverb.Header24kClickFlipsRate48WithLitAndLatchCoherence`).

## Baseline failures and flake triage

A full-suite run is expected to fail **exactly** the standing baseline set —
7 tests as of commit `3f497ad` (2026-12-05): `AllParamsSweep.EveryEffectParamIsLive`
(the known dead `RackReverb:rackReverbNoise` knob entry),
`PlateComb.OtherModesStayBitIdentical`, `PlateFamily.DecayLawAcrossTheFamily`,
`ReverbQuality.TableBaseline_SixModes`, and the three `SpringCompare.*`
tests. **Triage rule for any extra failure: re-run it in isolation.**
Isolated pass = load flake (the parallel CPU-budget guards and
`WaveChain.StateSaveRestorePreservesWaveFields` flake under full-suite
load); isolated fail = real regression — stop and fix before shipping.
Watch item: `ConvolutionReverb.ModTapSmoothingLaw` and
`ConvolutionReverb.TwoFreshEnginesSameModLayer` have thrown NaN under
parallel load while passing isolated (build #3, 2026-12-05) — a recurring
reproduction points at an uninitialized/timing-sensitive path in the conv
mod layer, not at load.

## Fixture set

`test/files/` ships the ground truth:

- `a2-am-test-2.nam`, `a2-amp-test.nam`, `a2-amp-cab-test.nam` — NAM A2
  capture models (amp, amp+cab).
- `cab-ir-test.wav`, `cab-ir-test-2.wav` — cabinet impulse responses.
- `reverb-ir-mono-test.wav`, `reverb-ir-stereo-test.wav` — reverb IRs.
- `em240-gold-plate-5s.wav` — the EMT 240 gold-standard plate reference
  (5 s), the basis of the plate mode reference-IR law.

## Silent-0 gtest trap

A comma-separated filter list like
`--gtest_filter='A*,B*'` can run **0 tests and still exit 0** — a green
lie. A single-pattern filter (`'A*'`) always works. **After any gtest run,
confirm the "Running N tests" line is non-zero before trusting the result.**

## Suite size

The suite grows with features — **1177 tests as of commit `3f497ad`
(2026-12-05**, the UniMod + multi-family wave closeout; 1176 ran in the
consolidated build #3 gate**)**. History lower bounds: 1024 at `2d0de5b`
(2026-12-01), 511 through the T-DAT-001 era and the repo-organization
reorg, 487 at the R2 final cut (2026-10-15). A count here is a lower-bound
snapshot — **never assert a stale total on a red run**; check the build RC
and that the test names you expect actually ran.

## juce-end-to-end supplement (2026-10-18, `f0b06d4`)

A juce-end-to-end layer is an **additional UI test layer, not a
replacement** (spec spc-1792273651114-39383 — DspTests, the testbed
selftest, and TileShot goldens stay primary). The C++ client lives
in-tree at `libs/focusrite-e2e/` (wired via
`plugin/ui/testbed/CMakeLists.txt` `add_subdirectory` +
`focusrite-e2e::focusrite-e2e` link into UiTestbed); the JS client is
`plugin/ui/testbed/e2e/` (npm `package.json`, `node_modules/`
gitignored). First regression: `node-drag.js` (35 check() asserts as of the
m06828 batch, grown from the initial 13 — it catches the quarter-ghost /
no-ghost / top-left-box drag-ghost bugs plus the symmetric-swap, drop-glow,
right-press-survives-drag, and positional far-slot drop laws) runs with
`xvfb-run -a node plugin/ui/testbed/e2e/node-drag.js` (`T3K_E2E_APP` env
overrides the app binary). **Second regression: `conv-strip.js`** — an
**11-check** standalone script driving the `node-conv-strip` handler
(NodeViewE2E.cpp, ops select / export-click / curve-in / curve-out): probe
the 6-section `convStripStateForE2E()` string, the guarded export toast, the
Dwell label in the `<labels>` field, the buttons-beside-the-bar coordinates,
and the F In / F Out curve-band opens (`band=in` / `out`). It is a separate
script, not a node-drag.js section, because two AppConnections in one
process race on socket teardown (unregistered message → `Response::fail`,
TestCentre.cpp:97). The shipped
plugin binary is untouched — only UiTestbed hosts the e2e port
(`--e2e-test-port=`).

`script/tileshot-batch.sh` renders all TileShot kinds in parallel (one Xvfb
on a free high display, 8-way concurrency); TileShot is multi-instance-safe
which is what makes the fan-out valid. TileShot processes exit with a
pre-existing double-free **after** writing their PNGs — tolerate the abort
when a shot run is only used for screenshots.
